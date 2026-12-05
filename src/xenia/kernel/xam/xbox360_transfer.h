/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XBOX360_TRANSFER_H_
#define XENIA_KERNEL_XAM_XBOX360_TRANSFER_H_

// Moving profiles and saved games to and from an Xbox 360: the console's
// CON packages, its key, the files XeniOS keeps beside a profile so it can
// give the console back what came from it (the original gamer picture and
// Account), and the saved games in the content folder.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "xenia/kernel/xam/stfs_writer.h"

namespace xe {
namespace kernel {
namespace xam {
namespace xbox360 {

// Files in a profile folder that only XeniOS reads; never packaged for a
// console. (XeniOS_gamer_picture.gif, the animated picture, is one too.)
constexpr char kAppFilePrefix[] = "XeniOS_";
constexpr char kOriginalHeaderFile[] = "XeniOS_package_header.bin";
constexpr char kOriginalTile64File[] = "XeniOS_original_tile_64.png";
constexpr char kOriginalTile32File[] = "XeniOS_original_tile_32.png";
constexpr char kOriginalAccountFile[] = "XeniOS_original_Account";
// Written when XeniOS changes the gamer picture.
constexpr char kCustomPictureFile[] = "XeniOS_custom_picture";
constexpr char kAnimatedPictureFile[] = "XeniOS_gamer_picture.gif";
// A saved game's thumbnail, as the emulator keeps it.
constexpr char kSaveThumbnailFile[] = "__thumbnail.png";
constexpr uint32_t kSavedGameContentType = 0x00000001;
constexpr uint32_t kProfileContentType = 0x00010000;

// ---- Console key.

enum class ConsoleKeyResult { kOk, kNeedsCpuKey, kFailed };

// A keyvault dump (KV.bin): decrypted, or as it is in the console's flash
// with the CPU key (32 hex digits) to decrypt it. |decrypted| gets the
// decrypted keyvault to keep.
ConsoleKeyResult ReadConsoleKey(const std::vector<uint8_t>& keyvault,
                                const std::string& cpu_key_hex,
                                stfs::ConsoleKey* key,
                                std::vector<uint8_t>* decrypted);
bool LoadConsoleKey(const std::filesystem::path& path, stfs::ConsoleKey* key);
// "Retail console 0123456789" from the certificate.
std::string DescribeConsoleKey(const stfs::ConsoleKey& key);

// The first bytes of a package file: its header, when it is one.
std::vector<uint8_t> ReadPackageHeader(const std::filesystem::path& path);
uint32_t PackageContentType(const std::vector<uint8_t>& header);
uint32_t PackageTitleId(const std::vector<uint8_t>& header);
uint64_t PackageProfileId(const std::vector<uint8_t>& header);
std::u16string PackageDisplayName(const std::vector<uint8_t>& header);
std::vector<uint8_t> PackageThumbnail(const std::vector<uint8_t>& header);
std::u16string PackageTitleName(const std::vector<uint8_t>& header);

// ---- Profiles. |profile_dir| is content/<XUID>/FFFE07D1/00010000/<XUID>.

// After a profile came in from a console: keeps its header, gamer picture and
// Account as they were, replacing any kept before.
void KeepOriginalProfileFiles(const std::filesystem::path& profile_dir,
                              const std::vector<uint8_t>& package_header);
// Before XeniOS writes a new gamer picture: keeps the picture there now
// unless XeniOS wrote it, and marks the picture as XeniOS's.
void BeforeGamerPictureChange(const std::filesystem::path& profile_dir);
bool HasOriginalGamerPicture(const std::filesystem::path& profile_dir);
bool IsGamerPictureCustom(const std::filesystem::path& profile_dir);
bool ReadOriginalGamerPicture(const std::filesystem::path& profile_dir,
                              std::vector<uint8_t>* picture,
                              std::vector<uint8_t>* picture_small);
// Once the original picture is back: drops the mark and the animation.
void AfterGamerPictureRestored(const std::filesystem::path& profile_dir);

// The profile as a console keeps it: XeniOS's own files left out, the
// original gamer picture (or none, when the profile only has XeniOS's), the
// Account without the offline Live of a profile made in XeniOS.
bool BuildProfilePackage(const std::filesystem::path& profile_dir,
                         uint64_t xuid, const stfs::ConsoleKey* key,
                         std::vector<uint8_t>* out, std::string* note,
                         std::string* error);

// ---- Saved games: content/<XUID>/<TitleID>/00000001/<file name>/.

struct SaveGame {
  uint32_t title_id = 0;
  std::string file_name;
  std::u16string display_name;
  // The game's name from the package the save came in, else empty.
  std::u16string title_name;
  uint64_t size = 0;
  int64_t modified = 0;  // Unix time.
  std::vector<uint8_t> thumbnail;
};

std::vector<SaveGame> ListSaveGames(const std::filesystem::path& content_root,
                                    uint64_t xuid);
std::filesystem::path SaveGameFolder(const std::filesystem::path& content_root,
                                     uint64_t xuid, uint32_t title_id,
                                     const std::string& file_name);
// The emulator's .header beside it, and the original package's header.
std::filesystem::path SaveGameHeaderFile(
    const std::filesystem::path& content_root, uint64_t xuid,
    uint32_t title_id, const std::string& file_name);
std::filesystem::path SaveGamePackageHeaderFile(
    const std::filesystem::path& content_root, uint64_t xuid,
    uint32_t title_id, const std::string& file_name);

// After a save came in from a package: keeps the package's header and its
// thumbnail.
void KeepOriginalSaveHeader(const std::filesystem::path& content_root,
                            uint64_t xuid, uint32_t title_id,
                            const std::string& file_name,
                            const std::vector<uint8_t>& package_header);

// The save as a console package, with |sign_as| as its profile.
bool BuildSavePackage(const std::filesystem::path& content_root, uint64_t xuid,
                      const SaveGame& save, uint64_t sign_as,
                      const std::u16string& title_name,
                      const std::vector<uint8_t>& title_icon,
                      const stfs::ConsoleKey* key, std::vector<uint8_t>* out,
                      std::string* error);

bool CopySaveGame(const std::filesystem::path& content_root, uint64_t from_xuid,
                  const SaveGame& save, uint64_t to_xuid, bool move,
                  std::string* error);
bool DeleteSaveGame(const std::filesystem::path& content_root, uint64_t xuid,
                    const SaveGame& save);

// ---- A zip of a USB drive's Content folder.

std::string ContentPath(uint64_t xuid, uint32_t title_id, uint32_t content_type,
                        const std::string& file_name);

class ZipWriter {
 public:
  explicit ZipWriter(const std::filesystem::path& path);
  bool ok() const { return bool(stream_); }
  bool Add(const std::string& name, const std::vector<uint8_t>& data);
  bool Finish();

 private:
  std::ofstream stream_;
  std::string central_;
  uint64_t offset_ = 0;
  uint32_t count_ = 0;
};

}  // namespace xbox360
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XBOX360_TRANSFER_H_
