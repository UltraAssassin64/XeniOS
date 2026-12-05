/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Compiled under MRC (manual reference counting), like the rest of the iOS
// app.

#include "xenia/ui/ui_assets_ios.h"

#import <Foundation/Foundation.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <system_error>

#include "third_party/tomlplusplus/include/toml++/toml.hpp"
#include "xenia/base/logging.h"
#include "xenia/ui/ui_sounds_ios.h"

namespace xe {
namespace ui {
namespace ios {

namespace {

namespace fs = std::filesystem;

constexpr int kFolderCount = int(UIAssetFolder::kCount);
constexpr const char* kConfigName = "ui.toml";
constexpr const char* kBuiltinPrefix = "builtin:";
// Packs are read into memory.
constexpr uintmax_t kMaxPackBytes = 512ull * 1024 * 1024;

struct FolderInfo {
  const char* key;
  const char* path;
  const char* title;
  // Art bundled with the app (ui_backgrounds/ or ui_boot/<file>), chosen by
  // default.
  const char* builtin;
  // The sound's name before the ui folders (open.wav, keyboard_2.wav).
  const char* legacy_sound;
};

constexpr FolderInfo kFolders[] = {
    {"bg_library", "bg_library", "Library", nullptr, nullptr},
    {"bg_cards", "bg_cards", "Cards", "bg_cards.jpg", nullptr},
    {"bg_shelf", "bg_shelf", "Shelf", "bg_shelf.jpg", nullptr},
    {"bg_cards_vertical", "bg_cards_vertical", "Cards, Upright", nullptr, nullptr},
    {"bg_cards_horizontal", "bg_cards_horizontal", "Cards, Wide", nullptr, nullptr},
    {"bg_shelf_vertical", "bg_shelf_vertical", "Shelf, Upright", nullptr, nullptr},
    {"bg_shelf_horizontal", "bg_shelf_horizontal", "Shelf, Wide", nullptr, nullptr},
    {"achievement_sounds", "sounds/achievement_sounds", "Achievement", nullptr, "achievement"},
    {"open_sound", "sounds/open_sound", "Open", nullptr, "open"},
    {"navigate_sound", "sounds/navigate_sound", "Navigate", nullptr, "navigate"},
    {"input_sound", "sounds/input_sound", "Input", nullptr, "input"},
    {"close_sound", "sounds/close_sound", "Close", nullptr, "close"},
    {"keyboard_sound", "sounds/keyboard_sound", "Keyboard", nullptr, "keyboard"},
    {"boot_light", "boot_light", "Light", "boot_light.mp4", nullptr},
    {"boot_dark", "boot_dark", "Dark", "boot_dark.mp4", nullptr},
};
static_assert(sizeof(kFolders) / sizeof(kFolders[0]) == kFolderCount);

const FolderInfo& Info(UIAssetFolder folder) {
  const int index = std::clamp(int(folder), 0, kFolderCount - 1);
  return kFolders[index];
}

std::string Lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool HasExtension(const fs::path& path, std::initializer_list<const char*> extensions) {
  const std::string extension = Lower(path.extension().string());
  for (const char* known : extensions) {
    if (extension == known) {
      return true;
    }
  }
  return false;
}

bool IsAudio(const fs::path& path) {
  return HasExtension(path,
                      {".wav", ".mp3", ".m4a", ".aac", ".caf", ".aif", ".aiff", ".flac", ".mp4"});
}

bool IsImage(const fs::path& path) {
  return HasExtension(path, {".png", ".jpg", ".jpeg", ".heic", ".webp", ".gif"});
}

bool IsVideo(const fs::path& path) { return HasExtension(path, {".mp4", ".mov", ".m4v"}); }

bool Fits(UIAssetFolder folder, const fs::path& path) {
  const std::string name = path.filename().string();
  if (name.empty() || name.front() == '.') {
    return false;
  }
  if (IsBootFolder(folder)) {
    return IsVideo(path);
  }
  return IsBackgroundFolder(folder) ? (IsImage(path) || IsVideo(path)) : IsAudio(path);
}

bool IsBuiltin(const std::string& name) { return name.rfind(kBuiltinPrefix, 0) == 0; }

fs::path BuiltinPath(const std::string& file) {
  @autoreleasepool {
    NSString* name = [NSString stringWithUTF8String:file.c_str()];
    for (NSString* directory in @[ @"ui_backgrounds", @"ui_boot" ]) {
      NSString* path = [[NSBundle mainBundle] pathForResource:name.stringByDeletingPathExtension
                                                       ofType:name.pathExtension
                                                  inDirectory:directory];
      if (path) {
        return fs::path([path UTF8String]);
      }
    }
    return fs::path();
  }
}

// The file's path: in the folder, or bundled; empty if it doesn't exist.
fs::path ResolvePath(UIAssetFolder folder, const std::string& name) {
  std::error_code ec;
  if (IsBuiltin(name)) {
    const std::string file = name.substr(std::strlen(kBuiltinPrefix));
    const FolderInfo& info = Info(folder);
    if (!info.builtin || file != info.builtin) {
      return {};
    }
    return BuiltinPath(file);
  }
  if (name.empty() || name.find('/') != std::string::npos || name.front() == '.') {
    return {};
  }
  const fs::path path = UIAssetFolderPath(folder) / name;
  return fs::is_regular_file(path, ec) ? path : fs::path();
}

// A name for a pack: letters, digits, spaces, '-', '_' and '.', at most 60.
std::string SafePackName(const std::string& raw) {
  std::string name;
  for (char c : raw) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (std::isalnum(u) || c == ' ' || c == '-' || c == '_' || c == '.' || u >= 0x80) {
      name.push_back(c);
    }
  }
  while (!name.empty() && (name.front() == '.' || name.front() == ' ')) {
    name.erase(name.begin());
  }
  while (!name.empty() && name.back() == ' ') {
    name.pop_back();
  }
  if (name.size() > 60) {
    name.resize(60);
  }
  return name.empty() ? std::string("Pack") : name;
}

// A path inside a pack, made safe: no absolute paths, no "..", no hidden or
// macOS resource-fork entries.
bool SafeRelativePath(const std::string& raw, fs::path* out) {
  std::string name = raw;
  std::replace(name.begin(), name.end(), '\\', '/');
  if (name.empty() || name.front() == '/' || name.back() == '/') {
    return false;
  }
  fs::path result;
  size_t start = 0;
  while (start <= name.size()) {
    size_t end = name.find('/', start);
    if (end == std::string::npos) {
      end = name.size();
    }
    const std::string part = name.substr(start, end - start);
    if (part.empty() || part == "." || part == ".." || part.front() == '.' ||
        part == "__MACOSX") {
      return false;
    }
    result /= part;
    start = end + 1;
  }
  *out = result;
  return true;
}

// ---------------------------------------------------------------------------
// ui.toml (and a pack's .toml): what each folder has chosen, and the rest.
// ---------------------------------------------------------------------------
struct Config {
  std::array<std::optional<std::vector<std::string>>, kFolderCount> selected;
  std::optional<std::string> mode;
  std::optional<UISlideshow> slideshow;
  std::optional<bool> sounds_shuffle;
  // "<folder key>/<name>".
  std::map<std::string, UIAssetFraming> framing;
};

std::string FramingKey(UIAssetFolder folder, const std::string& name) {
  return std::string(Info(folder).key) + "/" + name;
}

std::optional<Config> ParseConfig(const fs::path& file) {
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) {
    return std::nullopt;
  }
  toml::table table;
  try {
    table = toml::parse_file(file.string());
  } catch (const std::exception& e) {
    XELOGW("UI: {} could not be read: {}", file.string(), e.what());
    return std::nullopt;
  }
  Config config;
  const toml::table* backgrounds = table["backgrounds"].as_table();
  const toml::table* sounds = table["sounds"].as_table();
  const toml::table* boot = table["boot"].as_table();
  for (int i = 0; i < kFolderCount; ++i) {
    const UIAssetFolder folder = UIAssetFolder(i);
    const toml::table* section = IsBackgroundFolder(folder) ? backgrounds
                                 : IsBootFolder(folder)       ? boot
                                                              : sounds;
    const toml::node* node = section ? section->get(kFolders[i].key) : nullptr;
    if (!node) {
      continue;
    }
    std::vector<std::string> names;
    auto add = [&](const toml::node& entry) {
      if (const auto* text = entry.as_string()) {
        if (!text->get().empty()) {
          names.push_back(text->get());
        }
      }
    };
    if (const toml::array* list = node->as_array()) {
      for (const toml::node& entry : *list) {
        add(entry);
      }
    } else {
      add(*node);
    }
    config.selected[i] = std::move(names);
  }
  if (backgrounds) {
    if (auto mode = (*backgrounds)["mode"].value<std::string>()) {
      config.mode = Lower(*mode);
    }
    if (const toml::table* show = (*backgrounds)["slideshow"].as_table()) {
      UISlideshow slideshow;
      slideshow.interval_seconds =
          std::clamp(int((*show)["interval_seconds"].value_or(int64_t(30))), 0, 86400);
      slideshow.shuffle = Lower((*show)["order"].value_or(std::string("shuffle"))) != "in_order";
      slideshow.crossfade_seconds =
          std::clamp((*show)["crossfade_seconds"].value_or(1.0), 0.0, 10.0);
      slideshow.boomerang =
          Lower((*show)["video_loop"].value_or(std::string("loop"))) == "boomerang";
      config.slideshow = slideshow;
    }
  }
  if (sounds) {
    if (auto order = (*sounds)["order"].value<std::string>()) {
      config.sounds_shuffle = Lower(*order) != "in_order";
    }
  }
  if (const toml::table* framing = table["framing"].as_table()) {
    for (const auto& [key, node] : *framing) {
      const toml::table* entry = node.as_table();
      if (!entry) {
        continue;
      }
      UIAssetFraming value;
      value.fit = (*entry)["fit"].value_or(false);
      value.vertical = (*entry)["vertical"].value_or(std::string());
      value.wide = (*entry)["wide"].value_or(std::string());
      if (const toml::array* trim = (*entry)["trim"].as_array()) {
        if (trim->size() == 2) {
          value.start = std::max(0.0, (*trim)[0].value_or(0.0));
          value.end = std::max(0.0, (*trim)[1].value_or(0.0));
        }
      }
      config.framing[std::string(key.str())] = value;
    }
  }
  return config;
}

std::string Quote(const std::string& text) {
  std::string out = "\"";
  for (char c : text) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          continue;
        }
        out.push_back(c);
        break;
    }
  }
  return out + "\"";
}

