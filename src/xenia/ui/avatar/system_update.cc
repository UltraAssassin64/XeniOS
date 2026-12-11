/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/avatar/system_update.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "xenia/ui/avatar/avatar_data.h"

namespace xe {
namespace ui {
namespace avatar {

namespace {

uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint32_t Be24(const uint8_t* p) {
  return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
}
uint16_t Be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
uint32_t Le24(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16);
}

std::string Lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool WriteFile(const std::filesystem::path& path, const std::vector<uint8_t>& data) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
  return bool(f);
}

const char kPackageAssets[] = "FFFE07DF00000002";
const char kPackageDash[] = "FFFE07DF00000006";
const char kPackageFlash[] = "su20076000_00000000";
const char kDashXex[] = "dash.xex";

}  // namespace

// ---- STFS.

bool Stfs::Open(const std::vector<uint8_t>* data) {
  data_ = data;
  entries_.clear();
  const std::vector<uint8_t>& d = *data;
  if (d.size() < 0xA000) return false;
  if (std::memcmp(d.data(), "CON ", 4) && std::memcmp(d.data(), "LIVE", 4) &&
      std::memcmp(d.data(), "PIRS", 4)) {
    return false;
  }
  header_size_ = Be32(&d[0x340]);
  block_sep_ = d[0x37B];
  uint32_t ft_count = uint32_t(d[0x37C]) | (uint32_t(d[0x37D]) << 8);
  uint32_t ft_block = Le24(&d[0x37E]);
  total_blocks_ = Be32(&d[0x395]);
  sex_ = (~block_sep_) & 1;
  step0_ = sex_ == 0 ? 0xAB : 0xAC;
  first_hash_ = (header_size_ + 0xFFF) & 0xFFFFF000u;
  if (total_blocks_ > 0x70E4 || ft_count > 4096) return false;  // 3-level trees.
  std::vector<uint8_t> table;
  if (!ReadChain(ft_block, ft_count, false, &table, size_t(ft_count) * 0x1000)) {
    return false;
  }
  std::vector<Entry> all(table.size() / 0x40);
  std::vector<bool> used(all.size());
  for (size_t i = 0; i < all.size(); ++i) {
    const uint8_t* e = &table[i * 0x40];
    if (!e[0]) continue;
    used[i] = true;
    uint8_t flags = e[0x28];
    Entry& entry = all[i];
    entry.name.assign(reinterpret_cast<const char*>(e), flags & 0x3F);
    entry.directory = (flags & 0x80) != 0;
    entry.consecutive = (flags & 0x40) != 0;
    entry.blocks = Le24(e + 0x29);
    entry.start = Le24(e + 0x2F);
    entry.parent = int16_t(Be16(e + 0x32));
    entry.size = Be32(e + 0x34);
  }
  for (size_t i = 0; i < all.size(); ++i) {
    if (!used[i]) continue;
    std::string path = all[i].name;
    int j = all[i].parent;
    for (int depth = 0; j >= 0 && size_t(j) < all.size() && depth < 32; ++depth) {
      path = all[j].name + "/" + path;
      j = all[j].parent;
    }
    all[i].path = path;
    entries_.push_back(all[i]);
  }
  return true;
}

const Stfs::Entry* Stfs::Find(const std::string& name) const {
  std::string want = Lower(name);
  for (const Entry& e : entries_) {
    if (!e.directory && Lower(e.name) == want) return &e;
  }
  return nullptr;
}

uint64_t Stfs::BlockAddress(uint32_t b) const {
  uint64_t s = uint64_t(sex_);
  uint64_t r = (((uint64_t(b) + 0xAA) / 0xAA) << s) + b;
  uint64_t backing;
  if (b < 0xAA) {
    backing = r;
  } else if (b < 0x70E4) {
    backing = r + (((uint64_t(b) + 0x70E4) / 0x70E4) << s);
  } else {
    backing = (uint64_t(1) << s) + r + (((uint64_t(b) + 0x70E4) / 0x70E4) << s);
  }
  return (backing << 12) + first_hash_;
}

uint32_t Stfs::NextBlock(uint32_t b) const {
  const std::vector<uint8_t>& d = *data_;
  uint64_t n = 0;
  if (b >= 0xAA) {
    n = uint64_t(b / 0xAA) * step0_ + ((uint64_t(b / 0x70E4) + 1) << sex_);
    if (b / 0x70E4) n += uint64_t(1) << sex_;
  }
  uint64_t a = (n << 12) + first_hash_ + uint64_t(b % 0xAA) * 0x18;
  if (sex_ == 1) {
    if (total_blocks_ <= 0xAA) {
      a += uint64_t(block_sep_ & 2) << 0xB;
    } else {
      uint64_t l1 = (uint64_t(step0_) << 12) + first_hash_ +
                    (uint64_t(block_sep_ & 2) << 0xB);
      uint64_t o = l1 + uint64_t(b / 0xAA) * 0x18 + 0x14;
      if (o >= d.size()) return 0xFFFFFF;
      a += uint64_t(d[o] & 0x40) << 6;
    }
  }
  if (a + 0x18 > d.size()) return 0xFFFFFF;
  return Be24(&d[a + 0x15]);
}

bool Stfs::ReadChain(uint32_t start, uint32_t count, bool consecutive,
                     std::vector<uint8_t>* out, size_t limit) const {
  const std::vector<uint8_t>& d = *data_;
  out->clear();
  out->reserve(std::min<size_t>(limit, size_t(count) * 0x1000));
  uint32_t b = start;
  for (uint32_t i = 0; i < count && out->size() < limit; ++i) {
    if (b >= 0xFFFFFF) return false;
    uint64_t a = BlockAddress(b);
    if (a >= d.size()) return false;
    size_t n = size_t(std::min<uint64_t>(0x1000, d.size() - a));
    n = std::min(n, limit - out->size());
    out->insert(out->end(), d.begin() + a, d.begin() + a + n);
    b = consecutive ? b + 1 : NextBlock(b);
  }
  return out->size() >= std::min<size_t>(limit, size_t(count) * 0x1000);
}

bool Stfs::Read(const Entry& entry, std::vector<uint8_t>* out) const {
  if (!ReadChain(entry.start, entry.blocks, entry.consecutive, out, entry.size)) {
    return false;
  }
  return out->size() == entry.size;
}

// ---- XEX.

bool UnpackXex(const std::vector<uint8_t>& d, std::vector<uint8_t>* image,
               uint32_t* version, std::string* error) {
  auto fail = [error](const char* what) {
    if (error) *error = what;
    return false;
  };
  if (d.size() < 0x18 || std::memcmp(d.data(), "XEX2", 4)) return fail("not an XEX2 file");
  uint32_t pe_off = Be32(&d[8]), sec = Be32(&d[0x10]), n = Be32(&d[0x14]);
  if (n > 256 || 0x18 + size_t(n) * 8 > d.size() || sec + 0x114 > d.size() ||
      pe_off > d.size()) {
    return fail("XEX headers are not valid");
  }
  uint32_t image_size = Be32(&d[sec + 4]);
  uint32_t ffi = 0;
  if (version) *version = 0;
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t key = Be32(&d[0x18 + i * 8]), value = Be32(&d[0x18 + i * 8 + 4]);
    if (key == 0x3FF) ffi = value;
    if (key == 0x40006 && version && value + 8 <= d.size()) *version = Be32(&d[value + 4]);
  }
  if (!ffi || ffi + 8 > d.size() || image_size > (256u << 20)) {
    return fail("XEX has no file format info");
  }
  uint32_t ffi_size = Be32(&d[ffi]);
  uint16_t enc = Be16(&d[ffi + 4]), comp = Be16(&d[ffi + 6]);
  if (enc != 0) return fail("XEX is encrypted");
  if (ffi + size_t(ffi_size) > d.size()) return fail("XEX file format info past end");
  image->clear();
  if (comp == 0) {
    if (pe_off + size_t(image_size) > d.size()) return fail("XEX image past end");
    image->assign(d.begin() + pe_off, d.begin() + pe_off + image_size);
  } else if (comp == 1) {
    size_t p = pe_off;
    for (uint32_t k = 0; k < (ffi_size - 8) / 8; ++k) {
      uint32_t ds = Be32(&d[ffi + 8 + 8 * k]), zs = Be32(&d[ffi + 12 + 8 * k]);
      if (p + ds > d.size()) return fail("XEX block past end");
      image->insert(image->end(), d.begin() + p, d.begin() + p + ds);
      image->insert(image->end(), zs, 0);
      p += ds;
    }
  } else if (comp == 2) {
    uint32_t window = Be32(&d[ffi + 8]);
    uint32_t bsize = Be32(&d[ffi + 12]);
    size_t p = pe_off;
    std::vector<uint8_t> stream;
    while (bsize) {
      size_t next = p + bsize;
      if (p + 24 > d.size() || next > d.size()) return fail("XEX block past end");
      uint32_t next_size = Be32(&d[p]);
      p += 24;
      for (;;) {
        if (p + 2 > d.size()) return fail("XEX chunk past end");
        uint16_t cs = Be16(&d[p]);
        p += 2;
        if (!cs) break;
        if (p + cs > d.size()) return fail("XEX chunk past end");
        stream.insert(stream.end(), d.begin() + p, d.begin() + p + cs);
        p += cs;
      }
      p = next;
      bsize = next_size;
    }
    image->resize(image_size);
    if (!LzxDecompress(stream.data(), stream.size(), image->data(), image->size(),
                       window)) {
      return fail("XEX LZX data is not valid");
    }
  } else {
    return fail("XEX compression is not supported");
  }
  if (image->size() < 2 || (*image)[0] != 'M' || (*image)[1] != 'Z') {
    return fail("XEX image is not a PE file");
  }
  return true;
}

