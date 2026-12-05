/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_UI_SOUNDS_IOS_H_
#define XENIA_UI_UI_SOUNDS_IOS_H_

// Sounds for the Xbox-style prompts, the Guide and the library, and the
// achievement sound. Each has a folder, ui/sounds/<name>_sound (and
// ui/sounds/achievement_sounds), whose chosen files ui.toml lists (see
// ui_assets_ios.h). Any audio type AVAudioPlayer reads works (wav, mp3, m4a,
// aac, caf, aiff, flac).
//
//   open      a prompt opens
//   navigate  the focus moves
//   input     a choice is made (A, B, Shift, Caps, Symbols, Done)
//   close     a prompt closes
//   keyboard  a key types

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "xenia/ui/ui_assets_ios.h"

namespace xe {
namespace ui {
namespace ios {

enum class UISound : int {
  kOpen = 0,
  kNavigate,
  kInput,
  kClose,
  kKeyboard,
  kCount,
};

// "open", "navigate", "input", "close", "keyboard".
const char* UISoundName(UISound sound);
// Its folder, ui/sounds/<name>_sound.
UIAssetFolder UISoundFolder(UISound sound);

// Plays a sound (the next of its chosen files, at random or in order) unless
// sounds are off, audio is muted, or none is chosen. Main thread only.
void PlayUISound(UISound sound);

// One of the chosen achievement sounds (ui/sounds/achievement_sounds), unless
// audio is muted; false if none played. Main thread only.
bool PlayAchievementSound();

// Makes the players again (they're also remade when ui.toml changes).
void ReloadUISounds();

// The files of a zip (stored or deflated entries, no Zip64) whose names
// |want| accepts, as {name, data}. False when it isn't a zip that can be read.
bool ReadZipFiles(const std::vector<uint8_t>& zip,
                  const std::function<bool(const std::string&)>& want,
                  std::vector<std::pair<std::string, std::vector<uint8_t>>>* out);

}  // namespace ios
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_UI_SOUNDS_IOS_H_
