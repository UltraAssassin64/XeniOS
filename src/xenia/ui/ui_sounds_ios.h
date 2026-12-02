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

// Sounds for the Xbox-style prompts (Settings > UI & Theme > Sounds), kept in
// Documents/ui/sounds, which the Files app shows under XeniOS (sounds in the
// older Documents/ui_sounds move there on first use):
//
//   open.wav      a prompt opens
//   navigate.wav  the focus moves
//   input.wav     a choice is made (A, B, Shift, Caps, Symbols, Done)
//   close.wav     a prompt closes
//   keyboard.wav  a key types
//
// Any audio type AVAudioPlayer reads works (wav, mp3, m4a, aac, caf, aiff,
// flac). Numbered variants of a name (keyboard_1.wav, keyboard_2.wav, ...)
// play in turn. A sounds.toml in the folder can name the files instead,
// relative to the folder:
//
//   [sounds]
//   open = "menu/open.wav"
//   keyboard = ["keys/k1.wav", "keys/k2.wav"]
//
// A name with no file is silent. A pack is a .zip, or a folder, holding the
// same layout; importing one replaces the folder's contents.

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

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

// Documents/ui/sounds (not created).
std::filesystem::path UISoundsDirectory();

// Plays a sound (the next variant of it) unless sounds are off, audio is
// muted, or it has no file. Main thread only.
void PlayUISound(UISound sound);

// Reads the folder again; call after changing it.
void ReloadUISounds();

// Makes `source` the only file for `sound`, copied into the folder as
// <name>.<extension>. False with `error` set if it could not be copied.
bool InstallUISound(UISound sound, const std::filesystem::path& source, std::string* error);

// Replaces the folder's contents with the sounds of a .zip or a folder.
// Returns how many of the five sounds the pack has; `error` is set when the
// pack could not be read.
int ImportUISoundPack(const std::filesystem::path& pack, std::string* error);

// Deletes the folder: every prompt goes silent.
void RemoveAllUISounds();

// For Settings: "keyboard_1.wav and 2 more", or "None (silent)".
std::string DescribeUISound(UISound sound);

// The files of a zip (stored or deflated entries, no Zip64) whose names
// |want| accepts, as {name, data}. False when it isn't a zip that can be read.
bool ReadZipFiles(const std::vector<uint8_t>& zip,
                  const std::function<bool(const std::string&)>& want,
                  std::vector<std::pair<std::string, std::vector<uint8_t>>>* out);

}  // namespace ios
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_UI_SOUNDS_IOS_H_