std::string List(const std::vector<std::string>& names) {
  std::string out = "[";
  for (size_t i = 0; i < names.size(); ++i) {
    out += (i ? ", " : "") + Quote(names[i]);
  }
  return out + "]";
}

std::string Number(double value) {
  std::ostringstream stream;
  stream.precision(3);
  stream << std::fixed << value;
  return stream.str();
}

// With comments, so the file explains itself in Files. Leaves out what
// |config| doesn't have (a pack's .toml covers only some folders).
std::string WriteConfig(const Config& config, bool pack) {
  std::string out;
  if (pack) {
    out +=
        "# A XeniOS UI pack: the files it chooses in each folder of ui/, in order.\n"
        "# Import it in Settings > UI & Theme > Packs.\n";
  } else {
    out +=
        "# XeniOS UI: the files chosen in each folder of ui/, in order. Several\n"
        "# sounds take turns at random; several backgrounds make a slideshow.\n"
        "# \"builtin:<file>\" is art that comes with the app. [] chooses nothing.\n"
        "# Changes made here apply the next time XeniOS opens or comes back.\n";
  }
  bool any_background = config.mode || config.slideshow;
  bool any_sound = config.sounds_shuffle.has_value();
  bool any_boot = false;
  for (int i = 0; i < kFolderCount; ++i) {
    if (config.selected[i]) {
      const UIAssetFolder folder = UIAssetFolder(i);
      (IsBackgroundFolder(folder) ? any_background
       : IsBootFolder(folder)     ? any_boot
                                  : any_sound) = true;
    }
  }
  if (any_background) {
    out += "\n[backgrounds]\n";
    if (config.mode) {
      out +=
          "# off | single (bg_library) | layout (bg_cards, bg_shelf) |\n"
          "# orientation (bg_*_vertical and bg_*_horizontal, else the layout's)\n";
      out += "mode = " + Quote(*config.mode) + "\n";
    }
    for (int i = 0; i < kFolderCount; ++i) {
      if (IsBackgroundFolder(UIAssetFolder(i)) && config.selected[i]) {
        out += std::string(kFolders[i].key) + " = " + List(*config.selected[i]) + "\n";
      }
    }
    if (config.slideshow) {
      out += "\n[backgrounds.slideshow]\n";
      out += "# Seconds between backgrounds; 0 changes it each time the library opens.\n";
      out += "interval_seconds = " + std::to_string(config.slideshow->interval_seconds) + "\n";
      out += "# \"shuffle\" or \"in_order\"\n";
      out += "order = " + Quote(config.slideshow->shuffle ? "shuffle" : "in_order") + "\n";
      out += "crossfade_seconds = " + Number(config.slideshow->crossfade_seconds) + "\n";
      out += "# \"loop\" starts a video over; \"boomerang\" plays it forward, then backward\n";
      out += "video_loop = " + Quote(config.slideshow->boomerang ? "boomerang" : "loop") + "\n";
    }
  }
  if (any_sound) {
    out += "\n[sounds]\n";
    if (config.sounds_shuffle) {
      out += "# Several chosen sounds: \"shuffle\" (at random) or \"in_order\"\n";
      out += "order = " + Quote(*config.sounds_shuffle ? "shuffle" : "in_order") + "\n";
    }
    for (int i = 0; i < kFolderCount; ++i) {
      if (IsSoundFolder(UIAssetFolder(i)) && config.selected[i]) {
        out += std::string(kFolders[i].key) + " = " + List(*config.selected[i]) + "\n";
      }
    }
  }
  if (any_boot) {
    out += "\n[boot]\n";
    out += "# The boot animation for each theme; one of several plays at random.\n";
    for (int i = 0; i < kFolderCount; ++i) {
      if (IsBootFolder(UIAssetFolder(i)) && config.selected[i]) {
        out += std::string(kFolders[i].key) + " = " + List(*config.selected[i]) + "\n";
      }
    }
  }
  if (!config.framing.empty()) {
    out +=
        "\n# How each background is framed: fit shows the whole image; otherwise a\n"
        "# crop per orientation, {{x, y}, {w, h}} in 0..1 of the picture (none: the\n"
        "# largest centred crop). trim: a video's looped part, in seconds.\n";
    for (const auto& [key, framing] : config.framing) {
      out += "\n[framing." + Quote(key) + "]\n";
      out += std::string("fit = ") + (framing.fit ? "true" : "false") + "\n";
      if (!framing.vertical.empty()) {
        out += "vertical = " + Quote(framing.vertical) + "\n";
      }
      if (!framing.wide.empty()) {
        out += "wide = " + Quote(framing.wide) + "\n";
      }
      if (framing.end > framing.start) {
        out += "trim = [" + Number(framing.start) + ", " + Number(framing.end) + "]\n";
      }
    }
  }
  return out;
}

