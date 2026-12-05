/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/xbox360_transfer.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstring>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/string.h"
#include "xenia/kernel/title_id_utils.h"
#include "xenia/kernel/util/crypto_utils.h"
#include "xenia/kernel/xam/content_manager.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/xam.h"

namespace xe {
namespace kernel {
namespace xam {
namespace xbox360 {

namespace fs = std::filesystem;

namespace {

uint32_t LoadBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

bool StartsWith(const std::string& s, const char* prefix) {
  return s.rfind(prefix, 0) == 0;
}

std::vector<uint8_t> ReadFile(const fs::path& path) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) {
    return {};
  }
  return xe::filesystem::ReadAllBytes(path);
}

bool WriteFile(const fs::path& path, const std::vector<uint8_t>& data) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  return xe::filesystem::WriteAllBytes(path, data);
}

int64_t ModifiedTime(const fs::path& path) {
  std::error_code ec;
  const auto time = fs::last_write_time(path, ec);
  if (ec) {
    return 0;
  }
  const auto system = std::chrono::time_point_cast<std::chrono::seconds>(
      time - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
  return system.time_since_epoch().count();
}

// Every file and folder under |root|, relative with '/', skipping what
// |skip| says (by name) and files a Mac or Files leaves behind.
template <typename Skip>
std::vector<stfs::PackageFile> CollectFiles(const fs::path& root, Skip skip) {
  std::vector<stfs::PackageFile> files;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(
           root, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    const std::string name = xe::path_to_utf8(it->path().filename());
    if (name == ".DS_Store" || StartsWith(name, "._") || skip(name, it.depth())) {
      if (it->is_directory(ec)) {
        it.disable_recursion_pending();
      }
      continue;
    }
    stfs::PackageFile file;
    file.path = xe::path_to_utf8(fs::relative(it->path(), root, ec));
    std::replace(file.path.begin(), file.path.end(), '\\', '/');
    file.directory = it->is_directory(ec);
    if (!file.directory) {
      file.data = xe::filesystem::ReadAllBytes(it->path());
    }
    file.modified = ModifiedTime(it->path());
    files.push_back(std::move(file));
  }
  return files;
}

std::u16string ReadUtf16BE(const uint8_t* p, size_t capacity_bytes) {
  std::u16string out;
  for (size_t i = 0; i + 1 < capacity_bytes; i += 2) {
    const char16_t c = char16_t((p[i] << 8) | p[i + 1]);
    if (!c) {
      break;
    }
    out.push_back(c);
  }
  return out;
}

bool ParseHex(const std::string& text, std::vector<uint8_t>* out) {
  std::string digits;
  for (char c : text) {
    if (std::isxdigit(static_cast<unsigned char>(c))) {
      digits.push_back(c);
    } else if (c != ' ' && c != '-' && c != ':') {
      return false;
    }
  }
  if (digits.size() % 2) {
    return false;
  }
  out->clear();
  for (size_t i = 0; i < digits.size(); i += 2) {
    out->push_back(uint8_t(std::stoul(digits.substr(i, 2), nullptr, 16)));
  }
  return true;
}

bool ReadContentHeader(const fs::path& path, XCONTENT_AGGREGATE_DATA* data) {
  const std::vector<uint8_t> bytes = ReadFile(path);
  if (bytes.size() < sizeof(XCONTENT_AGGREGATE_DATA)) {
    return false;
  }
  std::memcpy(data, bytes.data(), sizeof(XCONTENT_AGGREGATE_DATA));
  return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Console key
// ---------------------------------------------------------------------------

ConsoleKeyResult ReadConsoleKey(const std::vector<uint8_t>& keyvault,
                                const std::string& cpu_key_hex, stfs::ConsoleKey* key,
                                std::vector<uint8_t>* decrypted) {
  if (stfs::FindConsoleKey(keyvault.data(), keyvault.size(), key)) {
    *decrypted = keyvault;
    return ConsoleKeyResult::kOk;
  }
  if (keyvault.size() < 0x4000) {
    return ConsoleKeyResult::kFailed;
  }
  std::vector<uint8_t> cpu_key;
  if (cpu_key_hex.empty()) {
    return ConsoleKeyResult::kNeedsCpuKey;
  }
  if (!ParseHex(cpu_key_hex, &cpu_key) || cpu_key.size() != 0x10) {
    return ConsoleKeyResult::kNeedsCpuKey;
  }
  // As kept in flash: an HMAC of the CPU key over the first 0x10 bytes keys
  // RC4 for the rest. Dumps may carry 0x10 bytes in front of that.
  for (size_t start : {size_t(0), size_t(0x10)}) {
    if (keyvault.size() < start + 0x4000) {
      continue;
    }
    std::vector<uint8_t> plain(keyvault.begin() + start, keyvault.begin() + start + 0x4000);
    uint8_t rc4_key[0x14];
    util::HmacSha(cpu_key.data(), 0x10, plain.data(), 0x10, nullptr, 0, nullptr, 0, rc4_key,
                  0x14);
    util::RC4(rc4_key, 0x10, plain.data() + 0x10, 0x4000 - 0x10, plain.data() + 0x10,
              0x4000 - 0x10);
    if (stfs::FindConsoleKey(plain.data(), plain.size(), key)) {
      *decrypted = std::move(plain);
      return ConsoleKeyResult::kOk;
    }
  }
  return ConsoleKeyResult::kFailed;
}

bool LoadConsoleKey(const fs::path& path, stfs::ConsoleKey* key) {
  const std::vector<uint8_t> keyvault = ReadFile(path);
  return !keyvault.empty() && stfs::FindConsoleKey(keyvault.data(), keyvault.size(), key);
}

std::string DescribeConsoleKey(const stfs::ConsoleKey& key) {
  const uint8_t* id = key.console_id();
  return fmt::format("{} console {:02X}{:02X}{:02X}{:02X}{:02X}",
                     key.is_devkit() ? "Development" : "Retail", id[0], id[1], id[2], id[3],
                     id[4]);
}

// ---------------------------------------------------------------------------
// Package headers
// ---------------------------------------------------------------------------

std::vector<uint8_t> ReadPackageHeader(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  std::vector<uint8_t> header(stfs::kHeaderSize);
  if (!file.read(reinterpret_cast<char*>(header.data()), std::streamsize(header.size()))) {
    return {};
  }
  if (std::memcmp(header.data(), "CON ", 4) && std::memcmp(header.data(), "LIVE", 4) &&
      std::memcmp(header.data(), "PIRS", 4)) {
    return {};
  }
  return header;
}

uint32_t PackageContentType(const std::vector<uint8_t>& header) {
  return header.size() >= stfs::kHeaderSize ? LoadBE32(&header[stfs::kOffsetContentType]) : 0;
}

uint32_t PackageTitleId(const std::vector<uint8_t>& header) {
  return header.size() >= stfs::kHeaderSize ? LoadBE32(&header[stfs::kOffsetTitleId]) : 0;
}

uint64_t PackageProfileId(const std::vector<uint8_t>& header) {
  if (header.size() < stfs::kHeaderSize) {
    return 0;
  }
  return (uint64_t(LoadBE32(&header[stfs::kOffsetProfileId])) << 32) |
         LoadBE32(&header[stfs::kOffsetProfileId + 4]);
}

std::u16string PackageDisplayName(const std::vector<uint8_t>& header) {
  if (header.size() < stfs::kHeaderSize) {
    return {};
  }
  return ReadUtf16BE(&header[stfs::kOffsetDisplayName], 0x100);
}

std::u16string PackageTitleName(const std::vector<uint8_t>& header) {
  if (header.size() < stfs::kHeaderSize) {
    return {};
  }
  return ReadUtf16BE(&header[stfs::kOffsetTitleName], 0x80);
}

std::vector<uint8_t> PackageThumbnail(const std::vector<uint8_t>& header) {
  if (header.size() < stfs::kHeaderSize) {
    return {};
  }
  const uint32_t size = LoadBE32(&header[stfs::kOffsetThumbnailSize]);
  if (!size || size > 0x4000) {
    return {};
  }
  return std::vector<uint8_t>(header.begin() + stfs::kOffsetThumbnail,
                              header.begin() + stfs::kOffsetThumbnail + size);
}

// ---------------------------------------------------------------------------
// Profiles
// ---------------------------------------------------------------------------

void KeepOriginalProfileFiles(const fs::path& profile_dir,
                              const std::vector<uint8_t>& package_header) {
  std::error_code ec;
  if (!package_header.empty()) {
    WriteFile(profile_dir / kOriginalHeaderFile, package_header);
  }
  for (const auto& [from, to] : {std::pair{"tile_64.png", kOriginalTile64File},
                                 std::pair{"tile_32.png", kOriginalTile32File},
                                 std::pair{"Account", kOriginalAccountFile}}) {
    if (fs::is_regular_file(profile_dir / from, ec)) {
      fs::copy_file(profile_dir / from, profile_dir / to, fs::copy_options::overwrite_existing,
                    ec);
    } else {
      fs::remove(profile_dir / to, ec);
    }
  }
  // The picture is the console's again.
  fs::remove(profile_dir / kCustomPictureFile, ec);
  fs::remove(profile_dir / kAnimatedPictureFile, ec);
}

void BeforeGamerPictureChange(const fs::path& profile_dir) {
  std::error_code ec;
  if (!IsGamerPictureCustom(profile_dir) && !HasOriginalGamerPicture(profile_dir)) {
    // The picture there now came from the console (or another emulator).
    if (fs::is_regular_file(profile_dir / "tile_64.png", ec)) {
      fs::copy_file(profile_dir / "tile_64.png", profile_dir / kOriginalTile64File,
                    fs::copy_options::overwrite_existing, ec);
      if (fs::is_regular_file(profile_dir / "tile_32.png", ec)) {
        fs::copy_file(profile_dir / "tile_32.png", profile_dir / kOriginalTile32File,
                      fs::copy_options::overwrite_existing, ec);
      }
    }
  }
  WriteFile(profile_dir / kCustomPictureFile, {'1'});
}

bool HasOriginalGamerPicture(const fs::path& profile_dir) {
  std::error_code ec;
  return fs::is_regular_file(profile_dir / kOriginalTile64File, ec);
}

bool IsGamerPictureCustom(const fs::path& profile_dir) {
  std::error_code ec;
  return fs::exists(profile_dir / kCustomPictureFile, ec);
}

bool ReadOriginalGamerPicture(const fs::path& profile_dir, std::vector<uint8_t>* picture,
                              std::vector<uint8_t>* picture_small) {
  *picture = ReadFile(profile_dir / kOriginalTile64File);
  *picture_small = ReadFile(profile_dir / kOriginalTile32File);
  if (picture_small->empty()) {
    *picture_small = *picture;
  }
  return !picture->empty();
}

void AfterGamerPictureRestored(const fs::path& profile_dir) {
  std::error_code ec;
  fs::remove(profile_dir / kCustomPictureFile, ec);
  fs::remove(profile_dir / kAnimatedPictureFile, ec);
}

namespace {

// The Account for the console: the original one with the gamertag as it is
// now, or, for a profile made here, without the offline Live.
std::vector<uint8_t> AccountForConsole(const fs::path& profile_dir) {
  std::vector<uint8_t> current = ReadFile(profile_dir / "Account");
  constexpr size_t kAccountFileSize = sizeof(X_XAMACCOUNTINFO) + 0x18;
  if (current.size() < kAccountFileSize) {
    return current;
  }
  X_XAMACCOUNTINFO account;
  if (!ProfileManager::DecryptAccountFile(current.data(), &account) &&
      !ProfileManager::DecryptAccountFile(current.data(), &account, true)) {
    return current;
  }
  const std::vector<uint8_t> original = ReadFile(profile_dir / kOriginalAccountFile);
  X_XAMACCOUNTINFO base;
  bool devkit = false;
  if (original.size() >= kAccountFileSize &&
      (ProfileManager::DecryptAccountFile(original.data(), &base) ||
       (devkit = ProfileManager::DecryptAccountFile(original.data(), &base, true)))) {
    std::memcpy(base.gamertag, account.gamertag, sizeof(base.gamertag));
    if (std::memcmp(&base, &account, sizeof(base)) == 0) {
      return current;
    }
  } else {
    base = account;
    if (!base.IsLiveEnabled()) {
      return current;
    }
    base.ToggleLiveFlag(false);
    base.xuid_online = 0;
  }
  std::vector<uint8_t> out(kAccountFileSize, 0);
  ProfileManager::EncryptAccountFile(&base, out.data(), devkit);
  return out;
}

}  // namespace

bool BuildProfilePackage(const fs::path& profile_dir, uint64_t xuid,
                         const stfs::ConsoleKey* key, std::vector<uint8_t>* out,
                         std::string* note, std::string* error) {
  std::error_code ec;
  if (!fs::is_regular_file(profile_dir / "Account", ec)) {
    *error = "The profile's files weren't found.";
    return false;
  }
  const bool has_original = HasOriginalGamerPicture(profile_dir);
  const bool custom = IsGamerPictureCustom(profile_dir);
  std::vector<uint8_t> tile_64, tile_32;
  if (has_original) {
    ReadOriginalGamerPicture(profile_dir, &tile_64, &tile_32);
  }
  std::vector<stfs::PackageFile> files =
      CollectFiles(profile_dir, [&](const std::string& name, int depth) {
        if (StartsWith(name, kAppFilePrefix)) {
          return true;
        }
        // The picture XeniOS set never goes to the console.
        return depth == 0 && (name == "tile_64.png" || name == "tile_32.png") &&
               (has_original || custom);
      });
  if (has_original) {
    stfs::PackageFile big;
    big.path = "tile_64.png";
    big.data = tile_64;
    files.push_back(std::move(big));
    stfs::PackageFile small;
    small.path = "tile_32.png";
    small.data = tile_32;
    files.push_back(std::move(small));
  } else if (custom && note) {
    *note =
        "This profile has no gamer picture from a console, so it goes without "
        "one and the console shows its own.";
  }
  for (auto& file : files) {
    if (file.path == "Account") {
      file.data = AccountForConsole(profile_dir);
    }
  }

  stfs::PackageOptions options;
  options.header_template = ReadFile(profile_dir / kOriginalHeaderFile);
  const bool has_template = options.header_template.size() >= stfs::kHeaderSize;
  options.content_type = kProfileContentType;
  options.title_id = kDashboardID;
  options.profile_id = xuid;
  if (!has_template) {
    options.display_name = xe::to_utf16(fmt::format("{:016X}", xuid));
    options.title_name = u"Xbox 360 Dashboard";
  }
  if (has_original) {
    options.replace_thumbnail = true;
    options.thumbnail = tile_64;
  } else if (custom || !has_template) {
    options.replace_thumbnail = true;
    if (!custom) {
      options.thumbnail = ReadFile(profile_dir / "tile_64.png");
    }
  }
  options.key = key;
  return stfs::BuildConPackage(options, files, out, error);
}

// ---------------------------------------------------------------------------
// Saved games
// ---------------------------------------------------------------------------

fs::path SaveGameFolder(const fs::path& content_root, uint64_t xuid, uint32_t title_id,
                        const std::string& file_name) {
  return content_root / fmt::format("{:016X}", xuid) / fmt::format("{:08X}", title_id) /
         fmt::format("{:08X}", kSavedGameContentType) / xe::to_path(file_name);
}

fs::path SaveGameHeaderFile(const fs::path& content_root, uint64_t xuid, uint32_t title_id,
                            const std::string& file_name) {
  return content_root / fmt::format("{:016X}", xuid) / fmt::format("{:08X}", title_id) /
         "Headers" / fmt::format("{:08X}", kSavedGameContentType) /
         xe::to_path(file_name + ".header");
}

fs::path SaveGamePackageHeaderFile(const fs::path& content_root, uint64_t xuid,
                                   uint32_t title_id, const std::string& file_name) {
  return content_root / fmt::format("{:016X}", xuid) / fmt::format("{:08X}", title_id) /
         "Headers" / fmt::format("{:08X}", kSavedGameContentType) /
         xe::to_path(file_name + ".xcontent");
}

std::vector<SaveGame> ListSaveGames(const fs::path& content_root, uint64_t xuid) {
  std::vector<SaveGame> saves;
  std::error_code ec;
  const fs::path user_root = content_root / fmt::format("{:016X}", xuid);
  for (const auto& title_dir : fs::directory_iterator(user_root, ec)) {
    const std::string title_name = xe::path_to_utf8(title_dir.path().filename());
    if (title_name.size() != 8 || !title_dir.is_directory(ec) ||
        !std::all_of(title_name.begin(), title_name.end(),
                     [](unsigned char c) { return std::isxdigit(c); })) {
      continue;
    }
    const uint32_t title_id = uint32_t(std::stoul(title_name, nullptr, 16));
    if (title_id == kDashboardID) {
      continue;
    }
    const fs::path saves_dir = title_dir.path() / fmt::format("{:08X}", kSavedGameContentType);
    std::error_code iter_ec;
    for (const auto& save_dir : fs::directory_iterator(saves_dir, iter_ec)) {
      if (!save_dir.is_directory(iter_ec)) {
        continue;
      }
      SaveGame save;
      save.title_id = title_id;
      save.file_name = xe::path_to_utf8(save_dir.path().filename());
      XCONTENT_AGGREGATE_DATA data;
      if (ReadContentHeader(SaveGameHeaderFile(content_root, xuid, title_id, save.file_name),
                            &data)) {
        save.display_name = data.display_name();
      }
      if (save.display_name.empty()) {
        save.display_name = xe::to_utf16(save.file_name);
      }
      save.modified = ModifiedTime(save_dir.path());
      std::error_code file_ec;
      for (auto it = fs::recursive_directory_iterator(save_dir.path(), file_ec);
           !file_ec && it != fs::recursive_directory_iterator(); it.increment(file_ec)) {
        if (it->is_regular_file(file_ec)) {
          if (xe::path_to_utf8(it->path().filename()) != kSaveThumbnailFile) {
            save.size += it->file_size(file_ec);
          }
          save.modified = std::max(save.modified, ModifiedTime(it->path()));
        }
      }
      save.thumbnail = ReadFile(save_dir.path() / kSaveThumbnailFile);
      save.title_name = PackageTitleName(ReadFile(
          SaveGamePackageHeaderFile(content_root, xuid, title_id, save.file_name)));
      saves.push_back(std::move(save));
    }
  }
  std::sort(saves.begin(), saves.end(), [](const SaveGame& a, const SaveGame& b) {
    if (a.title_id != b.title_id) {
      return a.title_id < b.title_id;
    }
    return a.modified > b.modified;
  });
  return saves;
}

void KeepOriginalSaveHeader(const fs::path& content_root, uint64_t xuid, uint32_t title_id,
                            const std::string& file_name,
                            const std::vector<uint8_t>& package_header) {
  if (package_header.size() < stfs::kHeaderSize) {
    return;
  }
  WriteFile(SaveGamePackageHeaderFile(content_root, xuid, title_id, file_name), package_header);
  const fs::path thumbnail =
      SaveGameFolder(content_root, xuid, title_id, file_name) / kSaveThumbnailFile;
  std::error_code ec;
  const std::vector<uint8_t> png = PackageThumbnail(package_header);
  if (!png.empty() && !fs::exists(thumbnail, ec)) {
    WriteFile(thumbnail, png);
  }
}

bool BuildSavePackage(const fs::path& content_root, uint64_t xuid, const SaveGame& save,
                      uint64_t sign_as, const std::u16string& title_name,
                      const std::vector<uint8_t>& title_icon, const stfs::ConsoleKey* key,
                      std::vector<uint8_t>* out, std::string* error) {
  const fs::path folder = SaveGameFolder(content_root, xuid, save.title_id, save.file_name);
  std::error_code ec;
  if (!fs::is_directory(folder, ec)) {
    *error = "The save wasn't found.";
    return false;
  }
  std::vector<stfs::PackageFile> files =
      CollectFiles(folder, [](const std::string& name, int depth) {
        return depth == 0 && name == kSaveThumbnailFile;
      });

  stfs::PackageOptions options;
  options.header_template = ReadFile(
      SaveGamePackageHeaderFile(content_root, xuid, save.title_id, save.file_name));
  const bool has_template = options.header_template.size() >= stfs::kHeaderSize;
  options.content_type = kSavedGameContentType;
  options.title_id = save.title_id;
  options.profile_id = sign_as;
  options.display_name = save.display_name;
  if (!has_template) {
    options.title_name = title_name;
    options.replace_title_thumbnail = true;
    if (title_icon.size() <= stfs::kMaxThumbnailSize) {
      options.title_thumbnail = title_icon;
    }
  }
  const std::vector<uint8_t> thumbnail = ReadFile(folder / kSaveThumbnailFile);
  if (!thumbnail.empty() && thumbnail.size() <= stfs::kMaxThumbnailSize) {
    options.replace_thumbnail = true;
    options.thumbnail = thumbnail;
  } else if (!has_template) {
    options.replace_thumbnail = true;
  }
  options.key = key;
  return stfs::BuildConPackage(options, files, out, error);
}

bool CopySaveGame(const fs::path& content_root, uint64_t from_xuid, const SaveGame& save,
                  uint64_t to_xuid, bool move, std::string* error) {
  std::error_code ec;
  const fs::path from = SaveGameFolder(content_root, from_xuid, save.title_id, save.file_name);
  const fs::path to = SaveGameFolder(content_root, to_xuid, save.title_id, save.file_name);
  if (from_xuid == to_xuid || !fs::is_directory(from, ec)) {
    *error = "The save wasn't found.";
    return false;
  }
  fs::remove_all(to, ec);
  fs::create_directories(to, ec);
  fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
  if (ec) {
    *error = "The save couldn't be copied: " + ec.message();
    return false;
  }
  // The emulator's header names the profile when the game wrote it.
  const fs::path header_from =
      SaveGameHeaderFile(content_root, from_xuid, save.title_id, save.file_name);
  const fs::path header_to = SaveGameHeaderFile(content_root, to_xuid, save.title_id,
                                                save.file_name);
  XCONTENT_AGGREGATE_DATA data;
  if (ReadContentHeader(header_from, &data)) {
    if (data.xuid != 0 && data.xuid != uint64_t(-1)) {
      data.xuid = to_xuid;
    }
    std::vector<uint8_t> bytes = ReadFile(header_from);
    std::memcpy(bytes.data(), &data, sizeof(data));
    WriteFile(header_to, bytes);
  } else {
    fs::remove(header_to, ec);
  }
  const fs::path package_from =
      SaveGamePackageHeaderFile(content_root, from_xuid, save.title_id, save.file_name);
  const fs::path package_to =
      SaveGamePackageHeaderFile(content_root, to_xuid, save.title_id, save.file_name);
  if (fs::is_regular_file(package_from, ec)) {
    fs::copy_file(package_from, package_to, fs::copy_options::overwrite_existing, ec);
  } else {
    fs::remove(package_to, ec);
  }
  if (move) {
    DeleteSaveGame(content_root, from_xuid, save);
  }
  return true;
}

bool DeleteSaveGame(const fs::path& content_root, uint64_t xuid, const SaveGame& save) {
  std::error_code ec;
  const fs::path folder = SaveGameFolder(content_root, xuid, save.title_id, save.file_name);
  if (save.file_name.empty() || !fs::is_directory(folder, ec)) {
    return false;
  }
  fs::remove_all(folder, ec);
  const bool ok = !ec;
  fs::remove(SaveGameHeaderFile(content_root, xuid, save.title_id, save.file_name), ec);
  fs::remove(SaveGamePackageHeaderFile(content_root, xuid, save.title_id, save.file_name), ec);
  return ok;
}

// ---------------------------------------------------------------------------
// Zips
// ---------------------------------------------------------------------------

std::string ContentPath(uint64_t xuid, uint32_t title_id, uint32_t content_type,
                        const std::string& file_name) {
  return fmt::format("Content/{:016X}/{:08X}/{:08X}/{}", xuid, title_id, content_type,
                     file_name);
}

namespace {

uint32_t Crc32(const uint8_t* data, size_t size) {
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
  uint32_t crc = 0xFFFFFFFFu;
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

}  // namespace

ZipWriter::ZipWriter(const fs::path& path)
    : stream_(path, std::ios::binary | std::ios::trunc) {}

bool ZipWriter::Add(const std::string& name, const std::vector<uint8_t>& data) {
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

bool ZipWriter::Finish() {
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

}  // namespace xbox360
}  // namespace xam
}  // namespace kernel
}  // namespace xe
