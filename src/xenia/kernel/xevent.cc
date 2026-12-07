/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xevent.h"

#include "xenia/base/byte_stream.h"
#include "xenia/base/clock.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/kernel/xthread.h"

DEFINE_bool(event_return_previous_state, true,
            "KeSetEvent and KeResetEvent return the event's state before the "
            "call, as the console's kernel does. Off: they return 1, as before "
            "the threading port.",
            "Kernel");

namespace xe {
namespace kernel {

XEvent::XEvent(KernelState* kernel_state)
    : XObject(kernel_state, kObjectType) {}

XEvent::~XEvent() = default;

void XEvent::Initialize(bool manual_reset, bool initial_state) {
  assert_false(event_);

  this->CreateNative<X_KEVENT>();

  if (manual_reset) {
    event_ = xe::threading::Event::CreateManualResetEvent(initial_state);
  } else {
    event_ = xe::threading::Event::CreateAutoResetEvent(initial_state);
  }
  assert_not_null(event_);
}

void XEvent::InitializeNative(void* native_ptr, X_DISPATCH_HEADER* header) {
  assert_false(event_);

  switch (header->type) {
    case 0x00:  // EventNotificationObject (manual reset)
      manual_reset_ = true;
      break;
    case 0x01:  // EventSynchronizationObject (auto reset)
      manual_reset_ = false;
      break;
    default:
      assert_always();
      return;
  }

  bool initial_state = header->signal_state ? true : false;
  if (manual_reset_) {
    event_ = xe::threading::Event::CreateManualResetEvent(initial_state);
  } else {
    event_ = xe::threading::Event::CreateAutoResetEvent(initial_state);
  }
  assert_not_null(event_);
  SetNativePointer(memory()->HostToGuestVirtual(native_ptr), true);
}

void XEvent::NoteSignal() {
  XThread* signal_thread =
      XThread::IsInThread() ? XThread::GetCurrentThread() : nullptr;
  cpu::ThreadState* thread_state = cpu::ThreadState::Get();
  last_signal_thread_.store(signal_thread ? signal_thread->handle() : 0,
                            std::memory_order_relaxed);
  last_signal_lr_.store(
      thread_state ? uint32_t(thread_state->context()->lr) : 0,
      std::memory_order_relaxed);
  // Two return addresses further up the guest stack: games set events through
  // a wrapper (SetEvent), whose own address says little. Read only within the
  // thread's stack, which stays mapped while it runs.
  uint32_t callers[2] = {};
  if (signal_thread && thread_state &&
      signal_thread->stack_base() > signal_thread->stack_limit()) {
    uint32_t frame = uint32_t(thread_state->context()->r[1]);
    for (uint32_t& caller : callers) {
      if (frame < signal_thread->stack_limit() ||
          frame > signal_thread->stack_base() - 4) {
        break;
      }
      uint32_t caller_frame =
          xe::load_and_swap<uint32_t>(memory()->TranslateVirtual(frame));
      if (caller_frame <= frame || caller_frame > signal_thread->stack_base()) {
        break;
      }
      caller = xe::load_and_swap<uint32_t>(
          memory()->TranslateVirtual(caller_frame - 8));
      frame = caller_frame;
    }
  }
  last_signal_callers_[0].store(callers[0], std::memory_order_relaxed);
  last_signal_callers_[1].store(callers[1], std::memory_order_relaxed);
  last_signal_ms_.store(Clock::QueryHostUptimeMillis(),
                        std::memory_order_relaxed);
  signal_count_.fetch_add(1, std::memory_order_relaxed);
}

std::string XEvent::DescribeLastSignal() const {
  const uint64_t signal_count = signal_count_.load(std::memory_order_relaxed);
  if (!signal_count) {
    return "never set";
  }
  return fmt::format(
      "set {} times, last by thread {:08X} at guest lr {:08X} (called from "
      "{:08X} {:08X}) {} ms ago",
      signal_count, last_signal_thread_.load(std::memory_order_relaxed),
      last_signal_lr_.load(std::memory_order_relaxed),
      last_signal_callers_[0].load(std::memory_order_relaxed),
      last_signal_callers_[1].load(std::memory_order_relaxed),
      Clock::QueryHostUptimeMillis() -
          last_signal_ms_.load(std::memory_order_relaxed));
}

// Returns the signal state before the set, as KeSetEvent does.
int32_t XEvent::Set(uint32_t priority_increment, bool wait) {
  NoteSignal();
  NoteSignaler();
  if (!cvars::event_return_previous_state) {
    event_->Set();
    return 1;
  }
  const int32_t old_signal_state = int32_t(event_->Query().state);
  event_->Set();
  return old_signal_state;
}

int32_t XEvent::Pulse(uint32_t priority_increment, bool wait) {
  NoteSignal();
  NoteSignaler();
  event_->Pulse();
  return 1;
}

// Returns the signal state before the reset, as KeResetEvent does.
int32_t XEvent::Reset() {
  if (!cvars::event_return_previous_state) {
    event_->Reset();
    return 1;
  }
  const int32_t old_signal_state = int32_t(event_->Query().state);
  event_->Reset();
  return old_signal_state;
}
void XEvent::Query(uint32_t* out_type, uint32_t* out_state) {
  auto [type, state] = event_->Query();

  *out_type = type;
  *out_state = state;
}
void XEvent::Clear() { event_->Reset(); }

bool XEvent::Save(ByteStream* stream) {
  XELOGD("XEvent {:08X} ({})", handle(), manual_reset_ ? "manual" : "auto");
  SaveObject(stream);

  bool signaled = true;
  auto result =
      xe::threading::Wait(event_.get(), false, std::chrono::milliseconds(0));
  if (result == xe::threading::WaitResult::kSuccess) {
    signaled = true;
  } else if (result == xe::threading::WaitResult::kTimeout) {
    signaled = false;
  } else {
    assert_always();
  }

  if (signaled) {
    // Reset the event in-case it's an auto-reset.
    event_->Set();
  }

  stream->Write<bool>(signaled);
  stream->Write<bool>(manual_reset_);

  return true;
}

object_ref<XEvent> XEvent::Restore(KernelState* kernel_state,
                                   ByteStream* stream) {
  auto evt = new XEvent(nullptr);
  evt->kernel_state_ = kernel_state;

  evt->RestoreObject(stream);
  bool signaled = stream->Read<bool>();
  evt->manual_reset_ = stream->Read<bool>();

  if (evt->manual_reset_) {
    evt->event_ = xe::threading::Event::CreateManualResetEvent(false);
  } else {
    evt->event_ = xe::threading::Event::CreateAutoResetEvent(false);
  }
  assert_not_null(evt->event_);

  if (signaled) {
    evt->event_->Set();
  }

  return object_ref<XEvent>(evt);
}

}  // namespace kernel
}  // namespace xe