bool WriteText(const fs::path& file, const std::string& text) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  const fs::path temporary = file.parent_path() / ("." + file.filename().string() + ".new");
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) {
      return false;
    }
    stream << text;
    if (!stream) {
      return false;
    }
  }
  fs::rename(temporary, file, ec);
  return !ec;
}

// ---------------------------------------------------------------------------
// The current choices.
// ---------------------------------------------------------------------------
struct State {
  bool loaded = false;
  // Fully populated (every folder has a list).
  Config config;
  uint64_t generation = 1;
  // ui.toml's time when last read or written, to notice edits in Files.
  fs::file_time_type written{};
};

State& Current() {
  static State state;
  return state;
}

std::vector<std::string> FolderFiles(UIAssetFolder folder) {
  std::vector<std::string> names;
  std::error_code ec;
  const fs::path directory = UIDirectory() / Info(folder).path;
  for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec) && Fits(folder, it->path())) {
      names.push_back(it->path().filename().string());
    }
  }
  std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
    return Lower(a) < Lower(b);
  });
  return names;
}

// Without a choice: the built-in art, else the folder's first file.
std::vector<std::string> DefaultSelection(UIAssetFolder folder) {
  const FolderInfo& info = Info(folder);
  // Named even when the app doesn't have it yet (boot_dark.mp4), so it's
  // chosen once an update brings it.
  if (info.builtin) {
    return {std::string(kBuiltinPrefix) + info.builtin};
  }
  std::vector<std::string> files = FolderFiles(folder);
  if (files.empty()) {
    return {};
  }
  return {files.front()};
}

void Save() {
  State& state = Current();
  const fs::path file = UIDirectory() / kConfigName;
  if (!WriteText(file, WriteConfig(state.config, false))) {
    XELOGW("UI: {} could not be written", file.string());
  }
  std::error_code ec;
  state.written = fs::last_write_time(file, ec);
  ++state.generation;
}

// A file name not yet in |directory|: "name (2).ext" and so on.
std::string UniqueName(const fs::path& directory, const std::string& wanted) {
  std::error_code ec;
  if (!fs::exists(directory / wanted, ec)) {
    return wanted;
  }
  const fs::path path(wanted);
  const std::string stem = path.stem().string();
  const std::string extension = path.extension().string();
  for (int n = 2; n < 10000; ++n) {
    const std::string name = stem + " (" + std::to_string(n) + ")" + extension;
    if (!fs::exists(directory / name, ec)) {
      return name;
    }
  }
  return wanted;
}

// Moves |from| into the folder (copying if it can't be moved); its new name.
std::string MoveInto(UIAssetFolder folder, const fs::path& from) {
  std::error_code ec;
  const fs::path directory = UIAssetFolderPath(folder);
  const std::string name = UniqueName(directory, from.filename().string());
  fs::rename(from, directory / name, ec);
  if (ec) {
    ec.clear();
    fs::copy_file(from, directory / name, ec);
    if (ec) {
      return {};
    }
  }
  return name;
}

// The variant number of a sound file named for |name|, as the flat sounds
// folder had them: 0 for "keyboard.wav", N for "keyboard_N.wav"; -1 if not.
long LegacyVariant(const fs::path& file, const std::string& name) {
  const std::string stem = Lower(file.stem().string());
  if (stem.size() < name.size() || stem.compare(0, name.size(), name) != 0) {
    return -1;
  }
  if (stem.size() == name.size()) {
    return 0;
  }
  size_t i = name.size();
  if (stem[i] == '_' || stem[i] == '-' || stem[i] == ' ' || stem[i] == '.') {
    ++i;
  }
  if (i >= stem.size()) {
    return -1;
  }
  long number = 0;
  for (; i < stem.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(stem[i]))) {
      return -1;
    }
    number = number * 10 + (stem[i] - '0');
    if (number > 1000000) {
      return -1;
    }
  }
  return number;
}

