/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_AVATAR_SYSTEM_UPDATE_H_
#define XENIA_UI_AVATAR_SYSTEM_UPDATE_H_

// Import of the user's own Xbox 360 system update: the $SystemUpdate folder
// from Xbox Support's "Copy to a USB flash drive" download. Only the files the
// avatar features read are kept, in the app's own storage. Plain C++17.

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace xe {
namespace ui {
namespace avatar {

// Read-only STFS (CON/LIVE/PIRS) package reader.
class Stfs {
 public:
  struct Entry {
    std::string name;
    std::string path;  // Folders joined with '/'.
    bool directory = false;
    bool consecutive = false;
    uint32_t blocks = 0, start = 0, size = 0;
    int parent = -1;
  };
  bool Open(const std::vector<uint8_t>* data);
  const std::vector<Entry>& entries() const { return entries_; }
  const Entry* Find(const std::string& name) const;  // Case-insensitive.
  bool Read(const Entry& entry, std::vector<uint8_t>* out) const;

 private:
  uint64_t BlockAddress(uint32_t block) const;
  uint32_t NextBlock(uint32_t block) const;
  bool ReadChain(uint32_t start, uint32_t count, bool consecutive,
                 std::vector<uint8_t>* out, size_t limit) const;

  const std::vector<uint8_t>* data_ = nullptr;
  uint32_t header_size_ = 0, total_blocks_ = 0, first_hash_ = 0;
  uint8_t block_sep_ = 0;
  int sex_ = 0;
  uint32_t step0_ = 0;
  std::vector<Entry> entries_;
};

// The PE image of an unencrypted XEX2 (no, basic or LZX compression).
// |version| gets the execution-info version (e.g. 0x20044470 = 2.0.17559.0).
bool UnpackXex(const std::vector<uint8_t>& xex, std::vector<uint8_t>* image,
               uint32_t* version, std::string* error);

// "2.0.17559.0" from an execution-info version word.
std::string FormatXexVersion(uint32_t version);

// The files of a $SystemUpdate folder, by file name. |read| loads one file
// (name as it appears in the folder, e.g. "FFFE07DF00000002"); false if it is
// not there.
using SystemUpdateReader =
    std::function<bool(const std::string& name, std::vector<uint8_t>* out)>;

// The names import reads, so a zip import can extract just these.
const std::vector<std::string>& SystemUpdateFileNames();

struct SystemUpdateInfo {
  uint32_t dash_version = 0;
  size_t toc_records = 0;
  size_t clips = 0;
  size_t dashpack_files = 0;
  bool has_bootanim = false;
};

// Reads the update through |read| and writes the avatar files into
// |out_dir| (created if needed; files there are replaced):
//   AvatarAssetPack.toc, skeleton.bin, dashpack/<name>, bootanim.xex,
//   info.txt.
bool ImportSystemUpdate(const SystemUpdateReader& read, const std::string& out_dir,
                        SystemUpdateInfo* info, std::string* error);

// Reads info.txt of an imported update.
bool ReadSystemUpdateInfo(const std::string& dir, SystemUpdateInfo* info);

}  // namespace avatar
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_AVATAR_SYSTEM_UPDATE_H_
