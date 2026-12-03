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

#include "xenia/ui/ui_sounds_ios.h"

#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#include "third_party/tomlplusplus/include/toml++/toml.hpp"
#include "third_party/zlib-ng/zlib-ng.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"

DECLARE_bool(mute);
DECLARE_bool(ios_prompt_sounds);

namespace xe {
namespace ui {
namespace ios {

namespace {

namespace fs = std::filesystem;

constexpr const char* kSoundNames[] = {"open", "navigate", "input", "close", "keyboard"};
constexpr int kSoundCount = int(UISound::kCount);
constexpr const char* kManifestName = "sounds.toml";
// Players kept per file, so quick repeats (typing) overlap instead of cutting
// each other off.
constexpr int kPlayersPerFile = 3;
// Packs are read into memory; nothing a set of short sounds needs is bigger.
constexpr uintmax_t kMaxPackBytes = 128ull * 1024 * 1024;

std::string Lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool IsAudioFile(const fs::path& path) {
  static const char* kExtensions[] = {".wav", ".mp3", ".m4a", ".aac", ".caf",
                                      ".aif", ".aiff", ".flac", ".mp4"};
  const std::string extension = Lower(path.extension().string());
  for (const char* known : kExtensions) {
    if (extension == known) {
      return true;
    }
  }
  return false;
}

// The variant number of a file named for `name`: 0 for "keyboard.wav", N for
// "keyboard_N.wav", "keyboard-N", "keyboard N" or "keyboardN"; -1 if the file
// isn't one of `name`'s.
long VariantNumber(const fs::path& file, const std::string& name) {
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

// A path inside a pack, made safe to put under the sounds folder: no
// absolute paths, no "..", no hidden or macOS resource-fork entries.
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
// The sounds found in the folder, and their players.
// ---------------------------------------------------------------------------
struct SoundSlot {
  std::vector<fs::path> files;
  // kPlayersPerFile players per file, retained (MRC).
  std::vector<AVAudioPlayer*> players;
  size_t next_file = 0;
};

std::array<SoundSlot, kSoundCount>& Slots() {
  static std::array<SoundSlot, kSoundCount> slots;
  return slots;
}

bool& Loaded() {
  static bool loaded = false;
  return loaded;
}

void ReleasePlayers(SoundSlot& slot) {
  for (AVAudioPlayer* player : slot.players) {
    [player stop];
    [player release];
  }
  slot.players.clear();
}

// The files sounds.toml names for each sound, relative to the folder; an
// entry it leaves out falls back to the file names.
std::array<std::vector<fs::path>, kSoundCount> ReadManifest(const fs::path& directory,
                                                            bool* has_manifest) {
  std::array<std::vector<fs::path>, kSoundCount> result;
  *has_manifest = false;
  const fs::path manifest = directory / kManifestName;
  std::error_code ec;
  if (!fs::is_regular_file(manifest, ec)) {
    return result;
  }
  toml::table table;
  try {
    table = toml::parse_file(manifest.string());
  } catch (const std::exception& e) {
    XELOGW("UI sounds: {} could not be read: {}", manifest.string(), e.what());
    return result;
  }
  *has_manifest = true;
  const toml::table* sounds = table["sounds"].as_table();
  if (!sounds) {
    // The names at the top level work too.
    sounds = &table;
  }
  for (int i = 0; i < kSoundCount; ++i) {
    const toml::node* node = sounds->get(kSoundNames[i]);
    if (!node) {
      continue;
    }
    auto add = [&](const toml::node& entry) {
      if (const auto* text = entry.as_string()) {
        fs::path relative;
        if (SafeRelativePath(text->get(), &relative)) {
          result[i].push_back(directory / relative);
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
  }
  return result;
}

void LoadSlots() {
  auto& slots = Slots();
  for (SoundSlot& slot : slots) {
    ReleasePlayers(slot);
    slot.files.clear();
    slot.next_file = 0;
  }
  Loaded() = true;

  const fs::path directory = UISoundsDirectory();
  std::error_code ec;
  if (!fs::is_directory(directory, ec)) {
    return;
  }
  bool has_manifest = false;
  auto manifest = ReadManifest(directory, &has_manifest);

  // Files named for each sound, in the folder itself.
  std::array<std::vector<std::pair<long, fs::path>>, kSoundCount> named;
  for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
    const fs::path& file = it->path();
    if (!it->is_regular_file(ec) || !IsAudioFile(file)) {
      continue;
    }
    for (int i = 0; i < kSoundCount; ++i) {
      const long number = VariantNumber(file, kSoundNames[i]);
      if (number >= 0) {
        named[i].emplace_back(number, file);
        break;
      }
    }
  }

  for (int i = 0; i < kSoundCount; ++i) {
    SoundSlot& slot = slots[i];
    if (!manifest[i].empty()) {
      slot.files = manifest[i];
    } else {
      std::sort(named[i].begin(), named[i].end());
      for (const auto& entry : named[i]) {
        slot.files.push_back(entry.second);
      }
    }
    // Drop what is missing or can't be played.
    std::vector<fs::path> playable;
    for (const fs::path& file : slot.files) {
      @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:file.c_str()]];
        bool file_ok = false;
        for (int copy = 0; copy < kPlayersPerFile; ++copy) {
          NSError* error = nil;
          AVAudioPlayer* player = [[AVAudioPlayer alloc] initWithContentsOfURL:url error:&error];
          if (!player) {
            if (copy == 0) {
              XELOGW("UI sounds: {} can't be played: {}", file.string(),
                     error ? std::string([error.localizedDescription UTF8String]) : "");
            }
            break;
          }
          [player prepareToPlay];
          slot.players.push_back(player);
          file_ok = true;
        }
        if (file_ok) {
          playable.push_back(file);
          // Keep the players in step with the files: kPlayersPerFile each.
          while (slot.players.size() < playable.size() * kPlayersPerFile) {
            slot.players.push_back([slot.players.back() retain]);
          }
        }
      }
    }
    slot.files = std::move(playable);
  }
}

// ---------------------------------------------------------------------------
// Zip packs: stored and deflated entries, no encryption or Zip64.
// ---------------------------------------------------------------------------
uint16_t Read16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t Read32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

struct ZipEntry {
  std::string name;
  uint16_t method = 0;
  uint16_t flags = 0;
  uint32_t compressed_size = 0;
  uint32_t size = 0;
  uint32_t local_offset = 0;
};

bool ReadZipEntries(const std::vector<uint8_t>& zip, std::vector<ZipEntry>* entries) {
  const size_t size = zip.size();
  if (size < 22) {
    return false;
  }
  // The end of central directory record, near the end (after a comment of
  // up to 64 KB).
  size_t eocd = std::string::npos;
  const size_t lowest = size > 22 + 0xFFFF ? size - 22 - 0xFFFF : 0;
  for (size_t i = size - 22 + 1; i-- > lowest;) {
    if (Read32(&zip[i]) == 0x06054B50) {
      eocd = i;
      break;
    }
  }
  if (eocd == std::string::npos) {
    return false;
  }
  const uint16_t count = Read16(&zip[eocd + 10]);
  size_t offset = Read32(&zip[eocd + 16]);
  for (uint16_t n = 0; n < count; ++n) {
    if (offset + 46 > size || Read32(&zip[offset]) != 0x02014B50) {
      return false;
    }
    ZipEntry entry;
    entry.flags = Read16(&zip[offset + 8]);
    entry.method = Read16(&zip[offset + 10]);
    entry.compressed_size = Read32(&zip[offset + 20]);
    entry.size = Read32(&zip[offset + 24]);
    const uint16_t name_length = Read16(&zip[offset + 28]);
    const uint16_t extra_length = Read16(&zip[offset + 30]);
    const uint16_t comment_length = Read16(&zip[offset + 32]);
    entry.local_offset = Read32(&zip[offset + 42]);
    if (offset + 46 + name_length > size) {
      return false;
    }
    entry.name.assign(reinterpret_cast<const char*>(&zip[offset + 46]), name_length);
    entries->push_back(std::move(entry));
    offset += 46 + size_t(name_length) + extra_length + comment_length;
  }
  return true;
}

bool ExtractZipEntry(const std::vector<uint8_t>& zip, const ZipEntry& entry,
                     std::vector<uint8_t>* out) {
  if ((entry.flags & 1) != 0 || entry.size > kMaxPackBytes) {
    return false;  // Encrypted, or too big.
  }
  const size_t header = entry.local_offset;
  if (header + 30 > zip.size() || Read32(&zip[header]) != 0x04034B50) {
    return false;
  }
  const size_t data = header + 30 + Read16(&zip[header + 26]) + Read16(&zip[header + 28]);
  if (data + entry.compressed_size > zip.size()) {
    return false;
  }
  out->resize(entry.size);
  if (entry.method == 0) {
    if (entry.compressed_size != entry.size) {
      return false;
    }
    std::memcpy(out->data(), &zip[data], entry.size);
    return true;
  }
  if (entry.method != 8) {
    return false;
  }
  zng_stream stream;
  std::memset(&stream, 0, sizeof(stream));
  if (zng_inflateInit2(&stream, -MAX_WBITS) != Z_OK) {  // Raw deflate.
    return false;
  }
  stream.next_in = const_cast<uint8_t*>(&zip[data]);
  stream.avail_in = entry.compressed_size;
  stream.next_out = out->data();
  stream.avail_out = entry.size;
  const int result = zng_inflate(&stream, Z_FINISH);
  const bool ok = result == Z_STREAM_END && stream.total_out == entry.size;
  zng_inflateEnd(&stream);
  return ok;
}

// The pack's files worth keeping: audio files and sounds.toml.
bool WantedInPack(const fs::path& relative) {
  return IsAudioFile(relative) || Lower(relative.filename().string()) == kManifestName;
}

// When everything in a pack sits in one folder (zipping a folder does that),
// that folder is the pack's root.
fs::path CommonRoot(const std::vector<fs::path>& files) {
  if (files.empty()) {
    return {};
  }
  fs::path root;
  for (const fs::path& file : files) {
    auto it = file.begin();
    if (std::next(it) == file.end()) {
      return {};  // A file at the top.
    }
    if (root.empty()) {
      root = *it;
    } else if (*it != root) {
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

int CountSoundsFound() {
  int found = 0;
  for (const SoundSlot& slot : Slots()) {
    found += slot.files.empty() ? 0 : 1;
  }
  return found;
}

}  // namespace

bool ReadZipFiles(const std::vector<uint8_t>& zip,
                  const std::function<bool(const std::string&)>& want,
                  std::vector<std::pair<std::string, std::vector<uint8_t>>>* out) {
  std::vector<ZipEntry> entries;
  if (!ReadZipEntries(zip, &entries)) {
    return false;
  }
  for (const ZipEntry& entry : entries) {
    if (entry.name.empty() || entry.name.back() == '/' || !want(entry.name)) {
      continue;
    }
    std::vector<uint8_t> data;
    if (ExtractZipEntry(zip, entry, &data)) {
      out->emplace_back(entry.name, std::move(data));
    }
  }
  return true;
}

const char* UISoundName(UISound sound) {
  const int index = int(sound);
  return index >= 0 && index < kSoundCount ? kSoundNames[index] : "";
}

fs::path UISoundsDirectory() {
  @autoreleasepool {
    NSArray* paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    fs::path documents = paths.count > 0
                             ? fs::path([paths[0] UTF8String])
                             : fs::path([NSHomeDirectory() UTF8String]) / "Documents";
    const fs::path folder = documents / "ui" / "sounds";
    // Sounds from before the ui folder (Documents/ui_sounds) move into it,
    // once.
    static bool migrated = false;
    if (!migrated) {
      migrated = true;
      const fs::path legacy = documents / "ui_sounds";
      std::error_code ec;
      if (fs::is_directory(legacy, ec) && !fs::exists(folder, ec)) {
        fs::create_directories(folder.parent_path(), ec);
        fs::rename(legacy, folder, ec);
      }
    }
    return folder;
  }
}

void ReloadUISounds() { LoadSlots(); }

void PlayUISound(UISound sound) {
  const int index = int(sound);
  if (index < 0 || index >= kSoundCount || !cvars::ios_prompt_sounds || cvars::mute) {
    return;
  }
  if (!Loaded()) {
    LoadSlots();
  }
  SoundSlot& slot = Slots()[index];
  if (slot.files.empty()) {
    return;
  }
  const size_t file = slot.next_file % slot.files.size();
  slot.next_file = (file + 1) % slot.files.size();
  // The first of the file's players that is free, else the first one again.
  AVAudioPlayer* chosen = nil;
  for (int copy = 0; copy < kPlayersPerFile; ++copy) {
    AVAudioPlayer* player = slot.players[file * kPlayersPerFile + copy];
    if (!player.playing) {
      chosen = player;
      break;
    }
  }
  if (!chosen) {
    chosen = slot.players[file * kPlayersPerFile];
    [chosen stop];
  }
  chosen.currentTime = 0;
  [chosen play];
}

bool InstallUISound(UISound sound, const fs::path& source, std::string* error) {
  const std::string name = UISoundName(sound);
  const fs::path directory = UISoundsDirectory();
  std::error_code ec;
  fs::create_directories(directory, ec);
  std::string extension = Lower(source.extension().string());
  if (extension.empty()) {
    extension = ".m4a";
  }
  const fs::path destination = directory / (name + extension);
  // Copy first, then remove the old files, so a failed copy changes nothing.
  const fs::path temporary = directory / (".incoming" + extension);
  fs::copy_file(source, temporary, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    if (error) {
      *error = ec.message();
    }
    fs::remove(temporary, ec);
    return false;
  }
  std::vector<fs::path> old_files;
  for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec) && VariantNumber(it->path(), name) >= 0 &&
        IsAudioFile(it->path())) {
      old_files.push_back(it->path());
    }
  }
  for (const fs::path& old_file : old_files) {
    fs::remove(old_file, ec);
  }
  fs::rename(temporary, destination, ec);
  if (ec) {
    if (error) {
      *error = ec.message();
    }
    return false;
  }
  // A sounds.toml entry would win over the file: point it at the new one.
  const fs::path manifest = directory / kManifestName;
  if (fs::is_regular_file(manifest, ec)) {
    try {
      toml::table table = toml::parse_file(manifest.string());
      toml::table* sounds = table["sounds"].as_table();
      if (!sounds) {
        sounds = &table;
      }
      if (sounds->contains(name)) {
        sounds->insert_or_assign(name, destination.filename().string());
        std::ofstream stream(manifest, std::ios::trunc);
        stream << table << "\n";
      }
    } catch (const std::exception& e) {
      XELOGW("UI sounds: {} could not be updated: {}", manifest.string(), e.what());
    }
  }
  LoadSlots();
  return true;
}

int ImportUISoundPack(const fs::path& pack, std::string* error) {
  std::error_code ec;
  // The pack's wanted files: path in the pack, and contents.
  std::vector<std::pair<fs::path, std::vector<uint8_t>>> files;

  if (fs::is_directory(pack, ec)) {
    for (fs::recursive_directory_iterator it(pack, ec), end; !ec && it != end;
         it.increment(ec)) {
      if (!it->is_regular_file(ec)) {
        continue;
      }
      fs::path relative;
      if (!SafeRelativePath(fs::relative(it->path(), pack, ec).generic_string(), &relative) ||
          !WantedInPack(relative) || it->file_size(ec) > kMaxPackBytes) {
        continue;
      }
      std::ifstream stream(it->path(), std::ios::binary);
      std::vector<uint8_t> data((std::istreambuf_iterator<char>(stream)),
                                std::istreambuf_iterator<char>());
      files.emplace_back(relative, std::move(data));
    }
  } else {
    if (fs::file_size(pack, ec) > kMaxPackBytes || ec) {
      if (error) {
        *error = "The pack is too big or can't be read.";
      }
      return 0;
    }
    std::ifstream stream(pack, std::ios::binary);
    std::vector<uint8_t> zip((std::istreambuf_iterator<char>(stream)),
                             std::istreambuf_iterator<char>());
    std::vector<ZipEntry> entries;
    if (!ReadZipEntries(zip, &entries)) {
      if (error) {
        *error = "This isn't a zip file XeniOS can read.";
      }
      return 0;
    }
    for (const ZipEntry& entry : entries) {
      fs::path relative;
      if (!SafeRelativePath(entry.name, &relative) || !WantedInPack(relative)) {
        continue;
      }
      std::vector<uint8_t> data;
      if (!ExtractZipEntry(zip, entry, &data)) {
        XELOGW("UI sounds: skipped {} in the pack (unsupported or damaged)", entry.name);
        continue;
      }
      files.emplace_back(relative, std::move(data));
    }
  }
  if (files.empty()) {
    if (error) {
      *error = "The pack has no sound files.";
    }
    return 0;
  }

  std::vector<fs::path> paths;
  for (const auto& file : files) {
    paths.push_back(file.first);
  }
  const fs::path root = CommonRoot(paths);

  const fs::path directory = UISoundsDirectory();
  fs::remove_all(directory, ec);
  fs::create_directories(directory, ec);
  for (const auto& file : files) {
    const fs::path destination = directory / StripRoot(file.first, root);
    fs::create_directories(destination.parent_path(), ec);
    std::ofstream stream(destination, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(file.second.data()),
                 std::streamsize(file.second.size()));
  }
  LoadSlots();
  const int found = CountSoundsFound();
  if (!found && error) {
    *error =
        "No file in the pack is named open, navigate, input, close or keyboard, and it has no "
        "sounds.toml naming them.";
  }
  return found;
}

void RemoveAllUISounds() {
  std::error_code ec;
  fs::remove_all(UISoundsDirectory(), ec);
  LoadSlots();
}

std::string DescribeUISound(UISound sound) {
  if (!Loaded()) {
    LoadSlots();
  }
  const int index = int(sound);
  if (index < 0 || index >= kSoundCount) {
    return "";
  }
  const SoundSlot& slot = Slots()[index];
  if (slot.files.empty()) {
    return "None (silent)";
  }
  std::string text = slot.files.front().filename().string();
  if (slot.files.size() > 1) {
    text += " and " + std::to_string(slot.files.size() - 1) + " more, in turn";
  }
  return text;
}

}  // namespace ios
}  // namespace ui
}  // namespace xe