// The files from before the ui folders, moved in once (when there is no
// ui.toml yet): ui/backgrounds/bg_*.* with their framing, and the flat
// ui/sounds/<name>[_N].* (or what its sounds.toml named).
void Migrate(Config& config) {
  std::error_code ec;
  const fs::path ui = UIDirectory();
  NSUserDefaults* defaults = [NSUserDefaults standardUserDefaults];

  const fs::path backgrounds = ui / "backgrounds";
  for (int i = 0; i < kFolderCount; ++i) {
    const UIAssetFolder folder = UIAssetFolder(i);
    if (!IsBackgroundFolder(folder)) {
      continue;
    }
    const std::string key = kFolders[i].key;
    NSString* defaults_name = [NSString stringWithUTF8String:key.c_str()];
    NSString* fit_key = [@"XeniaBackgroundFit." stringByAppendingString:defaults_name];
    NSString* crop_key = [@"XeniaBackgroundCrop." stringByAppendingString:defaults_name];
    NSString* trim_key = [@"XeniaBackgroundTrim." stringByAppendingString:defaults_name];
    UIAssetFraming framing;
    framing.fit = [defaults boolForKey:fit_key];
    NSDictionary* crops = [defaults dictionaryForKey:crop_key];
    if ([crops[@"vertical"] isKindOfClass:[NSString class]]) {
      framing.vertical = [crops[@"vertical"] UTF8String];
    }
    if ([crops[@"wide"] isKindOfClass:[NSString class]]) {
      framing.wide = [crops[@"wide"] UTF8String];
    }
    NSArray* trim = [defaults arrayForKey:trim_key];
    if (trim.count == 2 && [trim[0] isKindOfClass:[NSNumber class]] &&
        [trim[1] isKindOfClass:[NSNumber class]]) {
      framing.start = [trim[0] doubleValue];
      framing.end = [trim[1] doubleValue];
    }
    const bool framed = framing.fit || !framing.vertical.empty() || !framing.wide.empty() ||
                        framing.end > framing.start;
    std::string moved;
    for (fs::directory_iterator it(backgrounds, ec), end; !ec && it != end; it.increment(ec)) {
      if (it->is_regular_file(ec) && Lower(it->path().stem().string()) == key &&
          Fits(folder, it->path())) {
        moved = MoveInto(folder, it->path());
        break;
      }
    }
    ec.clear();
    if (!moved.empty()) {
      config.selected[i] = std::vector<std::string>{moved};
    }
    const std::string framed_name =
        !moved.empty() ? moved
        : kFolders[i].builtin ? std::string(kBuiltinPrefix) + kFolders[i].builtin
                              : std::string();
    if (framed && !framed_name.empty()) {
      config.framing[FramingKey(folder, framed_name)] = framing;
    }
    [defaults removeObjectForKey:fit_key];
    [defaults removeObjectForKey:crop_key];
    [defaults removeObjectForKey:trim_key];
  }
  // Removed only if nothing is left in it.
  fs::remove(backgrounds, ec);
  ec.clear();

  const fs::path sounds = ui / "sounds";
  if (!fs::is_directory(sounds, ec)) {
    return;
  }
  // sounds.toml named files (relative to the folder) per sound.
  std::map<std::string, std::vector<fs::path>> named;
  const fs::path manifest = sounds / "sounds.toml";
  if (fs::is_regular_file(manifest, ec)) {
    try {
      toml::table table = toml::parse_file(manifest.string());
      const toml::table* list = table["sounds"].as_table();
      if (!list) {
        list = &table;
      }
      for (const auto& [key, node] : *list) {
        auto add = [&, name = std::string(key.str())](const toml::node& entry) {
          fs::path relative;
          if (const auto* text = entry.as_string()) {
            if (SafeRelativePath(text->get(), &relative)) {
              named[Lower(name)].push_back(sounds / relative);
            }
          }
        };
        if (const toml::array* array = node.as_array()) {
          for (const toml::node& entry : *array) {
            add(entry);
          }
        } else {
          add(node);
        }
      }
    } catch (const std::exception& e) {
      XELOGW("UI: {} could not be read: {}", manifest.string(), e.what());
    }
  }
  std::vector<fs::path> loose;
  for (fs::directory_iterator it(sounds, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec) && IsAudio(it->path())) {
      loose.push_back(it->path());
    }
  }
  ec.clear();
  for (int i = 0; i < kFolderCount; ++i) {
    const UIAssetFolder folder = UIAssetFolder(i);
    const char* legacy = kFolders[i].legacy_sound;
    if (IsBackgroundFolder(folder) || !legacy) {
      continue;
    }
    std::vector<fs::path> files;
    auto it = named.find(legacy);
    if (it != named.end()) {
      files = it->second;
    } else {
      std::vector<std::pair<long, fs::path>> numbered;
      for (const fs::path& file : loose) {
        const long number = LegacyVariant(file, legacy);
        if (number >= 0) {
          numbered.emplace_back(number, file);
        }
      }
      std::sort(numbered.begin(), numbered.end());
      for (const auto& entry : numbered) {
        files.push_back(entry.second);
      }
    }
    std::vector<std::string> moved;
    for (const fs::path& file : files) {
      if (fs::is_regular_file(file, ec) && IsAudio(file)) {
        const std::string name = MoveInto(folder, file);
        if (!name.empty()) {
          moved.push_back(name);
        }
      }
    }
    if (!moved.empty()) {
      config.selected[i] = std::move(moved);
    }
  }
  if (fs::is_regular_file(manifest, ec)) {
    fs::rename(manifest, sounds / "sounds (before ui folders).toml", ec);
  }
}

