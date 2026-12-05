/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2013 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_KERNEL_FLAGS_H_
#define XENIA_KERNEL_KERNEL_FLAGS_H_
#include "xenia/base/cvar.h"

DECLARE_bool(headless);
DECLARE_bool(log_high_frequency_kernel_calls);
DECLARE_uint32(kernel_call_repeat_threshold);
DECLARE_bool(kernel_call_watch_high_frequency);
DECLARE_bool(log_guest_thread_hotspots);
DECLARE_string(debug_watch_guest_addresses);
DECLARE_string(debug_dump_guest_code);
DECLARE_bool(guest_scheduler);
DECLARE_uint32(guest_scheduler_cpus);

#endif  // XENIA_KERNEL_KERNEL_FLAGS_H_