std::string FormatXexVersion(uint32_t v) {
  char s[32];
  std::snprintf(s, sizeof(s), "%u.%u.%u.%u", v >> 28, (v >> 24) & 15, (v >> 8) & 0xFFFF,
                v & 0xFF);
  return s;
}

// ---- Import.

const std::vector<std::string>& SystemUpdateFileNames() {
  static const std::vector<std::string> names = {kPackageAssets, kPackageDash,
                                                 kPackageFlash, kDashXex};
  return names;
}

bool ImportSystemUpdate(const SystemUpdateReader& read, const std::string& out_dir,
                        SystemUpdateInfo* info, std::string* error) {
  auto fail = [error](const std::string& what) {
    if (error) *error = what;
    return false;
  };
  SystemUpdateInfo result;

  // Avatar asset pack.
  std::vector<uint8_t> package;
  if (!read(kPackageAssets, &package)) {
    return fail("FFFE07DF00000002 is missing. Pick the $SystemUpdate folder from the "
                "Xbox 360 system update download, or the zip that holds it.");
  }
  std::vector<uint8_t> toc_bytes;
  {
    Stfs stfs;
    const Stfs::Entry* entry = nullptr;
    if (!stfs.Open(&package) || !(entry = stfs.Find("AvatarAssetPack.toc")) ||
        !stfs.Read(*entry, &toc_bytes)) {
      return fail("Couldn't read AvatarAssetPack.toc from FFFE07DF00000002.");
    }
  }
  package.clear();
  package.shrink_to_fit();
  {
    Toc toc;
    std::string toc_error;
    if (!toc.Load(toc_bytes, &toc_error)) return fail("AvatarAssetPack.toc: " + toc_error);
    result.toc_records = toc.records().size();
    for (const TocRecord& r : toc.records()) {
      if (!r.data_only && (r.mask & kMaskAnimation)) ++result.clips;
    }
  }

  // Skeleton: dash.xex, or the flash copy in su20076000_00000000.
  std::vector<uint8_t> flash;
  bool have_flash = read(kPackageFlash, &flash);
  Stfs flash_stfs;
  if (have_flash) have_flash = flash_stfs.Open(&flash);
  std::vector<uint8_t> xex;
  if (!read(kDashXex, &xex)) {
    const Stfs::Entry* entry =
        have_flash ? flash_stfs.Find("$flash_dash.xex") : nullptr;
    if (!entry || !flash_stfs.Read(*entry, &xex)) {
      return fail("dash.xex is missing from the update.");
    }
  }
  std::vector<uint8_t> skeleton;
  {
    std::vector<uint8_t> image;
    std::string xex_error;
    if (!UnpackXex(xex, &image, &result.dash_version, &xex_error)) {
      return fail("dash.xex: " + xex_error);
    }
    long at = FindSkeletonInImage(image);
    if (at < 0) return fail("Couldn't find the avatar skeleton in dash.xex.");
    skeleton.assign(image.begin() + at, image.begin() + at + kSkeletonBlobSize);
  }
  xex.clear();
  xex.shrink_to_fit();

  // Boot animation module (kept for later use).
  std::vector<uint8_t> bootanim;
  if (have_flash) {
    const Stfs::Entry* entry = flash_stfs.Find("$flash_bootanim.xex");
    if (entry && flash_stfs.Read(*entry, &bootanim)) result.has_bootanim = true;
  }
  flash.clear();
  flash.shrink_to_fit();

  // DashPack: sign-in animations and other complete STRB bundles.
  std::vector<std::pair<std::string, std::vector<uint8_t>>> dashpack;
  if (read(kPackageDash, &package)) {
    Stfs stfs;
    if (stfs.Open(&package)) {
      for (const Stfs::Entry& e : stfs.entries()) {
        if (e.directory || e.name.find('/') != std::string::npos ||
            e.name.find("..") != std::string::npos) {
          continue;
        }
        std::vector<uint8_t> data;
        if (stfs.Read(e, &data)) dashpack.emplace_back(e.name, std::move(data));
      }
    }
  }
  result.dashpack_files = dashpack.size();

  // Write.
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path dir(out_dir);
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "dashpack", ec);
  if (ec) return fail("Couldn't create " + out_dir);
  bool ok = WriteFile(dir / "AvatarAssetPack.toc", toc_bytes) &&
            WriteFile(dir / "skeleton.bin", skeleton);
  if (ok && result.has_bootanim) ok = WriteFile(dir / "bootanim.xex", bootanim);
  for (auto& f : dashpack) {
    if (!ok) break;
    ok = WriteFile(dir / "dashpack" / f.first, f.second);
  }
  std::ostringstream text;
  text << "dash_version=" << result.dash_version << "\n"
       << "toc_records=" << result.toc_records << "\n"
       << "clips=" << result.clips << "\n"
       << "dashpack_files=" << result.dashpack_files << "\n"
       << "has_bootanim=" << (result.has_bootanim ? 1 : 0) << "\n";
  std::string s = text.str();
  if (ok) ok = WriteFile(dir / "info.txt", std::vector<uint8_t>(s.begin(), s.end()));
  if (!ok) {
    fs::remove_all(dir, ec);
    return fail("Couldn't write the imported files to " + out_dir);
  }
  if (info) *info = result;
  return true;
}

bool ReadSystemUpdateInfo(const std::string& dir, SystemUpdateInfo* info) {
  std::ifstream f(std::filesystem::path(dir) / "info.txt");
  if (!f) return false;
  std::error_code ec;
  if (!std::filesystem::exists(std::filesystem::path(dir) / "AvatarAssetPack.toc", ec) ||
      !std::filesystem::exists(std::filesystem::path(dir) / "skeleton.bin", ec)) {
    return false;
  }
  SystemUpdateInfo r;
  std::string line;
  while (std::getline(f, line)) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = line.substr(0, eq);
    unsigned long long v = std::strtoull(line.c_str() + eq + 1, nullptr, 10);
    if (key == "dash_version") r.dash_version = uint32_t(v);
    if (key == "toc_records") r.toc_records = size_t(v);
    if (key == "clips") r.clips = size_t(v);
    if (key == "dashpack_files") r.dashpack_files = size_t(v);
    if (key == "has_bootanim") r.has_bootanim = v != 0;
  }
  if (info) *info = r;
  return true;
}

}  // namespace avatar
}  // namespace ui
}  // namespace xe