void Load() {
  State& state = Current();
  state.loaded = true;
  const fs::path file = UIDirectory() / kConfigName;
  std::error_code ec;
  const bool exists = fs::is_regular_file(file, ec);
  Config config;
  if (exists) {
    if (auto parsed = ParseConfig(file)) {
      config = std::move(*parsed);
    }
  } else {
    Migrate(config);
  }
  for (int i = 0; i < kFolderCount; ++i) {
    // Make sure the folders are there to put files in.
    UIAssetFolderPath(UIAssetFolder(i));
    if (!config.selected[i]) {
      config.selected[i] = DefaultSelection(UIAssetFolder(i));
    }
  }
  if (!config.mode) {
    config.mode = std::string("layout");
  }
  if (!config.slideshow) {
    config.slideshow = UISlideshow();
  }
  if (!config.sounds_shuffle) {
    config.sounds_shuffle = true;
  }
  state.config = std::move(config);
  ++state.generation;
  if (!exists) {
    Save();
  } else {
    state.written = fs::last_write_time(file, ec);
  }
}

State& Loaded() {
  State& state = Current();
  if (!state.loaded) {
    Load();
  }
  return state;
}

// ---------------------------------------------------------------------------
// Zips: written stored (the files are already compressed media).
// ---------------------------------------------------------------------------
uint32_t Crc32(const uint8_t* data, size_t size, uint32_t crc = 0) {
  static uint32_t table[256];
  static bool ready = false;
  if (!ready) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) {
        c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      }
      table[i] = c;
    }
    ready = true;
  }
  crc = ~crc;
  for (size_t i = 0; i < size; ++i) {
    crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  }
  return ~crc;
}

void Put16(std::string& out, uint16_t value) {
  out.push_back(char(value & 0xFF));
  out.push_back(char(value >> 8));
}

void Put32(std::string& out, uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(char((value >> (8 * i)) & 0xFF));
  }
}

class ZipWriter {
 public:
  explicit ZipWriter(const fs::path& path) : stream_(path, std::ios::binary | std::ios::trunc) {}
  bool ok() const { return bool(stream_); }

  bool Add(const std::string& name, const std::vector<uint8_t>& data) {
    if (data.size() > 0xFFFFFFF0u || offset_ > 0xFFFFFFF0u) {
      return false;
    }
    const uint32_t crc = Crc32(data.data(), data.size());
    std::string header;
    Put32(header, 0x04034B50);
    Put16(header, 20);
    Put16(header, 0x0800);  // UTF-8 names.
    Put16(header, 0);       // Stored.
    Put16(header, 0);
    Put16(header, 0x21);  // 1980-01-01.
    Put32(header, crc);
    Put32(header, uint32_t(data.size()));
    Put32(header, uint32_t(data.size()));
    Put16(header, uint16_t(name.size()));
    Put16(header, 0);
    header += name;
    stream_.write(header.data(), std::streamsize(header.size()));
    stream_.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));

    Put32(central_, 0x02014B50);
    Put16(central_, 20);
    Put16(central_, 20);
    Put16(central_, 0x0800);
    Put16(central_, 0);
    Put16(central_, 0);
    Put16(central_, 0x21);
    Put32(central_, crc);
    Put32(central_, uint32_t(data.size()));
    Put32(central_, uint32_t(data.size()));
    Put16(central_, uint16_t(name.size()));
    Put16(central_, 0);
    Put16(central_, 0);
    Put16(central_, 0);
    Put16(central_, 0);
    Put32(central_, 0);
    Put32(central_, uint32_t(offset_));
    central_ += name;
    offset_ += header.size() + data.size();
    ++count_;
    return bool(stream_);
  }

  bool Finish() {
    stream_.write(central_.data(), std::streamsize(central_.size()));
    std::string end;
    Put32(end, 0x06054B50);
    Put16(end, 0);
    Put16(end, 0);
    Put16(end, uint16_t(count_));
    Put16(end, uint16_t(count_));
    Put32(end, uint32_t(central_.size()));
    Put32(end, uint32_t(offset_));
    Put16(end, 0);
    stream_.write(end.data(), std::streamsize(end.size()));
    stream_.close();
    return !stream_.fail();
  }

 private:
  std::ofstream stream_;
  std::string central_;
  uint64_t offset_ = 0;
  uint32_t count_ = 0;
};

bool ReadFile(const fs::path& path, std::vector<uint8_t>* out) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    return false;
  }
  out->assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
  return true;
}

fs::path PacksDirectory() { return UIDirectory() / "packs"; }

// Where a file in a pack goes: ui/<folder>/<file>, or a sound named as the
// flat sounds folder had them (open.wav, sounds/keyboard_2.wav), or a
// background as ui/backgrounds had them (backgrounds/bg_cards.jpg).
std::optional<UIAssetFolder> PackFolderFor(const fs::path& relative) {
  std::vector<std::string> parts;
  for (const fs::path& part : relative) {
    parts.push_back(Lower(part.string()));
  }
  if (parts.empty()) {
    return std::nullopt;
  }
  const std::string file = parts.back();
  parts.pop_back();
  std::string directory;
  for (const std::string& part : parts) {
    directory += (directory.empty() ? "" : "/") + part;
  }
  for (int i = 0; i < kFolderCount; ++i) {
    if (directory == kFolders[i].path ||
        (!IsBackgroundFolder(UIAssetFolder(i)) && directory == kFolders[i].key)) {
      return Fits(UIAssetFolder(i), relative) ? std::optional<UIAssetFolder>(UIAssetFolder(i))
                                              : std::nullopt;
    }
  }
  if (directory.empty() || directory == "sounds") {
    for (int i = 0; i < kFolderCount; ++i) {
      if (kFolders[i].legacy_sound && IsAudio(relative) &&
          LegacyVariant(relative.filename(), kFolders[i].legacy_sound) >= 0) {
        return UIAssetFolder(i);
      }
    }
  }
  if (directory.empty() || directory == "backgrounds") {
    for (int i = 0; i < kFolderCount; ++i) {
      if (IsBackgroundFolder(UIAssetFolder(i)) &&
          Lower(relative.stem().string()) == kFolders[i].key &&
          Fits(UIAssetFolder(i), relative)) {
        return UIAssetFolder(i);
      }
    }
  }
  return std::nullopt;
}

// When everything in a pack sits in one folder that isn't one of ui's own
// (zipping a folder does that), that folder is the pack's root.
fs::path CommonRoot(const std::vector<fs::path>& files) {
  fs::path root;
  for (const fs::path& file : files) {
    auto it = file.begin();
    if (std::next(it) == file.end()) {
      return {};
    }
    if (root.empty()) {
      root = *it;
    } else if (*it != root) {
      return {};
    }
  }
  const std::string name = Lower(root.string());
  if (name == "sounds" || name == "backgrounds") {
    return {};
  }
  for (const FolderInfo& info : kFolders) {
    if (name == info.key) {
      return {};
    }
  }
  return root;
}

