/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_UI_ASSETS_IOS_H_
#define XENIA_UI_UI_ASSETS_IOS_H_

// The app's own UI files, kept in Files > XeniOS > ui:
//
//   ui/ui.toml                     what is chosen in each folder, the
//                                  background mode, the slideshow, framing
//   ui/bg_library, bg_cards, bg_shelf, bg_cards_vertical,
//      bg_cards_horizontal, bg_shelf_vertical, bg_shelf_horizontal
//   ui/sounds/achievement_sounds, open_sound, navigate_sound, input_sound,
//             close_sound, keyboard_sound
//   ui/boot_light, boot_dark       boot animations (videos) per theme
//   ui/packs/<name>.toml           the choices of each imported pack
//
// Each folder can hold any number of files; ui.toml lists the chosen ones,
// in order (several sounds take turns at random, several backgrounds make a
// slideshow). Without a ui.toml, each folder's first file is chosen, and
// bg_cards and bg_shelf get the built-in art (by AutisticDirtVeggie), listed
// as "builtin:<file>". A pack is a .zip laid out like ui/ (any part of it),
// with an optional <name>.toml of its choices.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace xe {
namespace ui {
namespace ios {

enum class UIAssetFolder : int {
  kBgLibrary = 0,
  kBgCards,
  kBgShelf,
  kBgCardsVertical,
  kBgCardsHorizontal,
  kBgShelfVertical,
  kBgShelfHorizontal,
  kAchievementSounds,
  kOpenSound,
  kNavigateSound,
  kInputSound,
  kCloseSound,
  kKeyboardSound,
  kBootLight,
  kBootDark,
  kCount,
};

bool IsBackgroundFolder(UIAssetFolder folder);
// The boot animations' folders (videos).
bool IsBootFolder(UIAssetFolder folder);
bool IsSoundFolder(UIAssetFolder folder);
// The key in ui.toml: "bg_cards", "open_sound".
const char* UIAssetFolderKey(UIAssetFolder folder);
// Under ui/: "bg_cards", "sounds/open_sound".
const char* UIAssetFolderPathName(UIAssetFolder folder);
// For Settings: "Cards", "Open".
const char* UIAssetFolderTitle(UIAssetFolder folder);

// Documents/ui.
std::filesystem::path UIDirectory();
// The folder (created).
std::filesystem::path UIAssetFolderPath(UIAssetFolder folder);

struct UIAsset {
  // The file's name in the folder, or "builtin:<file>".
  std::string name;
  std::filesystem::path path;
  bool builtin = false;
  bool selected = false;
};

// The folder's built-in files, then its own (sorted by name), each marked
// whether it is chosen.
std::vector<UIAsset> ListUIAssets(UIAssetFolder folder);
// The chosen files that exist, in order.
std::vector<UIAsset> SelectedUIAssets(UIAssetFolder folder);
void SetSelectedUIAssets(UIAssetFolder folder, const std::vector<std::string>& names);
// Copies |source| into the folder (a number is added if the name is taken)
// and chooses it, alone when |only|, else after the others. |name_out| gets
// its name.
bool ImportUIAsset(UIAssetFolder folder, const std::filesystem::path& source, bool only,
                   std::string* name_out, std::string* error);
// Deletes the file (built-in files can't be) and forgets its framing.
bool DeleteUIAsset(UIAssetFolder folder, const std::string& name);
// Whether a file can go in the folder (audio for sounds; images, GIFs and
// videos for backgrounds).
bool UIAssetFileFits(UIAssetFolder folder, const std::filesystem::path& file);
bool IsUIVideoFile(const std::filesystem::path& file);
// For Settings: "nxe.jpg", "a.wav and 2 more", "None".
std::string DescribeUIAssets(UIAssetFolder folder);

// A background's framing, from the editor.
struct UIAssetFraming {
  bool fit = false;
  // XeniaStringFromCrop text; empty: the largest centred crop.
  std::string vertical;
  std::string wide;
  // A video's looped part, in seconds; end 0: to the end.
  double start = 0;
  double end = 0;
};
UIAssetFraming GetUIAssetFraming(UIAssetFolder folder, const std::string& name);
void SetUIAssetFraming(UIAssetFolder folder, const std::string& name,
                       const UIAssetFraming& framing);

// [backgrounds] mode: off, single, layout or orientation.
std::string UIBackgroundMode();
void SetUIBackgroundMode(const std::string& mode);

struct UISlideshow {
  // Between backgrounds; 0: the next one each time the library opens.
  int interval_seconds = 30;
  bool shuffle = true;
  double crossfade_seconds = 1.0;
  // A video plays forward then backward, again and again, instead of
  // starting over.
  bool boomerang = false;
};
UISlideshow GetUISlideshow();
void SetUISlideshow(const UISlideshow& slideshow);

// [sounds] order: several chosen sounds take turns at random (else in order).
bool UISoundsShuffle();
void SetUISoundsShuffle(bool shuffle);

// Bumped by every change (and by a reload), for caches.
uint64_t UIAssetsGeneration();
// Reads ui.toml again if it was changed (or removed) in Files.
void ReloadUIAssets();

// Packs. Export writes the chosen files of |folders| (built-in art is named,
// not copied) and <pack_name>.toml to |zip|.
bool ExportUIPack(const std::string& pack_name, const std::vector<UIAssetFolder>& folders,
                  const std::filesystem::path& zip, std::string* error);
// Adds a pack's files (a .zip or a folder) to the folders and keeps its
// choices as ui/packs/<name>.toml; nothing chosen changes until the pack is
// applied. Returns how many files were added (0 with |error| set when none);
// |pack_name_out| gets the pack's name.
int ImportUIPack(const std::filesystem::path& pack, std::string* pack_name_out,
                 std::string* error);
std::vector<std::string> ListUIPacks();
// The folders a pack makes choices for, for Settings.
std::string DescribeUIPack(const std::string& pack_name);
// Makes the pack's choices current, for the folders it covers.
bool ApplyUIPack(const std::string& pack_name, std::string* error);
// Forgets the pack (its files stay in the folders).
bool DeleteUIPack(const std::string& pack_name);

}  // namespace ios
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_UI_ASSETS_IOS_H_
