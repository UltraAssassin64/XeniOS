/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/avatar/avatar_data.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xe {
namespace ui {
namespace avatar {

namespace {

uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
         (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint16_t Be16(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
uint32_t Le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
         (uint32_t(p[3]) << 24);
}
float AsFloat(uint32_t u) {
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

// Lattice steps: tolerance x (2, 2*sqrt(6)/3, sqrt(3)).
const double kLattice[3] = {2.0, 1.6329931618554521, 1.7320508075688772};

const uint8_t kNamespace[8] = {0xC1, 0xC8, 0xF1, 0x09, 0xA1, 0x9C, 0xB2, 0xE0};

std::string Utf16BeToUtf8(const uint8_t* data, size_t size, size_t offset) {
  std::string out;
  if (!offset || offset >= size) return out;
  for (size_t p = offset; p + 1 < size; p += 2) {
    uint32_t c = Be16(data + p);
    if (!c) break;
    if (c >= 0xD800 && c < 0xDC00 && p + 3 < size) {
      uint32_t lo = Be16(data + p + 2);
      c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
      p += 2;
    }
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | (c >> 6));
      out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += char(0xE0 | (c >> 12));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    } else {
      out += char(0xF0 | (c >> 18));
      out += char(0x80 | ((c >> 12) & 0x3F));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    }
  }
  return out;
}

// One quantised vertex as stored in vertex blocks and vertex patches. |p| is
// the bit position and moves past the vertex.
struct VertexLayout {
  Channel position;
  uint32_t base[4] = {}, width[4] = {};
  uint32_t halves = 0;
  // Reads the 0x37-byte header at bit |h|.
  void Read(const BitReader& bits, size_t h) {
    position = Channel::Read(bits, h + 0x20);
    static const unsigned kBase[4] = {0xB2, 0xF2, 0x132, 0x172};
    for (int k = 0; k < 4; ++k) {
      base[k] = bits.Get(h + kBase[k], 32);
      width[k] = bits.Get(h + kBase[k] + 0x20, 32);
    }
  }
  size_t BitsPerVertex() const {
    return position.bits() + width[0] + width[1] + width[2] + width[3] +
           16 * halves;
  }
  void Decode(const BitReader& bits, size_t* p, Vertex* v) const {
    v->position = position.Decode(bits, p);
    uint32_t* fields[4] = {&v->normal, &v->weights, &v->bones, &v->color};
    for (int k = 0; k < 4; ++k) {
      unsigned w = std::min<uint32_t>(width[k], 32);
      *fields[k] = bits.Get(*p, w) + base[k];
      *p += width[k];
    }
    v->uv_sets = uint8_t(halves / 2);
    for (uint32_t k = 0; k < halves; ++k) {
      uint16_t h = uint16_t(bits.Get(*p, 16));
      if (k < v->uv.size()) v->uv[k] = h;
      *p += 16;
    }
  }
};

// A texture record: the 0x21-byte bit header at |pos|, then the slices.
bool ReadTexture(const uint8_t* data, size_t size, size_t* pos,
                 Texture* texture) {
  if (*pos + 0x21 > size) return false;
  BitReader h(data + *pos, 0x21);
  texture->format = h.Get(0, 32);
  texture->width = h.Get(32, 32);
  texture->height = h.Get(64, 32);
  texture->count = h.Get(160, 32);
  texture->empty = h.Get(0xC0, 1) != 0;
  texture->row_bytes = h.Get(0xC2, 32);
  texture->rows = h.Get(0xE2, 32);
  size_t p = *pos + 0x21;
  texture->slices.clear();
  if (!texture->empty) {
    size_t slice = size_t(texture->row_bytes) * texture->rows;
    if (texture->count > 4096 || slice > (64u << 20)) return false;
    for (uint32_t s = 0; s < texture->count; ++s) {
      if (p + slice > size) return false;
      texture->slices.emplace_back(data + p, data + p + slice);
      p += slice;
    }
  }
  *pos = p;
  return true;
}

void Rgb565(uint16_t c, uint8_t out[3]) {
  out[0] = uint8_t(((c >> 11) & 31) * 255 / 31);
  out[1] = uint8_t(((c >> 5) & 63) * 255 / 63);
  out[2] = uint8_t((c & 31) * 255 / 31);
}

// One animation track (avatar or prop) at |section| (relative to 0x70).
bool DecodeTrack(const uint8_t* data, size_t size, size_t section,
                 uint32_t frames, std::vector<std::vector<BonePose>>* out,
                 uint32_t* bits_per_frame, size_t* end_byte) {
  BitReader bits(data, size);
  size_t p = (0x70 + section) * 8;
  if ((0x70 + section + 8) > size) return false;
  p += 32;  // Frame count again.
  uint32_t count = bits.Get(p, 32);
  p += 32;
  if (count > 1024) return false;
  std::vector<std::array<Channel, 3>> channels(count);
  for (uint32_t i = 0; i < count; ++i) {
    for (int c = 0; c < 3; ++c) {
      channels[i][c] = Channel::Read(bits, p);
      p += 146;
    }
  }
  std::reverse(channels.begin(), channels.end());
  uint32_t bpf = 0;
  for (auto& bone : channels) {
    for (auto& c : bone) bpf += c.bits();
  }
  size_t start = (0x70 + section + 0xF6E) * 8;
  size_t end = (start + size_t(frames) * bpf + 7) / 8;
  if (end > size) return false;
  out->assign(frames, std::vector<BonePose>(count));
  for (uint32_t f = 0; f < frames; ++f) {
    size_t q = start + size_t(f) * bpf;
    for (uint32_t b = 0; b < count; ++b) {
      BonePose& pose = (*out)[f][b];
      pose.translation = channels[b][0].Decode(bits, &q);
      pose.rotation = QuatFromLog(channels[b][1].Decode(bits, &q));
      pose.scale = channels[b][2].Decode(bits, &q);
    }
  }
  if (bits_per_frame) *bits_per_frame = bpf;
  if (end_byte) *end_byte = end;
  return true;
}

}  // namespace

// ---- Bits and maths.

uint32_t BitReader::Get(size_t bit, unsigned count) const {
  if (!count) return 0;
  size_t byte = bit >> 3;
  uint64_t v = 0;
  for (unsigned k = 0; k < 5; ++k) {
    if (byte + k < size_) v |= uint64_t(data_[byte + k]) << (8 * k);
  }
  v >>= (bit & 7);
  if (count >= 32) return uint32_t(v);
  return uint32_t(v & ((uint64_t(1) << count) - 1));
}

float BitReader::GetFloat(size_t bit) const { return AsFloat(Get(bit, 32)); }

Quat QuatFromLog(const Vec3& v) {
  double a = std::sqrt(double(v.x) * v.x + double(v.y) * v.y + double(v.z) * v.z);
  if (a < 1e-12) return Quat{v.x, v.y, v.z, 1.0f};
  double k = std::sin(a) / a;
  return Quat{float(v.x * k), float(v.y * k), float(v.z * k), float(std::cos(a))};
}

Quat QuatMul(const Quat& a, const Quat& b) {
  return Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
              a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
              a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
              a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 QuatRotate(const Quat& q, const Vec3& v) {
  // v + 2w(u x v) + 2u x (u x v)
  Vec3 u{q.x, q.y, q.z};
  Vec3 t{2 * (u.y * v.z - u.z * v.y), 2 * (u.z * v.x - u.x * v.z),
         2 * (u.x * v.y - u.y * v.x)};
  return Vec3{v.x + q.w * t.x + (u.y * t.z - u.z * t.y),
              v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
              v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}

Quat QuatSlerp(const Quat& a, const Quat& b0, float t) {
  Quat b = b0;
  float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
  if (d < 0) {
    d = -d;
    b = Quat{-b.x, -b.y, -b.z, -b.w};
  }
  float wa, wb;
  if (d > 0.9995f) {
    wa = 1 - t;
    wb = t;
  } else {
    float th = std::acos(d), s = std::sin(th);
    wa = std::sin((1 - t) * th) / s;
    wb = std::sin(t * th) / s;
  }
  Quat r{wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z,
         wa * a.w + wb * b.w};
  float n = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
  if (n > 0) r = Quat{r.x / n, r.y / n, r.z / n, r.w / n};
  return r;
}

Channel Channel::Read(const BitReader& bits, size_t bit) {
  Channel c;
  c.tolerance = bits.GetFloat(bit);
  c.base.x = bits.GetFloat(bit + 32);
  c.base.y = bits.GetFloat(bit + 64);
  c.base.z = bits.GetFloat(bit + 96);
  for (int i = 0; i < 3; ++i) c.width[i] = bits.Get(bit + 0x80 + 6 * i, 6);
  return c;
}

Vec3 Channel::Decode(const BitReader& bits, size_t* bit) const {
  uint32_t qx = bits.Get(*bit, width[0]);
  uint32_t qy = bits.Get(*bit + width[0], width[1]);
  uint32_t qz = bits.Get(*bit + width[0] + width[1], width[2]);
  *bit += width[0] + width[1] + width[2];
  double sx = tolerance * kLattice[0], sy = tolerance * kLattice[1],
         sz = tolerance * kLattice[2];
  double y = base.y + qy * sy;
  double z = base.z + qz * sz + ((qy & 1) ? sz / 3.0 : 0.0);
  double x = base.x + qx * sx + (((qy ^ qz) & 1) ? sx * 0.5 : 0.0);
  return Vec3{float(x), float(y), float(z)};
}

// ---- TOC.

bool Toc::Load(std::vector<uint8_t> data, std::string* error) {
  data_ = std::move(data);
  records_.clear();
  const uint8_t* d = data_.data();
  size_t n = data_.size();
  if (n < 0x30) {
    if (error) *error = "TOC too small";
    return false;
  }
  version_ = Be32(d + 0x18);
  uint32_t count = Be32(d + 0x1C);
  uint32_t langs, header, stride;
  if (version_ >= 2) {
    langs = Be32(d + 0x28);
    header = 0x28;
    stride = 0x10C;
  } else {
    langs = 13;
    header = 0x20;
    stride = 0xF8;
  }
  if (!langs || langs * 4 > stride - 0xB8 + 4 * 13 || count > 100000 ||
      header + size_t(count) * stride > n) {
    if (error) *error = "TOC header is not valid";
    return false;
  }
  uint32_t name_off = stride - 4 * langs;
  records_.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* r = d + header + size_t(i) * stride;
    TocRecord& rec = records_[i];
    rec.offset = (i == 0 && version_ >= 2) ? 0 : Be32(r);
    rec.size = Be32(r + 4);
    rec.mask = Be32(r + 8);
    uint32_t name = Be32(r + name_off);
    rec.data_only = name == 0;
    rec.name = Utf16BeToUtf8(d, n, name);
  }
  return true;
}

bool Toc::Blob(size_t index, const uint8_t** data, size_t* size) const {
  if (index + 1 >= records_.size()) return false;
  const TocRecord& next = records_[index + 1];
  if (!next.offset || size_t(next.offset) + next.size > data_.size()) {
    return false;
  }
  *data = data_.data() + next.offset;
  *size = next.size;
  return true;
}

int Toc::Find(const std::string& name) const {
  for (size_t i = 0; i < records_.size(); ++i) {
    if (records_[i].name == name) return int(i);
  }
  return -1;
}

// ---- STRB.

bool WalkStrb(const uint8_t* b, size_t size, std::vector<StrbBlock>* blocks) {
  blocks->clear();
  if (size < 0x1D || std::memcmp(b, "STRB", 4) != 0) return false;
  uint8_t ver = b[4], flag = b[5];
  unsigned ts = b[0x16], ls = b[0x17];
  if (!ts || ts > 4 || !ls || ls > 4) return false;
  size_t align = ver == 1 ? b[0x1A] : 1;
  if (!align) align = 1;
  size_t hdr_end = ver == 1 ? 0x1D : 0x19;
  auto up = [align](size_t v) { return (v + align - 1) / align * align; };
  auto rd = [&](size_t o, unsigned len) {
    uint32_t v = 0;
    for (unsigned k = 0; k < len; ++k) {
      if (flag == 0) {
        v = (v << 8) | b[o + k];
      } else {
        v |= uint32_t(b[o + k]) << (8 * k);
      }
    }
    return v;
  };
  size_t p = up(hdr_end);
  size_t hs = up(ts + 2 * ls);
  while (p + hs <= size) {
    StrbBlock block;
    block.type = rd(p, ts);
    block.size = rd(p + ts, ls);
    block.data = p + hs;
    if (block.data + block.size > size) break;
    blocks->push_back(block);
    p = block.data + up(block.size);
  }
  return true;
}

bool Unchunk(const uint8_t* d, size_t size, std::vector<uint8_t>* out) {
  out->clear();
  size_t o = 0;
  while (o + 12 <= size) {
    uint32_t cs = Le32(d + o), off = Le32(d + o + 4), us = Le32(d + o + 8);
    if (!cs) break;
    if (off != out->size() || o + 12 + cs > size || us > (16u << 20)) {
      return false;
    }
    out->resize(off + us);
    if (!LzxDecompress(d + o + 12, cs, out->data() + off, us, 0x8000)) {
      return false;
    }
    o += 12 + cs;
  }
  return !out->empty();
}

// ---- Meshes.

Vec3 DecodeNormal(uint32_t v) {
  auto sx = [](uint32_t val, int bits) {
    int m = 1 << (bits - 1);
    return float((int(val ^ m)) - m) / float(m - 1);
  };
  return Vec3{sx(v & 0x7FF, 11), sx((v >> 11) & 0x7FF, 11), sx(v >> 22, 10)};
}

float HalfToFloat(uint16_t h) {
  uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
  float v;
  if (!e) {
    v = std::ldexp(float(m), -24);
  } else if (e == 31) {
    v = m ? NAN : INFINITY;
  } else {
    v = std::ldexp(float(m | 1024), int(e) - 25);
  }
  return s ? -v : v;
}

int Submesh::SamplerTexture(uint32_t sampler) const {
  for (const Element& e : elements) {
    if (e.type == 1 && e.id == sampler) return int(e.texture);
  }
  return -1;
}

bool DecodeMesh(const std::vector<uint8_t>& u, Mesh* mesh, std::string* error) {
  mesh->submeshes.clear();
  mesh->textures.clear();
  auto fail = [error](const char* what) {
    if (error) *error = what;
    return false;
  };
  if (u.size() < 0x30) return fail("mesh payload too small");
  BitReader top(u.data(), 0x30);
  uint32_t nsub = top.Get(5 * 32, 32), ntex = top.Get(6 * 32, 32);
  if (nsub > 64 || ntex > 64) return fail("mesh header is not valid");
  size_t pos = 0x30;
  for (uint32_t k = 0; k < nsub; ++k) {
    if (pos + 0x21 > u.size()) return fail("submesh header past end");
    BitReader sb(u.data() + pos, 0x21);
    uint32_t nelem = sb.Get(0x20, 5), tris = sb.Get(0x25, 32),
             verts = sb.Get(0x45, 32);
    Submesh s;
    s.format = sb.Get(0x65, 32);
    s.stride = sb.Get(0x85, 32);
    if (s.format < 1 || s.format > 6) return fail("unknown vertex format");
    pos += 0x21;
    for (uint32_t e = 0; e < nelem; ++e) {
      if (pos + 0x18 > u.size()) return fail("element past end");
      BitReader eb(u.data() + pos, 0x18);
      Element el;
      el.type = eb.Get(0, 32);
      el.id = eb.Get(32, 32);
      if (el.type == 1) {
        el.texture = eb.Get(64, 16);
        el.uv_set = eb.Get(80, 16);
      } else {
        for (int j = 0; j < 4; ++j) el.value[j] = eb.GetFloat(64 + 32 * j);
      }
      s.elements.push_back(el);
      pos += 0x18;
    }
    // Vertex block.
    BitReader vb(u.data() + pos, u.size() - pos);
    uint32_t n = vb.Get(0, 32);
    if (n != verts) return fail("vertex count mismatch");
    VertexLayout layout;
    layout.Read(vb, 0);
    layout.halves = 2 * s.format;
    size_t bpv = layout.BitsPerVertex();
    size_t vend = pos + (size_t(n) * bpv + 0x1B9) / 8;
    if (vend > u.size()) return fail("vertex block past end");
    s.vertices.resize(n);
    size_t p = 0x1B2;
    for (uint32_t i = 0; i < n; ++i) layout.Decode(vb, &p, &s.vertices[i]);
    pos = vend;
    // Index block.
    if (pos + 8 > u.size()) return fail("index header past end");
    BitReader ih(u.data() + pos, 8);
    uint32_t ni = ih.Get(0, 32), bias = ih.Get(0x20, 16), w = ih.Get(0x30, 16);
    if (ni != 3 * tris || w > 32) return fail("index count mismatch");
    size_t iend = pos + (size_t(ni) * w + 0x47) / 8;
    if (iend > u.size()) return fail("index block past end");
    BitReader id(u.data() + pos + 8, u.size() - pos - 8);
    s.indices.resize(ni);
    for (uint32_t i = 0; i < ni; ++i) {
      s.indices[i] = id.Get(size_t(i) * w, w) + bias;
      if (s.indices[i] >= n) return fail("index out of range");
    }
    pos = iend;
    mesh->submeshes.push_back(std::move(s));
  }
  for (uint32_t t = 0; t < ntex; ++t) {
    if (pos + 8 > u.size()) return fail("texture record past end");
    pos += 8;  // Destination offset and size.
    Texture tex;
    if (!ReadTexture(u.data(), u.size(), &pos, &tex)) {
      return fail("texture data past end");
    }
    mesh->textures.push_back(std::move(tex));
  }
  return true;
}

bool DecodeFaceTexture(const std::vector<uint8_t>& payload, Texture* texture) {
  size_t pos = 0;
  return ReadTexture(payload.data(), payload.size(), &pos, texture);
}

bool DecodeTexture(const Texture& t, size_t slice, std::vector<uint8_t>* rgba) {
  if (slice >= t.slices.size() || !t.width || !t.height || t.width > 4096 ||
      t.height > 4096) {
    return false;
  }
  const std::vector<uint8_t>& raw = t.slices[slice];
  // 16-bit words are stored big-endian.
  std::vector<uint8_t> s(raw.size());
  for (size_t i = 0; i + 1 < raw.size(); i += 2) {
    s[i] = raw[i + 1];
    s[i + 1] = raw[i];
  }
  uint32_t fmt = t.format & 0xFF;
  uint32_t W = t.width, H = t.height;
  rgba->assign(size_t(W) * H * 4, 255);
  if (fmt == 0x86) {
    if (s.size() < size_t(W) * H * 4) return false;
    for (size_t i = 0; i < size_t(W) * H; ++i) {
      // Words swapped: bytes are R A B G in memory order.
      const uint8_t* p = raw.data() + i * 4;  // A R G B big-endian.
      (*rgba)[i * 4 + 0] = p[1];
      (*rgba)[i * 4 + 1] = p[2];
      (*rgba)[i * 4 + 2] = p[3];
      (*rgba)[i * 4 + 3] = p[0];
    }
    return true;
  }
  unsigned bpb;
  if (fmt == 0x52) {
    bpb = 8;
  } else if (fmt == 0x53 || fmt == 0x54) {
    bpb = 16;
  } else {
    return false;
  }
  uint32_t bw = std::max<uint32_t>(1, W / 4), bh = std::max<uint32_t>(1, H / 4);
  if (s.size() < size_t(bw) * bh * bpb) return false;
  for (uint32_t by = 0; by < bh; ++by) {
    for (uint32_t bx = 0; bx < bw; ++bx) {
      const uint8_t* blk = s.data() + (size_t(by) * bw + bx) * bpb;
      uint8_t alpha[16];
      std::fill(alpha, alpha + 16, 255);
      const uint8_t* cb = blk;
      if (bpb == 16) {
        if (fmt == 0x53) {
          for (int i = 0; i < 16; ++i) {
            uint8_t nib = (blk[i / 2] >> ((i & 1) * 4)) & 15;
            alpha[i] = uint8_t(nib * 17);
          }
        } else {
          unsigned a0 = blk[0], a1 = blk[1];
          uint8_t pal[8] = {uint8_t(a0), uint8_t(a1)};
          if (a0 > a1) {
            for (int k = 1; k < 7; ++k) pal[k + 1] = uint8_t(((7 - k) * a0 + k * a1) / 7);
          } else {
            for (int k = 1; k < 5; ++k) pal[k + 1] = uint8_t(((5 - k) * a0 + k * a1) / 5);
            pal[6] = 0;
            pal[7] = 255;
          }
          uint64_t bits = 0;
          for (int k = 0; k < 6; ++k) bits |= uint64_t(blk[2 + k]) << (8 * k);
          for (int i = 0; i < 16; ++i) alpha[i] = pal[(bits >> (3 * i)) & 7];
        }
        cb = blk + 8;
      }
      uint16_t c0 = uint16_t(cb[0] | (cb[1] << 8)), c1 = uint16_t(cb[2] | (cb[3] << 8));
      uint32_t idx = Le32(cb + 4);
      uint8_t pal[4][4];
      Rgb565(c0, pal[0]);
      Rgb565(c1, pal[1]);
      for (int k = 0; k < 4; ++k) pal[k][3] = 255;
      if (c0 > c1 || bpb == 16) {
        for (int c = 0; c < 3; ++c) {
          pal[2][c] = uint8_t((2 * pal[0][c] + pal[1][c]) / 3);
          pal[3][c] = uint8_t((pal[0][c] + 2 * pal[1][c]) / 3);
        }
      } else {
        for (int c = 0; c < 3; ++c) {
          pal[2][c] = uint8_t((pal[0][c] + pal[1][c]) / 2);
          pal[3][c] = 0;
        }
        pal[3][3] = 0;
      }
      for (int i = 0; i < 16; ++i) {
        uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
        if (x >= W || y >= H) continue;
        const uint8_t* c = pal[(idx >> (2 * i)) & 3];
        uint8_t* o = rgba->data() + (size_t(y) * W + x) * 4;
        o[0] = c[0];
        o[1] = c[1];
        o[2] = c[2];
        o[3] = bpb == 16 ? alpha[i] : c[3];
      }
    }
  }
  return true;
}

// ---- Skeletons.

bool DecodeSkeleton(const uint8_t* data, size_t size, std::vector<Bone>* bones,
                    size_t* end_bit) {
  bones->clear();
  if (size < 0x29) return false;
  BitReader h(data, size);
  uint32_t n = h.Get(0, 32);
  if (!n || n > 256) return false;
  Channel t = Channel::Read(h, 0x20), r = Channel::Read(h, 0xB2);
  size_t p = 0x144;
  for (uint32_t i = 0; i < n; ++i) {
    Bone b;
    uint32_t parent = h.Get(p, 8);
    p += 8;
    b.parent = parent == 0xFF ? -1 : int(parent);
    b.position = t.Decode(h, &p);
    b.rotation = QuatFromLog(r.Decode(h, &p));
    if (p > size * 8) return false;
    if (b.parent >= int(i)) return false;
    bones->push_back(b);
  }
  if (end_bit) *end_bit = p;
  return true;
}

long FindSkeletonInImage(const std::vector<uint8_t>& image) {
  auto valid = [&](size_t o) {
    if (o + kSkeletonBlobSize > image.size()) return false;
    if (Le32(image.data() + o) != kAvatarBoneCount) return false;
    std::vector<Bone> bones;
    size_t end = 0;
    if (!DecodeSkeleton(image.data() + o, kSkeletonBlobSize, &bones, &end)) {
      return false;
    }
    if (bones[0].parent != -1 || end > kSkeletonBlobSize * 8) return false;
    for (const Bone& b : bones) {
      if (!(std::fabs(b.position.x) < 4 && std::fabs(b.position.y) < 4 &&
            std::fabs(b.position.z) < 4)) {
        return false;
      }
    }
    return true;
  };
  // dash.xex 17559: the second (newer) blob is at image offset 0xF97A8.
  if (valid(0xF97A8)) return 0xF97A8;
  long found = -1;
  for (size_t o = 0; o + kSkeletonBlobSize <= image.size(); o += 4) {
    if (image[o] == kAvatarBoneCount && !image[o + 1] && !image[o + 2] &&
        !image[o + 3] && valid(o)) {
      found = long(o);  // Keep the last one: the newer skeleton.
    }
  }
  return found;
}

// ---- Clips.

bool DecodeClip(const uint8_t* data, size_t size, Clip* clip, std::string* error) {
  auto fail = [error](const char* what) {
    if (error) *error = what;
    return false;
  };
  if (size < 0x70 + 0xF6E) return fail("clip too small");
  BitReader hb(data + 0x48, 0x28);
  uint32_t H[10];
  for (int k = 0; k < 10; ++k) H[k] = hb.Get(32 * k, 32);
  clip->frames = H[0];
  clip->fps = AsFloat(H[1]);
  if (!clip->frames || clip->frames > 100000 || !(clip->fps > 0 && clip->fps < 1000)) {
    return fail("clip header is not valid");
  }
  if (!DecodeTrack(data, size, 0, clip->frames, &clip->avatar,
                   &clip->bits_per_frame, &clip->end_byte)) {
    return fail("avatar track is not valid");
  }
  clip->prop.clear();
  if (H[3] && !DecodeTrack(data, size, H[6], clip->frames, &clip->prop, nullptr,
                           nullptr)) {
    clip->prop.clear();
  }
  clip->expressions.clear();
  size_t ex = 0x70 + size_t(H[7]);
  if (H[5] && H[7] && ex + 8 <= size) {
    const uint8_t* x = data + ex;
    size_t xs = size - ex;
    uint32_t frames = Le32(x), n = Le32(x + 4);
    if (n == 5 && 8 + 8 * n <= xs && frames >= clip->frames) {
      uint32_t off[5], width[5];
      for (uint32_t k = 0; k < n; ++k) {
        // Stored reversed.
        off[n - 1 - k] = Le32(x + 8 + 8 * k);
        width[n - 1 - k] = Le32(x + 12 + 8 * k);
      }
      if (xs > 0x30) {
        BitReader bb(x + 0x30, xs - 0x30);
        size_t p = 0;
        clip->expressions.resize(clip->frames);
        for (uint32_t f = 0; f < clip->frames; ++f) {
          for (uint32_t k = 0; k < 5; ++k) {
            unsigned w = std::min<uint32_t>(width[k], 32);
            clip->expressions[f][k] = off[k] + bb.Get(p, w);
            p += width[k];
          }
        }
      }
    }
  }
  return true;
}

// ---- Patches.

bool DecodePatch(const uint8_t* x, size_t size, std::vector<PatchEntry>* entries) {
  entries->clear();
  static const uint8_t kVertexTag[4] = {0x02, 0x44, 0xED, 0x36};
  size_t o = 0;
  while (o + 0x20 <= size) {
    if (std::memcmp(x + o + 0x10, kNamespace, 8) != 0) break;
    uint32_t n = Le32(x + o), target = Le32(x + o + 4), w = Le32(x + o + 0x1C);
    PatchEntry e;
    e.target_size = target;
    if (n && o + 0x24 <= size && std::memcmp(x + o + 0x20, kVertexTag, 4) == 0) {
      e.vertex = true;
      BitReader h(x + o + 0x1C, size - o - 0x1C);
      VertexLayout layout;
      layout.Read(h, 0);
      layout.halves = 0;
      size_t bpv = layout.BitsPerVertex() + w;
      size_t end = o + 0x1C + (size_t(n) * bpv + 0x1B9) / 8;
      if (end > size || w > 32) return false;
      size_t p = 0x1B2;
      e.vertices.resize(n);
      for (uint32_t j = 0; j < n; ++j) {
        e.vertices[j].byte_offset = h.Get(p, w);
        p += w;
        layout.Decode(h, &p, &e.vertices[j].vertex);
      }
      o = end;
    } else {
      if (w > 32) return false;
      size_t end = o + 0x20 + (size_t(n) * w + 7) / 8;
      if (end > size) return false;
      BitReader h(x + o + 0x20, size - o - 0x20);
      for (uint32_t k = 0; k < n && w; ++k) e.triangles.push_back(h.Get(size_t(k) * w, w));
      o = end;
    }
    entries->push_back(std::move(e));
  }
  return true;
}

// ---- Manifest.

bool ParseManifest(const uint8_t* data, size_t size, Manifest* manifest) {
  manifest->items.clear();
  size = std::min<size_t>(size, 1000);
  if (size < 0xFC + 36) return false;
  for (int k = 0; k < 9; ++k) manifest->colors[k] = Be32(data + 0xFC + 4 * k);
  for (size_t j = 8; j + 8 <= size; ++j) {
    if (std::memcmp(data + j, kNamespace, 8) != 0) continue;
    ManifestItem item;
    item.mask = Be32(data + j - 8);
    item.index = Be16(data + j - 4);
    item.gender = Be16(data + j - 2);
    for (int k = 0; k < 3; ++k) {
      if (j + 12 + 4 * k + 4 <= size) item.colors[k] = Be32(data + j + 12 + 4 * k);
    }
    manifest->items.push_back(item);
  }
  return !manifest->items.empty();
}

}  // namespace avatar
}  // namespace ui
}  // namespace xe