fs::path StripRoot(const fs::path& file, const fs::path& root) {
  if (root.empty()) {
    return file;
  }
  fs::path result;
  auto it = file.begin();
  for (++it; it != file.end(); ++it) {
    result /= *it;
  }
  return result;
}

}  // namespace

bool IsBootFolder(UIAssetFolder folder) {
  return folder == UIAssetFolder::kBootLight || folder == UIAssetFolder::kBootDark;
}

bool IsSoundFolder(UIAssetFolder folder) {
  return !IsBackgroundFolder(folder) && !IsBootFolder(folder) &&
         int(folder) >= 0 && int(folder) < kFolderCount;
}

bool IsBackgroundFolder(UIAssetFolder folder) {
  return int(folder) >= int(UIAssetFolder::kBgLibrary) &&
         int(folder) <= int(UIAssetFolder::kBgShelfHorizontal);
}

const char* UIAssetFolderKey(UIAssetFolder folder) { return Info(folder).key; }
const char* UIAssetFolderPathName(UIAssetFolder folder) { return Info(folder).path; }
const char* UIAssetFolderTitle(UIAssetFolder folder) { return Info(folder).title; }

fs::path UIDirectory() {
  @autoreleasepool {
    NSArray* paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    const fs::path documents = paths.count > 0
                                   ? fs::path([paths[0] UTF8String])
                                   : fs::path([NSHomeDirectory() UTF8String]) / "Documents";
    return documents / "ui";
  }
}

fs::path UIAssetFolderPath(UIAssetFolder folder) {
  const fs::path path = UIDirectory() / Info(folder).path;
  std::error_code ec;
  fs::create_directories(path, ec);
  return path;
}

std::vector<UIAsset> ListUIAssets(UIAssetFolder folder) {
  State& state = Loaded();
  const std::vector<std::string>& chosen = *state.config.selected[int(folder)];
  auto is_chosen = [&](const std::string& name) {
    return std::find(chosen.begin(), chosen.end(), name) != chosen.end();
  };
  std::vector<UIAsset> assets;
  const FolderInfo& info = Info(folder);
  if (info.builtin) {
    const fs::path path = BuiltinPath(info.builtin);
    if (!path.empty()) {
      UIAsset asset;
      asset.name = std::string(kBuiltinPrefix) + info.builtin;
      asset.path = path;
      asset.builtin = true;
      asset.selected = is_chosen(asset.name);
      assets.push_back(asset);
    }
  }
  for (const std::string& name : FolderFiles(folder)) {
    UIAsset asset;
    asset.name = name;
    asset.path = UIDirectory() / info.path / name;
    asset.selected = is_chosen(name);
    assets.push_back(asset);
  }
  return assets;
}

std::vector<UIAsset> SelectedUIAssets(UIAssetFolder folder) {
  State& state = Loaded();
  std::vector<UIAsset> assets;
  for (const std::string& name : *state.config.selected[int(folder)]) {
    const fs::path path = ResolvePath(folder, name);
    if (!path.empty()) {
      UIAsset asset;
      asset.name = name;
      asset.path = path;
      asset.builtin = IsBuiltin(name);
      asset.selected = true;
      assets.push_back(asset);
    }
  }
  return assets;
}

void SetSelectedUIAssets(UIAssetFolder folder, const std::vector<std::string>& names) {
  State& state = Loaded();
  state.config.selected[int(folder)] = names;
  Save();
}

bool ImportUIAsset(UIAssetFolder folder, const fs::path& source, bool only, std::string* name_out,
                   std::string* error) {
  State& state = Loaded();
  if (!Fits(folder, source)) {
    if (error) {
      *error = IsBackgroundFolder(folder) ? "Not an image, GIF or video."
               : IsBootFolder(folder)       ? "Not a video."
                                            : "Not an audio file.";
    }
    return false;
  }
  std::error_code ec;
  const fs::path directory = UIAssetFolderPath(folder);
  const std::string name = UniqueName(directory, source.filename().string());
  fs::copy_file(source, directory / name, ec);
  if (ec) {
    if (error) {
      *error = ec.message();
    }
    return false;
  }
  std::vector<std::string>& chosen = *state.config.selected[int(folder)];
  if (only) {
    chosen.clear();
  }
  chosen.push_back(name);
  if (name_out) {
    *name_out = name;
  }
  Save();
  return true;
}

bool DeleteUIAsset(UIAssetFolder folder, const std::string& name) {
  State& state = Loaded();
  if (IsBuiltin(name) || ResolvePath(folder, name).empty()) {
    return false;
  }
  std::error_code ec;
  fs::remove(UIAssetFolderPath(folder) / name, ec);
  std::vector<std::string>& chosen = *state.config.selected[int(folder)];
  chosen.erase(std::remove(chosen.begin(), chosen.end(), name), chosen.end());
  state.config.framing.erase(FramingKey(folder, name));
  Save();
  return !ec;
}

bool UIAssetFileFits(UIAssetFolder folder, const fs::path& file) { return Fits(folder, file); }

bool IsUIVideoFile(const fs::path& file) { return IsVideo(file); }

std::string DescribeUIAssets(UIAssetFolder folder) {
  const std::vector<UIAsset> chosen = SelectedUIAssets(folder);
  if (chosen.empty()) {
    return IsBackgroundFolder(folder) ? "None"
           : IsBootFolder(folder)     ? "None (no animation)"
                                      : "None (silent)";
  }
  std::string text = !chosen.front().builtin ? chosen.front().name
                     : IsBootFolder(folder)  ? std::string("Built-in animation")
                                             : std::string("Built-in art");
  if (chosen.size() > 1) {
    text += " and " + std::to_string(chosen.size() - 1) + " more";
    text += IsBackgroundFolder(folder) ? " (slideshow)"
            : IsBootFolder(folder)     ? " (one at random)"
                                       : " (at random)";
  }
  return text;
}

UIAssetFraming GetUIAssetFraming(UIAssetFolder folder, const std::string& name) {
  State& state = Loaded();
  auto it = state.config.framing.find(FramingKey(folder, name));
  return it != state.config.framing.end() ? it->second : UIAssetFraming();
}

