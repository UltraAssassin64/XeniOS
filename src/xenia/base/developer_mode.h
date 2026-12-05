/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_DEVELOPER_MODE_H_
#define XENIA_BASE_DEVELOPER_MODE_H_

#include <atomic>

namespace xe {

// Whether the debugging tools are on: the iOS app's Developer Mode
// (Settings > Developer Mode), which test builds turn on by default and
// release builds off. While it's off, diagnostics that cost speed (GPU pass
// timing, guest thread hotspots, the Metal HUD) stay off whatever their own
// settings say. Other platforms leave it on.
inline std::atomic<bool> developer_mode_enabled{true};

inline bool IsDeveloperMode() {
  return developer_mode_enabled.load(std::memory_order_relaxed);
}

inline void SetDeveloperMode(bool enabled) {
  developer_mode_enabled.store(enabled, std::memory_order_relaxed);
}

}  // namespace xe

#endif  // XENIA_BASE_DEVELOPER_MODE_H_
