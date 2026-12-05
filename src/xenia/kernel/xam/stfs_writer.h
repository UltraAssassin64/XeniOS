/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_STFS_WRITER_H_
#define XENIA_KERNEL_XAM_STFS_WRITER_H_

// Builds Xbox 360 CON packages (STFS), the format a console keeps profiles
// and saved games in, and signs them with a console's key the way a console
// does. Only standard headers, so it can be tested on its own.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xe {
namespace kernel {
namespace xam {
namespace stfs {

// Metadata version 2 header: 0x971A bytes, padded to the first block.
constexpr size_t kHeaderSize = 0x971A;
constexpr size_t kHeaderPaddedSize = 0xA000;
constexpr size_t kBlockSize = 0x1000;
// Version 2's thumbnail slots.
constexpr size_t kMaxThumbnailSize = 0x3D00;

// Header offsets used by the writer and its callers.
constexpr size_t kOffsetCertificate = 0x004;
constexpr size_t kOffsetSignature = 0x1AC;
constexpr size_t kOffsetLicenses = 0x22C;
constexpr size_t kOffsetHeaderHash = 0x32C;
constexpr size_t kOffsetHeaderSize = 0x340;
constexpr size_t kOffsetContentType = 0x344;
constexpr size_t kOffsetMetadataVersion = 0x348;
constexpr size_t kOffsetContentSize = 0x34C;
constexpr size_t kOffsetTitleId = 0x360;
constexpr size_t kOffsetConsoleId = 0x36C;
constexpr size_t kOffsetProfileId = 0x371;
constexpr size_t kOffsetVolumeDescriptor = 0x379;
constexpr size_t kOffsetDataFileCount = 0x39D;
constexpr size_t kOffsetDataFileSize = 0x3A1;
constexpr size_t kOffsetVolumeType = 0x3A9;
constexpr size_t kOffsetDeviceId = 0x3FD;
constexpr size_t kOffsetDisplayName = 0x411;
constexpr size_t kOffsetTitleName = 0x1691;
constexpr size_t kOffsetTransferFlags = 0x1711;
constexpr size_t kOffsetThumbnailSize = 0x1712;
constexpr size_t kOffsetTitleThumbnailSize = 0x1716;
constexpr size_t kOffsetThumbnail = 0x171A;
constexpr size_t kOffsetTitleThumbnail = 0x571A;
constexpr size_t kCertificateSize = 0x1A8;

// A console's certificate and private key, from its keyvault.
struct ConsoleKey {
  // As it sits in a CON header at 0x004: size, console ID, part number,
  // type, date, public key and Microsoft's signature of it.
  std::array<uint8_t, kCertificateSize> certificate = {};
  // Big-endian integers.
  std::vector<uint8_t> modulus;
  std::vector<uint8_t> p;
  std::vector<uint8_t> q;
  std::vector<uint8_t> dp;
  std::vector<uint8_t> dq;
  uint32_t exponent = 0;

  const uint8_t* console_id() const { return certificate.data() + 2; }
  // "Retail" or "Devkit", from the certificate's console type.
  bool is_devkit() const;
};

// Finds the console certificate and the private key that matches it in a
// decrypted keyvault (either dump layout: with or without the 0x10 bytes some
// tools keep in front).
bool FindConsoleKey(const uint8_t* keyvault, size_t size, ConsoleKey* out);

struct PackageFile {
  // Relative, separated by '/'. Each name at most 40 bytes.
  std::string path;
  bool directory = false;
  std::vector<uint8_t> data;
  // Unix time, UTC. 0 for now.
  int64_t modified = 0;
};

struct PackageOptions {
  // The original package's header (at least kHeaderSize bytes), kept apart
  // from the fields below: names, thumbnails, device ID, transfer flags. Empty
  // to start from a blank header.
  std::vector<uint8_t> header_template;
  uint32_t content_type = 0;
  uint32_t title_id = 0;
  uint64_t profile_id = 0;
  // Replace the template's English display name and title name when set.
  std::u16string display_name;
  std::u16string title_name;
  bool replace_thumbnail = false;
  std::vector<uint8_t> thumbnail;  // PNG, at most kMaxThumbnailSize.
  bool replace_title_thumbnail = false;
  std::vector<uint8_t> title_thumbnail;
  // Without a template: 0x40, as a console writes profiles.
  int transfer_flags = -1;
  // Signs the package. Without one the header keeps the template's
  // certificate (or none) and an empty signature: a console that checks
  // signatures turns it down, a modified one or an emulator takes it.
  const ConsoleKey* key = nullptr;
};

// The whole package file.
bool BuildConPackage(const PackageOptions& options,
                     const std::vector<PackageFile>& files,
                     std::vector<uint8_t>* out, std::string* error);

// Checks a CON header's signature against its own certificate's public key.
bool VerifyConSignature(const uint8_t* header, size_t size);

void Sha1(const uint8_t* data, size_t size, uint8_t out[20]);

}  // namespace stfs
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_STFS_WRITER_H_