void SetUIAssetFraming(UIAssetFolder folder, const std::string& name,
                       const UIAssetFraming& framing) {
  State& state = Loaded();
  const bool plain = !framing.fit && framing.vertical.empty() && framing.wide.empty() &&
                     !(framing.end > framing.start);
  if (plain) {
    state.config.framing.erase(FramingKey(folder, name));
  } else {
    state.config.framing[FramingKey(folder, name)] = framing;
  }
  Save();
}

std::string UIBackgroundMode() { return *Loaded().config.mode; }

void SetUIBackgroundMode(const std::string& mode) {
  State& state = Loaded();
  const std::string lower = Lower(mode);
  if (*state.config.mode == lower) {
    return;
  }
  state.config.mode = lower;
  Save();
}

UISlideshow GetUISlideshow() { return *Loaded().config.slideshow; }

void SetUISlideshow(const UISlideshow& slideshow) {
  State& state = Loaded();
  const UISlideshow& old = *state.config.slideshow;
  if (old.interval_seconds == slideshow.interval_seconds && old.shuffle == slideshow.shuffle &&
      old.crossfade_seconds == slideshow.crossfade_seconds &&
      old.boomerang == slideshow.boomerang) {
    return;
  }
  state.config.slideshow = slideshow;
  Save();
}

bool UISoundsShuffle() { return *Loaded().config.sounds_shuffle; }

void SetUISoundsShuffle(bool shuffle) {
  State& state = Loaded();
  if (*state.config.sounds_shuffle == shuffle) {
    return;
  }
  state.config.sounds_shuffle = shuffle;
  Save();
}

uint64_t UIAssetsGeneration() { return Loaded().generation; }

void ReloadUIAssets() {
  State& state = Current();
  std::error_code ec;
  const fs::path file = UIDirectory() / kConfigName;
  if (!state.loaded || !fs::exists(file, ec) || fs::last_write_time(file, ec) != state.written) {
    Load();
  }
}

bool ExportUIPack(const std::string& pack_name, const std::vector<UIAssetFolder>& folders,
                  const fs::path& zip, std::string* error) {
  State& state = Loaded();
  const std::string name = SafePackName(pack_name);
  Config pack;
  ZipWriter writer(zip);
  if (!writer.ok()) {
    if (error) {
      *error = "The pack file could not be created.";
    }
    return false;
  }
  bool any_background = false;
  bool any_sound = false;
  for (UIAssetFolder folder : folders) {
    std::vector<std::string> names;
    for (const UIAsset& asset : SelectedUIAssets(folder)) {
      names.push_back(asset.name);
      if (!asset.builtin) {
        std::vector<uint8_t> data;
        if (!ReadFile(asset.path, &data) ||
            !writer.Add(std::string(Info(folder).path) + "/" + asset.name, data)) {
          if (error) {
            *error = asset.name + " could not be added.";
          }
          return false;
        }
      }
      auto framing = state.config.framing.find(FramingKey(folder, asset.name));
      if (framing != state.config.framing.end()) {
        pack.framing[framing->first] = framing->second;
      }
    }
    pack.selected[int(folder)] = std::move(names);
    any_background |= IsBackgroundFolder(folder);
    any_sound |= IsSoundFolder(folder);
  }
  if (any_sound) {
    pack.sounds_shuffle = state.config.sounds_shuffle;
  }
  if (any_background) {
    pack.mode = state.config.mode;
    pack.slideshow = state.config.slideshow;
  }
  const std::string text = WriteConfig(pack, true);
  if (!writer.Add(name + ".toml", std::vector<uint8_t>(text.begin(), text.end())) ||
      !writer.Finish()) {
    if (error) {
      *error = "The pack file could not be written.";
    }
    return false;
  }
  return true;
}

