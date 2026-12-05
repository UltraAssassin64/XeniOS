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

#include "third_party/zlib-ng/zlib-ng.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/ui/ui_assets_ios.h"

DECLARE_bool(mute);
DECLARE_bool(ios_prompt_sounds);

namespace xe {
namespace ui {
namespace ios {

namespace {

namespace fs = std::filesystem;

constexpr int kSoundCount = int(UISound::kCount);
// The prompt sounds, then the achievement sound.
constexpr int kSlotCount = kSoundCount + 1;
constexpr int kAchievementSlot = kSoundCount;
constexpr const char* kSoundNames[] = {"open", "navigate", "input", "close", "keyboard"};
constexpr UIAssetFolder kSlotFolders[kSlotCount] = {
    UIAssetFolder::kOpenSound,  UIAssetFolder::kNavigateSound,  UIAssetFolder::kInputSound,
    UIAssetFolder::kCloseSound, UIAssetFolder::kKeyboardSound, UIAssetFolder::kAchievementSounds,
};
// Players kept per file, so quick repeats (typing) overlap instead of cutting
// each other off.
constexpr int kPlayersPerFile = 3;
// Zip entries are read into memory; nothing bigger is extracted.
constexpr uint32_t kMaxPackBytes = 512u * 1024 * 1024;

// ---------------------------------------------------------------------------
// The chosen sounds (ui/sounds/<name>_sound, as ui.toml chooses), and their
// players.
// ---------------------------------------------------------------------------
struct SoundSlot {
  std::vector<fs::path> files;
  // kPlayersPerFile players per file, retained (MRC).
  std::vector<AVAudioPlayer*> players;
  size_t next_file = 0;
  size_t last_file = SIZE_MAX;
};

std::array<SoundSlot, kSlotCount>& Slots() {
  static std::array<SoundSlot, kSlotCount> slots;
  return slots;
}

// The ui.toml generation the players were made for; 0: not yet.
uint64_t& LoadedGeneration() {
  static uint64_t generation = 0;
  return generation;
}

void ReleasePlayers(SoundSlot& slot) {
  for (AVAudioPlayer* player : slot.players) {
    [player stop];
    [player release];
  }
  slot.players.clear();
}

void LoadSlots() {
  auto& slots = Slots();
  LoadedGeneration() = UIAssetsGeneration();
  for (int i = 0; i < kSlotCount; ++i) {
    SoundSlot& slot = slots[i];
    ReleasePlayers(slot);
    slot.files.clear();
    slot.next_file = 0;
    slot.last_file = SIZE_MAX;
    std::vector<fs::path> playable;
    for (const UIAsset& asset : SelectedUIAssets(kSlotFolders[i])) {
      @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:asset.path.c_str()]];
        bool file_ok = false;
        for (int copy = 0; copy < kPlayersPerFile; ++copy) {
          NSError* error = nil;
          AVAudioPlayer* player = [[AVAudioPlayer alloc] initWithContentsOfURL:url error:&error];
          if (!player) {
            if (copy == 0) {
              XELOGW("UI sounds: {} can't be played: {}", asset.path.string(),
                     error ? std::string([error.localizedDescription UTF8String]) : "");
            }
            break;
          }
          [player prepareToPlay];
          slot.players.push_back(player);
          file_ok = true;
        }
        if (file_ok) {
          playable.push_back(asset.path);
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

void EnsureLoaded() {
  if (LoadedGeneration() != UIAssetsGeneration()) {
    LoadSlots();
  }
}

// The next of the slot's files: in order, or at random (never the same one
// twice in a row).
size_t NextFile(SoundSlot& slot) {
  const size_t count = slot.files.size();
  size_t file;
  if (count > 1 && UISoundsShuffle()) {
    file = size_t(arc4random_uniform(uint32_t(count)));
    if (file == slot.last_file) {
      file = (file + 1 + size_t(arc4random_uniform(uint32_t(count - 1)))) % count;
    }
  } else {
    file = slot.next_file % count;
    slot.next_file = (file + 1) % count;
  }
  slot.last_file = file;
  return file;
}

bool PlaySlot(int index) {
  EnsureLoaded();
  SoundSlot& slot = Slots()[index];
  if (slot.files.empty()) {
    return false;
  }
  const size_t file = NextFile(slot);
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
  return [chosen play];
}

// ---------------------------------------------------------------------------
// Zip reading: stored and deflated entries, no encryption or Zip64.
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
    } else {
      XELOGW("UI: skipped {} in the zip (unsupported or damaged)", entry.name);
    }
  }
  return true;
}

const char* UISoundName(UISound sound) {
  const int index = int(sound);
  return index >= 0 && index < kSoundCount ? kSoundNames[index] : "";
}

UIAssetFolder UISoundFolder(UISound sound) {
  const int index = int(sound);
  return index >= 0 && index < kSoundCount ? kSlotFolders[index] : UIAssetFolder::kOpenSound;
}

void ReloadUISounds() {
  ReloadUIAssets();
  LoadSlots();
}

void PlayUISound(UISound sound) {
  const int index = int(sound);
  if (index < 0 || index >= kSoundCount || !cvars::ios_prompt_sounds || cvars::mute) {
    return;
  }
  PlaySlot(index);
}

bool PlayAchievementSound() {
  if (cvars::mute) {
    return false;
  }
  return PlaySlot(kAchievementSlot);
}

}  // namespace ios
}  // namespace ui
}  // namespace xe
