/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_AVATAR_AVATAR_DATA_H_
#define XENIA_UI_AVATAR_AVATAR_DATA_H_

// Xbox 360 avatar assets, read from the user's own system update (the
// AvatarAssetPack.toc, the DashPack and the skeleton in dash.xex). XeniOS
// ships none of this data. Formats: tools/avatar_reference (the Python
// reference decoders and docs/PHASE4_REPORT.md, section 11).
//
// Plain C++17 with no Xenia dependencies other than LzxDecompress, so the
// same code builds the Windows test tool in tools/avatar_reference/cpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace xe {
namespace ui {
namespace avatar {

// One LZX stream (libmspack semantics). |window_bytes| is a power of two.
// Implemented by the app (Xenia's decoder) or the test tool.
bool LzxDecompress(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_size,
                   uint32_t window_bytes);

// Bit-packed fields: LSB first over little-endian bytes. Reads past the end
// read zero bits.
class BitReader {
 public:
  BitReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  uint32_t Get(size_t bit, unsigned count) const;
  float GetFloat(size_t bit) const;
  size_t size() const { return size_; }

 private:
  const uint8_t* data_;
  size_t size_;
};

struct Vec3 {
  float x = 0, y = 0, z = 0;
};
struct Quat {
  float x = 0, y = 0, z = 0, w = 1;
};
Quat QuatFromLog(const Vec3& v);
Quat QuatMul(const Quat& a, const Quat& b);
Vec3 QuatRotate(const Quat& q, const Vec3& v);
Quat QuatSlerp(const Quat& a, const Quat& b, float t);

// A quantised channel (146 bits): tolerance, base and per-axis widths, on the
// hexagonal close-packed lattice.
struct Channel {
  float tolerance = 0;
  Vec3 base;
  uint32_t width[3] = {};
  static Channel Read(const BitReader& bits, size_t bit);
  unsigned bits() const { return width[0] + width[1] + width[2]; }
  // Reads the three values at |bit| and moves |bit| past them.
  Vec3 Decode(const BitReader& bits, size_t* bit) const;
};

// ---- AvatarAssetPack.toc.
struct TocRecord {
  uint32_t offset = 0;
  uint32_t size = 0;
  uint32_t mask = 0;  // Component mask (0x1 head, 0x2 body, 0x4 hair...).
  bool data_only = false;
  std::string name;  // English.
};

class Toc {
 public:
  bool Load(std::vector<uint8_t> data, std::string* error);
  const std::vector<TocRecord>& records() const { return records_; }
  // The asset of record |index|: it is at the NEXT record's offset and size.
  bool Blob(size_t index, const uint8_t** data, size_t* size) const;
  // The first record with this English name, or -1.
  int Find(const std::string& name) const;
  uint32_t version() const { return version_; }

