/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_CAPTURE_REQUESTS_H_
#define XENIA_GPU_METAL_METAL_CAPTURE_REQUESTS_H_

#include <atomic>
#include <cstdint>

// One-shot capture requests from the UI (the touch debug buttons), taken by
// the Metal command processor at the next guest swap. Unlike the
// metal_frame_detail_log and metal_gpu_trace_frames settings, which start a
// capture only when their value changes, every request starts one, so the
// same capture can be asked for again and again. Header-only, so the app can
// include it without the Metal headers.

namespace xe {
namespace gpu {
namespace metal {

// Number of frames asked for, 0 when there is no request.
inline std::atomic<uint32_t> metal_frame_detail_request{0};
inline std::atomic<uint32_t> metal_gpu_trace_request{0};

// Logs the next `frames` frames pass by pass and draw by draw.
inline void RequestFrameDetailLog(uint32_t frames) {
  metal_frame_detail_request.store(frames, std::memory_order_relaxed);
}

// Records the GPU commands of the next `frames` frames into a trace file.
// Ignored while a recording is still running.
inline void RequestGpuTrace(uint32_t frames) {
  metal_gpu_trace_request.store(frames, std::memory_order_relaxed);
}

}  // namespace metal
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_METAL_METAL_CAPTURE_REQUESTS_H_
