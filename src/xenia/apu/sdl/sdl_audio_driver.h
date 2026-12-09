/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2020 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_APU_SDL_SDL_AUDIO_DRIVER_H_
#define XENIA_APU_SDL_SDL_AUDIO_DRIVER_H_

#include <mutex>
#include <queue>
#include <stack>
#include <vector>

#include "SDL.h"
#include "xenia/apu/audio_driver.h"
#include "xenia/base/platform.h"
#include "xenia/base/threading.h"

namespace xe {
namespace apu {
namespace sdl {

class SDLAudioDriver : public AudioDriver {
 public:
  SDLAudioDriver(xe::threading::Semaphore* semaphore,
                 uint32_t frequency = kFrameFrequencyDefault,
                 uint32_t channels = kFrameChannelsDefault,
                 bool need_format_conversion = true);
  ~SDLAudioDriver() override;

  bool Initialize() override;
  void SubmitFrame(float* frame) override;
  void Pause() override;
  void Resume() override;
  void SetVolume(float volume) override { volume_ = volume; };
  void Shutdown() override;
  PlaybackStats TakePlaybackStats() override;

 protected:
  static void SDLCallback(void* userdata, Uint8* stream, int len);
  // Writes this driver's next queued frame (or silence) to stream.
  void RenderFrame(Uint8* stream, int len);

#if XE_PLATFORM_IOS
  // iOS exposes one output device and SDL refuses to open it twice, so every
  // guest audio client shares the first driver's device and SDLCallback mixes
  // them. Guarded by shared_drivers_mutex_.
  static std::mutex shared_drivers_mutex_;
  static std::vector<SDLAudioDriver*> shared_drivers_;
#endif  // XE_PLATFORM_IOS

  xe::threading::Semaphore* semaphore_ = nullptr;

  SDL_AudioDeviceID sdl_device_id_ = -1;
  bool sdl_initialized_ = false;
  uint8_t sdl_device_channels_ = 0;

  float volume_ = 1.0f;

  uint32_t frame_frequency_;
  uint32_t frame_channels_;
  uint32_t channel_samples_;
  uint32_t frame_size_;
  bool need_format_conversion_;
  std::queue<float*> frames_queued_ = {};
  std::stack<float*> frames_unused_ = {};
  std::mutex frames_mutex_ = {};
  // Guarded by frames_mutex_.
  bool submitted_any_ = false;
  uint64_t stats_played_ = 0;
  uint64_t stats_silent_ = 0;
  uint32_t stats_lowest_queued_ = UINT32_MAX;
};

}  // namespace sdl
}  // namespace apu
}  // namespace xe

#endif  // XENIA_APU_SDL_SDL_AUDIO_DRIVER_H_