 private:
  std::vector<uint8_t> data_;
  std::vector<TocRecord> records_;
  uint32_t version_ = 0;
};

// ---- STRB containers.
struct StrbBlock {
  uint32_t type = 0;  // 1 clip, 2 face texture, 3 mesh, 4 patch, 5 rig, 7 tints, 8 info.
  size_t data = 0;    // Offset in the container.
  size_t size = 0;
};
bool WalkStrb(const uint8_t* data, size_t size, std::vector<StrbBlock>* blocks);
// The chunked LZX payloads of mesh, face texture and rig blocks.
bool Unchunk(const uint8_t* data, size_t size, std::vector<uint8_t>* out);

// ---- Meshes (block type 3).
struct Vertex {
  Vec3 position;
  uint32_t normal = 0;   // 11:11:10 signed.
  uint32_t weights = 0;  // 4 x u8, sum 255.
  uint32_t bones = 0;    // 4 x u8.
  uint32_t color = 0;    // Baked occlusion.
  std::array<uint16_t, 12> uv = {};  // Half floats: up to 6 (u, v) sets.
  uint8_t uv_sets = 0;
};
Vec3 DecodeNormal(uint32_t packed);
float HalfToFloat(uint16_t h);

struct Element {
  uint32_t type = 0;  // 1 sampler, 3 shader constant.
  uint32_t id = 0;    // Sampler or constant id.
  uint32_t texture = 0, uv_set = 0;  // Samplers.
  float value[4] = {};               // Constants.
};

struct Submesh {
  uint32_t format = 0, stride = 0;
  std::vector<Element> elements;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;  // Triangle list.
  // The texture index bound to |sampler|, or -1.
  int SamplerTexture(uint32_t sampler) const;
};

struct Texture {
  uint32_t format = 0, width = 0, height = 0, count = 0;
  bool empty = false;  // Filled at runtime; no data stored.
  uint32_t row_bytes = 0, rows = 0;
  std::vector<std::vector<uint8_t>> slices;
};
// RGBA8 of one slice of a DXT1/DXT3/DXT5/A8R8G8B8 texture.
bool DecodeTexture(const Texture& texture, size_t slice, std::vector<uint8_t>* rgba);

struct Mesh {
  std::vector<Submesh> submeshes;
  std::vector<Texture> textures;
};
bool DecodeMesh(const std::vector<uint8_t>& payload, Mesh* mesh, std::string* error);
// The face texture of a type-2 block's payload.
bool DecodeFaceTexture(const std::vector<uint8_t>& payload, Texture* texture);

// ---- Skeletons (dash.xex, and prop rigs in block type 5).
struct Bone {
  int parent = -1;
  Vec3 position;  // Model-space bind position.
  Quat rotation;
};
bool DecodeSkeleton(const uint8_t* data, size_t size, std::vector<Bone>* bones,
                    size_t* end_bit = nullptr);
constexpr size_t kAvatarBoneCount = 71;
constexpr size_t kSkeletonBlobSize = 538;
// The newer of dash.xex's two 71-bone skeletons in its PE image, or -1.
long FindSkeletonInImage(const std::vector<uint8_t>& image);

// ---- Clips (block type 1, or a TOC animation record).
struct BonePose {
  Vec3 translation;  // On top of the bind offset from the parent.
  Quat rotation;
  Vec3 scale;
};
struct Clip {
  uint32_t frames = 0;
  float fps = 0;
  uint32_t bits_per_frame = 0;
  size_t end_byte = 0;
  std::vector<std::vector<BonePose>> avatar;  // [frame][bone].
  std::vector<std::vector<BonePose>> prop;
  // [frame] = {mouth, brow L, brow R, eye L, eye R} face slices.
  std::vector<std::array<uint32_t, 5>> expressions;
};
// |data| is a TOC clip record's blob, or a clip block with 0x48 bytes added
// in front.
bool DecodeClip(const uint8_t* data, size_t size, Clip* clip, std::string* error);

// ---- Patches (block type 4): face shapes and clothing hiding templates.
struct PatchVertex {
  uint32_t byte_offset = 0;  // In the target's vertex buffer.
  Vertex vertex;             // UVs unused: the target's are kept.
};
struct PatchEntry {
  bool vertex = false;
  uint32_t target_size = 0;  // The target buffer's size in bytes.
  std::vector<uint32_t> triangles;  // Index entries: triangles to hide.
  std::vector<PatchVertex> vertices;
};
bool DecodePatch(const uint8_t* data, size_t size, std::vector<PatchEntry>* entries);

// ---- The profile's avatar manifest (dashboard setting 0x63E80044).
struct ManifestItem {
  uint32_t mask = 0;
  uint16_t index = 0;   // TOC record.
  uint16_t gender = 0;  // 1 male, 2 female, 3 both.
  std::array<uint32_t, 3> colors = {};
};
struct Manifest {
  // ARGB: skin, hair, lips, iris, eyebrows, eye shadow, facial hair, facial
  // feature 1 and 2.
  std::array<uint32_t, 9> colors = {};
  std::vector<ManifestItem> items;
};
bool ParseManifest(const uint8_t* data, size_t size, Manifest* manifest);

// Component mask bits.
enum : uint32_t {
  kMaskHead = 0x1,
  kMaskBody = 0x2,
  kMaskHair = 0x4,
  kMaskEyes = 0x2000,
  kMaskEyebrows = 0x4000,
  kMaskMouth = 0x8000,
  kMaskAnimation = 0x400000,
};

}  // namespace avatar
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_AVATAR_AVATAR_DATA_H_
