/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xobject.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

#include "xenia/base/byte_stream.h"
#include "xenia/base/clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_private.h"
#include "xenia/kernel/xenumerator.h"
#include "xenia/kernel/xevent.h"
#include "xenia/kernel/xfile.h"
#include "xenia/kernel/xmodule.h"
#include "xenia/kernel/xmutant.h"
#include "xenia/kernel/xnotifylistener.h"
#include "xenia/kernel/xsemaphore.h"
#include "xenia/kernel/xsymboliclink.h"
#include "xenia/kernel/xthread.h"
#include "xenia/xbox.h"

#if XE_PLATFORM_APPLE
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>
#endif  // XE_PLATFORM_APPLE

DEFINE_bool(
    alertable_wait_signalled_first, true,
    "An alertable wait whose object is already signalled returns signalled "
    "even with a user APC pending, as the console's kernel does. Off: a "
    "pending user APC ends the wait first, as before the threading port.",
    "Kernel");

namespace xe {
namespace kernel {

namespace {

// A POSIX host wait does not end when a guest APC is queued (the host user
// callback xeNtQueueApcThread sends only runs a no-op), so an alertable host
// wait checks for a pending guest user APC itself: before waiting, and on iOS
// between slices. Signalled objects still win over a pending APC: the wait
// checks them without waiting first, as the console does. Without it, an async
// read whose completion is a user APC queued inline (ReadFileEx) leaves the
// alertable wait for it hanging.
bool UserApcPendingForHostWait(uint32_t alertable) {
  return alertable && XThread::IsInThread() &&
         XThread::GetCurrentThread()->HasPendingUserApc();
}

}  // namespace

#if XE_PLATFORM_IOS
namespace {

// How often a blocked guest thread re-checks the iOS title-stop flag. A
// signaled wait object still wakes the host primitive immediately mid-slice,
// so this only bounds title-stop detection latency (not normal wait latency).
// Kept generous to minimize per-thread wakeup/clock churn while idle.
constexpr std::chrono::milliseconds kTitleStopWaitPollIntervalIOS(50);
// Slices of an alertable wait, to see an APC another thread queues (as the
// alertable KeDelayExecutionThread slices on iOS).
constexpr std::chrono::milliseconds kAlertableWaitPollIntervalIOS(10);

XThread* CurrentXThreadIOS() {
  if (!XThread::IsInThread()) {
    return nullptr;
  }

  return XThread::GetCurrentThread();
}

bool IsTitleStopPollThreadIOS(XThread* thread) {
  return thread &&
         (thread->is_guest_thread() || thread->can_debugger_suspend());
}

XThread* CurrentTitleStopPollThreadIOS() {
  auto* current_thread = CurrentXThreadIOS();
  return IsTitleStopPollThreadIOS(current_thread) ? current_thread : nullptr;
}

bool ShouldPollTitleStopIOS(KernelState* kernel_state) {
  return kernel_state && CurrentTitleStopPollThreadIOS();
}

void ExitCurrentTitleStopThreadIfRequestedIOS(KernelState* kernel_state) {
  auto* current_thread = CurrentTitleStopPollThreadIOS();
  if (!current_thread || !kernel_state ||
      !kernel_state->IsTitleStopRequestedIOS()) {
    return;
  }

  current_thread->Exit(0);
}

std::chrono::milliseconds TitleStopWaitSliceIOS(
    bool infinite_timeout, std::chrono::steady_clock::time_point deadline) {
  if (infinite_timeout) {
    return kTitleStopWaitPollIntervalIOS;
  }

  auto now = std::chrono::steady_clock::now();
  if (now >= deadline) {
    return std::chrono::milliseconds::zero();
  }

  auto remaining =
      std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
  return std::max(std::chrono::milliseconds(1),
                  std::min(kTitleStopWaitPollIntervalIOS, remaining));
}

bool TitleStopWaitTimedOutIOS(xe::threading::WaitResult result) {
  return result == xe::threading::WaitResult::kTimeout;
}

bool TitleStopWaitTimedOutIOS(
    const std::pair<xe::threading::WaitResult, size_t>& result) {
  return result.first == xe::threading::WaitResult::kTimeout;
}

template <typename WaitCall>
auto WaitWithTitleStopPollIOS(KernelState* kernel_state,
                              std::chrono::milliseconds timeout,
                              WaitCall wait_call, bool alertable = false) {
  if (!ShouldPollTitleStopIOS(kernel_state) ||
      timeout == std::chrono::milliseconds::zero()) {
    return wait_call(timeout);
  }

  const bool infinite_timeout = timeout == std::chrono::milliseconds::max();
  const auto deadline = infinite_timeout
                            ? std::chrono::steady_clock::time_point::max()
                            : std::chrono::steady_clock::now() + timeout;

  while (true) {
    ExitCurrentTitleStopThreadIfRequestedIOS(kernel_state);

    auto slice = TitleStopWaitSliceIOS(infinite_timeout, deadline);
    if (alertable) {
      slice = std::min(slice, kAlertableWaitPollIntervalIOS);
    }
    auto result = wait_call(slice);
    if (!TitleStopWaitTimedOutIOS(result)) {
      return result;
    }

    ExitCurrentTitleStopThreadIfRequestedIOS(kernel_state);
    if (!infinite_timeout && std::chrono::steady_clock::now() >= deadline) {
      return result;
    }
  }
}

}  // namespace
#endif  // XE_PLATFORM_IOS

XObject::XObject(Type type)
    : kernel_state_(nullptr), pointer_ref_count_(1), type_(type) {
  handles_.reserve(10);
}

XObject::XObject(KernelState* kernel_state, Type type, bool host_object)
    : kernel_state_(kernel_state),
      type_(type),
      pointer_ref_count_(1),
      guest_object_ptr_(0),
      allocated_guest_object_(false),
      host_object_(host_object) {
  handles_.reserve(10);

  // TODO: Assert kernel_state != nullptr in this constructor.
  if (kernel_state) {
    kernel_state->object_table()->AddHandle(this, nullptr);
  }
}

XObject::~XObject() {
  assert_true(handles_.empty());
  assert_zero(pointer_ref_count_);

  if (allocated_guest_object_) {
    uint32_t header_addr = guest_object_ptr_ - sizeof(X_OBJECT_HEADER);
    auto header = memory()->TranslateVirtual<X_OBJECT_HEADER*>(header_addr);

    // Free the object creation info
    if (header->object_type_ptr) {
      memory()->SystemHeapFree(header->object_type_ptr);
    }

    memory()->SystemHeapFree(header_addr - kGuestObjectPrePad);
  }
}

Emulator* XObject::emulator() const { return kernel_state_->emulator_; }
KernelState* XObject::kernel_state() const { return kernel_state_; }
Memory* XObject::memory() const { return kernel_state_->memory(); }

XObject::Type XObject::type() const { return type_; }

void XObject::RetainHandle() {
#if XE_PLATFORM_IOS
  if (handles_.empty()) {
    return;
  }
#endif  // XE_PLATFORM_IOS
  kernel_state_->object_table()->RetainHandle(handles_[0]);
}

bool XObject::ReleaseHandle() {
#if XE_PLATFORM_IOS
  if (handles_.empty()) {
    return false;
  }
#endif  // XE_PLATFORM_IOS
  // FIXME: Return true when handle is actually released.
  return kernel_state_->object_table()->ReleaseHandle(handles_[0]) ==
         X_STATUS_SUCCESS;
}

void XObject::Retain() { ++pointer_ref_count_; }

void XObject::Release() {
  if (--pointer_ref_count_ == 0) {
    delete this;
  }
}

X_STATUS XObject::Delete() {
  if (kernel_state_ == nullptr) {
    // Fake return value for api-scanner
    return X_STATUS_SUCCESS;
  } else {
    if (!name_.empty()) {
      kernel_state_->object_table()->RemoveNameMapping(name_);
    }
    return kernel_state_->object_table()->RemoveHandle(handles_[0]);
  }
}

bool XObject::SaveObject(ByteStream* stream) {
  stream->Write<uint32_t>(allocated_guest_object_);
  stream->Write<uint32_t>(guest_object_ptr_);

  stream->Write(uint32_t(handles_.size()));
  stream->Write(&handles_[0], handles_.size() * sizeof(X_HANDLE));

  return true;
}

bool XObject::RestoreObject(ByteStream* stream) {
  allocated_guest_object_ = stream->Read<uint32_t>() > 0;
  guest_object_ptr_ = stream->Read<uint32_t>();

  handles_.resize(stream->Read<uint32_t>());
  stream->Read(&handles_[0], handles_.size() * sizeof(X_HANDLE));

  // Restore our pointer to our handles in the object table.
  for (size_t i = 0; i < handles_.size(); i++) {
    kernel_state_->object_table()->RestoreHandle(handles_[i], this);
  }

  return true;
}

object_ref<XObject> XObject::Restore(KernelState* kernel_state, Type type,
                                     ByteStream* stream) {
  switch (type) {
    case Type::Enumerator:
      break;
    case Type::Event:
      return XEvent::Restore(kernel_state, stream);
    case Type::File:
      return XFile::Restore(kernel_state, stream);
    case Type::IOCompletion:
      break;
    case Type::Module:
      return XModule::Restore(kernel_state, stream);
    case Type::Mutant:
      return XMutant::Restore(kernel_state, stream);
    case Type::NotifyListener:
      return XNotifyListener::Restore(kernel_state, stream);
    case Type::Semaphore:
      return XSemaphore::Restore(kernel_state, stream);
    case Type::Session:
      break;
    case Type::Socket:
      break;
    case Type::SymbolicLink:
      return XSymbolicLink::Restore(kernel_state, stream);
    case Type::Thread:
      return XThread::Restore(kernel_state, stream);
    case Type::Timer:
      break;
    case Type::Undefined:
      break;
  }

  assert_always("No restore handler exists for this object!");
  return nullptr;
}

void XObject::SetAttributes(uint32_t obj_attributes_ptr) {
  if (!obj_attributes_ptr) {
    return;
  }

  auto name = util::TranslateAnsiStringAddress(
      memory(), xe::load_and_swap<uint32_t>(
                    memory()->TranslateVirtual(obj_attributes_ptr + 4)));
  if (!name.empty()) {
    name_ = std::string(name);
    kernel_state_->object_table()->AddNameMapping(name_, handles_[0]);
  }
}

uint32_t XObject::TimeoutTicksToMs(int64_t timeout_ticks) {
  if (timeout_ticks > 0) {
    // NetDll_WSAWaitForMultipleEvents provides timeout in form of MS.
    return (uint32_t)timeout_ticks;
  } else if (timeout_ticks < 0) {
    // Relative time.
    return (uint32_t)(-timeout_ticks / 10000);  // Ticks -> MS
  } else {
    return 0;
  }
}

namespace {
// Mirror NT-observable KTHREAD wait fields so guest code that inline-reads
// them gets live values. Returns null for non-guest host callers.
// Time each guest thread spends blocked in object waits, for
// shim::LogGuestThreadWaits: with a thread's CPU time it tells waiting on
// another thread apart from being ready to run without a core.
//
// Apple: the thread also reads its own CPU time and cycles per CPU kind
// (thread_selfcounts, THSC_TIME_CPI_PER_PERF_LEVEL) at most every 250 ms when
// it waits or sleeps, so the log can tell a thread that got slower because it
// ran on the efficiency cores, or at a lower clock, from one that got more
// work. The kernel's array is indexed by its CPU kind, efficiency first: on an
// A16 entry 0 ran at 2.0 GHz and entry 1 at 3.4 GHz.
constexpr uint32_t kGuestCoreLevels = 2;
constexpr uint32_t kGuestCoreEfficiency = 0;
constexpr uint32_t kGuestCorePerformance = 1;
struct GuestCoreCounts {
  uint64_t instructions = 0;
  uint64_t cycles = 0;
  uint64_t user_time_mach = 0;
  uint64_t system_time_mach = 0;
  // Energy the thread used on these cores (0 where the kernel doesn't give
  // it).
  uint64_t energy_nj = 0;
};
struct GuestWaitStats {
  uint32_t thread_id = 0;
  std::string name;  // guest_wait_stats_mutex
  std::atomic<uint64_t> us{0};
  std::atomic<uint64_t> count{0};
  std::atomic<uint64_t> max_us{0};
  // Time in XThread::Delay (guest sleeps and yields).
  std::atomic<uint64_t> sleep_us{0};
  std::atomic<uint64_t> sleep_count{0};
  // Per CPU kind since the last report, and the time between the readings
  // they came from (guest_wait_stats_mutex).
  GuestCoreCounts core_delta[kGuestCoreLevels] = {};
  uint64_t core_span_us = 0;
  // CPU kinds the kernel reports (1 on a CPU with one kind).
  uint32_t core_levels = 0;
  // Wait time by the thread whose signal ended the wait (XObject::Wait only;
  // waits on several objects and timeouts are not charged). The owner claims
  // the IDs; the last slot takes the rest.
  static constexpr uint32_t kWokenBySlots = 8;
  std::atomic<uint32_t> woken_by_id[kWokenBySlots] = {};
  std::atomic<uint64_t> woken_by_us[kWokenBySlots] = {};
  // The report the IDs were claimed in (owner only): each report starts the
  // slots afresh, so threads seen while loading don't hold them all.
  uint32_t woken_by_report = 0;
  // The thread's own last reading (only it touches these).
  GuestCoreCounts core_last[kGuestCoreLevels] = {};
  bool core_last_valid = false;
  std::chrono::steady_clock::time_point core_last_time;
};
std::mutex guest_wait_stats_mutex;
std::vector<GuestWaitStats*> guest_wait_stats;
thread_local GuestWaitStats* guest_wait_self = nullptr;
thread_local std::chrono::steady_clock::time_point guest_wait_start;
thread_local bool guest_wait_timing = false;
// The signaler of the object a successful single-object wait got, for
// WaitExit to charge the wait to.
thread_local uint32_t guest_wait_signaler = 0;
// Pseudo signalers: a wait that timed out, and the overflow slot.
constexpr uint32_t kWokenByTimeout = UINT32_MAX - 2;
// An object no NoteSignaler call has marked (a timer, a thread ending, ...):
// kWokenByUnmarked minus its type.
constexpr uint32_t kWokenByUnmarked = UINT32_MAX - 3;
constexpr uint32_t kWokenByUnmarkedTypes = 16;
uint32_t WokenBy(const XObject* object) {
  const uint32_t signaler = object->last_signaler();
  return signaler ? signaler
                  : kWokenByUnmarked - (uint32_t(object->type()) &
                                        (kWokenByUnmarkedTypes - 1));
}
std::atomic<uint32_t> guest_wait_report{0};

#if XE_PLATFORM_APPLE
using ThreadSelfCountsFn = int (*)(uint32_t kind, void* dst, size_t size);
constexpr uint32_t kThscTimeCpiPerPerfLevel = 4;
// The same with energy: struct thsc_time_energy_cpi.
constexpr uint32_t kThscTimeEnergyCpiPerPerfLevel = 6;
struct ThscTimeCpi {
  uint64_t instructions, cycles, system_time_mach, user_time_mach;
};
struct ThscTimeEnergyCpi {
  uint64_t instructions, cycles, system_time_mach, user_time_mach, energy_nj;
};
// The function, and hw.nperflevels, or nullptr when the OS lacks it.
ThreadSelfCountsFn GuestCoreCountsFn(uint32_t* levels_out) {
  static uint32_t levels = 0;
  static ThreadSelfCountsFn fn = []() -> ThreadSelfCountsFn {
    int nperflevels = 0;
    size_t size = sizeof(nperflevels);
    if (sysctlbyname("hw.nperflevels", &nperflevels, &size, nullptr, 0) ||
        nperflevels < 1 || nperflevels > 8) {
      return nullptr;
    }
    levels = uint32_t(nperflevels);
    return reinterpret_cast<ThreadSelfCountsFn>(
        dlsym(RTLD_DEFAULT, "thread_selfcounts"));
  }();
  *levels_out = levels;
  return fn;
}
#endif  // XE_PLATFORM_APPLE

void SampleGuestCoreCounts(GuestWaitStats* stats, XThread* self) {
#if XE_PLATFORM_APPLE
  const auto now = std::chrono::steady_clock::now();
  if (stats->core_last_valid &&
      now - stats->core_last_time < std::chrono::milliseconds(250)) {
    return;
  }
  uint32_t levels = 0;
  ThreadSelfCountsFn fn = GuestCoreCountsFn(&levels);
  if (!fn) {
    return;
  }
  GuestCoreCounts counts[8] = {};
  // With energy where the kernel supports it, else without.
  static std::atomic<bool> energy_supported{true};
  bool read = false;
  if (energy_supported.load(std::memory_order_relaxed)) {
    ThscTimeEnergyCpi raw[8] = {};
    if (!fn(kThscTimeEnergyCpiPerPerfLevel, raw, sizeof(raw[0]) * levels)) {
      for (uint32_t i = 0; i < levels; ++i) {
        counts[i] = {raw[i].instructions, raw[i].cycles,
                     raw[i].user_time_mach, raw[i].system_time_mach,
                     raw[i].energy_nj};
      }
      read = true;
    } else {
      energy_supported.store(false, std::memory_order_relaxed);
    }
  }
  if (!read) {
    ThscTimeCpi raw[8] = {};
    if (fn(kThscTimeCpiPerPerfLevel, raw, sizeof(raw[0]) * levels)) {
      return;
    }
    for (uint32_t i = 0; i < levels; ++i) {
      counts[i] = {raw[i].instructions, raw[i].cycles, raw[i].user_time_mach,
                   raw[i].system_time_mach, 0};
    }
  }
  // Entry 0 is the efficiency kind; fold any further kinds into the
  // performance one.
  GuestCoreCounts folded[kGuestCoreLevels] = {counts[0], {}};
  for (uint32_t i = 1; i < levels; ++i) {
    folded[1].instructions += counts[i].instructions;
    folded[1].cycles += counts[i].cycles;
    folded[1].user_time_mach += counts[i].user_time_mach;
    folded[1].system_time_mach += counts[i].system_time_mach;
    folded[1].energy_nj += counts[i].energy_nj;
  }
  std::lock_guard<std::mutex> lock(guest_wait_stats_mutex);
  stats->core_levels = levels;
  if (stats->core_last_valid) {
    stats->core_span_us += uint64_t(
        std::chrono::duration_cast<std::chrono::microseconds>(
            now - stats->core_last_time)
            .count());
    for (uint32_t i = 0; i < kGuestCoreLevels; ++i) {
      stats->core_delta[i].instructions +=
          folded[i].instructions - stats->core_last[i].instructions;
      stats->core_delta[i].cycles +=
          folded[i].cycles - stats->core_last[i].cycles;
      stats->core_delta[i].user_time_mach +=
          folded[i].user_time_mach - stats->core_last[i].user_time_mach;
      stats->core_delta[i].system_time_mach +=
          folded[i].system_time_mach - stats->core_last[i].system_time_mach;
      stats->core_delta[i].energy_nj +=
          folded[i].energy_nj - stats->core_last[i].energy_nj;
    }
  }
  std::memcpy(stats->core_last, folded, sizeof(folded));
  stats->core_last_valid = true;
  stats->core_last_time = now;
  stats->name = self->thread_name();
#else
  (void)stats;
  (void)self;
#endif  // XE_PLATFORM_APPLE
}

// The calling guest thread's stats, created on first use.
GuestWaitStats* GuestWaitSelf(XThread* self) {
  if (!guest_wait_self) {
    auto* stats = new GuestWaitStats();
    stats->thread_id = self->thread_id();
    stats->name = self->thread_name();
    std::lock_guard<std::mutex> lock(guest_wait_stats_mutex);
    guest_wait_stats.push_back(stats);
    guest_wait_self = stats;
  }
  return guest_wait_self;
}

X_KTHREAD* WaitEnter(uint32_t wait_reason, uint32_t processor_mode,
                     uint32_t alertable) {
  // Waits can come from non-guest host threads (e.g. waiting on a thread object
  // during teardown), where IsInThread() avoids GetCurrentThread() asserting.
  if (!XThread::IsInThread()) {
    return nullptr;
  }
  XThread* self = XThread::GetCurrentThread();
  auto* kthread = self->guest_object<X_KTHREAD>();
  auto* context = self->thread_state()->context();
  auto* kpcr = context->TranslateVirtualGPR<X_KPCR*>(context->r[13]);
  kthread->thread_state = KTHREAD_STATE_WAITING;
  kthread->wait_irql = kpcr->current_irql;
  kthread->wait_reason = static_cast<uint8_t>(wait_reason);
  kthread->processor_mode = static_cast<uint8_t>(processor_mode);
  kthread->alertable = alertable ? 1 : 0;
  SampleGuestCoreCounts(GuestWaitSelf(self), self);
  self->UpdateHighPriority();
  guest_wait_start = std::chrono::steady_clock::now();
  guest_wait_timing = true;
  return kthread;
}

void WaitExit(X_KTHREAD* kthread, X_STATUS result) {
  if (!kthread) {
    guest_wait_signaler = 0;
    return;
  }
  if (guest_wait_timing && guest_wait_self) {
    guest_wait_timing = false;
    const uint64_t us = uint64_t(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - guest_wait_start)
            .count());
    guest_wait_self->us.fetch_add(us, std::memory_order_relaxed);
    guest_wait_self->count.fetch_add(1, std::memory_order_relaxed);
    if (!guest_wait_signaler && result == X_STATUS_TIMEOUT) {
      guest_wait_signaler = kWokenByTimeout;
    }
    if (guest_wait_signaler) {
      GuestWaitStats* stats = guest_wait_self;
      const uint32_t report =
          guest_wait_report.load(std::memory_order_relaxed);
      if (stats->woken_by_report != report) {
        stats->woken_by_report = report;
        for (auto& woken_id : stats->woken_by_id) {
          woken_id.store(0, std::memory_order_relaxed);
        }
      }
      uint32_t slot = 0;
      for (; slot < GuestWaitStats::kWokenBySlots - 1; ++slot) {
        const uint32_t id =
            stats->woken_by_id[slot].load(std::memory_order_relaxed);
        if (id == guest_wait_signaler) {
          break;
        }
        if (!id) {
          stats->woken_by_id[slot].store(guest_wait_signaler,
                                         std::memory_order_relaxed);
          break;
        }
      }
      if (slot == GuestWaitStats::kWokenBySlots - 1) {
        stats->woken_by_id[slot].store(UINT32_MAX, std::memory_order_relaxed);
      }
      stats->woken_by_us[slot].fetch_add(us, std::memory_order_relaxed);
    }
    if (us > guest_wait_self->max_us.load(std::memory_order_relaxed)) {
      guest_wait_self->max_us.store(us, std::memory_order_relaxed);
    }
  }
  if (guest_wait_signaler && guest_wait_signaler ==
                                  XThread::audio_worker_thread_id()) {
    XThread::GetCurrentThread()->NoteAudioThread();
  }
  guest_wait_signaler = 0;
  kthread->thread_state = KTHREAD_STATE_RUNNING;
  kthread->wait_result = result;
}

// Drives the cooperative poll-yield loop for a fiber-backed waiter. Repeatedly
// runs |poll| (a zero-timeout acquire returning the terminal X_STATUS on
// success / abandon / failure, or std::nullopt while not yet signaled),
// yielding to the scheduler between attempts via BlockCurrentThread, until it
// resolves, an alertable user APC is pending, or |deadline_ms| (absolute host
// uptime, 0 = infinite) elapses. Polling the host primitive preserves its exact
// acquire semantics, only the blocking is made cooperative.
template <typename PollFn>
X_STATUS CooperativeWait(GuestScheduler* scheduler, X_KTHREAD* kthread,
                         bool alertable, uint64_t deadline_ms, PollFn&& poll) {
  while (true) {
    // The objects first: a signalled one satisfies the wait before user APCs
    // run.
    std::optional<X_STATUS> resolved = poll();
    if (resolved) {
      WaitExit(kthread, *resolved);
      return *resolved;
    }
    // Alertable waits return on a queued user APC (the cooperative equivalent
    // of a host alertable-wait wake), then the caller runs xeProcessUserApcs.
    if (alertable && XThread::GetCurrentThread()->HasPendingUserApc()) {
      WaitExit(kthread, X_STATUS_USER_APC);
      return X_STATUS_USER_APC;
    }
    if (deadline_ms != 0 && Clock::QueryHostUptimeMillis() >= deadline_ms) {
      WaitExit(kthread, X_STATUS_TIMEOUT);
      return X_STATUS_TIMEOUT;
    }
    scheduler->BlockCurrentThread();
  }
}
}  // namespace

void XObject::NoteSignaler() {
  uint32_t id = UINT32_MAX - 1;  // A thread outside the guest's.
  if (XThread::IsInThread()) {
    id = XThread::GetCurrentThread()->thread_id();
  }
  if (last_signaler_.load(std::memory_order_relaxed) != id) {
    last_signaler_.store(id, std::memory_order_relaxed);
  }
}

X_STATUS XObject::Wait(uint32_t wait_reason, uint32_t processor_mode,
                       uint32_t alertable, uint64_t* opt_timeout) {
  auto wait_handle = GetWaitHandle();
  if (!wait_handle) {
    // Object doesn't support waiting.
    return X_STATUS_SUCCESS;
  }

  if (GuestScheduler::enabled() && XThread::GetCurrentFiberThread()) {
    // Cooperative path: poll the host primitive (preserving its exact
    // semantics) and yield the fiber between polls instead of blocking the
    // dispatch host thread.
    auto* scheduler = kernel_state()->guest_scheduler();
    X_KTHREAD* kthread = WaitEnter(wait_reason, processor_mode, alertable);
    uint64_t deadline_ms = opt_timeout ? Clock::QueryHostUptimeMillis() +
                                             Clock::ScaleGuestDurationMillis(
                                                 TimeoutTicksToMs(*opt_timeout))
                                       : 0;
    return CooperativeWait(
        scheduler, kthread, alertable != 0, deadline_ms,
        [&]() -> std::optional<X_STATUS> {
          auto poll = xe::threading::Wait(wait_handle, alertable ? true : false,
                                          std::chrono::milliseconds(0));
          switch (poll) {
            case xe::threading::WaitResult::kSuccess: {
              auto current_thread = XThread::GetCurrentThread();
              if (current_thread) {
                current_thread->BoostOnWake(priority_increment());
              }
              WaitCallback();
              return X_STATUS_SUCCESS;
            }
            case xe::threading::WaitResult::kUserCallback:
              return X_STATUS_USER_APC;
            case xe::threading::WaitResult::kTimeout:
              return std::nullopt;  // not signaled yet
            default:
            case xe::threading::WaitResult::kAbandoned:
            case xe::threading::WaitResult::kFailed:
              return X_STATUS_ABANDONED_WAIT_0;
          }
        });
  }

  auto timeout_ms =
      opt_timeout ? std::chrono::milliseconds(Clock::ScaleGuestDurationMillis(
                        TimeoutTicksToMs(*opt_timeout)))
                  : std::chrono::milliseconds::max();

  X_KTHREAD* kthread = WaitEnter(wait_reason, processor_mode, alertable);
  auto result =
#if XE_PLATFORM_IOS
      WaitWithTitleStopPollIOS(
          kernel_state_, timeout_ms,
          [wait_handle, alertable](std::chrono::milliseconds wait_timeout) {
            if (UserApcPendingForHostWait(alertable)) {
              // A signalled object satisfies the wait before user APCs run.
              auto probe =
                  !cvars::alertable_wait_signalled_first
                      ? xe::threading::WaitResult::kTimeout
                      : xe::threading::Wait(wait_handle, false,
                                               std::chrono::milliseconds(0));
              return probe == xe::threading::WaitResult::kTimeout
                         ? xe::threading::WaitResult::kUserCallback
                         : probe;
            }
            return xe::threading::Wait(wait_handle, alertable ? true : false,
                                       wait_timeout);
          },
          alertable != 0);
#else
      [&]() {
        if (UserApcPendingForHostWait(alertable)) {
          // A signalled object satisfies the wait before user APCs run.
          auto probe =
                  !cvars::alertable_wait_signalled_first
                      ? xe::threading::WaitResult::kTimeout
                      : xe::threading::Wait(wait_handle, false,
                                           std::chrono::milliseconds(0));
          return probe == xe::threading::WaitResult::kTimeout
                     ? xe::threading::WaitResult::kUserCallback
                     : probe;
        }
        return xe::threading::Wait(wait_handle, alertable ? true : false,
                                   timeout_ms);
      }();
#endif  // XE_PLATFORM_IOS

  switch (result) {
    case xe::threading::WaitResult::kSuccess:
    case xe::threading::WaitResult::kUserCallback: {
      if (XThread::IsInThread()) {
        XThread::GetCurrentThread()->BoostOnWake(priority_increment());
      }
      if (result == xe::threading::WaitResult::kSuccess) {
        WaitCallback();
        guest_wait_signaler = WokenBy(this);
        WaitExit(kthread, X_STATUS_SUCCESS);
        return X_STATUS_SUCCESS;
      }
      WaitExit(kthread, X_STATUS_USER_APC);
      return X_STATUS_USER_APC;
    }
    case xe::threading::WaitResult::kTimeout:
      xe::threading::MaybeYield();
      WaitExit(kthread, X_STATUS_TIMEOUT);
      return X_STATUS_TIMEOUT;
    default:
    case xe::threading::WaitResult::kAbandoned:
    case xe::threading::WaitResult::kFailed:
      WaitExit(kthread, X_STATUS_ABANDONED_WAIT_0);
      return X_STATUS_ABANDONED_WAIT_0;
  }
}

X_STATUS XObject::SignalAndWait(XObject* signal_object, XObject* wait_object,
                                uint32_t wait_reason, uint32_t processor_mode,
                                uint32_t alertable, uint64_t* opt_timeout) {
  if (GuestScheduler::enabled() && XThread::GetCurrentFiberThread()) {
    // Cooperative: atomically signal + try-acquire with a zero timeout, then
    // fall into the cooperative poll loop on wait_object if it didn't acquire
    // immediately. The signal happens once, atomically, in this first call.
    auto* scheduler = wait_object->kernel_state()->guest_scheduler();
    X_KTHREAD* kthread = WaitEnter(wait_reason, processor_mode, alertable);
    auto first = xe::threading::SignalAndWait(
        signal_object->GetWaitHandle(), wait_object->GetWaitHandle(),
        alertable ? true : false, std::chrono::milliseconds(0));
    switch (first) {
      case xe::threading::WaitResult::kSuccess: {
        auto* current = XThread::GetCurrentThread();
        if (current) {
          current->BoostOnWake(wait_object->priority_increment());
        }
        wait_object->WaitCallback();
        WaitExit(kthread, X_STATUS_SUCCESS);
        return X_STATUS_SUCCESS;
      }
      case xe::threading::WaitResult::kUserCallback:
        WaitExit(kthread, X_STATUS_USER_APC);
        return X_STATUS_USER_APC;
      case xe::threading::WaitResult::kTimeout:
        break;  // signal done; wait_object would block -- poll cooperatively
      default:
      case xe::threading::WaitResult::kAbandoned:
      case xe::threading::WaitResult::kFailed:
        WaitExit(kthread, X_STATUS_ABANDONED_WAIT_0);
        return X_STATUS_ABANDONED_WAIT_0;
    }
    auto* wait_handle = wait_object->GetWaitHandle();
    uint64_t deadline_ms = opt_timeout ? Clock::QueryHostUptimeMillis() +
                                             Clock::ScaleGuestDurationMillis(
                                                 TimeoutTicksToMs(*opt_timeout))
                                       : 0;
    return CooperativeWait(
        scheduler, kthread, alertable != 0, deadline_ms,
        [&]() -> std::optional<X_STATUS> {
          auto poll = xe::threading::Wait(wait_handle, alertable ? true : false,
                                          std::chrono::milliseconds(0));
          switch (poll) {
            case xe::threading::WaitResult::kSuccess: {
              auto* current = XThread::GetCurrentThread();
              if (current) {
                current->BoostOnWake(wait_object->priority_increment());
              }
              wait_object->WaitCallback();
              return X_STATUS_SUCCESS;
            }
            case xe::threading::WaitResult::kUserCallback:
              return X_STATUS_USER_APC;
            case xe::threading::WaitResult::kTimeout:
              return std::nullopt;
            default:
            case xe::threading::WaitResult::kAbandoned:
            case xe::threading::WaitResult::kFailed:
              return X_STATUS_ABANDONED_WAIT_0;
          }
        });
  }

  auto timeout_ms =
      opt_timeout ? std::chrono::milliseconds(Clock::ScaleGuestDurationMillis(
                        TimeoutTicksToMs(*opt_timeout)))
                  : std::chrono::milliseconds::max();

  X_KTHREAD* kthread = WaitEnter(wait_reason, processor_mode, alertable);
  auto result = xe::threading::SignalAndWait(
      signal_object->GetWaitHandle(), wait_object->GetWaitHandle(),
      alertable ? true : false, timeout_ms);

  switch (result) {
    case xe::threading::WaitResult::kSuccess:
    case xe::threading::WaitResult::kUserCallback: {
      if (XThread::IsInThread()) {
        XThread::GetCurrentThread()->BoostOnWake(
            wait_object->priority_increment());
      }
      if (result == xe::threading::WaitResult::kSuccess) {
        wait_object->WaitCallback();
        WaitExit(kthread, X_STATUS_SUCCESS);
        return X_STATUS_SUCCESS;
      }
      WaitExit(kthread, X_STATUS_USER_APC);
      return X_STATUS_USER_APC;
    }
    case xe::threading::WaitResult::kTimeout:
      xe::threading::MaybeYield();
      WaitExit(kthread, X_STATUS_TIMEOUT);
      return X_STATUS_TIMEOUT;
    default:
    case xe::threading::WaitResult::kAbandoned:
    case xe::threading::WaitResult::kFailed:
      WaitExit(kthread, X_STATUS_ABANDONED_WAIT_0);
      return X_STATUS_ABANDONED_WAIT_0;
  }
}

X_STATUS XObject::WaitMultiple(uint32_t count, XObject** objects,
                               uint32_t wait_type, uint32_t wait_reason,
                               uint32_t processor_mode, uint32_t alertable,
                               uint64_t* opt_timeout) {
  xe::threading::WaitHandle* wait_handles[64];

  for (size_t i = 0; i < count; ++i) {
    wait_handles[i] = objects[i]->GetWaitHandle();
    assert_not_null(wait_handles[i]);
  }
#if XE_PLATFORM_IOS
  KernelState* wait_kernel_state = count ? objects[0]->kernel_state_ : nullptr;
#endif  // XE_PLATFORM_IOS

  if (GuestScheduler::enabled() && count > 0 &&
      XThread::GetCurrentFiberThread()) {
    // Cooperative path: poll (WaitAny/WaitAll at zero timeout, preserving the
    // host primitives' atomic acquire) and yield between polls. WaitMultiple is
    // static, so reach the scheduler through an object.
    auto* scheduler = objects[0]->kernel_state()->guest_scheduler();
    X_KTHREAD* kthread = WaitEnter(wait_reason, processor_mode, alertable);
    uint64_t deadline_ms = opt_timeout ? Clock::QueryHostUptimeMillis() +
                                             Clock::ScaleGuestDurationMillis(
                                                 TimeoutTicksToMs(*opt_timeout))
                                       : 0;
    return CooperativeWait(
        scheduler, kthread, alertable != 0, deadline_ms,
        [&]() -> std::optional<X_STATUS> {
          if (wait_type) {
            auto r = xe::threading::WaitAny(wait_handles, count,
                                            alertable ? true : false,
                                            std::chrono::milliseconds(0));
            switch (r.first) {
              case xe::threading::WaitResult::kSuccess: {
                objects[r.second]->WaitCallback();
                auto* current = XThread::GetCurrentThread();
                if (current) {
                  current->BoostOnWake(objects[r.second]->priority_increment());
                }
                return X_STATUS(r.second);
              }
              case xe::threading::WaitResult::kUserCallback:
                return X_STATUS_USER_APC;
              case xe::threading::WaitResult::kTimeout:
                return std::nullopt;
              case xe::threading::WaitResult::kAbandoned:
                return X_STATUS(X_STATUS_ABANDONED_WAIT_0 + r.second);
              default:
              case xe::threading::WaitResult::kFailed:
                return X_STATUS_UNSUCCESSFUL;
            }
          }
          auto r = xe::threading::WaitAll(wait_handles, count,
                                          alertable ? true : false,
                                          std::chrono::milliseconds(0));
          switch (r) {
            case xe::threading::WaitResult::kSuccess: {
              uint32_t boost_increment = 0;
              for (uint32_t i = 0; i < count; i++) {
                objects[i]->WaitCallback();
                if (objects[i]->priority_increment() > boost_increment) {
                  boost_increment = objects[i]->priority_increment();
                }
              }
              auto* current = XThread::GetCurrentThread();
              if (current) {
                current->BoostOnWake(boost_increment);
              }
              return X_STATUS_SUCCESS;
            }
            case xe::threading::WaitResult::kUserCallback:
              return X_STATUS_USER_APC;
            case xe::threading::WaitResult::kTimeout:
              return std::nullopt;
            default:
            case xe::threading::WaitResult::kAbandoned:
            case xe::threading::WaitResult::kFailed:
              return X_STATUS_ABANDONED_WAIT_0;
          }
        });
  }

  auto timeout_ms =
      opt_timeout ? std::chrono::milliseconds(Clock::ScaleGuestDurationMillis(
                        TimeoutTicksToMs(*opt_timeout)))
                  : std::chrono::milliseconds::max();

  X_KTHREAD* kthread = WaitEnter(wait_reason, processor_mode, alertable);
  X_STATUS status;
  uint32_t boost_increment = 0;
  if (wait_type) {
    auto result =
#if XE_PLATFORM_IOS
        WaitWithTitleStopPollIOS(
            wait_kernel_state, timeout_ms,
            [&](std::chrono::milliseconds wait_timeout)
                -> std::pair<xe::threading::WaitResult, size_t> {
              if (UserApcPendingForHostWait(alertable)) {
                // Signalled objects satisfy the wait before user APCs run.
                auto probe =
                  !cvars::alertable_wait_signalled_first
                      ? std::make_pair(xe::threading::WaitResult::kTimeout,
                                       size_t(0))
                      : xe::threading::WaitAny(
                    wait_handles, count, false, std::chrono::milliseconds(0));
                if (probe.first == xe::threading::WaitResult::kTimeout) {
                  probe = {xe::threading::WaitResult::kUserCallback, 0};
                }
                return probe;
              }
              return xe::threading::WaitAny(
                  wait_handles, count, alertable ? true : false, wait_timeout);
            },
            alertable != 0);
#else
        [&]() -> std::pair<xe::threading::WaitResult, size_t> {
      if (UserApcPendingForHostWait(alertable)) {
        // Signalled objects satisfy the wait before user APCs run.
        auto probe =
                  !cvars::alertable_wait_signalled_first
                      ? std::make_pair(xe::threading::WaitResult::kTimeout,
                                       size_t(0))
                      : xe::threading::WaitAny(wait_handles, count, false,
                                            std::chrono::milliseconds(0));
        if (probe.first == xe::threading::WaitResult::kTimeout) {
          probe = {xe::threading::WaitResult::kUserCallback, 0};
        }
        return probe;
      }
      return xe::threading::WaitAny(wait_handles, count,
                                    alertable ? true : false, timeout_ms);
    }();
#endif  // XE_PLATFORM_IOS
    switch (result.first) {
      case xe::threading::WaitResult::kSuccess:
        objects[result.second]->WaitCallback();
        boost_increment = objects[result.second]->priority_increment();
        guest_wait_signaler = WokenBy(objects[result.second]);
        status = X_STATUS(result.second);
        break;
      case xe::threading::WaitResult::kUserCallback:
        status = X_STATUS_USER_APC;
        break;
      case xe::threading::WaitResult::kTimeout:
        xe::threading::MaybeYield();
        status = X_STATUS_TIMEOUT;
        break;
      case xe::threading::WaitResult::kAbandoned:
        status = X_STATUS(X_STATUS_ABANDONED_WAIT_0 + result.second);
        break;
      default:
      case xe::threading::WaitResult::kFailed:
        status = X_STATUS_UNSUCCESSFUL;
        break;
    }
  } else {
    auto result =
#if XE_PLATFORM_IOS
        WaitWithTitleStopPollIOS(
            wait_kernel_state, timeout_ms,
            [&](std::chrono::milliseconds wait_timeout)
                -> xe::threading::WaitResult {
              if (UserApcPendingForHostWait(alertable)) {
                // Signalled objects satisfy the wait before user APCs run.
                auto probe =
                  !cvars::alertable_wait_signalled_first
                      ? xe::threading::WaitResult::kTimeout
                      : xe::threading::WaitAll(
                    wait_handles, count, false, std::chrono::milliseconds(0));
                return probe == xe::threading::WaitResult::kTimeout
                           ? xe::threading::WaitResult::kUserCallback
                           : probe;
              }
              return xe::threading::WaitAll(
                  wait_handles, count, alertable ? true : false, wait_timeout);
            },
            alertable != 0);
#else
        [&]() {
          if (UserApcPendingForHostWait(alertable)) {
            // Signalled objects satisfy the wait before user APCs run.
            auto probe =
                  !cvars::alertable_wait_signalled_first
                      ? xe::threading::WaitResult::kTimeout
                      : xe::threading::WaitAll(wait_handles, count, false,
                                                std::chrono::milliseconds(0));
            return probe == xe::threading::WaitResult::kTimeout
                       ? xe::threading::WaitResult::kUserCallback
                       : probe;
          }
          return xe::threading::WaitAll(wait_handles, count,
                                        alertable ? true : false, timeout_ms);
        }();
#endif  // XE_PLATFORM_IOS
    switch (result) {
      case xe::threading::WaitResult::kSuccess:
        for (uint32_t i = 0; i < count; i++) {
          objects[i]->WaitCallback();
          // Use the largest increment among the signaled objects.
          if (objects[i]->priority_increment() > boost_increment) {
            boost_increment = objects[i]->priority_increment();
          }
        }
        status = X_STATUS_SUCCESS;
        break;
      case xe::threading::WaitResult::kUserCallback:
        status = X_STATUS_USER_APC;
        break;
      case xe::threading::WaitResult::kTimeout:
        xe::threading::MaybeYield();
        status = X_STATUS_TIMEOUT;
        break;
      default:
      case xe::threading::WaitResult::kAbandoned:
      case xe::threading::WaitResult::kFailed:
        status = X_STATUS_ABANDONED_WAIT_0;
        break;
    }
  }

  // Apply priority boost if the thread actually blocked (not on
  // timeout/failure).
  if (status != X_STATUS_TIMEOUT && status != X_STATUS_UNSUCCESSFUL &&
      status != X_STATUS_ABANDONED_WAIT_0) {
    if (XThread::IsInThread()) {
      XThread::GetCurrentThread()->BoostOnWake(boost_increment);
    }
  }
  WaitExit(kthread, status);
  return status;
}

uint8_t* XObject::CreateNative(uint32_t size) {
  auto global_lock = xe::global_critical_region::AcquireDirect();

  static_assert((kGuestObjectPrePad + sizeof(X_OBJECT_HEADER)) % 32 == 0);

  uint32_t total_size = kGuestObjectPrePad + sizeof(X_OBJECT_HEADER) + size;

  auto mem = memory()->SystemHeapAlloc(total_size);
  if (!mem) {
    // Out of memory!
    return nullptr;
  }

  allocated_guest_object_ = true;
  memory()->Zero(mem, total_size);
  uint32_t header_addr = mem + kGuestObjectPrePad;
  SetNativePointer(header_addr + sizeof(X_OBJECT_HEADER), true);

  auto header = memory()->TranslateVirtual<X_OBJECT_HEADER*>(header_addr);

  auto object_type = memory()->SystemHeapAlloc(sizeof(X_OBJECT_TYPE));
  if (object_type) {
    // Set it up in the header.
    // Some kernel method is accessing this struct and dereferencing a member
    // @ offset 0x14
    header->object_type_ptr = object_type;
  }

  return memory()->TranslateVirtual(guest_object_ptr_);
}

void XObject::SetNativePointer(uint32_t native_ptr, bool uninitialized) {
  auto global_lock = xe::global_critical_region::AcquireDirect();

  // If hit: We've already setup the native ptr with CreateNative!
  assert_zero(guest_object_ptr_);

  auto header =
      kernel_state_->memory()->TranslateVirtual<X_DISPATCH_HEADER*>(native_ptr);

  // Memory uninitialized, so don't bother with the check.
  if (!uninitialized) {
    assert_true(!(header->wait_list.blink_ptr & 0x1));
  }

  // Stash pointer in struct.
  // FIXME: This assumes the object has a dispatch header (some don't!)
  StashHandle(header, handle());

  guest_object_ptr_ = native_ptr;
}

object_ref<XObject> XObject::GetNativeObject(KernelState* kernel_state,
                                             void* native_ptr, int32_t as_type,
                                             bool already_locked) {
  assert_not_null(native_ptr);

  // Unfortunately the XDK seems to inline some KeInitialize calls, meaning
  // we never see it and just randomly start getting passed events/timers/etc.
  // Luckily it seems like all other calls (Set/Reset/Wait/etc) are used and
  // we don't have to worry about PPC code poking the struct. Because of that,
  // we init on first use, store our handle in the struct, and dereference it
  // each time.
  // We identify this by setting wait_list.flink_ptr to a magic value. When set,
  // wait_list.blink_ptr will hold a handle to our object.
  if (!already_locked) {
    global_critical_region::mutex().lock();
  }

  XObject* result;

  auto header = reinterpret_cast<X_DISPATCH_HEADER*>(native_ptr);
  if (as_type == -1) {
    as_type = header->type;
  }

  if (header->wait_list.flink_ptr == kXObjSignature) {
    // Already initialized.
    // TODO: assert if the type of the object != as_type
    uint32_t handle = header->wait_list.blink_ptr;
    result = kernel_state->object_table()
                 ->LookupObject<XObject>(handle, true)
                 .release();
  } else {
    // First use, create new.
    // https://www.nirsoft.net/kernel_struct/vista/KOBJECTS.html
    XObject* object = nullptr;
    switch (as_type) {
      case 0:  // EventNotificationObject
      case 1:  // EventSynchronizationObject
      {
        auto ev = new XEvent(kernel_state);
        ev->InitializeNative(native_ptr, header);
        object = ev;
      } break;
      case 2:  // MutantObject
      {
        auto mutant = new XMutant(kernel_state);
        mutant->InitializeNative(native_ptr, header);
        object = mutant;
      } break;
      case 5:  // SemaphoreObject
      {
        auto sem = new XSemaphore(kernel_state);
        auto success = sem->InitializeNative(native_ptr, header);
        // Can't report failure to the guest at late initialization:
        assert_true(success);
        object = sem;
      } break;
      case 3:   // ProcessObject
      case 4:   // QueueObject
      case 6:   // ThreadObject
      case 7:   // GateObject
      case 8:   // TimerNotificationObject
      case 9:   // TimerSynchronizationObject
      case 18:  // ApcObject
      case 19:  // DpcObject
      case 20:  // DeviceQueueObject
      case 21:  // EventPairObject
      case 22:  // InterruptObject
      case 23:  // ProfileObject
      case 24:  // ThreadedDpcObject
      default:
        // Unimplemented object type - just log and return nullptr
        XELOGW("GetNativeObject: Unimplemented object type {}", as_type);
        result = nullptr;
    }
    // InitializeNative paths call SetNativePointer, which stashes the handle.
    // New object types (when implemented) must do the same.
    result = object;
  }

  if (!already_locked) {
    global_critical_region::mutex().unlock();
  }
  return object_ref<XObject>(result);
}

namespace shim {
void NoteGuestThreadSleep(uint64_t us) {
  if (!XThread::IsInThread()) {
    return;
  }
  XThread* self = XThread::GetCurrentThread();
  GuestWaitStats* stats = GuestWaitSelf(self);
  stats->sleep_us.fetch_add(us, std::memory_order_relaxed);
  stats->sleep_count.fetch_add(1, std::memory_order_relaxed);
  SampleGuestCoreCounts(stats, self);
}

void LogGuestThreadWaits() {
  static auto last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  const uint64_t window_us = uint64_t(
      std::chrono::duration_cast<std::chrono::microseconds>(now - last)
          .count());
  last = now;
  if (!window_us) {
    return;
  }
#if XE_PLATFORM_APPLE
  static const double mach_to_us = []() {
    mach_timebase_info_data_t timebase = {};
    mach_timebase_info(&timebase);
    return timebase.denom ? double(timebase.numer) / timebase.denom / 1000.0
                          : 1.0 / 1000.0;
  }();
#else
  const double mach_to_us = 1.0 / 1000.0;
#endif
  struct Row {
    uint64_t us, count, max_us, sleep_us, sleep_count;
    // (us, thread ID) of the threads whose signals ended waits.
    std::vector<std::pair<uint64_t, uint32_t>> woken_by;
    uint32_t thread_id;
    std::string name;
    GuestCoreCounts core[kGuestCoreLevels];
    uint64_t core_span_us;
    uint32_t core_levels;
    double cpu_us;
  };
  std::vector<Row> rows;
  {
    std::lock_guard<std::mutex> lock(guest_wait_stats_mutex);
    for (GuestWaitStats* stats : guest_wait_stats) {
      Row row{stats->us.exchange(0),
              stats->count.exchange(0),
              stats->max_us.exchange(0),
              stats->sleep_us.exchange(0),
              stats->sleep_count.exchange(0),
              {},
              stats->thread_id,
              stats->name,
              {},
              stats->core_span_us,
              stats->core_levels,
              0.0};
      for (uint32_t slot = 0; slot < GuestWaitStats::kWokenBySlots; ++slot) {
        const uint64_t woken_us = stats->woken_by_us[slot].exchange(0);
        if (woken_us) {
          row.woken_by.emplace_back(woken_us,
                                    stats->woken_by_id[slot].load());
        }
      }
      std::sort(row.woken_by.rbegin(), row.woken_by.rend());
      std::memcpy(row.core, stats->core_delta, sizeof(row.core));
      std::memset(stats->core_delta, 0, sizeof(stats->core_delta));
      stats->core_span_us = 0;
      for (const GuestCoreCounts& core : row.core) {
        row.cpu_us +=
            (core.user_time_mach + core.system_time_mach) * mach_to_us;
      }
      if (row.count || row.sleep_count) {
        rows.push_back(std::move(row));
      }
    }
  }
  guest_wait_report.fetch_add(1, std::memory_order_relaxed);
  if (rows.empty()) {
    return;
  }
  // Names for the woken-by lists.
  std::map<uint32_t, std::string> names;
  for (const Row& row : rows) {
    names[row.thread_id] = row.name;
  }
  // Busiest on the CPU first, then by waits.
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    if (a.cpu_us != b.cpu_us) {
      return a.cpu_us > b.cpu_us;
    }
    return a.count + a.sleep_count > b.count + b.sleep_count;
  });
  std::string text;
  for (size_t i = 0; i < std::min<size_t>(rows.size(), 12); ++i) {
    const Row& row = rows[i];
    text += fmt::format(
        "; {:08X} {}: waits {}% ({}, longest {:.1f} ms), sleeps {}% ({})",
        row.thread_id, row.name, row.us * 100 / window_us, row.count,
        row.max_us / 1000.0, row.sleep_us * 100 / window_us, row.sleep_count);
    // Whose signal the waits ended on: the thread this one waits for.
    for (size_t j = 0; j < std::min<size_t>(row.woken_by.size(), 3); ++j) {
      const auto& [woken_us, woken_id] = row.woken_by[j];
      const uint64_t woken_percent = woken_us * 100 / window_us;
      if (!woken_percent) {
        break;
      }
      std::string who;
      if (woken_id == UINT32_MAX) {
        who = "others";
      } else if (woken_id == UINT32_MAX - 1) {
        who = "a host thread";
      } else if (woken_id == kWokenByTimeout) {
        who = "timeouts";
      } else if (woken_id <= kWokenByUnmarked &&
                 woken_id > kWokenByUnmarked - kWokenByUnmarkedTypes) {
        static const char* const kTypeNames[] = {
            "undefined", "enumerator", "event",     "file",
            "I/O completion", "module", "mutant",  "notify listener",
            "semaphore", "session",    "socket",    "symbolic link",
            "thread",    "timer",      "device",    "object"};
        who = fmt::format("an unmarked {}",
                          kTypeNames[kWokenByUnmarked - woken_id]);
      } else {
        auto it = names.find(woken_id);
        if (it != names.end()) {
          who = it->second;
        } else if (auto woken_thread =
                       kernel_state()->GetThreadByID(woken_id)) {
          who = woken_thread->thread_name();
          names[woken_id] = who;
        } else {
          who = fmt::format("{:08X}", woken_id);
        }
      }
      text += fmt::format("{} {}% {}", j ? "," : ", woken by", woken_percent,
                          who);
    }
    // CPU time on each kind of core, as a share of the time the readings
    // span (a thread that went long without waiting or sleeping is read
    // late), with its clock and instructions per cycle.
    const double span_us =
        double(row.core_span_us ? row.core_span_us : window_us);
    static const uint32_t kOrder[kGuestCoreLevels] = {kGuestCorePerformance,
                                                     kGuestCoreEfficiency};
    for (uint32_t level : kOrder) {
      const GuestCoreCounts& core = row.core[level];
      const double cpu_us =
          (core.user_time_mach + core.system_time_mach) * mach_to_us;
      if (cpu_us < 1000.0) {
        continue;
      }
      const char* kind = row.core_levels < 2 ? "CPU"
                         : level == kGuestCorePerformance ? "P"
                                                          : "E";
      text += fmt::format(", {} {:.0f}% at {:.2f} GHz IPC {:.2f}", kind,
                          cpu_us * 100.0 / span_us,
                          core.cycles / (cpu_us * 1000.0),
                          core.cycles ? double(core.instructions) / core.cycles
                                      : 0.0);
      if (core.energy_nj) {
        // nJ per microsecond is mW.
        text += fmt::format(" {:.0f} mW", core.energy_nj / span_us);
      }
    }
  }
  XELOGI(
      "Guest thread waits over {:.1f} s (busiest on the CPU first: time "
      "blocked in object waits and in sleeps or yields, then CPU time on "
      "performance (P) and efficiency (E) cores, with clock, instructions per "
      "cycle and average power){}",
      window_us / 1e6, text);
}
}  // namespace shim

}  // namespace kernel
}  // namespace xe