int ImportUIPack(const fs::path& pack, std::string* pack_name_out, std::string* error) {
  std::error_code ec;
  // The pack's files: path in the pack, and contents.
  std::vector<std::pair<fs::path, std::vector<uint8_t>>> files;
  auto wanted = [](const fs::path& relative) {
    return Lower(relative.extension().string()) == ".toml" || IsAudio(relative) ||
           IsImage(relative) || IsVideo(relative);
  };
  if (fs::is_directory(pack, ec)) {
    uintmax_t total = 0;
    for (fs::recursive_directory_iterator it(pack, ec), end; !ec && it != end;
         it.increment(ec)) {
      if (!it->is_regular_file(ec)) {
        continue;
      }
      fs::path relative;
      if (!SafeRelativePath(fs::relative(it->path(), pack, ec).generic_string(), &relative) ||
          !wanted(relative)) {
        continue;
      }
      total += it->file_size(ec);
      if (total > kMaxPackBytes) {
        if (error) {
          *error = "The pack is bigger than 512 MB.";
        }
        return 0;
      }
      std::vector<uint8_t> data;
      if (ReadFile(it->path(), &data)) {
        files.emplace_back(relative, std::move(data));
      }
    }
  } else {
    if (fs::file_size(pack, ec) > kMaxPackBytes || ec) {
      if (error) {
        *error = "The pack is bigger than 512 MB, or can't be read.";
      }
      return 0;
    }
    std::vector<uint8_t> zip;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> entries;
    if (!ReadFile(pack, &zip) || !ReadZipFiles(
                                     zip,
                                     [&](const std::string& entry) {
                                       fs::path relative;
                                       return SafeRelativePath(entry, &relative) &&
                                              wanted(relative);
                                     },
                                     &entries)) {
      if (error) {
        *error = "This isn't a zip file XeniOS can read.";
      }
      return 0;
    }
    for (auto& entry : entries) {
      fs::path relative;
      if (SafeRelativePath(entry.first, &relative)) {
        files.emplace_back(relative, std::move(entry.second));
      }
    }
  }
  std::vector<fs::path> paths;
  for (const auto& file : files) {
    paths.push_back(file.first);
  }
  const fs::path root = CommonRoot(paths);

  // The pack's own .toml (at its top), and its name.
  std::optional<Config> manifest;
  std::string name = pack.stem().string();
  for (const auto& file : files) {
    const fs::path relative = StripRoot(file.first, root);
    if (std::next(relative.begin()) == relative.end() &&
        Lower(relative.extension().string()) == ".toml") {
      const fs::path temporary =
          fs::temp_directory_path(ec) / ("xenios-pack-" + std::to_string(file.second.size()));
      if (WriteText(temporary, std::string(file.second.begin(), file.second.end()))) {
        manifest = ParseConfig(temporary);
        fs::remove(temporary, ec);
      }
      if (manifest && Lower(relative.stem().string()) != "ui") {
        name = relative.stem().string();
      }
      break;
    }
  }
  name = SafePackName(name);

  // The files, into the folders: the same file already there is used as it
  // is; another with the name gets a number.
  std::array<std::map<std::string, std::string>, kFolderCount> renamed;
  std::array<std::vector<std::string>, kFolderCount> added;
  int count = 0;
  for (const auto& file : files) {
    const fs::path relative = StripRoot(file.first, root);
    const std::optional<UIAssetFolder> folder = PackFolderFor(relative);
    if (!folder) {
      continue;
    }
    const fs::path directory = UIAssetFolderPath(*folder);
    const std::string original = relative.filename().string();
    std::string stored = original;
    std::vector<uint8_t> existing;
    if (fs::exists(directory / original, ec)) {
      if (!(ReadFile(directory / original, &existing) && existing == file.second)) {
        stored = UniqueName(directory, original);
      }
    }
    if (stored != original || existing.empty()) {
      std::ofstream stream(directory / stored, std::ios::binary | std::ios::trunc);
      stream.write(reinterpret_cast<const char*>(file.second.data()),
                   std::streamsize(file.second.size()));
      if (!stream) {
        continue;
      }
    }
    renamed[int(*folder)][original] = stored;
    added[int(*folder)].push_back(stored);
    ++count;
  }
  if (!count && !manifest) {
    if (error) {
      *error =
          "Nothing in the pack is laid out like the ui folder (bg_cards/…, "
          "sounds/open_sound/…).";
    }
    return 0;
  }

  // The pack's choices, with the files' names as kept; a folder it brings
  // files for but doesn't name chooses them all.
  Config choices;
  if (manifest) {
    choices.mode = manifest->mode;
    choices.slideshow = manifest->slideshow;
    choices.sounds_shuffle = manifest->sounds_shuffle;
  }
  for (int i = 0; i < kFolderCount; ++i) {
    if (manifest && manifest->selected[i]) {
      std::vector<std::string> names;
      for (const std::string& entry : *manifest->selected[i]) {
        auto it = renamed[i].find(entry);
        names.push_back(it != renamed[i].end() ? it->second : entry);
      }
      choices.selected[i] = std::move(names);
    } else if (!added[i].empty()) {
      choices.selected[i] = added[i];
    }
  }
  if (manifest) {
    for (const auto& [key, framing] : manifest->framing) {
      const size_t slash = key.find('/');
      std::string mapped = key;
      if (slash != std::string::npos) {
        for (int i = 0; i < kFolderCount; ++i) {
          if (key.compare(0, slash, kFolders[i].key) == 0 &&
              std::strlen(kFolders[i].key) == slash) {
            auto it = renamed[i].find(key.substr(slash + 1));
            if (it != renamed[i].end()) {
              mapped = key.substr(0, slash + 1) + it->second;
            }
          }
        }
      }
      choices.framing[mapped] = framing;
    }
  }
  if (!WriteText(PacksDirectory() / (name + ".toml"), WriteConfig(choices, true))) {
    if (error) {
      *error = "The pack's choices could not be saved.";
    }
    return 0;
  }
  ++Current().generation;
  if (pack_name_out) {
    *pack_name_out = name;
  }
  if (!count && error) {
    *error = "The pack has choices but no files.";
  }
  return std::max(count, 1);
}

std::vector<std::string> ListUIPacks() {
  std::vector<std::string> names;
  std::error_code ec;
  for (fs::directory_iterator it(PacksDirectory(), ec), end; !ec && it != end;
       it.increment(ec)) {
    if (it->is_regular_file(ec) && Lower(it->path().extension().string()) == ".toml") {
      names.push_back(it->path().stem().string());
    }
  }
  std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
    return Lower(a) < Lower(b);
  });
  return names;
}

std::string DescribeUIPack(const std::string& pack_name) {
  auto config = ParseConfig(PacksDirectory() / (SafePackName(pack_name) + ".toml"));
  if (!config) {
    return "Can't be read";
  }
  int backgrounds = 0, sounds = 0, boot = 0;
  for (int i = 0; i < kFolderCount; ++i) {
    if (config->selected[i] && !config->selected[i]->empty()) {
      const UIAssetFolder folder = UIAssetFolder(i);
      ++(IsBackgroundFolder(folder) ? backgrounds : IsBootFolder(folder) ? boot : sounds);
    }
  }
  std::string text;
  if (backgrounds) {
    text += std::to_string(backgrounds) + (backgrounds == 1 ? " background" : " backgrounds");
  }
  if (sounds) {
    text += (text.empty() ? "" : ", ") + std::to_string(sounds) +
            (sounds == 1 ? " sound" : " sounds");
  }
  if (boot) {
    text += (text.empty() ? "" : ", ") + std::to_string(boot) +
            (boot == 1 ? " boot animation" : " boot animations");
  }
  return text.empty() ? std::string("Chooses nothing") : text;
}

bool ApplyUIPack(const std::string& pack_name, std::string* error) {
  State& state = Loaded();
  auto config = ParseConfig(PacksDirectory() / (SafePackName(pack_name) + ".toml"));
  if (!config) {
    if (error) {
      *error = "The pack's choices can't be read.";
    }
    return false;
  }
  for (int i = 0; i < kFolderCount; ++i) {
    if (config->selected[i]) {
      state.config.selected[i] = config->selected[i];
    }
  }
  if (config->mode) {
    state.config.mode = config->mode;
  }
  if (config->slideshow) {
    state.config.slideshow = config->slideshow;
  }
  if (config->sounds_shuffle) {
    state.config.sounds_shuffle = config->sounds_shuffle;
  }
  for (const auto& [key, framing] : config->framing) {
    state.config.framing[key] = framing;
  }
  Save();
  return true;
}

bool DeleteUIPack(const std::string& pack_name) {
  std::error_code ec;
  const bool removed = fs::remove(PacksDirectory() / (SafePackName(pack_name) + ".toml"), ec);
  ++Current().generation;
  return removed && !ec;
}

}  // namespace ios
}  // namespace ui
}  // namespace xe
