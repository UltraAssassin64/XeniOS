/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2015 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/util/shim_utils.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "xenia/base/platform.h"
#if XE_PLATFORM_APPLE && XE_ARCH_ARM64
#include <mach/mach.h>
#include <pthread.h>
#endif
#if !XE_PLATFORM_WIN32
#include <cxxabi.h>
#include <dlfcn.h>
#endif

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/clock.h"
#include "xenia/base/developer_mode.h"
#include "xenia/base/mutex.h"
#include "xenia/base/threading.h"
#include "xenia/cpu/backend/backend.h"
#include "xenia/cpu/backend/code_cache.h"
#include "xenia/cpu/function.h"
#include "xenia/cpu/processor.h"
#include "xenia/kernel/kernel_flags.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/object_table.h"
#include "xenia/kernel/xevent.h"
#include "xenia/kernel/xobject.h"
#include "xenia/kernel/xthread.h"
#include "xenia/vfs/entry.h"
namespace xe {
namespace kernel {
namespace shim {

thread_local StringBuffer string_buffer_;

StringBuffer* thread_local_string_buffer() { return &string_buffer_; }

XThread* ContextParam::CurrentXThread() const {
  return XThread::GetCurrentThread();
}

namespace {
// What each guest thread is doing in the kernel, readable from any thread so
// a stall report can show every thread. Entries are allocated once per host
// thread and never freed, so a report never reads freed memory.
struct KernelCallThreadState {
  std::atomic<const cpu::Export*> last_export{nullptr};
  std::atomic<uint64_t> call_count{0};
  std::atomic<uint64_t> enter_ms{0};
  std::atomic<bool> in_call{false};
  std::atomic<uint32_t> handle{0};
  std::atomic<uint32_t> lr{0};
  // Guest stack pointer and first two arguments at the last call, so a
  // thread blocked in a wait can be shown with its stack and wait object.
  std::atomic<uint32_t> guest_stack_pointer{0};
  std::atomic<uint32_t> guest_arg0{0};
  std::atomic<uint32_t> guest_arg1{0};
  std::string name;
};
std::mutex kernel_call_threads_mutex;
std::vector<KernelCallThreadState*> kernel_call_threads;
thread_local KernelCallThreadState* kernel_call_this_thread = nullptr;

}  // namespace

// Guest return addresses up the stack from a frame: the back chain is at
// 0(r1) and each function saves its return address at -8 from its caller's
// frame.
// Whether guest memory [address, address + size) is committed and readable.
// A thread that has exited may have had its stack released, and reading a
// released page faults. The caller holds the global critical region.
bool KernelCallReadable(uint32_t address, uint32_t size) {
  BaseHeap* kernel_call_heap = kernel_memory()->LookupHeap(address);
  if (!kernel_call_heap) {
    return false;
  }
  return kernel_call_heap->QueryRangeAccess(address, address + size - 1) !=
         xe::memory::PageAccess::kNoAccess;
}

std::string LogKernelCallStack(uint32_t kernel_call_frame) {
  Memory* kernel_call_memory = kernel_memory();
  std::string kernel_call_stack;
  // The page table is guarded by the global lock; a stuck thread may hold
  // it, so never wait for it here.
  auto& kernel_call_global = xe::global_critical_region::mutex();
  if (!kernel_call_global.try_lock()) {
    return " (memory busy)";
  }
  for (uint32_t kernel_call_depth = 0; kernel_call_depth < 24;
       ++kernel_call_depth) {
    if (!kernel_call_frame || kernel_call_frame >= 0xF0000000u) {
      break;
    }
    if (!KernelCallReadable(kernel_call_frame, 4)) {
      kernel_call_stack +=
          fmt::format(" (unreadable {:08X})", kernel_call_frame);
      break;
    }
    uint32_t kernel_call_caller_frame = xe::load_and_swap<uint32_t>(
        kernel_call_memory->TranslateVirtual(kernel_call_frame));
    if (kernel_call_caller_frame <= kernel_call_frame ||
        kernel_call_caller_frame >= 0xF0000000u ||
        !KernelCallReadable(kernel_call_caller_frame - 8, 4)) {
      break;
    }
    kernel_call_stack += fmt::format(
        " {:08X}",
        xe::load_and_swap<uint32_t>(kernel_call_memory->TranslateVirtual(
            kernel_call_caller_frame - 8)));
    kernel_call_frame = kernel_call_caller_frame;
  }
  kernel_call_global.unlock();
  return kernel_call_stack;
}

void LogGuestCalleeCode(uint32_t callee);
void LogGuestThreadRegisters(XThread* thread,
                             const cpu::ppc::PPCContext* context);

void LogKernelCallStackCode(uint32_t kernel_call_lr,
                            uint32_t kernel_call_frame) {
  Memory* kernel_call_memory = kernel_memory();
  auto& kernel_call_global = xe::global_critical_region::mutex();
  if (!kernel_call_global.try_lock()) {
    return;
  }
  // The caller, then each return address up the stack (as
  // LogKernelCallStack walks it).
  std::vector<uint32_t> kernel_call_returns = {kernel_call_lr};
  for (uint32_t kernel_call_depth = 0; kernel_call_depth < 24;
       ++kernel_call_depth) {
    if (!kernel_call_frame || kernel_call_frame >= 0xF0000000u ||
        !KernelCallReadable(kernel_call_frame, 4)) {
      break;
    }
    uint32_t kernel_call_caller_frame = xe::load_and_swap<uint32_t>(
        kernel_call_memory->TranslateVirtual(kernel_call_frame));
    if (kernel_call_caller_frame <= kernel_call_frame ||
        kernel_call_caller_frame >= 0xF0000000u ||
        !KernelCallReadable(kernel_call_caller_frame - 8, 4)) {
      break;
    }
    kernel_call_returns.push_back(xe::load_and_swap<uint32_t>(
        kernel_call_memory->TranslateVirtual(kernel_call_caller_frame - 8)));
    kernel_call_frame = kernel_call_caller_frame;
  }
  // 128 words before each return address and 8 after, each address once per
  // run, so a stuck loop's condition can be disassembled from the log.
  static std::unordered_set<uint32_t> kernel_call_code_logged;
  for (uint32_t kernel_call_return : kernel_call_returns) {
    const uint32_t kernel_call_code = (kernel_call_return - 0x200) & ~3u;
    if (kernel_call_return < 0x80000000u || kernel_call_return >= 0xF0000000u ||
        !kernel_call_code_logged.insert(kernel_call_return).second ||
        !KernelCallReadable(kernel_call_code, 0x220)) {
      continue;
    }
    for (uint32_t kernel_call_line = 0; kernel_call_line < 136;
         kernel_call_line += 8) {
      std::string kernel_call_words;
      for (uint32_t kernel_call_word = kernel_call_line;
           kernel_call_word < kernel_call_line + 8; ++kernel_call_word) {
        kernel_call_words += fmt::format(
            " {:08X}",
            xe::load_and_swap<uint32_t>(kernel_call_memory->TranslateVirtual(
                kernel_call_code + kernel_call_word * 4)));
      }
      XELOGW("Kernel call storm: code for {:08X} at {:08X}:{}",
             kernel_call_return, kernel_call_code + kernel_call_line * 4,
             kernel_call_words);
    }
    // The functions this code calls (bl), from their entry, once each: what
    // a wait loop polls is usually in a callee, not at the return address.
    for (uint32_t kernel_call_word = 0; kernel_call_word < 136;
         ++kernel_call_word) {
      const uint32_t kernel_call_at = kernel_call_code + kernel_call_word * 4;
      const uint32_t kernel_call_insn = xe::load_and_swap<uint32_t>(
          kernel_call_memory->TranslateVirtual(kernel_call_at));
      // bl: primary opcode 18, AA 0, LK 1.
      if ((kernel_call_insn & 0xFC000003u) != 0x48000001u) {
        continue;
      }
      uint32_t kernel_call_offset = kernel_call_insn & 0x03FFFFFCu;
      if (kernel_call_offset & 0x02000000u) {
        kernel_call_offset |= 0xFC000000u;
      }
      const uint32_t kernel_call_callee = kernel_call_at + kernel_call_offset;
      LogGuestCalleeCode(kernel_call_callee);
    }
  }
  kernel_call_global.unlock();
}

void LogGuestThreadRegisters(XThread* thread,
                             const cpu::ppc::PPCContext* context) {
  std::string regs_text;
  for (uint32_t reg = 0; reg < 32; ++reg) {
    fmt::format_to(std::back_inserter(regs_text), " r{}={:08X}", reg,
                   uint32_t(context->r[reg]));
  }
  XELOGW("Guest thread {:08X} registers: ctr={:08X} lr={:08X}{}",
         thread->handle(), uint32_t(context->ctr), uint32_t(context->lr),
         regs_text);
  auto& regs_global = xe::global_critical_region::mutex();
  if (!regs_global.try_lock()) {
    XELOGW("Guest thread {:08X} memory: busy", thread->handle());
    return;
  }
  Memory* regs_memory = kernel_memory();
  if (KernelCallReadable(thread->guest_object(), sizeof(X_KTHREAD))) {
    auto* regs_kthread = thread->guest_object<X_KTHREAD>();
    // The user-mode list is the second; empty when it links to itself.
    const uint32_t regs_user_list =
        regs_memory->HostToGuestVirtual(&regs_kthread->apc_lists[1]);
    const uint32_t regs_user_flink = regs_kthread->apc_lists[1].flink_ptr;
    XELOGW(
        "Guest thread {:08X} APCs: user APC pending {}, user list {}, "
        "alertable {}, wait reason {}",
        thread->handle(), uint32_t(regs_kthread->user_apc_pending),
        regs_user_flink && regs_user_flink != regs_user_list ? "not empty"
                                                             : "empty",
        uint32_t(regs_kthread->alertable), uint32_t(regs_kthread->wait_reason));
  }
  // Kernel objects named by r3 to r6 (a wait's handle is in r3), with who
  // last signalled an event.
  for (uint32_t reg = 3; reg <= 6; ++reg) {
    const uint32_t regs_handle = uint32_t(context->r[reg]);
    if (regs_handle < 0xF8000000u || regs_handle >= 0xFFFFFFFEu) {
      continue;
    }
    auto regs_object = kernel_state()->object_table()->LookupObject<XObject>(
        regs_handle, true);
    if (!regs_object) {
      continue;
    }
    XELOGW(
        "Guest thread {:08X} r{} handle {:08X}: object type {} name \"{}\"{}",
        thread->handle(), reg, regs_handle, uint32_t(regs_object->type()),
        regs_object->name(),
        regs_object->type() == XObject::Type::Event
            ? ", " +
                  static_cast<XEvent*>(regs_object.get())->DescribeLastSignal()
            : std::string());
  }
  // 32 bytes at each distinct register value that is readable guest memory
  // outside the stack's code-free low range, at most 24 per thread.
  std::unordered_set<uint32_t> regs_seen;
  for (uint32_t reg = 2; reg < 32 && regs_seen.size() < 24; ++reg) {
    const uint32_t regs_value = uint32_t(context->r[reg]) & ~3u;
    if (regs_value < 0x40000000u || regs_value >= 0xF0000000u ||
        !regs_seen.insert(regs_value).second ||
        !KernelCallReadable(regs_value, 32)) {
      continue;
    }
    std::string regs_words;
    for (uint32_t word = 0; word < 8; ++word) {
      regs_words += fmt::format(
          " {:08X}", xe::load_and_swap<uint32_t>(
                         regs_memory->TranslateVirtual(regs_value + word * 4)));
    }
    XELOGW("Guest thread {:08X} r{} -> {:08X}:{}", thread->handle(), reg,
           regs_value, regs_words);
  }
  regs_global.unlock();
}

void LogGuestCalleeCode(uint32_t callee) {
  // Called with the global critical region held. 96 words from the entry,
  // each callee once per run, at most 256 per run.
  static std::unordered_set<uint32_t> callee_logged;
  if (callee < 0x80000000u || callee >= 0xF0000000u ||
      callee_logged.size() >= 256 || !callee_logged.insert(callee).second ||
      !KernelCallReadable(callee, 0x180)) {
    return;
  }
  Memory* callee_memory = kernel_memory();
  for (uint32_t callee_line = 0; callee_line < 96; callee_line += 8) {
    std::string callee_words;
    for (uint32_t callee_word = callee_line; callee_word < callee_line + 8;
         ++callee_word) {
      callee_words += fmt::format(
          " {:08X}",
          xe::load_and_swap<uint32_t>(
              callee_memory->TranslateVirtual(callee + callee_word * 4)));
    }
    XELOGW("Guest callee code for {:08X} at {:08X}:{}", callee,
           callee + callee_line * 4, callee_words);
  }
}

namespace {

// The host program counter of another thread, read while it is stopped for
// a moment; nothing that could take a lock runs while it is stopped. Apple
// ARM64 only; 0 elsewhere or on failure.
uint64_t SampleHostPcOfPort(uint64_t kernel_call_system_id) {
  uint64_t kernel_call_host_pc = 0;
#if XE_PLATFORM_APPLE && XE_ARCH_ARM64
  const mach_port_t kernel_call_port = mach_port_t(kernel_call_system_id);
  if (kernel_call_port &&
      kernel_call_port != xe::threading::current_thread_system_id() &&
      thread_suspend(kernel_call_port) == KERN_SUCCESS) {
    arm_thread_state64_t kernel_call_arm_state;
    mach_msg_type_number_t kernel_call_state_count = ARM_THREAD_STATE64_COUNT;
    if (thread_get_state(
            kernel_call_port, ARM_THREAD_STATE64,
            reinterpret_cast<thread_state_t>(&kernel_call_arm_state),
            &kernel_call_state_count) == KERN_SUCCESS) {
      kernel_call_host_pc =
          uint64_t(arm_thread_state64_get_pc(kernel_call_arm_state));
    }
    thread_resume(kernel_call_port);
  }
#endif
  return kernel_call_host_pc;
}

// The program counter, link register and the return addresses of the frame
// pointer chain of another thread, read while it is stopped (no allocation or
// lock while it is). Frame records are followed only upward within 8 MB of
// its stack pointer. Returns how many were written to pcs. Apple ARM64 only.
int SampleHostStackOfPort(uint64_t system_id, uint64_t* pcs, int max_pcs) {
  int count = 0;
#if XE_PLATFORM_APPLE && XE_ARCH_ARM64
  const mach_port_t port = mach_port_t(system_id);
  if (!port || port == xe::threading::current_thread_system_id() ||
      max_pcs < 2 || thread_suspend(port) != KERN_SUCCESS) {
    return 0;
  }
  arm_thread_state64_t state;
  mach_msg_type_number_t state_count = ARM_THREAD_STATE64_COUNT;
  if (thread_get_state(port, ARM_THREAD_STATE64,
                       reinterpret_cast<thread_state_t>(&state),
                       &state_count) == KERN_SUCCESS) {
    constexpr uint64_t kPointerMask = 0x0000000FFFFFFFFFull;
    pcs[count++] = uint64_t(arm_thread_state64_get_pc(state)) & kPointerMask;
    pcs[count++] = uint64_t(arm_thread_state64_get_lr(state)) & kPointerMask;
    const uint64_t sp = uint64_t(arm_thread_state64_get_sp(state));
    uint64_t fp = uint64_t(arm_thread_state64_get_fp(state));
    uint64_t lowest = sp;
    while (count < max_pcs && fp >= lowest && fp < sp + (8u << 20) &&
           !(fp & 15)) {
      const uint64_t* record = reinterpret_cast<const uint64_t*>(fp);
      const uint64_t return_address = record[1] & kPointerMask;
      if (!return_address) {
        break;
      }
      // A leaf with a frame record repeats the link register.
      if (return_address != pcs[count - 1]) {
        pcs[count++] = return_address;
      }
      lowest = fp + 16;
      fp = record[0];
    }
  }
  thread_resume(port);
#endif
  return count;
}

uint64_t SampleKernelCallHostPc(
    xe::threading::Thread* kernel_call_host_thread) {
  return SampleHostPcOfPort(kernel_call_host_thread->system_id());
}

}  // namespace

void LogKernelCallThreads() {
  const uint64_t kernel_call_now = Clock::QueryHostUptimeMillis();
  std::lock_guard<std::mutex> kernel_call_lock(kernel_call_threads_mutex);
  for (KernelCallThreadState* kernel_call_state : kernel_call_threads) {
    const cpu::Export* kernel_call_last = kernel_call_state->last_export;
    const bool kernel_call_inside = kernel_call_state->in_call;
    // ExTerminateThread does not return: the thread has exited.
    if (kernel_call_inside && kernel_call_last &&
        !std::strcmp(kernel_call_last->name, "ExTerminateThread")) {
      continue;
    }
    const uint64_t kernel_call_ms =
        kernel_call_now - kernel_call_state->enter_ms.load();
    XELOGW(
        "Kernel thread {:08X} ({}): {} {}{} for {} ms, guest lr {:08X}, {} "
        "calls",
        kernel_call_state->handle.load(), kernel_call_state->name,
        kernel_call_inside ? "inside" : "last called",
        kernel_call_last ? kernel_call_last->name : "nothing",
        kernel_call_inside ? "" : ", returned", kernel_call_ms,
        kernel_call_state->lr.load(), kernel_call_state->call_count.load());
    // A thread blocked in the kernel for a second or more: what it waits on
    // and how it got there. r3 is the handle for NtWaitForSingleObjectEx;
    // for other calls the object type is shown only if r3 happens to be a
    // handle.
    if (kernel_call_inside && kernel_call_ms >= 1000) {
      const uint32_t kernel_call_handle = kernel_call_state->guest_arg0;
      std::string kernel_call_object = "no object";
      // For an event: the code that last set it, dumped below.
      uint32_t kernel_call_signal_callers[2] = {};
      // The object table shares the global lock with the kernel; a stuck
      // thread may hold it, so never wait for it here.
      auto& kernel_call_global = xe::global_critical_region::mutex();
      if (kernel_call_global.try_lock()) {
        // The current-thread pseudo-handles (0xFFFFFFFE, as in a
        // self-suspend) name the logging thread here, not the stuck one.
        if (auto kernel_call_xobject =
                kernel_call_handle >= 0xFFFFFFFE
                    ? object_ref<XObject>()
                    : kernel_state()->object_table()->LookupObject<XObject>(
                          kernel_call_handle, true)) {
          kernel_call_object =
              fmt::format("object type {} name \"{}\"",
                          uint32_t(kernel_call_xobject->type()),
                          kernel_call_xobject->name());
          if (kernel_call_xobject->type() == XObject::Type::Event) {
            auto* kernel_call_event =
                static_cast<XEvent*>(kernel_call_xobject.get());
            kernel_call_object +=
                ", " + kernel_call_event->DescribeLastSignal();
            kernel_call_signal_callers[0] =
                kernel_call_event->last_signal_caller(0);
            kernel_call_signal_callers[1] =
                kernel_call_event->last_signal_caller(1);
          }
        }
        kernel_call_global.unlock();
      } else {
        kernel_call_object = "object table busy";
      }
      XELOGW("Kernel thread {:08X}: r3 {:08X} ({}) r4 {:08X}; guest stack{}",
             kernel_call_state->handle.load(), kernel_call_handle,
             kernel_call_object, kernel_call_state->guest_arg1.load(),
             LogKernelCallStack(kernel_call_state->guest_stack_pointer));
      // The guest code of the wait and of what last set the event, once per
      // address, to disassemble what each side is waiting for.
      LogKernelCallStackCode(kernel_call_state->lr.load(),
                             kernel_call_state->guest_stack_pointer);
      for (uint32_t kernel_call_signal_caller : kernel_call_signal_callers) {
        if (kernel_call_signal_caller) {
          LogKernelCallStackCode(kernel_call_signal_caller, 0);
        }
      }
      // NtWaitForMultipleObjectsEx: r3 is the count, r4 the handle array.
      if (kernel_call_last &&
          !std::strcmp(kernel_call_last->name, "NtWaitForMultipleObjectsEx") &&
          kernel_call_handle && kernel_call_handle <= 64 &&
          kernel_call_global.try_lock()) {
        std::string kernel_call_wait_objects;
        const uint32_t kernel_call_handles = kernel_call_state->guest_arg1;
        if (KernelCallReadable(kernel_call_handles, kernel_call_handle * 4)) {
          for (uint32_t i = 0; i < kernel_call_handle; ++i) {
            const uint32_t kernel_call_wait_handle =
                xe::load_and_swap<uint32_t>(
                    kernel_memory()->TranslateVirtual(kernel_call_handles) +
                    i * 4);
            auto kernel_call_wait_object =
                kernel_call_wait_handle >= 0xFFFFFFFE
                    ? object_ref<XObject>()
                    : kernel_state()->object_table()->LookupObject<XObject>(
                          kernel_call_wait_handle, true);
            fmt::format_to(std::back_inserter(kernel_call_wait_objects),
                           " {:08X} ", kernel_call_wait_handle);
            if (kernel_call_wait_object) {
              fmt::format_to(
                  std::back_inserter(kernel_call_wait_objects),
                  "(type {} name \"{}\"{})",
                  uint32_t(kernel_call_wait_object->type()),
                  kernel_call_wait_object->name(),
                  kernel_call_wait_object->type() == XObject::Type::Event
                      ? ", " +
                            static_cast<XEvent*>(kernel_call_wait_object.get())
                                ->DescribeLastSignal()
                      : std::string());
            } else {
              kernel_call_wait_objects += "(no object)";
            }
          }
        } else {
          kernel_call_wait_objects = " (array unreadable)";
        }
        kernel_call_global.unlock();
        XELOGW("Kernel thread {:08X}: waits on{}",
               kernel_call_state->handle.load(), kernel_call_wait_objects);
      }
    }
  }

  // Every guest thread the kernel knows, including ones that have never made
  // a kernel call (a thread that only runs game code, or never started):
  // whether it runs, its suspend count and priority, and where its host
  // thread is right now, mapped back to the guest function.
  auto& kernel_call_global = xe::global_critical_region::mutex();
  if (!kernel_call_global.try_lock()) {
    XELOGW("Guest threads: object table busy");
    return;
  }
  auto kernel_call_xthreads =
      kernel_state()->object_table()->GetObjectsByType<XThread>();
  kernel_call_global.unlock();
  for (auto& kernel_call_xthread : kernel_call_xthreads) {
    if (!kernel_call_xthread->is_guest_thread()) {
      continue;
    }
    // Only a running thread still has a live host thread to sample.
    xe::threading::Thread* kernel_call_host_thread =
        kernel_call_xthread->is_running() ? kernel_call_xthread->thread()
                                          : nullptr;
    const uint64_t kernel_call_host_pc =
        kernel_call_host_thread
            ? SampleKernelCallHostPc(kernel_call_host_thread)
            : 0;
    std::string kernel_call_object = "host code";
    auto* kernel_call_code_cache =
        kernel_state()->processor()->backend()->code_cache();
    cpu::GuestFunction* kernel_call_function =
        kernel_call_host_pc
            ? kernel_call_code_cache->LookupFunction(kernel_call_host_pc)
            : nullptr;
    uint32_t kernel_call_guest_pc = 0;
    if (kernel_call_function) {
      kernel_call_guest_pc = kernel_call_function->MapMachineCodeToGuestAddress(
          uintptr_t(kernel_call_host_pc));
      kernel_call_object =
          fmt::format("guest function {:08X} near {:08X}",
                      kernel_call_function->address(), kernel_call_guest_pc);
      // A thread running game code: sample it seven more times, 1 ms apart,
      // to show the range of the loop it is in.
      kernel_call_object += "; then";
      for (uint32_t kernel_call_sample = 0; kernel_call_sample < 7;
           ++kernel_call_sample) {
        xe::threading::Sleep(std::chrono::milliseconds(1));
        const uint64_t kernel_call_sample_pc =
            SampleKernelCallHostPc(kernel_call_host_thread);
        kernel_call_function =
            kernel_call_sample_pc
                ? kernel_call_code_cache->LookupFunction(kernel_call_sample_pc)
                : nullptr;
        kernel_call_object +=
            kernel_call_function
                ? fmt::format(
                      " {:08X}",
                      kernel_call_function->MapMachineCodeToGuestAddress(
                          uintptr_t(kernel_call_sample_pc)))
                : std::string(" host");
      }
    }
#if !XE_PLATFORM_WIN32
    else if (kernel_call_host_pc) {
      // Outside JIT code: name the host function, e.g. a lock or wait.
      Dl_info kernel_call_symbol;
      if (dladdr(reinterpret_cast<void*>(kernel_call_host_pc),
                 &kernel_call_symbol) &&
          kernel_call_symbol.dli_sname) {
        kernel_call_object = fmt::format(
            "host code {}+{:X}", kernel_call_symbol.dli_sname,
            kernel_call_host_pc - uint64_t(kernel_call_symbol.dli_saddr));
      }
    }
#endif
    // The thread's kernel object and processor control region live in
    // guest memory, which an exiting thread may already have released.
    std::string kernel_call_names = "kernel object unreadable";
    if (kernel_call_global.try_lock()) {
      if (KernelCallReadable(kernel_call_xthread->guest_object(),
                             sizeof(X_KTHREAD)) &&
          KernelCallReadable(kernel_call_xthread->pcr_ptr(), sizeof(X_KPCR))) {
        kernel_call_names =
            fmt::format("suspend count {}, priority {}, cpu {}, start {:08X}",
                        kernel_call_xthread->suspend_count(),
                        kernel_call_xthread->priority(),
                        uint32_t(kernel_call_xthread->active_cpu()),
                        kernel_call_xthread->start_address());
      }
      kernel_call_global.unlock();
    } else {
      kernel_call_names = "kernel object busy";
    }
    const cpu::ppc::PPCContext* kernel_call_context =
        kernel_call_xthread->thread_state()
            ? kernel_call_xthread->thread_state()->context()
            : nullptr;
    XELOGW(
        "Guest thread {:08X}: {}, {}; host pc {:016X} in {}; guest lr {:08X}; "
        "guest stack{}",
        kernel_call_xthread->handle(),
        kernel_call_xthread->is_running() ? "running" : "not running",
        kernel_call_names, kernel_call_host_pc, kernel_call_object,
        kernel_call_context ? uint32_t(kernel_call_context->lr) : 0,
        kernel_call_context
            ? LogKernelCallStack(uint32_t(kernel_call_context->r[1]))
            : std::string());
    // Its registers as of its last kernel call (all a thread blocked in the
    // kernel has), the words each pointer register points at, and whether it
    // has user APCs queued: what a loop polls and what it waits to be told.
    if (kernel_call_context) {
      LogGuestThreadRegisters(kernel_call_xthread.get(), kernel_call_context);
    }
    // The code of its call stack too (a thread running guest code may be the
    // one others wait for: Spider-Man: Web of Shadows' loading-screen job).
    if (kernel_call_context) {
      LogKernelCallStackCode(uint32_t(kernel_call_context->lr),
                             uint32_t(kernel_call_context->r[1]));
    }
    // The game code around the first sample, to disassemble the loop.
    if (kernel_call_guest_pc && kernel_call_global.try_lock()) {
      Memory* kernel_call_memory = kernel_memory();
      const uint32_t kernel_call_code = (kernel_call_guest_pc - 0x40) & ~3u;
      if (KernelCallReadable(kernel_call_code, 0x80)) {
        for (uint32_t kernel_call_line = 0; kernel_call_line < 32;
             kernel_call_line += 8) {
          std::string kernel_call_words;
          for (uint32_t kernel_call_word = kernel_call_line;
               kernel_call_word < kernel_call_line + 8; ++kernel_call_word) {
            kernel_call_words += fmt::format(
                " {:08X}", xe::load_and_swap<uint32_t>(
                               kernel_call_memory->TranslateVirtual(
                                   kernel_call_code + kernel_call_word * 4)));
          }
          XELOGW("Guest thread {:08X} code {:08X}:{}",
                 kernel_call_xthread->handle(),
                 kernel_call_code + kernel_call_line * 4, kernel_call_words);
        }
      }
      kernel_call_global.unlock();
    }
  }
}

void StartGuestValueWatch() {
  static std::atomic<bool> watch_started{false};
  if ((cvars::debug_watch_guest_addresses.empty() &&
       cvars::debug_dump_guest_code.empty()) ||
      watch_started.exchange(true)) {
    return;
  }
  // debug_dump_guest_code: "start-end" ranges (hex), comma-separated.
  std::vector<std::pair<uint32_t, uint32_t>> dump_ranges;
  for (size_t watch_start = 0;
       watch_start < cvars::debug_dump_guest_code.size();) {
    size_t watch_end = cvars::debug_dump_guest_code.find(',', watch_start);
    if (watch_end == std::string::npos) {
      watch_end = cvars::debug_dump_guest_code.size();
    }
    const std::string watch_text = cvars::debug_dump_guest_code.substr(
        watch_start, watch_end - watch_start);
    char* watch_parse_end = nullptr;
    const unsigned long dump_first =
        std::strtoul(watch_text.c_str(), &watch_parse_end, 16);
    if (watch_parse_end != watch_text.c_str() && *watch_parse_end == '-') {
      const unsigned long dump_last =
          std::strtoul(watch_parse_end + 1, nullptr, 16);
      // At most 64 KB per range.
      if (dump_last > dump_first && dump_last - dump_first <= 0x10000) {
        dump_ranges.emplace_back(uint32_t(dump_first) & ~31u,
                                 uint32_t(dump_last));
      }
    }
    watch_start = watch_end + 1;
  }
  std::vector<uint32_t> watch_addresses;
  for (size_t watch_start = 0;
       watch_start < cvars::debug_watch_guest_addresses.size();) {
    size_t watch_end =
        cvars::debug_watch_guest_addresses.find(',', watch_start);
    if (watch_end == std::string::npos) {
      watch_end = cvars::debug_watch_guest_addresses.size();
    }
    const std::string watch_text = cvars::debug_watch_guest_addresses.substr(
        watch_start, watch_end - watch_start);
    char* watch_parse_end = nullptr;
    const unsigned long watch_address =
        std::strtoul(watch_text.c_str(), &watch_parse_end, 16);
    if (watch_parse_end != watch_text.c_str()) {
      watch_addresses.push_back(uint32_t(watch_address) & ~3u);
    }
    watch_start = watch_end + 1;
  }
  if (watch_addresses.empty() && dump_ranges.empty()) {
    return;
  }
  std::thread([watch_addresses, dump_ranges]() {
    // The code dump, once, 20 seconds in (the game has loaded its code).
    if (!dump_ranges.empty()) {
      xe::threading::Sleep(std::chrono::seconds(20));
      for (const auto& [dump_first, dump_last] : dump_ranges) {
        for (uint32_t dump_line = dump_first; dump_line < dump_last;
             dump_line += 32) {
          auto& dump_global = xe::global_critical_region::mutex();
          std::string dump_words;
          if (kernel_state()) {
            std::lock_guard<decltype(dump_global)> dump_lock(dump_global);
            if (KernelCallReadable(dump_line, 32)) {
              for (uint32_t i = 0; i < 8; ++i) {
                dump_words += fmt::format(
                    " {:08X}",
                    xe::load_and_swap<uint32_t>(
                        kernel_memory()->TranslateVirtual(dump_line + i * 4)));
              }
            }
          }
          if (!dump_words.empty()) {
            XELOGI("Guest code dump at {:08X}:{}", dump_line, dump_words);
          }
        }
      }
      if (watch_addresses.empty()) {
        return;
      }
    }
    const size_t watch_count = watch_addresses.size();
    std::vector<uint32_t> watch_min(watch_count), watch_max(watch_count),
        watch_last(watch_count), watch_zero(watch_count);
    while (true) {
      std::fill(watch_min.begin(), watch_min.end(), UINT32_MAX);
      std::fill(watch_max.begin(), watch_max.end(), 0);
      std::fill(watch_zero.begin(), watch_zero.end(), 0);
      uint32_t watch_samples = 0;
      const uint64_t watch_window_start = Clock::QueryHostUptimeMillis();
      while (Clock::QueryHostUptimeMillis() - watch_window_start < 2000) {
        // Checked under the global lock every 5 ms (never waiting for it):
        // the game may be gone, or not mapped the addresses yet.
        bool watch_readable = false;
        uint8_t* watch_host[64] = {};
        auto& watch_global = xe::global_critical_region::mutex();
        if (kernel_state() && watch_global.try_lock()) {
          watch_readable = true;
          for (size_t i = 0; i < watch_count && i < 64; ++i) {
            if (!KernelCallReadable(watch_addresses[i], 4)) {
              watch_readable = false;
              break;
            }
            watch_host[i] =
                kernel_memory()->TranslateVirtual<uint8_t*>(watch_addresses[i]);
          }
          watch_global.unlock();
        }
        for (uint32_t watch_step = 0; watch_step < 50; ++watch_step) {
          if (watch_readable) {
            for (size_t i = 0; i < watch_count && i < 64; ++i) {
              const uint32_t watch_value =
                  xe::load_and_swap<uint32_t>(watch_host[i]);
              watch_min[i] = std::min(watch_min[i], watch_value);
              watch_max[i] = std::max(watch_max[i], watch_value);
              watch_last[i] = watch_value;
              watch_zero[i] += watch_value == 0;
            }
            ++watch_samples;
          }
          xe::threading::Sleep(std::chrono::microseconds(100));
        }
      }
      if (!watch_samples) {
        continue;
      }
      std::string watch_line;
      for (size_t i = 0; i < watch_count && i < 64; ++i) {
        watch_line += fmt::format(
            "; {:08X} min {:08X} max {:08X} last {:08X} zero {}%",
            watch_addresses[i], watch_min[i], watch_max[i], watch_last[i],
            uint64_t(watch_zero[i]) * 100 / watch_samples);
      }
      XELOGI("Guest value watch over {} samples{}", watch_samples, watch_line);
    }
  }).detach();
}

namespace {
// Guest file I/O by the kind of device the file is on.
enum GuestFileDeviceKind : uint32_t {
  kGuestFileDisc,
  kGuestFileCache,
  kGuestFileOther,
  kGuestFileDeviceKindCount,
};
const char* const kGuestFileDeviceKindNames[kGuestFileDeviceKindCount] = {
    "disc", "cache", "other"};
struct GuestFileIoCounters {
  std::atomic<uint64_t> count{0};
  std::atomic<uint64_t> bytes{0};
  std::atomic<uint64_t> us{0};
};
// [device kind][0 read, 1 write]
GuestFileIoCounters guest_file_io[kGuestFileDeviceKindCount][2];
std::atomic<uint64_t> guest_file_io_max_us[2];
std::atomic<uint64_t> guest_file_io_slow[2];
std::atomic<uint64_t> guest_file_creates[kGuestFileDeviceKindCount];
std::atomic<uint32_t> guest_file_create_logs{0};

GuestFileDeviceKind GuestFileDeviceKindOf(const std::string& device) {
  if (device.rfind("\\CACHE", 0) == 0) {
    return kGuestFileCache;
  }
  if (device.rfind("\\Device\\Cdrom", 0) == 0) {
    return kGuestFileDisc;
  }
  return kGuestFileOther;
}

const char* GuestFileActionName(uint32_t file_action) {
  switch (vfs::FileAction(file_action)) {
    case vfs::FileAction::kSuperseded:
      return "replaced";
    case vfs::FileAction::kCreated:
      return "created";
    case vfs::FileAction::kOverwritten:
      return "overwritten";
    default:
      return "opened";
  }
}
}  // namespace

namespace {
struct GuestFileOpEntry {
  GuestFileOp op;
  uint64_t ms = 0;
  uint32_t thread = 0;
};
std::mutex guest_file_ops_mutex;
GuestFileOpEntry guest_file_ops[128];
uint64_t guest_file_ops_count = 0;
}  // namespace

void NoteGuestFileOp(GuestFileOp op) {
  const uint64_t op_ms = Clock::QueryHostUptimeMillis();
  XThread* op_thread = XThread::GetCurrentThread();
  const uint32_t op_thread_handle = op_thread ? op_thread->handle() : 0;
  std::lock_guard<std::mutex> op_lock(guest_file_ops_mutex);
  GuestFileOpEntry& op_entry = guest_file_ops[guest_file_ops_count % 128];
  op_entry.op = std::move(op);
  op_entry.ms = op_ms;
  op_entry.thread = op_thread_handle;
  ++guest_file_ops_count;
}

void LogGuestFileOps() {
  const uint64_t ops_now = Clock::QueryHostUptimeMillis();
  std::lock_guard<std::mutex> ops_lock(guest_file_ops_mutex);
  const uint64_t ops_first =
      guest_file_ops_count > 128 ? guest_file_ops_count - 128 : 0;
  XELOGW("Guest file operations: {} in all, the last {} (oldest first):",
         guest_file_ops_count, guest_file_ops_count - ops_first);
  for (uint64_t i = ops_first; i < guest_file_ops_count; ++i) {
    const GuestFileOpEntry& e = guest_file_ops[i % 128];
    XELOGW(
        "Guest file op {} ms ago, thread {:08X}: {} handle {:08X} \"{}\" "
        "offset {:X} length {:X}: status {:08X}, {:X} bytes; event {:08X} "
        "APC {:08X} context {:08X}; {}",
        ops_now - e.ms, e.thread, e.op.op ? e.op.op : "?", e.op.handle,
        e.op.path, e.op.offset, e.op.length, e.op.status, e.op.bytes,
        e.op.event, e.op.apc_routine, e.op.apc_context,
        e.op.synchronous < 0 ? "-"
                             : (e.op.synchronous ? "synchronous handle"
                                                 : "asynchronous handle"));
  }
}

void NoteGuestFileIo(const std::string& device, const std::string& path,
                     uint64_t offset, uint32_t bytes, uint64_t us,
                     bool write) {
  GuestFileIoCounters& counters =
      guest_file_io[GuestFileDeviceKindOf(device)][write ? 1 : 0];
  counters.count.fetch_add(1, std::memory_order_relaxed);
  counters.bytes.fetch_add(bytes, std::memory_order_relaxed);
  counters.us.fetch_add(us, std::memory_order_relaxed);
  std::atomic<uint64_t>& max = guest_file_io_max_us[write ? 1 : 0];
  uint64_t max_us = max.load(std::memory_order_relaxed);
  while (us > max_us &&
         !max.compare_exchange_weak(max_us, us, std::memory_order_relaxed)) {
  }
  if (us >= 20000) {
    guest_file_io_slow[write ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
    XELOGW("Slow guest file {}: {}\\{} at offset {:X}, {} bytes, {:.1f} ms",
           write ? "write" : "read", device, path, offset, bytes,
           us / 1000.0);
  }
}

void NoteGuestFileCreated(const std::string& device, const std::string& path,
                          uint32_t file_action) {
  const vfs::FileAction action = vfs::FileAction(file_action);
  if (action != vfs::FileAction::kSuperseded &&
      action != vfs::FileAction::kCreated &&
      action != vfs::FileAction::kOverwritten) {
    return;
  }
  guest_file_creates[GuestFileDeviceKindOf(device)].fetch_add(
      1, std::memory_order_relaxed);
  // The first 32 of each report window, with their paths.
  if (guest_file_create_logs.fetch_add(1, std::memory_order_relaxed) < 32) {
    XELOGI("Guest file {}: {}\\{}", GuestFileActionName(file_action), device,
           path);
  }
}

void LogGuestFileReads() {
  std::string text;
  uint64_t total = 0;
  for (uint32_t kind = 0; kind < kGuestFileDeviceKindCount; ++kind) {
    std::string kind_text;
    for (uint32_t write = 0; write < 2; ++write) {
      GuestFileIoCounters& counters = guest_file_io[kind][write];
      const uint64_t count = counters.count.exchange(0);
      const uint64_t bytes = counters.bytes.exchange(0);
      const uint64_t us = counters.us.exchange(0);
      if (!count) {
        continue;
      }
      total += count;
      kind_text += fmt::format("{}{} {}, {:.1f} MB, {:.1f} ms",
                               kind_text.empty() ? "" : "; ", count,
                               write ? "writes" : "reads",
                               bytes / (1024.0 * 1024.0), us / 1000.0);
    }
    const uint64_t creates = guest_file_creates[kind].exchange(0);
    if (creates) {
      kind_text += fmt::format("{}{} files created or overwritten",
                               kind_text.empty() ? "" : "; ", creates);
    }
    if (!kind_text.empty()) {
      text += fmt::format("{}{}: {}", text.empty() ? "" : " | ",
                          kGuestFileDeviceKindNames[kind], kind_text);
    }
  }
  const uint64_t max_read_us = guest_file_io_max_us[0].exchange(0);
  const uint64_t max_write_us = guest_file_io_max_us[1].exchange(0);
  const uint64_t slow_reads = guest_file_io_slow[0].exchange(0);
  const uint64_t slow_writes = guest_file_io_slow[1].exchange(0);
  const uint32_t create_logs = guest_file_create_logs.exchange(0);
  if (text.empty()) {
    return;
  }
  XELOGI(
      "Guest file I/O since the last report: {}; slowest read {:.1f} ms, "
      "slowest write {:.1f} ms, {} reads and {} writes took 20 ms or more{}",
      text, max_read_us / 1000.0, max_write_us / 1000.0, slow_reads,
      slow_writes,
      create_logs > 32
          ? fmt::format(" ({} more created files not listed)", create_logs - 32)
          : std::string());
}

#if XE_PLATFORM_APPLE && XE_ARCH_ARM64
namespace {
// A host function's name without its namespaces' clutter and parameters, at
// most 90 characters: "xe::gpu::metal::MetalCommandProcessor::IssueDraw".
std::string ShortHostSymbol(const char* mangled) {
  int status = -1;
  char* demangled = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
  std::string name = (status == 0 && demangled) ? demangled : mangled;
  std::free(demangled);
  // Cut the parameter list: the first '(' outside template brackets.
  int depth = 0;
  for (size_t i = 0; i < name.size(); ++i) {
    if (name[i] == '<') {
      ++depth;
    } else if (name[i] == '>') {
      --depth;
    } else if (name[i] == '(' && depth <= 0 && i) {
      name.resize(i);
      break;
    }
  }
  if (name.size() > 90) {
    name = "..." + name.substr(name.size() - 87);
  }
  // Commas would split the log's list.
  std::replace(name.begin(), name.end(), ',', ';');
  return name;
}

// dladdr and demangling, once per host address: the reports looked up every
// address sampled since launch each time, thousands after a few minutes,
// which is what made them slower the longer a game ran. Only the report
// thread uses these.
const std::string& CachedHostSymbol(uint64_t pc, bool short_name) {
  static std::unordered_map<uint64_t, std::string> cache[2];
  auto [it, inserted] = cache[short_name].try_emplace(pc);
  if (inserted) {
    Dl_info symbol;
    if (dladdr(reinterpret_cast<void*>(pc), &symbol) && symbol.dli_sname) {
      it->second =
          short_name ? ShortHostSymbol(symbol.dli_sname) : symbol.dli_sname;
    }
  }
  return it->second;
}

// Whether a host address is in the app's own executable (not a system
// library such as Metal's driver or libc). Report thread only.
bool CachedHostInApp(uint64_t pc) {
  static const void* app_base = []() -> const void* {
    Dl_info self;
    return dladdr(reinterpret_cast<const void*>(&CachedHostInApp), &self)
               ? self.dli_fbase
               : nullptr;
  }();
  static std::unordered_map<uint64_t, bool> cache;
  auto [it, inserted] = cache.try_emplace(pc, false);
  if (inserted) {
    Dl_info symbol;
    it->second = app_base && dladdr(reinterpret_cast<void*>(pc), &symbol) &&
                 symbol.dli_fbase == app_base;
  }
  return it->second;
}
}  // namespace
#endif  // XE_PLATFORM_APPLE && XE_ARCH_ARM64

void LogGuestThreadHotspots(xe::threading::Thread* report_thread) {
  if (!cvars::log_guest_thread_hotspots || !xe::IsDeveloperMode() ||
      !kernel_state()) {
    return;
  }
  if (auto* processor = kernel_state()->processor()) {
    if (auto* backend = processor->backend()) {
      const std::string physical_access_report =
          backend->PhysicalAccessReport();
      if (!physical_access_report.empty()) {
        XELOGI("{}", physical_access_report);
      }
    }
  }
#if XE_PLATFORM_APPLE && XE_ARCH_ARM64
  // The thread the reports are for (GPU Commands) is sampled apart: a helper
  // thread samples it every 10 ms, recording only the program counter while
  // it is stopped, and its totals since launch are logged here. The helper
  // ends once these reports stop for 30 s (the title closed).
  static std::mutex self_mutex;
  static std::unordered_map<uint64_t, uint32_t> self_pcs;
  static uint32_t self_samples = 0;
  // The same since the last report.
  static std::unordered_map<uint64_t, uint32_t> self_window_pcs;
  static uint32_t self_window_samples = 0;
  static std::string self_name;
  // Each sample's call stack since the last report (at most 8192), for the
  // time in each of our functions including what they call, and the time in
  // system code (the Metal driver, libc, waits) by which of ours called it.
  constexpr int kSelfStackDepth = 32;
  struct SelfStack {
    uint64_t pcs[kSelfStackDepth];
    int count;
  };
  static std::vector<SelfStack> self_window_stacks;
  static std::map<std::string, uint32_t> self_inclusive_total;
  static std::map<std::string, uint32_t> self_system_by_caller_total;
  static uint32_t self_stack_total = 0;
  static std::atomic<uint64_t> self_last_report_ms{0};
  self_last_report_ms.store(Clock::QueryHostUptimeMillis());
  if (self_name.empty()) {
    if (xe::threading::Thread* self_thread = report_thread) {
      self_name = self_thread->name();
      const uint64_t self_port = self_thread->system_id();
      std::thread([self_port] {
        pthread_setname_np("Hotspot sampler");
        while (Clock::QueryHostUptimeMillis() -
                   self_last_report_ms.load() <
               30000) {
          // Every 10 ms: stopping the thread to read it costs this thread
          // far more than the read (every 2 ms it took ~40% of a core).
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
          SelfStack stack;
          stack.count =
              SampleHostStackOfPort(self_port, stack.pcs, kSelfStackDepth);
          if (!stack.count) {
            continue;
          }
          const uint64_t pc = stack.pcs[0];
          std::lock_guard<std::mutex> self_lock(self_mutex);
          if (self_window_stacks.size() < 8192) {
            self_window_stacks.push_back(stack);
          }
          ++self_pcs[pc];
          ++self_samples;
          ++self_window_pcs[pc];
          ++self_window_samples;
        }
      }).detach();
    } else {
      self_name = "?";
    }
  }
  auto log_self = [](const std::unordered_map<uint64_t, uint32_t>& self_copy,
                     uint32_t self_total, const char* self_span) {
    if (self_total) {
      std::map<std::string, uint32_t> self_places;
      for (const auto& [self_pc, self_count] : self_copy) {
        const std::string& self_symbol = CachedHostSymbol(self_pc, true);
        self_places[self_symbol.empty() ? std::string("?") : self_symbol] +=
            self_count;
      }
      std::vector<std::pair<uint32_t, std::string>> self_sorted;
      for (const auto& [self_place, self_count] : self_places) {
        self_sorted.emplace_back(self_count, self_place);
      }
      std::sort(self_sorted.rbegin(), self_sorted.rend());
      std::string self_text;
      for (size_t i = 0; i < std::min<size_t>(self_sorted.size(), 24); ++i) {
        self_text += fmt::format("{} {} {:.1f}%", i ? "," : "",
                                 self_sorted[i].second,
                                 100.0 * self_sorted[i].first / self_total);
      }
      XELOGI("Host thread hotspots {}, {} ({} samples):{}", self_span,
             self_name, self_total, self_text);
    }
  };
  {
    std::unordered_map<uint64_t, uint32_t> self_copy;
    std::unordered_map<uint64_t, uint32_t> self_window_copy;
    uint32_t self_total;
    uint32_t self_window_total;
    {
      std::lock_guard<std::mutex> self_lock(self_mutex);
      self_copy = self_pcs;
      self_total = self_samples;
      self_window_copy.swap(self_window_pcs);
      self_window_total = self_window_samples;
      self_window_samples = 0;
    }
    log_self(self_copy, self_total, "since launch");
    log_self(self_window_copy, self_window_total, "since the last report");

    std::vector<SelfStack> stacks;
    {
      std::lock_guard<std::mutex> self_lock(self_mutex);
      stacks.swap(self_window_stacks);
    }
    std::map<std::string, uint32_t> inclusive_window;
    std::map<std::string, uint32_t> system_by_caller_window;
    for (const SelfStack& stack : stacks) {
      // Each of our functions once per sample, however deep it recurs.
      std::unordered_set<std::string> seen;
      std::string first_app_caller;
      for (int i = 0; i < stack.count; ++i) {
        if (!CachedHostInApp(stack.pcs[i])) {
          continue;
        }
        const std::string& symbol = CachedHostSymbol(stack.pcs[i], true);
        const std::string name = symbol.empty() ? std::string("?") : symbol;
        if (i && first_app_caller.empty()) {
          first_app_caller = name;
        }
        if (seen.insert(name).second) {
          ++inclusive_window[name];
          ++self_inclusive_total[name];
        }
      }
      if (!CachedHostInApp(stack.pcs[0])) {
        const std::string& leaf = CachedHostSymbol(stack.pcs[0], true);
        const std::string key =
            (leaf.empty() ? std::string("?") : leaf) + " < " +
            (first_app_caller.empty() ? std::string("?") : first_app_caller);
        ++system_by_caller_window[key];
        ++self_system_by_caller_total[key];
      }
    }
    self_stack_total += uint32_t(stacks.size());
    auto log_ranked = [](const std::map<std::string, uint32_t>& counts,
                         uint32_t total, size_t limit) {
      std::vector<std::pair<uint32_t, std::string>> sorted;
      for (const auto& [name, count] : counts) {
        sorted.emplace_back(count, name);
      }
      std::sort(sorted.rbegin(), sorted.rend());
      std::string text;
      for (size_t i = 0; i < std::min(sorted.size(), limit); ++i) {
        text += fmt::format("{} {} {:.1f}%", i ? "," : "", sorted[i].second,
                            100.0 * sorted[i].first / std::max(total, 1u));
      }
      return text;
    };
    if (!stacks.empty()) {
      XELOGI(
          "Host thread time inside each of our functions (with what they "
          "call), {}, since the last report ({} samples):{}",
          self_name, stacks.size(),
          log_ranked(inclusive_window, uint32_t(stacks.size()), 40));
      XELOGI(
          "Host thread time in system code (Metal driver, libc, waits) by "
          "our nearest caller, {}, since the last report ({} samples):{}",
          self_name, stacks.size(),
          log_ranked(system_by_caller_window, uint32_t(stacks.size()), 30));
      XELOGI(
          "Host thread time inside each of our functions, {}, since launch "
          "({} samples):{}",
          self_name, self_stack_total,
          log_ranked(self_inclusive_total, self_stack_total, 40));
      XELOGI(
          "Host thread time in system code by our nearest caller, {}, since "
          "launch ({} samples):{}",
          self_name, self_stack_total,
          log_ranked(self_system_by_caller_total, self_stack_total, 30));
    }
  }
  auto& hotspot_global = xe::global_critical_region::mutex();
  if (!hotspot_global.try_lock()) {
    return;
  }
  auto hotspot_xthreads =
      kernel_state()->object_table()->GetObjectsByType<XThread>();
  hotspot_global.unlock();
  struct HotspotThread {
    object_ref<XThread> xthread;
    xe::threading::Thread* host_thread;
    // Where each sample was: a guest function's address, or a host symbol.
    std::map<std::string, uint32_t> places;
    uint32_t guest_samples = 0;
    uint32_t samples = 0;
  };
  std::vector<HotspotThread> hotspot_threads;
  for (auto& hotspot_xthread : hotspot_xthreads) {
    // Host threads the kernel runs (GPU Commands, XMA Decoder, audio
    // workers) are sampled too, into host symbol totals since launch: the
    // emulator's own CPU time, which no guest hotspot shows.
    // The report's own thread is sampled by the helper above.
    if (hotspot_xthread->is_running() && hotspot_xthread->thread() &&
        hotspot_xthread->thread() != report_thread) {
      hotspot_threads.push_back(
          {hotspot_xthread, hotspot_xthread->thread(), {}, 0, 0});
    }
  }
  if (hotspot_threads.empty()) {
    return;
  }
  auto* hotspot_code_cache =
      kernel_state()->processor()->backend()->code_cache();
  // Samples since launch, by guest function and by function and instruction
  // (function << 32 | instruction), so the functions a game spends its time
  // in stand out over the few samples of one report. Only the perf logging
  // thread calls this.
  static std::map<uint32_t, uint32_t> hotspot_totals;
  static std::map<uint64_t, uint32_t> hotspot_total_lines;
  static std::unordered_set<uint32_t> hotspot_dumped;
  // Host threads: by thread name, the samples and where they were.
  static std::map<std::string,
                  std::pair<uint32_t, std::map<std::string, uint32_t>>>
      hotspot_host_totals;
  // Each sampled function's guest end and host code size, for dumping it.
  struct HotspotFunctionInfo {
    uint32_t end_address = 0;
    size_t machine_code_length = 0;
    // A host address in its code, to look it up again for the dump.
    uint64_t host_pc = 0;
  };
  static std::map<uint32_t, HotspotFunctionInfo> hotspot_function_info;
  // Each round stops every thread just long enough to read its program
  // counter; the lookups run after it has resumed.
  constexpr uint32_t kHotspotRounds = 16;
  for (uint32_t hotspot_round = 0; hotspot_round < kHotspotRounds;
       ++hotspot_round) {
    if (hotspot_round) {
      xe::threading::Sleep(std::chrono::milliseconds(1));
    }
    for (HotspotThread& hotspot_thread : hotspot_threads) {
      const uint64_t hotspot_pc =
          SampleKernelCallHostPc(hotspot_thread.host_thread);
      if (!hotspot_pc) {
        continue;
      }
      ++hotspot_thread.samples;
      std::string hotspot_place = "host";
      if (cpu::GuestFunction* hotspot_function =
              hotspot_code_cache->LookupFunction(hotspot_pc)) {
        hotspot_place = fmt::format("{:08X}", hotspot_function->address());
        ++hotspot_thread.guest_samples;
        ++hotspot_totals[hotspot_function->address()];
        hotspot_function_info[hotspot_function->address()] = {
            hotspot_function->end_address(),
            hotspot_function->machine_code_length(), hotspot_pc};
        ++hotspot_total_lines[uint64_t(hotspot_function->address()) << 32 |
                              hotspot_function->MapMachineCodeToGuestAddress(
                                  uintptr_t(hotspot_pc))];
      } else if (hotspot_pc - hotspot_code_cache->execute_base_address() <
                 hotspot_code_cache->total_size()) {
        // JIT code outside any guest function: the guest/host thunks, call
        // resolution and other emitted helpers.
        hotspot_place = "jit glue";
      } else {
        const std::string& hotspot_symbol = CachedHostSymbol(
            hotspot_pc, !hotspot_thread.xthread->is_guest_thread());
        if (!hotspot_symbol.empty()) {
          hotspot_place = hotspot_symbol;
        }
      }
      if (!hotspot_thread.xthread->is_guest_thread()) {
        auto& hotspot_host = hotspot_host_totals[hotspot_thread.host_thread->name()];
        ++hotspot_host.first;
        ++hotspot_host.second[hotspot_place];
        continue;
      }
      ++hotspot_thread.places[hotspot_place];
    }
  }
  for (const auto& [hotspot_host_name, hotspot_host] : hotspot_host_totals) {
    std::vector<std::pair<uint32_t, std::string>> hotspot_host_sorted;
    for (const auto& [hotspot_place, hotspot_count] : hotspot_host.second) {
      hotspot_host_sorted.emplace_back(hotspot_count, hotspot_place);
    }
    std::sort(hotspot_host_sorted.rbegin(), hotspot_host_sorted.rend());
    std::string hotspot_host_text;
    for (size_t i = 0; i < std::min<size_t>(hotspot_host_sorted.size(), 16);
         ++i) {
      hotspot_host_text += fmt::format(
          "{} {} {:.1f}%", i ? "," : "", hotspot_host_sorted[i].second,
          100.0 * hotspot_host_sorted[i].first / hotspot_host.first);
    }
    XELOGI("Host thread hotspots since launch, {} ({} samples):{}",
           hotspot_host_name, hotspot_host.first, hotspot_host_text);
  }
  for (HotspotThread& hotspot_thread : hotspot_threads) {
    if (!hotspot_thread.xthread->is_guest_thread()) {
      continue;
    }
    // A thread whose samples were all in a host wait is idle.
    bool hotspot_busy = hotspot_thread.guest_samples != 0;
    for (const auto& [hotspot_place, hotspot_count] : hotspot_thread.places) {
      if (hotspot_place.find("wait") == std::string::npos &&
          hotspot_place.find("mach_msg") == std::string::npos &&
          hotspot_place.find("nanosleep") == std::string::npos &&
          hotspot_place.find("switch_pri") == std::string::npos &&
          hotspot_place.find("thread_switch") == std::string::npos) {
        hotspot_busy = true;
      }
    }
    if (!hotspot_busy) {
      continue;
    }
    std::vector<std::pair<uint32_t, std::string>> hotspot_sorted;
    for (const auto& [hotspot_place, hotspot_count] : hotspot_thread.places) {
      hotspot_sorted.emplace_back(hotspot_count, hotspot_place);
    }
    std::sort(hotspot_sorted.rbegin(), hotspot_sorted.rend());
    std::string hotspot_text;
    for (size_t i = 0; i < std::min<size_t>(hotspot_sorted.size(), 6); ++i) {
      hotspot_text += fmt::format("{} {} x{}", i ? "," : "",
                                  hotspot_sorted[i].second,
                                  hotspot_sorted[i].first);
    }
    XELOGI(
        "Guest thread hotspots {:08X} ({}): {}/{} samples in guest code;{}",
        hotspot_thread.xthread->handle(), hotspot_thread.host_thread->name(),
        hotspot_thread.guest_samples, hotspot_thread.samples, hotspot_text);
  }
  // The top functions since launch, all threads together, each with its most
  // sampled instruction; the code around that instruction is logged once per
  // function, for reading the game's hot paths offline.
  std::vector<std::pair<uint32_t, uint32_t>> hotspot_sorted;
  uint32_t hotspot_total = 0;
  for (const auto& [hotspot_address, hotspot_count] : hotspot_totals) {
    hotspot_sorted.emplace_back(hotspot_count, hotspot_address);
    hotspot_total += hotspot_count;
  }
  std::sort(hotspot_sorted.rbegin(), hotspot_sorted.rend());
  std::string hotspot_text;
  auto* hotspot_memory = kernel_state()->memory();
  for (size_t i = 0; i < std::min<size_t>(hotspot_sorted.size(), 16); ++i) {
    const uint32_t hotspot_address = hotspot_sorted[i].second;
    uint32_t hotspot_line = hotspot_address;
    uint32_t hotspot_line_count = 0;
    for (auto it =
             hotspot_total_lines.lower_bound(uint64_t(hotspot_address) << 32);
         it != hotspot_total_lines.end() &&
         (it->first >> 32) == hotspot_address;
         ++it) {
      if (it->second > hotspot_line_count) {
        hotspot_line_count = it->second;
        hotspot_line = uint32_t(it->first);
      }
    }
    hotspot_text += fmt::format("{} {:08X} {:.1f}% (at {:08X} x{})",
                                i ? "," : "", hotspot_address,
                                100.0 * hotspot_sorted[i].first / hotspot_total,
                                hotspot_line, hotspot_line_count);
    if (i < 12 && hotspot_sorted[i].first >= 12 &&
        hotspot_dumped.insert(hotspot_address).second) {
      // The whole function (a game's audio or physics code spreads its time
      // over all of it), eight words a line, up to 768 words from the hot
      // instruction's side; with its host code size, as the JIT's expansion
      // shows which functions translate badly. The four most sampled
      // instructions are listed for a start.
      const HotspotFunctionInfo& hotspot_info =
          hotspot_function_info[hotspot_address];
      constexpr uint32_t kHotspotDumpWords = 768;
      // end_address is the last instruction's.
      const uint32_t hotspot_instructions =
          hotspot_info.end_address >= hotspot_address
              ? (hotspot_info.end_address - hotspot_address) / 4 + 1
              : 0;
      uint32_t hotspot_start = hotspot_address;
      uint32_t hotspot_end = hotspot_instructions ? hotspot_info.end_address + 4
                                                  : hotspot_line + 32 * 4;
      if ((hotspot_end - hotspot_start) / 4 > kHotspotDumpWords) {
        if (hotspot_line - hotspot_address > kHotspotDumpWords * 2) {
          hotspot_start =
              (hotspot_line - kHotspotDumpWords * 2) & ~uint32_t(31);
        }
        hotspot_end =
            std::min(hotspot_end, hotspot_start + kHotspotDumpWords * 4);
      }
      std::vector<std::pair<uint32_t, uint32_t>> hotspot_function_lines;
      for (auto it =
               hotspot_total_lines.lower_bound(uint64_t(hotspot_address) << 32);
           it != hotspot_total_lines.end() &&
           (it->first >> 32) == hotspot_address;
           ++it) {
        hotspot_function_lines.emplace_back(it->second, uint32_t(it->first));
      }
      std::sort(hotspot_function_lines.rbegin(), hotspot_function_lines.rend());
      std::string hotspot_lines_text;
      for (size_t j = 0; j < std::min<size_t>(hotspot_function_lines.size(), 4);
           ++j) {
        hotspot_lines_text += fmt::format("{} {:08X} x{}", j ? "," : "",
                                          hotspot_function_lines[j].second,
                                          hotspot_function_lines[j].first);
      }
      XELOGI(
          "Guest hotspot function {:08X}-{:08X}: {} guest instructions, {} "
          "bytes of host code ({:.1f} per instruction), {} samples; hot "
          "instructions:{}",
          hotspot_address, hotspot_info.end_address, hotspot_instructions,
          hotspot_info.machine_code_length,
          hotspot_instructions
              ? double(hotspot_info.machine_code_length) / hotspot_instructions
              : 0.0,
          hotspot_sorted[i].first, hotspot_lines_text);
      for (uint32_t row_address = hotspot_start; row_address < hotspot_end;
           row_address += 32) {
        std::string hotspot_words;
        for (uint32_t word = 0; word < 8; ++word) {
          hotspot_words += fmt::format(
              " {:08X}",
              xe::load_and_swap<uint32_t>(
                  hotspot_memory->TranslateVirtual(row_address + word * 4)));
        }
        XELOGI("Guest hotspot code {:08X}:{}", row_address, hotspot_words);
      }
      // Its host code, as the JIT emitted it, and where each guest
      // instruction's starts in it, for disassembling offline: what each
      // guest instruction costs, not only how much code it became.
      cpu::GuestFunction* hotspot_host_function =
          hotspot_code_cache->LookupFunction(hotspot_info.host_pc);
      if (hotspot_host_function &&
          hotspot_host_function->address() == hotspot_address &&
          hotspot_host_function->machine_code()) {
        const uint8_t* hotspot_host_code =
            hotspot_host_function->machine_code();
        const size_t hotspot_host_length =
            std::min<size_t>(hotspot_host_function->machine_code_length(),
                             size_t(128) * 1024) &
            ~size_t(3);
        for (size_t row = 0; row < hotspot_host_length; row += 64) {
          std::string hotspot_host_words;
          for (size_t word = row;
               word < std::min(row + 64, hotspot_host_length); word += 4) {
            uint32_t hotspot_host_word;
            std::memcpy(&hotspot_host_word, hotspot_host_code + word, 4);
            hotspot_host_words += fmt::format(" {:08X}", hotspot_host_word);
          }
          XELOGI("Guest hotspot host {:08X} +{:X}:{}", hotspot_address, row,
                 hotspot_host_words);
        }
        const auto& hotspot_source_map = hotspot_host_function->source_map();
        for (size_t entry = 0; entry < hotspot_source_map.size();
             entry += 16) {
          std::string hotspot_map_text;
          for (size_t k = entry;
               k < std::min(entry + 16, hotspot_source_map.size()); ++k) {
            hotspot_map_text +=
                fmt::format(" {:08X}={:X}", hotspot_source_map[k].guest_address,
                            hotspot_source_map[k].code_offset);
          }
          XELOGI("Guest hotspot map {:08X}:{}", hotspot_address,
                 hotspot_map_text);
        }
      }
    }
  }
  if (hotspot_total) {
    XELOGI("Guest hotspots since launch ({} samples):{}", hotspot_total,
           hotspot_text);
  }
#endif  // XE_PLATFORM_APPLE && XE_ARCH_ARM64
}

namespace {
std::mutex perf_report_mutex;
std::condition_variable perf_report_cv;
bool perf_report_pending = false;
bool perf_report_running = false;
xe::threading::Thread* perf_report_for = nullptr;
}  // namespace

void QueuePerfReports() {
  std::unique_lock<std::mutex> lock(perf_report_mutex);
  if (perf_report_pending || perf_report_running) {
    // Still busy with the last one: skip this report rather than queue up.
    return;
  }
  static bool started = false;
  if (!started) {
    started = true;
    std::thread([] {
#if XE_PLATFORM_APPLE
      pthread_setname_np("Perf reports");
#endif
      std::unique_lock<std::mutex> worker_lock(perf_report_mutex);
      while (true) {
        perf_report_cv.wait(worker_lock, [] { return perf_report_pending; });
        perf_report_pending = false;
        perf_report_running = true;
        xe::threading::Thread* report_thread = perf_report_for;
        worker_lock.unlock();
        LogGuestThreadHotspots(report_thread);
        LogGuestFileReads();
        LogGuestThreadWaits();
        worker_lock.lock();
        perf_report_running = false;
        perf_report_cv.notify_all();
      }
    }).detach();
  }
  perf_report_for = xe::threading::Thread::GetCurrentThread();
  perf_report_pending = true;
  perf_report_cv.notify_all();
}

void FlushPerfReports() {
  std::unique_lock<std::mutex> lock(perf_report_mutex);
  perf_report_cv.wait(
      lock, [] { return !perf_report_pending && !perf_report_running; });
}

void NoteKernelCallDone() {
  if (kernel_call_this_thread) {
    kernel_call_this_thread->enter_ms = Clock::QueryHostUptimeMillis();
    kernel_call_this_thread->in_call = false;
  }
}

void NoteKernelCall(const cpu::Export* export_entry, PPCContext* ppc_context) {
  if (!kernel_call_this_thread) {
    kernel_call_this_thread = new KernelCallThreadState();
    if (XThread* kernel_call_owner = XThread::GetCurrentThread()) {
      kernel_call_this_thread->handle = kernel_call_owner->handle();
      kernel_call_this_thread->name = kernel_call_owner->name();
    }
    std::lock_guard<std::mutex> kernel_call_lock(kernel_call_threads_mutex);
    kernel_call_threads.push_back(kernel_call_this_thread);
  }
  kernel_call_this_thread->last_export = export_entry;
  kernel_call_this_thread->lr = uint32_t(ppc_context->lr);
  kernel_call_this_thread->guest_stack_pointer = uint32_t(ppc_context->r[1]);
  kernel_call_this_thread->guest_arg0 = uint32_t(ppc_context->r[3]);
  kernel_call_this_thread->guest_arg1 = uint32_t(ppc_context->r[4]);
  const uint64_t kernel_call_now = Clock::QueryHostUptimeMillis();
  kernel_call_this_thread->enter_ms = kernel_call_now;
  kernel_call_this_thread->in_call = true;
  const uint64_t kernel_call_total = ++kernel_call_this_thread->call_count;

  // The last 32 calls on this thread with their guest return addresses, a
  // ring written at kernel_call_history_head (the call k places before the
  // newest is at (head - 1 - k) & 31), and for each cycle length 1 to 8 how
  // many calls in a row have matched the call that many places earlier. A
  // ring rather than a shift: this runs on every kernel call.
  thread_local const cpu::Export* kernel_call_history[32] = {};
  thread_local uint32_t kernel_call_history_lr[32] = {};
  thread_local uint32_t kernel_call_history_head = 0;
  thread_local uint32_t kernel_call_runs[9] = {};
  for (uint32_t kernel_call_period = 1; kernel_call_period <= 8;
       ++kernel_call_period) {
    if (kernel_call_history[(kernel_call_history_head - kernel_call_period) &
                            31] == export_entry) {
      ++kernel_call_runs[kernel_call_period];
    } else {
      kernel_call_runs[kernel_call_period] = 0;
    }
  }
  kernel_call_history[kernel_call_history_head & 31] = export_entry;
  kernel_call_history_lr[kernel_call_history_head & 31] =
      uint32_t(ppc_context->lr);
  ++kernel_call_history_head;

  const uint32_t kernel_call_threshold = cvars::kernel_call_repeat_threshold;
  XThread* kernel_call_thread = XThread::GetCurrentThread();

  // A storm: a million calls in under a second, whatever their pattern (a
  // loop longer than eight calls, or one that varies, is not caught below).
  // Reported the first time and then every tenth time.
  thread_local uint64_t kernel_call_storm_ms = 0;
  thread_local uint32_t kernel_call_storm_reports = 0;
  if (!(kernel_call_total % 1000000)) {
    const uint64_t kernel_call_storm_elapsed =
        kernel_call_now - kernel_call_storm_ms;
    kernel_call_storm_ms = kernel_call_now;
    if (kernel_call_storm_elapsed < 1000 &&
        !(kernel_call_storm_reports++ % 10)) {
      std::string kernel_call_names;
      for (uint32_t kernel_call_index = 32; kernel_call_index;
           --kernel_call_index) {
        const uint32_t kernel_call_slot =
            (kernel_call_history_head - kernel_call_index) & 31;
        if (!kernel_call_history[kernel_call_slot]) {
          continue;
        }
        kernel_call_names += fmt::format(
            " {}@{:08X}", kernel_call_history[kernel_call_slot]->name,
            kernel_call_history_lr[kernel_call_slot]);
      }
      XELOGW(
          "Kernel call storm on thread {:08X}: 1000000 calls in {} ms ({} in "
          "total); r3 {:08X} r4 {:08X} r5 {:08X} r6 {:08X}; last 32 calls:{}",
          kernel_call_thread ? kernel_call_thread->handle() : 0,
          kernel_call_storm_elapsed, kernel_call_total,
          uint32_t(ppc_context->r[3]), uint32_t(ppc_context->r[4]),
          uint32_t(ppc_context->r[5]), uint32_t(ppc_context->r[6]),
          kernel_call_names);
      XELOGW("Kernel call storm: guest stack{}",
             LogKernelCallStack(uint32_t(ppc_context->r[1])));
      if (kernel_call_storm_reports == 1) {
        LogKernelCallStackCode(uint32_t(ppc_context->lr),
                               uint32_t(ppc_context->r[1]));
        LogKernelCallThreads();
      }
    }
  }

  for (uint32_t kernel_call_period = 1; kernel_call_period <= 8;
       ++kernel_call_period) {
    const uint32_t kernel_call_run = kernel_call_runs[kernel_call_period];
    // A cycle of length p also matches at 2p, 3p, ...: report only the
    // shortest one, once at the threshold and then every 100 thresholds.
    if (kernel_call_run < kernel_call_threshold) {
      continue;
    }
    // The shortest repeating cycle wins; its multiples also match but are
    // not reported again.
    if (kernel_call_run != kernel_call_threshold &&
        kernel_call_run % (kernel_call_threshold * 100)) {
      break;
    }
    // A thread that only sleeps is idle, not stuck: stay quiet about it.
    bool kernel_call_only_sleeps = true;
    for (uint32_t kernel_call_index = 0; kernel_call_index < kernel_call_period;
         ++kernel_call_index) {
      if (std::strcmp(kernel_call_history[(kernel_call_history_head - 1 -
                                           kernel_call_index) &
                                          31]
                          ->name,
                      "KeDelayExecutionThread")) {
        kernel_call_only_sleeps = false;
      }
    }
    if (kernel_call_only_sleeps) {
      break;
    }
    std::string kernel_call_names;
    for (uint32_t kernel_call_index = kernel_call_period; kernel_call_index;
         --kernel_call_index) {
      if (!kernel_call_names.empty()) {
        kernel_call_names += " -> ";
      }
      kernel_call_names +=
          kernel_call_history[(kernel_call_history_head - kernel_call_index) &
                              31]
              ->name;
    }
    XELOGW(
        "Kernel calls repeating {} times in a row on thread {:08X}: {}; guest "
        "lr {:08X} r3 {:08X} r4 {:08X} r5 {:08X} r6 {:08X}",
        kernel_call_run, kernel_call_thread ? kernel_call_thread->handle() : 0,
        kernel_call_names, uint32_t(ppc_context->lr),
        uint32_t(ppc_context->r[3]), uint32_t(ppc_context->r[4]),
        uint32_t(ppc_context->r[5]), uint32_t(ppc_context->r[6]));
    if (kernel_call_run == kernel_call_threshold) {
      XELOGW("Kernel calls repeating: guest stack{}",
             LogKernelCallStack(uint32_t(ppc_context->r[1])));
      // The guest code around the caller, to see what the loop waits on.
      Memory* kernel_call_memory = kernel_memory();
      const uint32_t kernel_call_code =
          (uint32_t(ppc_context->lr) - 0x80) & ~3u;
      for (uint32_t kernel_call_line = 0; kernel_call_line < 64;
           kernel_call_line += 8) {
        std::string kernel_call_words;
        for (uint32_t kernel_call_word = kernel_call_line;
             kernel_call_word < kernel_call_line + 8; ++kernel_call_word) {
          kernel_call_words += fmt::format(
              " {:08X}",
              xe::load_and_swap<uint32_t>(kernel_call_memory->TranslateVirtual(
                  kernel_call_code + kernel_call_word * 4)));
        }
        XELOGW("Kernel calls repeating: code {:08X}:{}",
               kernel_call_code + kernel_call_line * 4, kernel_call_words);
      }
    }
    // At the first report and then at every tenth threshold: what every
    // guest thread is doing in the kernel, to find the one this thread is
    // waiting on.
    if (!(kernel_call_run % (kernel_call_threshold * 10)) ||
        kernel_call_run == kernel_call_threshold) {
      LogKernelCallThreads();
    }
    break;
  }
}

}  // namespace shim
}  // namespace kernel
}  // namespace xe
