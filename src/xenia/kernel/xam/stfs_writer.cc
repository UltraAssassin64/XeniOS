/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Developers. All rights reserved.                      *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/stfs_writer.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>

#include "third_party/crypto/TinySHA1.hpp"

namespace xe {
namespace kernel {
namespace xam {
namespace stfs {

namespace {

// ---------------------------------------------------------------------------
// Big integers, just enough for RSA-1024 signing: little-endian 32-bit limbs.
// ---------------------------------------------------------------------------
using Limbs = std::vector<uint32_t>;

void Trim(Limbs& a) {
  while (!a.empty() && a.back() == 0) {
    a.pop_back();
  }
}

Limbs FromBigEndian(const uint8_t* bytes, size_t size) {
  Limbs out((size + 3) / 4, 0);
  for (size_t i = 0; i < size; ++i) {
    const size_t bit = (size - 1 - i) * 8;
    out[bit / 32] |= uint32_t(bytes[i]) << (bit % 32);
  }
  Trim(out);
  return out;
}

std::vector<uint8_t> ToBigEndian(const Limbs& a, size_t size) {
  std::vector<uint8_t> out(size, 0);
  for (size_t i = 0; i < size; ++i) {
    const size_t bit = i * 8;
    if (bit / 32 < a.size()) {
      out[size - 1 - i] = uint8_t(a[bit / 32] >> (bit % 32));
    }
  }
  return out;
}

int Compare(const Limbs& a, const Limbs& b) {
  if (a.size() != b.size()) {
    return a.size() < b.size() ? -1 : 1;
  }
  for (size_t i = a.size(); i-- > 0;) {
    if (a[i] != b[i]) {
      return a[i] < b[i] ? -1 : 1;
    }
  }
  return 0;
}

// a -= b, a >= b.
void SubInPlace(Limbs& a, const Limbs& b) {
  int64_t borrow = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    int64_t value = int64_t(a[i]) - borrow - (i < b.size() ? int64_t(b[i]) : 0);
    borrow = value < 0 ? 1 : 0;
    a[i] = uint32_t(value + (borrow << 32));
  }
  Trim(a);
}

Limbs Add(const Limbs& a, const Limbs& b) {
  Limbs out(std::max(a.size(), b.size()) + 1, 0);
  uint64_t carry = 0;
  for (size_t i = 0; i < out.size(); ++i) {
    uint64_t value = carry;
    if (i < a.size()) value += a[i];
    if (i < b.size()) value += b[i];
    out[i] = uint32_t(value);
    carry = value >> 32;
  }
  Trim(out);
  return out;
}

Limbs Multiply(const Limbs& a, const Limbs& b) {
  if (a.empty() || b.empty()) {
    return {};
  }
  Limbs out(a.size() + b.size(), 0);
  for (size_t i = 0; i < a.size(); ++i) {
    uint64_t carry = 0;
    for (size_t j = 0; j < b.size(); ++j) {
      uint64_t value = uint64_t(a[i]) * b[j] + out[i + j] + carry;
      out[i + j] = uint32_t(value);
      carry = value >> 32;
    }
    size_t k = i + b.size();
    while (carry) {
      uint64_t value = uint64_t(out[k]) + carry;
      out[k] = uint32_t(value);
      carry = value >> 32;
      ++k;
    }
  }
  Trim(out);
  return out;
}

size_t BitLength(const Limbs& a) {
  if (a.empty()) {
    return 0;
  }
  size_t bits = (a.size() - 1) * 32;
  uint32_t top = a.back();
  while (top) {
    ++bits;
    top >>= 1;
  }
  return bits;
}

bool Bit(const Limbs& a, size_t bit) {
  return bit / 32 < a.size() && ((a[bit / 32] >> (bit % 32)) & 1);
}

// a mod m, by shifting a's bits in one at a time.
Limbs Mod(const Limbs& a, const Limbs& m) {
  if (Compare(a, m) < 0) {
    return a;
  }
  Limbs r;
  r.reserve(m.size() + 1);
  for (size_t bit = BitLength(a); bit-- > 0;) {
    // r = r * 2 + bit
    uint32_t carry = Bit(a, bit) ? 1 : 0;
    for (auto& limb : r) {
      const uint32_t next = limb >> 31;
      limb = (limb << 1) | carry;
      carry = next;
    }
    if (carry) {
      r.push_back(carry);
    }
    if (Compare(r, m) >= 0) {
      SubInPlace(r, m);
    }
  }
  Trim(r);
  return r;
}

Limbs PowMod(const Limbs& base, const Limbs& exponent, const Limbs& m) {
  Limbs result = {1};
  result = Mod(result, m);
  Limbs b = Mod(base, m);
  for (size_t bit = BitLength(exponent); bit-- > 0;) {
    result = Mod(Multiply(result, result), m);
    if (Bit(exponent, bit)) {
      result = Mod(Multiply(result, b), m);
    }
  }
  return result;
}

// XeCrypt keeps big numbers as big-endian qwords, least significant first.
std::vector<uint8_t> QwordsToBigEndian(const uint8_t* data, size_t size) {
  std::vector<uint8_t> out(size);
  for (size_t i = 0; i < size / 8; ++i) {
    std::memcpy(out.data() + i * 8, data + size - (i + 1) * 8, 8);
  }
  return out;
}

const uint8_t kSha1DigestInfo[] = {0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2B, 0x0E,
                                   0x03, 0x02, 0x1A, 0x05, 0x00, 0x04, 0x14};

// PKCS #1 v1.5 with SHA-1, as XeCryptBnQwBeSigFormat lays it out (big-endian).
std::vector<uint8_t> EncodeSha1(const uint8_t digest[20], size_t size) {
  std::vector<uint8_t> em(size, 0xFF);
  em[0] = 0x00;
  em[1] = 0x01;
  const size_t tail = sizeof(kSha1DigestInfo) + 20;
  em[size - tail - 1] = 0x00;
  std::memcpy(em.data() + size - tail, kSha1DigestInfo, sizeof(kSha1DigestInfo));
  std::memcpy(em.data() + size - 20, digest, 20);
  return em;
}

void StoreBE16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}
void StoreBE32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
void StoreBE64(uint8_t* p, uint64_t v) {
  StoreBE32(p, uint32_t(v >> 32));
  StoreBE32(p + 4, uint32_t(v));
}
void StoreLE24(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
  p[2] = uint8_t(v >> 16);
}
uint32_t LoadBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

void StoreUtf16BE(uint8_t* p, size_t capacity_bytes, const std::u16string& text) {
  std::memset(p, 0, capacity_bytes);
  const size_t count = std::min(text.size(), capacity_bytes / 2 - 1);
  for (size_t i = 0; i < count; ++i) {
    StoreBE16(p + i * 2, uint16_t(text[i]));
  }
}

// FAT date and time, as STFS directory entries keep them.
uint32_t FatTimestamp(int64_t unix_time) {
  if (unix_time <= 0) {
    unix_time = int64_t(std::time(nullptr));
  }
  const time_t t = time_t(unix_time);
  std::tm tm = {};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  const int year = std::clamp(tm.tm_year + 1900, 1980, 2107);
  const uint16_t date =
      uint16_t(((year - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
  const uint16_t time =
      uint16_t((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
  return (uint32_t(date) << 16) | time;
}

// Block layout of a package whose hash tables have two copies each (the
// layout consoles write profiles and saves in).
constexpr uint32_t kBlocksPerTable = 0xAA;
constexpr uint32_t kBlocksPerL1 = 0x70E4;
constexpr uint32_t kStep0 = 0xAC;
constexpr uint32_t kStep1 = 0x723A;

uint32_t BackingBlock(uint32_t block) {
  uint32_t r = (((block + kBlocksPerTable) / kBlocksPerTable) << 1) + block;
  if (block < kBlocksPerTable) {
    return r;
  }
  if (block < kBlocksPerL1) {
    return r + (((block + kBlocksPerL1) / kBlocksPerL1) << 1);
  }
  return (1u << 1) + r + (((block + kBlocksPerL1) / kBlocksPerL1) << 1);
}

uint32_t HashTableBlock(uint32_t block, int level) {
  if (level == 0) {
    uint32_t n = (block / kBlocksPerTable) * kStep0;
    if (block >= kBlocksPerTable) {
      n += ((block / kBlocksPerL1) + 1) << 1;
      if (block >= kBlocksPerL1) {
        n += 1u << 1;
      }
    }
    return n;
  }
  if (level == 1) {
    if (block < kBlocksPerL1) {
      return kStep0;
    }
    return (1u << 1) + (block / kBlocksPerL1) * kStep1;
  }
  return kStep1;
}

struct Entry {
  std::string name;
  bool directory = false;
  int parent = -1;
  const PackageFile* file = nullptr;
  uint32_t start = 0;
  uint32_t blocks = 0;
};

}  // namespace

void Sha1(const uint8_t* data, size_t size, uint8_t out[20]) {
  sha1::SHA1 sha;
  sha.processBytes(data, size);
  sha.finalize(out);
}

bool ConsoleKey::is_devkit() const { return LoadBE32(certificate.data() + 0x18) == 1; }

bool FindConsoleKey(const uint8_t* keyvault, size_t size, ConsoleKey* out) {
  if (!keyvault || size < kCertificateSize + 0x200) {
    return false;
  }
  for (size_t cert = 0; cert + kCertificateSize <= size; ++cert) {
    if (keyvault[cert] != 0x01 || keyvault[cert + 1] != 0xA8) {
      continue;
    }
    const uint32_t exponent = LoadBE32(keyvault + cert + 0x24);
    if (exponent != 0x10001 && exponent != 3) {
      continue;
    }
    const uint8_t* modulus = keyvault + cert + 0x28;
    // The private key keeps the same modulus bytes, then P, Q, DP, DQ, CR.
    for (size_t key = 0; key + 0x80 + 0x40 * 5 <= size; ++key) {
      if (key == cert + 0x28 || std::memcmp(keyvault + key, modulus, 0x80) != 0) {
        continue;
      }
      ConsoleKey found;
      std::memcpy(found.certificate.data(), keyvault + cert, kCertificateSize);
      found.exponent = exponent;
      found.modulus = QwordsToBigEndian(modulus, 0x80);
      found.p = QwordsToBigEndian(keyvault + key + 0x80, 0x40);
      found.q = QwordsToBigEndian(keyvault + key + 0xC0, 0x40);
      found.dp = QwordsToBigEndian(keyvault + key + 0x100, 0x40);
      found.dq = QwordsToBigEndian(keyvault + key + 0x140, 0x40);
      const Limbs n = FromBigEndian(found.modulus.data(), found.modulus.size());
      const Limbs pq = Multiply(FromBigEndian(found.p.data(), found.p.size()),
                                FromBigEndian(found.q.data(), found.q.size()));
      if (n.empty() || Compare(n, pq) != 0) {
        continue;
      }
      *out = std::move(found);
      return true;
    }
  }
  return false;
}

namespace {

// RSA with the CRT parts, checked against the public key.
bool SignDigest(const ConsoleKey& key, const uint8_t digest[20], uint8_t signature_le[0x80]) {
  const std::vector<uint8_t> em = EncodeSha1(digest, 0x80);
  const Limbs m = FromBigEndian(em.data(), em.size());
  const Limbs n = FromBigEndian(key.modulus.data(), key.modulus.size());
  const Limbs p = FromBigEndian(key.p.data(), key.p.size());
  const Limbs q = FromBigEndian(key.q.data(), key.q.size());
  const Limbs dp = FromBigEndian(key.dp.data(), key.dp.size());
  const Limbs dq = FromBigEndian(key.dq.data(), key.dq.size());
  const Limbs m1 = PowMod(m, dp, p);
  const Limbs m2 = PowMod(m, dq, q);
  // q^-1 mod p by Fermat (p is prime).
  Limbs p_minus_2 = p;
  SubInPlace(p_minus_2, Limbs{2});
  const Limbs q_inv = PowMod(q, p_minus_2, p);
  // h = q_inv * (m1 - m2) mod p
  Limbs diff = m1;
  const Limbs m2p = Mod(m2, p);
  if (Compare(diff, m2p) < 0) {
    diff = Add(diff, p);
  }
  SubInPlace(diff, m2p);
  const Limbs h = Mod(Multiply(q_inv, diff), p);
  const Limbs s = Add(m2, Multiply(h, q));
  // Check: s^e mod n == m.
  if (Compare(PowMod(s, Limbs{key.exponent}, n), m) != 0) {
    return false;
  }
  const std::vector<uint8_t> be = ToBigEndian(s, 0x80);
  for (size_t i = 0; i < 0x80; ++i) {
    signature_le[i] = be[0x7F - i];
  }
  return true;
}

}  // namespace

bool VerifyConSignature(const uint8_t* header, size_t size) {
  if (!header || size < 0x344 || std::memcmp(header, "CON ", 4) != 0) {
    return false;
  }
  const uint32_t exponent = LoadBE32(header + 0x28);
  const std::vector<uint8_t> modulus = QwordsToBigEndian(header + 0x2C, 0x80);
  uint8_t signature_be[0x80];
  for (size_t i = 0; i < 0x80; ++i) {
    signature_be[i] = header[kOffsetSignature + 0x7F - i];
  }
  const Limbs n = FromBigEndian(modulus.data(), modulus.size());
  if (n.empty()) {
    return false;
  }
  const Limbs m = PowMod(FromBigEndian(signature_be, 0x80), Limbs{exponent}, n);
  uint8_t digest[20];
  Sha1(header + kOffsetLicenses, 0x344 - kOffsetLicenses, digest);
  const std::vector<uint8_t> expected = EncodeSha1(digest, 0x80);
  return ToBigEndian(m, 0x80) == expected;
}

bool BuildConPackage(const PackageOptions& options, const std::vector<PackageFile>& files,
                     std::vector<uint8_t>* out, std::string* error) {
  auto fail = [error](const std::string& message) {
    if (error) {
      *error = message;
    }
    return false;
  };

  // ---- Directory entries, parents before children.
  std::vector<Entry> entries;
  std::map<std::string, int> directories;  // path -> entry index
  std::vector<const PackageFile*> sorted;
  for (const auto& file : files) {
    sorted.push_back(&file);
  }
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const PackageFile* a, const PackageFile* b) {
                     const auto depth = [](const std::string& s) {
                       return std::count(s.begin(), s.end(), '/');
                     };
                     return depth(a->path) < depth(b->path);
                   });
  // Directories named only by a file's path are added too.
  std::function<int(const std::string&)> ensure_directory;
  ensure_directory = [&](const std::string& path) -> int {
    if (path.empty()) {
      return -1;
    }
    auto it = directories.find(path);
    if (it != directories.end()) {
      return it->second;
    }
    const size_t slash = path.rfind('/');
    const int parent = ensure_directory(slash == std::string::npos ? "" : path.substr(0, slash));
    Entry entry;
    entry.name = slash == std::string::npos ? path : path.substr(slash + 1);
    entry.directory = true;
    entry.parent = parent;
    entries.push_back(entry);
    directories[path] = int(entries.size() - 1);
    return int(entries.size() - 1);
  };
  for (const PackageFile* file : sorted) {
    std::string path = file->path;
    while (!path.empty() && path.back() == '/') {
      path.pop_back();
    }
    if (path.empty()) {
      continue;
    }
    if (file->directory) {
      ensure_directory(path);
      continue;
    }
    const size_t slash = path.rfind('/');
    Entry entry;
    entry.name = slash == std::string::npos ? path : path.substr(slash + 1);
    entry.parent = ensure_directory(slash == std::string::npos ? "" : path.substr(0, slash));
    entry.file = file;
    entries.push_back(entry);
  }
  for (const auto& entry : entries) {
    if (entry.name.empty() || entry.name.size() > 40) {
      return fail("The file name \"" + entry.name + "\" is longer than 40 characters.");
    }
  }
  if (entries.size() > 0xFFFF) {
    return fail("Too many files.");
  }

  // ---- Blocks: the file table, then each file.
  const uint32_t table_blocks = uint32_t(std::max<size_t>(1, (entries.size() + 63) / 64));
  uint64_t next_block = table_blocks;
  for (auto& entry : entries) {
    if (entry.directory || !entry.file || entry.file->data.empty()) {
      continue;
    }
    entry.start = uint32_t(next_block);
    entry.blocks = uint32_t((entry.file->data.size() + kBlockSize - 1) / kBlockSize);
    next_block += entry.blocks;
  }
  if (next_block > uint64_t(kBlocksPerL1) * kBlocksPerTable) {
    return fail("The package would be too large.");
  }
  const uint32_t total_blocks = uint32_t(next_block);
  const int top_level = total_blocks <= kBlocksPerTable ? 0 : (total_blocks <= kBlocksPerL1 ? 1 : 2);

  uint32_t last_backing = BackingBlock(total_blocks - 1);
  for (int level = 0; level <= top_level; ++level) {
    last_backing = std::max(last_backing, HashTableBlock(total_blocks - 1, level) + 1);
  }
  out->assign(kHeaderPaddedSize + size_t(last_backing + 1) * kBlockSize, 0);
  uint8_t* package = out->data();
  auto block_data = [&](uint32_t block) {
    return package + kHeaderPaddedSize + size_t(BackingBlock(block)) * kBlockSize;
  };

  // The file table.
  std::vector<uint32_t> next_in_chain(total_blocks, 0xFFFFFF);
  for (uint32_t i = 0; i + 1 < table_blocks; ++i) {
    next_in_chain[i] = i + 1;
  }
  for (size_t i = 0; i < entries.size(); ++i) {
    const Entry& entry = entries[i];
    uint8_t* e = block_data(uint32_t(i / 64)) + (i % 64) * 0x40;
    std::memcpy(e, entry.name.data(), entry.name.size());
    uint8_t flags = uint8_t(entry.name.size());
    if (entry.directory) {
      flags |= 0x80;
    } else if (entry.blocks) {
      flags |= 0x40;  // Contiguous.
    }
    e[0x28] = flags;
    StoreLE24(e + 0x29, entry.blocks);
    StoreLE24(e + 0x2C, entry.blocks);
    StoreLE24(e + 0x2F, entry.start);
    StoreBE16(e + 0x32, entry.parent < 0 ? 0xFFFF : uint16_t(entry.parent));
    StoreBE32(e + 0x34, entry.directory || !entry.file ? 0 : uint32_t(entry.file->data.size()));
    const uint32_t stamp = FatTimestamp(entry.file ? entry.file->modified : 0);
    StoreBE32(e + 0x38, stamp);
    StoreBE32(e + 0x3C, stamp);
    if (entry.file && entry.blocks) {
      // Block by block: hash tables sit between runs of blocks.
      const auto& data = entry.file->data;
      for (uint32_t b = 0; b < entry.blocks; ++b) {
        const size_t offset = size_t(b) * kBlockSize;
        std::memcpy(block_data(entry.start + b), data.data() + offset,
                    std::min(kBlockSize, data.size() - offset));
        if (b + 1 < entry.blocks) {
          next_in_chain[entry.start + b] = entry.start + b + 1;
        }
      }
    }
  }

  // ---- Hash tables, both copies the same; copy 0 is the active one.
  auto write_table = [&](uint32_t table_block, const uint8_t* table) {
    for (uint32_t copy = 0; copy < 2; ++copy) {
      std::memcpy(package + kHeaderPaddedSize + size_t(table_block + copy) * kBlockSize, table,
                  kBlockSize);
    }
  };
  const uint32_t l0_count = (total_blocks + kBlocksPerTable - 1) / kBlocksPerTable;
  std::vector<std::array<uint8_t, 20>> l0_hashes(l0_count);
  std::vector<uint8_t> table(kBlockSize);
  for (uint32_t t = 0; t < l0_count; ++t) {
    std::fill(table.begin(), table.end(), 0);
    for (uint32_t i = 0; i < kBlocksPerTable; ++i) {
      const uint32_t block = t * kBlocksPerTable + i;
      if (block >= total_blocks) {
        break;
      }
      uint8_t* e = table.data() + i * 0x18;
      Sha1(block_data(block), kBlockSize, e);
      StoreBE32(e + 20, 0x80000000u | next_in_chain[block]);
    }
    write_table(HashTableBlock(t * kBlocksPerTable, 0), table.data());
    Sha1(table.data(), kBlockSize, l0_hashes[t].data());
  }
  uint8_t top_hash[20];
  if (top_level == 0) {
    std::memcpy(top_hash, l0_hashes[0].data(), 20);
  } else {
    const uint32_t l1_count = (total_blocks + kBlocksPerL1 - 1) / kBlocksPerL1;
    std::vector<std::array<uint8_t, 20>> l1_hashes(l1_count);
    for (uint32_t t = 0; t < l1_count; ++t) {
      std::fill(table.begin(), table.end(), 0);
      for (uint32_t i = 0; i < kBlocksPerTable; ++i) {
        const uint32_t l0 = t * kBlocksPerTable + i;
        if (l0 >= l0_count) {
          break;
        }
        uint8_t* e = table.data() + i * 0x18;
        std::memcpy(e, l0_hashes[l0].data(), 20);
        StoreBE32(e + 20, 0);  // Child copy 0 active, no free blocks.
      }
      const uint32_t covered = std::min(kBlocksPerL1, total_blocks - t * kBlocksPerL1);
      StoreBE32(table.data() + 0xFF0, covered);
      write_table(HashTableBlock(t * kBlocksPerL1, 1), table.data());
      Sha1(table.data(), kBlockSize, l1_hashes[t].data());
    }
    if (top_level == 1) {
      std::memcpy(top_hash, l1_hashes[0].data(), 20);
    } else {
      std::fill(table.begin(), table.end(), 0);
      for (uint32_t i = 0; i < l1_count; ++i) {
        uint8_t* e = table.data() + i * 0x18;
        std::memcpy(e, l1_hashes[i].data(), 20);
        StoreBE32(e + 20, 0);
      }
      StoreBE32(table.data() + 0xFF0, total_blocks);
      write_table(HashTableBlock(0, 2), table.data());
      Sha1(table.data(), kBlockSize, top_hash);
    }
  }

  // ---- Header.
  uint8_t* header = package;
  const auto& tmpl = options.header_template;
  const bool has_template =
      tmpl.size() >= kHeaderSize &&
      (!std::memcmp(tmpl.data(), "CON ", 4) || !std::memcmp(tmpl.data(), "LIVE", 4) ||
       !std::memcmp(tmpl.data(), "PIRS", 4));
  std::memcpy(header, "CON ", 4);
  if (has_template) {
    std::memcpy(header + kOffsetContentType, tmpl.data() + kOffsetContentType,
                kHeaderSize - kOffsetContentType);
    if (!std::memcmp(tmpl.data(), "CON ", 4)) {
      std::memcpy(header + kOffsetCertificate, tmpl.data() + kOffsetCertificate,
                  kCertificateSize);
      std::memcpy(header + kOffsetLicenses, tmpl.data() + kOffsetLicenses, 0x100);
    } else {
      std::memset(header + kOffsetLicenses, 0xFF, 8);
    }
  } else {
    std::memset(header + kOffsetLicenses, 0xFF, 8);
    StoreBE32(header + kOffsetMetadataVersion, 2);
    header[kOffsetTransferFlags] = 0x40;
  }
  if (options.transfer_flags >= 0) {
    header[kOffsetTransferFlags] = uint8_t(options.transfer_flags);
  }
  StoreBE32(header + kOffsetHeaderSize, uint32_t(kHeaderSize));
  // A size the template kept goes with the new blocks (as Horizon does).
  if (std::any_of(header + kOffsetContentSize, header + kOffsetContentSize + 8,
                  [](uint8_t b) { return b != 0; })) {
    StoreBE64(header + kOffsetContentSize, uint64_t(out->size() - kHeaderPaddedSize));
  }
  StoreBE32(header + kOffsetContentType, options.content_type);
  StoreBE32(header + kOffsetTitleId, options.title_id);
  StoreBE64(header + kOffsetProfileId, options.profile_id);
  if (options.key) {
    std::memcpy(header + kOffsetCertificate, options.key->certificate.data(), kCertificateSize);
    std::memcpy(header + kOffsetConsoleId, options.key->console_id(), 5);
  }
  // Volume descriptor.
  uint8_t* vd = header + kOffsetVolumeDescriptor;
  std::memset(vd, 0, 0x24);
  vd[0] = 0x24;
  vd[1] = 0x00;
  vd[2] = 0x00;  // Two hash table copies, copy 0 active.
  vd[3] = uint8_t(table_blocks);
  vd[4] = uint8_t(table_blocks >> 8);
  StoreLE24(vd + 5, 0);
  std::memcpy(vd + 8, top_hash, 20);
  StoreBE32(vd + 28, total_blocks);
  StoreBE32(vd + 32, 0);
  StoreBE32(header + kOffsetDataFileCount, 0);
  StoreBE64(header + kOffsetDataFileSize, 0);
  StoreBE32(header + kOffsetVolumeType, 0);
  if (!options.display_name.empty()) {
    StoreUtf16BE(header + kOffsetDisplayName, 0x100, options.display_name);
  }
  if (!options.title_name.empty()) {
    StoreUtf16BE(header + kOffsetTitleName, 0x80, options.title_name);
  }
  const bool version2 = LoadBE32(header + kOffsetMetadataVersion) == 2;
  const size_t thumb_capacity = version2 ? kMaxThumbnailSize : 0x4000;
  auto set_thumbnail = [&](size_t size_offset, size_t data_offset,
                           const std::vector<uint8_t>& png) {
    std::memset(header + data_offset, 0, thumb_capacity);
    if (png.size() > thumb_capacity) {
      StoreBE32(header + size_offset, 0);
      return;
    }
    StoreBE32(header + size_offset, uint32_t(png.size()));
    if (!png.empty()) {
      std::memcpy(header + data_offset, png.data(), png.size());
    }
  };
  if (options.replace_thumbnail) {
    set_thumbnail(kOffsetThumbnailSize, kOffsetThumbnail, options.thumbnail);
  }
  if (options.replace_title_thumbnail) {
    set_thumbnail(kOffsetTitleThumbnailSize, kOffsetTitleThumbnail, options.title_thumbnail);
  }

  Sha1(header + kOffsetContentType, kHeaderPaddedSize - kOffsetContentType,
       header + kOffsetHeaderHash);
  std::memset(header + kOffsetSignature, 0, 0x80);
  if (options.key) {
    uint8_t digest[20];
    Sha1(header + kOffsetLicenses, kOffsetContentType - kOffsetLicenses, digest);
    if (!SignDigest(*options.key, digest, header + kOffsetSignature)) {
      return fail("The console key couldn't sign the package.");
    }
  }
  return true;
}

}  // namespace stfs
}  // namespace xam
}  // namespace kernel
}  // namespace xe
