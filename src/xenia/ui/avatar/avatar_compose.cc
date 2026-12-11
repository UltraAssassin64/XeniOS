/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/ui/avatar/avatar_compose.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>

namespace xe {
namespace ui {
namespace avatar {

namespace {

bool ReadAll(const std::filesystem::path& path, std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  std::streamoff size = f.tellg();
  if (size < 0) return false;
  f.seekg(0);
  out->resize(size_t(size));
  f.read(reinterpret_cast<char*>(out->data()), size);
  return bool(f);
}

struct Rgb {
  float r = 0, g = 0, b = 0;
};
Rgb FromArgb(uint32_t c) {
  return Rgb{float((c >> 16) & 255), float((c >> 8) & 255), float(c & 255)};
}

const Rgb kWhite{245, 245, 245};
const Rgb kTeeth{240, 240, 235};

bool StartsWith(const std::string& s, const char* prefix) {
  return s.compare(0, std::strlen(prefix), prefix) == 0;
}

void SolidImage(const Rgb& c, Image* image) {
  image->width = image->height = 4;
  image->rgba.resize(64);
  for (size_t i = 0; i < 16; ++i) {
    image->rgba[i * 4 + 0] = uint8_t(c.r);
    image->rgba[i * 4 + 1] = uint8_t(c.g);
    image->rgba[i * 4 + 2] = uint8_t(c.b);
    image->rgba[i * 4 + 3] = 255;
  }
}

// Nearest sample; outside [0, 1] is transparent.
const uint8_t* SampleClamp(const Image& image, float u, float v) {
  static const uint8_t kClear[4] = {0, 0, 0, 0};
  if (!(u >= 0 && u <= 1 && v >= 0 && v <= 1) || image.rgba.empty()) return kClear;
  uint32_t x = std::min(image.width - 1, uint32_t(u * image.width));
  uint32_t y = std::min(image.height - 1, uint32_t(v * image.height));
  return &image.rgba[(size_t(y) * image.width + x) * 4];
}

bool ClipFromBlob(const uint8_t* data, size_t size, bool block_relative, Clip* clip) {
  std::string error;
  if (!block_relative) return DecodeClip(data, size, clip, &error);
  std::vector<StrbBlock> blocks;
  if (!WalkStrb(data, size, &blocks)) return false;
  for (const StrbBlock& b : blocks) {
    if (b.type != 1) continue;
    // Bundle clip offsets are relative to the block: put it at 0x48.
    std::vector<uint8_t> buffer(0x48, 0);
    buffer.insert(buffer.end(), data + b.data, data + b.data + b.size);
    return DecodeClip(buffer.data(), buffer.size(), clip, &error);
  }
  return false;
}

}  // namespace

// ---- AssetLibrary.

bool AssetLibrary::Open(const std::string& dir, std::string* error) {
  namespace fs = std::filesystem;
  dir_ = dir;
  std::vector<uint8_t> toc, skeleton;
  if (!ReadAll(fs::path(dir) / "AvatarAssetPack.toc", &toc) ||
      !ReadAll(fs::path(dir) / "skeleton.bin", &skeleton)) {
    if (error) *error = "No imported system update";
    return false;
  }
  if (!toc_.Load(std::move(toc), error)) return false;
  if (!DecodeSkeleton(skeleton.data(), skeleton.size(), &skeleton_) ||
      skeleton_.size() != kAvatarBoneCount) {
    if (error) *error = "skeleton.bin is not valid";
    return false;
  }
  return true;
}

bool AssetLibrary::LoadClip(const std::string& name, Clip* clip) const {
  int index = toc_.Find(name);
  if (index < 0) {
    for (size_t i = 0; i < toc_.records().size(); ++i) {
      const TocRecord& r = toc_.records()[i];
      if (!r.data_only && (r.mask & kMaskAnimation) &&
          r.name.find(name) != std::string::npos) {
        index = int(i);
        break;
      }
    }
  }
  const uint8_t* data;
  size_t size;
  if (index < 0 || !toc_.Blob(size_t(index), &data, &size)) return false;
  // Plain clips are read in place; composite assets (clip plus props) hold
  // the clip as a block.
  return ClipFromBlob(data, size, false, clip) || ClipFromBlob(data, size, true, clip);
}

bool AssetLibrary::LoadDashPackClip(const std::string& file, Clip* clip) const {
  if (file.find('/') != std::string::npos || file.find("..") != std::string::npos) {
    return false;
  }
  std::vector<uint8_t> data;
  if (!ReadAll(std::filesystem::path(dir_) / "dashpack" / file, &data)) return false;
  return ClipFromBlob(data.data(), data.size(), true, clip);
}

std::vector<std::string> AssetLibrary::ClipNames() const {
  std::vector<std::string> names;
  for (const TocRecord& r : toc_.records()) {
    if (!r.data_only && (r.mask & kMaskAnimation)) names.push_back(r.name);
  }
  return names;
}

// ---- Avatar.

bool Avatar::Build(const AssetLibrary& library, const Manifest& manifest,
                   std::string* error) {
  const Toc& toc = library.toc();
  const auto& records = toc.records();
  skeleton_ = &library.skeleton();
  bind_world_.clear();
  for (const Bone& b : *skeleton_) bind_world_.push_back(b.position);
  parts_.clear();
  head_cache_.clear();
  colors_ = manifest.colors;
  eyes_ = brows_ = mouth_ = FaceLayer();

  // Items worn, without duplicates; add a body and head if the manifest has
  // none.
  struct Item {
    size_t index;
    uint32_t mask;
    std::array<uint32_t, 3> colors;
  };
  std::vector<Item> items;
  std::set<size_t> seen;
  bool female = false, has_body = false, has_head = false;
  uint32_t covered = 0;
  for (const ManifestItem& m : manifest.items) {
    if (m.index >= records.size() || records[m.index].data_only) continue;
    if (!seen.insert(m.index).second) continue;
    uint32_t mask = records[m.index].mask;
    if (mask & kMaskAnimation) continue;
    // The manifest lists the worn items, then defaults (jeans, a tee...):
    // an item whose component a worn one already covers (a suit covers
    // shirt and trousers) is left off.
    const uint32_t components = mask & 0x3FFFFF;
    if (components & covered) continue;
    covered |= components;
    if (m.gender == 2) female = true;
    has_body |= (mask & kMaskBody) != 0;
    has_head |= (mask & kMaskHead) != 0;
    items.push_back(Item{m.index, mask, m.colors});
  }
  auto add_named = [&](std::initializer_list<const char*> names) {
    for (const char* n : names) {
      int i = toc.Find(n);
      if (i >= 0 && seen.insert(size_t(i)).second) {
        items.insert(items.begin(), Item{size_t(i), records[i].mask, {}});
        return;
      }
    }
  };
  if (!has_head) add_named(female ? std::initializer_list<const char*>{"FemaleHead", "Head"}
                                  : std::initializer_list<const char*>{"MaleHead", "Head"});
  if (!has_body) add_named(female ? std::initializer_list<const char*>{"FemaleBody"}
                                  : std::initializer_list<const char*>{"MaleBody"});

  // Parts, face layers and patches.
  struct Group {
    std::string name;
    uint32_t mask;
    std::vector<size_t> parts;
  };
  std::vector<Group> groups;
  std::vector<std::pair<uint32_t, PatchEntry>> patches;  // (source mask, entry)
  auto load_patches = [&](size_t index) {
    const uint8_t* data;
    size_t size;
    std::vector<StrbBlock> blocks;
    if (!toc.Blob(index, &data, &size) || !WalkStrb(data, size, &blocks)) return;
    for (const StrbBlock& b : blocks) {
      if (b.type != 4) continue;
      std::vector<PatchEntry> entries;
      DecodePatch(data + b.data, b.size, &entries);
      for (auto& e : entries) patches.emplace_back(records[index].mask, std::move(e));
    }
  };
  for (const Item& item : items) {
    const TocRecord& rec = records[item.index];
    const uint8_t* data;
    size_t size;
    std::vector<StrbBlock> blocks;
    if (!toc.Blob(item.index, &data, &size) || !WalkStrb(data, size, &blocks)) continue;
    Group group{rec.name, rec.mask, {}};
    for (const StrbBlock& b : blocks) {
      if (b.type == 3) {
        std::vector<uint8_t> payload;
        Mesh mesh;
        if (!Unchunk(data + b.data, b.size, &payload) ||
            !DecodeMesh(payload, &mesh, nullptr)) {
          continue;
        }
        for (Submesh& s : mesh.submeshes) {
          Part part;
          part.name = rec.name;
          part.mask = rec.mask;
          part.stride = s.stride;
          part.head = (rec.mask & kMaskHead) != 0;
          double sx = 0;
          for (const Vertex& v : s.vertices) sx += v.position.x;
          part.left = sx > 0;
          // Texture: diffuse (sampler 1) tinted by the mask's red (sampler 2).
          int diffuse = s.SamplerTexture(1), tint_mask = s.SamplerTexture(2);
          for (const Element& e : s.elements) {
            if (e.type == 1 && e.id == 1) part.uv_set = e.uv_set;
          }
          if (part.head) part.uv_set = 0;
          Rgb tint;
          bool tinted = false;
          if (rec.mask & (kMaskBody | kMaskHead)) {
            tint = FromArgb(colors_[0]);
            tinted = true;
          } else if (rec.mask & kMaskHair) {
            tint = FromArgb(colors_[1]);
            tinted = true;
          } else if (item.colors[0] >> 24) {
            // Clothing colour choice (provisional: first item colour).
            tint = FromArgb(item.colors[0]);
            tinted = true;
          }
          Image diff, maskimg;
          if (diffuse >= 0 && size_t(diffuse) < mesh.textures.size() &&
              DecodeTexture(mesh.textures[diffuse], 0, &diff.rgba)) {
            diff.width = mesh.textures[diffuse].width;
            diff.height = mesh.textures[diffuse].height;
          } else {
            SolidImage(tinted ? tint : Rgb{200, 200, 200}, &diff);
          }
          if (tinted && tint_mask >= 0 && size_t(tint_mask) < mesh.textures.size() &&
              DecodeTexture(mesh.textures[tint_mask], 0, &maskimg.rgba)) {
            maskimg.width = mesh.textures[tint_mask].width;
            maskimg.height = mesh.textures[tint_mask].height;
            for (uint32_t y = 0; y < diff.height; ++y) {
              for (uint32_t x = 0; x < diff.width; ++x) {
                const uint8_t* m =
                    &maskimg.rgba[(size_t(y * maskimg.height / diff.height) * maskimg.width +
                                   x * maskimg.width / diff.width) * 4];
                float t = m[3] ? m[0] / 255.0f : 0.0f;
                uint8_t* p = &diff.rgba[(size_t(y) * diff.width + x) * 4];
                p[0] = uint8_t(p[0] * (1 - t) + tint.r * t);
                p[1] = uint8_t(p[1] * (1 - t) + tint.g * t);
                p[2] = uint8_t(p[2] * (1 - t) + tint.b * t);
              }
            }
          }
          for (size_t i = 3; i < diff.rgba.size(); i += 4) diff.rgba[i] = 255;
          part.texture = std::move(diff);
          part.vertices = std::move(s.vertices);
          part.indices = std::move(s.indices);
          group.parts.push_back(parts_.size());
          parts_.push_back(std::move(part));
        }
      } else if (b.type == 2) {
        FaceLayer* layer = (rec.mask & kMaskEyes)       ? &eyes_
                           : (rec.mask & kMaskEyebrows) ? &brows_
                           : (rec.mask & kMaskMouth)    ? &mouth_
                                                        : nullptr;
        std::vector<uint8_t> payload;
        Texture tex;
        if (!layer || !Unchunk(data + b.data, b.size, &payload) ||
            !DecodeFaceTexture(payload, &tex)) {
          continue;
        }
        layer->slices.clear();
        for (size_t k = 0; k < tex.slices.size(); ++k) {
          Image img;
          img.width = tex.width;
          img.height = tex.height;
          if (DecodeTexture(tex, k, &img.rgba)) layer->slices.push_back(std::move(img));
        }
      } else if (b.type == 4) {
        std::vector<PatchEntry> entries;
        DecodePatch(data + b.data, b.size, &entries);
        for (auto& e : entries) patches.emplace_back(rec.mask, std::move(e));
      }
    }
    if (!group.parts.empty()) groups.push_back(std::move(group));
    // Hiding template: "<name> Hiding Template", without "Male "/"Female ".
    std::string base = rec.name;
    if (StartsWith(base, "Male ")) base = base.substr(5);
    if (StartsWith(base, "Female ")) base = base.substr(7);
    for (const std::string& n : {rec.name + " Hiding Template", base + " Hiding Template"}) {
      int t = toc.Find(n);
      if (t >= 0) {
        load_patches(size_t(t));
        break;
      }
    }
  }
  if (parts_.empty()) {
    if (error) *error = "None of the avatar's items have meshes";
    return false;
  }

  // Patches: vertex entries replace vertices of the part whose vertex buffer
  // has the target size; index entries hide body triangles.
  auto group_vertex_bytes = [&](const Group& g) {
    size_t n = 0;
    for (size_t p : g.parts) n += parts_[p].vertices.size() * parts_[p].stride;
    return n;
  };
  std::map<size_t, std::set<uint32_t>> hidden;  // group -> triangle ids
  for (auto& [source_mask, e] : patches) {
    if (e.vertex) {
      Group* target = nullptr;
      for (Group& g : groups) {
        if (group_vertex_bytes(g) == e.target_size) target = &g;
      }
      if (!target) continue;
      for (const PatchVertex& pv : e.vertices) {
        size_t offset = pv.byte_offset;
        for (size_t p : target->parts) {
          Part& part = parts_[p];
          size_t bytes = part.vertices.size() * part.stride;
          if (offset < bytes) {
            if (part.stride && offset % part.stride == 0) {
              Vertex& v = part.vertices[offset / part.stride];
              auto uv = v.uv;
              uint8_t sets = v.uv_sets;
              v = pv.vertex;
              v.uv = uv;
              v.uv_sets = sets;
            }
            break;
          }
          offset -= bytes;
        }
      }
    } else if (!e.triangles.empty()) {
      size_t target = groups.size();
      for (size_t g = 0; g < groups.size(); ++g) {
        if (groups[g].mask & kMaskBody) target = g;
      }
      if (target < groups.size()) hidden[target].insert(e.triangles.begin(), e.triangles.end());
    }
  }
  for (auto& [g, tris] : hidden) {
    uint32_t base = 0;
    for (size_t p : groups[g].parts) {
      Part& part = parts_[p];
      std::vector<uint32_t> kept;
      uint32_t count = uint32_t(part.indices.size() / 3);
      for (uint32_t t = 0; t < count; ++t) {
        if (tris.count(base + t)) continue;
        kept.insert(kept.end(), part.indices.begin() + t * 3, part.indices.begin() + t * 3 + 3);
      }
      base += count;
      part.indices = std::move(kept);
    }
  }

  // Heads start with a neutral face.
  for (size_t p = 0; p < parts_.size(); ++p) {
    if (parts_[p].head) parts_[p].texture = HeadTexture(p, FaceKey());
  }
  return true;
}

FaceKey Avatar::FaceFor(size_t part, const std::array<uint32_t, 5>& f) const {
  bool left = part < parts_.size() && parts_[part].left;
  return left ? FaceKey{f[0], f[1], f[3]} : FaceKey{f[0], f[2], f[4]};
}

const Image& Avatar::HeadTexture(size_t part, const FaceKey& key) {
  auto k = std::make_pair(part, key);
  auto it = head_cache_.find(k);
  if (it != head_cache_.end()) return it->second;
  Image& img = head_cache_[k];
  BakeHead(parts_[part], key, &img);
  return img;
}

void Avatar::BakeHead(const Part& part, const FaceKey& key, Image* out) const {
  const uint32_t S = 256;
  Rgb skin = FromArgb(colors_[0]), lips = FromArgb(colors_[2]),
      iris = FromArgb(colors_[3]), brow = FromArgb(colors_[4]);
  out->width = out->height = S;
  out->rgba.assign(size_t(S) * S * 4, 255);
  for (size_t i = 0; i < size_t(S) * S; ++i) {
    out->rgba[i * 4 + 0] = uint8_t(skin.r);
    out->rgba[i * 4 + 1] = uint8_t(skin.g);
    out->rgba[i * 4 + 2] = uint8_t(skin.b);
  }
  auto slice = [](const FaceLayer& l, uint32_t k) -> const Image* {
    if (l.slices.empty()) return nullptr;
    return &l.slices[std::min<size_t>(k, l.slices.size() - 1)];
  };
  const Image* eye = slice(eyes_, key.eye);
  const Image* mouth = slice(mouth_, key.mouth);
  const Image* brows = slice(brows_, key.brow);
  auto uv = [&](uint32_t v, int set) {
    const Vertex& vx = part.vertices[v];
    return std::make_pair(HalfToFloat(vx.uv[set * 2]), HalfToFloat(vx.uv[set * 2 + 1]));
  };
  auto mix = [](Rgb a, Rgb b, float t) {
    return Rgb{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
  };
  for (size_t t = 0; t + 2 < part.indices.size(); t += 3) {
    uint32_t ids[3] = {part.indices[t], part.indices[t + 1], part.indices[t + 2]};
    float px[3], py[3];
    for (int k = 0; k < 3; ++k) {
      auto p = uv(ids[k], 0);
      px[k] = p.first * S;
      py[k] = p.second * S;
    }
    float den = (py[1] - py[2]) * (px[0] - px[2]) + (px[2] - px[1]) * (py[0] - py[2]);
    if (std::fabs(den) < 1e-9f) continue;
    int x0 = std::max(0, int(std::min({px[0], px[1], px[2]})) - 1);
    int x1 = std::min(int(S) - 1, int(std::max({px[0], px[1], px[2]})) + 1);
    int y0 = std::max(0, int(std::min({py[0], py[1], py[2]})) - 1);
    int y1 = std::min(int(S) - 1, int(std::max({py[0], py[1], py[2]})) + 1);
    std::pair<float, float> sets[3][3];  // [layer 2..4][vertex]
    for (int s = 0; s < 3; ++s) {
      for (int k = 0; k < 3; ++k) sets[s][k] = uv(ids[k], s + 2);
    }
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        float fx = x + 0.5f, fy = y + 0.5f;
        float w0 = ((py[1] - py[2]) * (fx - px[2]) + (px[2] - px[1]) * (fy - py[2])) / den;
        float w1 = ((py[2] - py[0]) * (fx - px[2]) + (px[0] - px[2]) * (fy - py[2])) / den;
        float w2 = 1 - w0 - w1;
        if (std::min({w0, w1, w2}) < -0.02f) continue;
        auto at = [&](int s) {
          return std::make_pair(w0 * sets[s][0].first + w1 * sets[s][1].first + w2 * sets[s][2].first,
                                w0 * sets[s][0].second + w1 * sets[s][1].second +
                                    w2 * sets[s][2].second);
        };
        Rgb col = skin;
        if (eye) {
          auto c = at(1);
          const uint8_t* e = SampleClamp(*eye, c.first, c.second);
          if (e[3]) {
            float r = e[0] / 255.f, g = e[1] / 255.f, b = e[2] / 255.f, a = e[3] / 255.f;
            Rgb c2{std::min(255.f, r * iris.r + (g + b) * kWhite.r),
                   std::min(255.f, r * iris.g + (g + b) * kWhite.g),
                   std::min(255.f, r * iris.b + (g + b) * kWhite.b)};
            col = mix(col, c2, a);
          }
        }
        if (mouth) {
          auto c = at(2);
          const uint8_t* m = SampleClamp(*mouth, c.first, c.second);
          if (m[3]) {
            float r = m[0] / 255.f, g = m[1] / 255.f, b = m[2] / 255.f, a = m[3] / 255.f;
            Rgb c2{std::min(255.f, r * lips.r + g * kTeeth.r + b * kWhite.r),
                   std::min(255.f, r * lips.g + g * kTeeth.g + b * kWhite.g),
                   std::min(255.f, r * lips.b + g * kTeeth.b + b * kWhite.b)};
            col = mix(col, c2, a);
          }
        }
        if (brows) {
          auto c = at(0);
          const uint8_t* m = SampleClamp(*brows, c.first, c.second);
          if (m[3]) {
            float r = m[0] / 255.f, a = m[3] / 255.f;
            col = mix(col, Rgb{r * brow.r, r * brow.g, r * brow.b}, a);
          }
        }
        uint8_t* o = &out->rgba[(size_t(y) * S + x) * 4];
        o[0] = uint8_t(col.r);
        o[1] = uint8_t(col.g);
        o[2] = uint8_t(col.b);
      }
    }
  }
}

void Avatar::BindPose(Pose* pose) const {
  const auto& sk = *skeleton_;
  pose->translation.resize(sk.size());
  pose->rotation.assign(sk.size(), Quat());
  pose->face = {};
  for (size_t i = 0; i < sk.size(); ++i) {
    Vec3 p = sk[i].position;
    if (sk[i].parent >= 0) {
      const Vec3& q = sk[sk[i].parent].position;
      p = Vec3{p.x - q.x, p.y - q.y, p.z - q.z};
    }
    pose->translation[i] = p;
  }
}

void Avatar::Sample(const Clip& clip, double time, bool loop, Pose* pose) const {
  BindPose(pose);
  if (clip.avatar.empty()) return;
  size_t frames = clip.avatar.size();
  double f = time * clip.fps;
  if (loop) {
    f = std::fmod(f, double(frames));
    if (f < 0) f += frames;
  } else {
    f = std::min(std::max(f, 0.0), double(frames - 1));
  }
  size_t f0 = size_t(f);
  size_t f1 = f0 + 1 < frames ? f0 + 1 : (loop ? 0 : f0);
  float t = float(f - double(f0));
  size_t n = std::min(pose->translation.size(), clip.avatar[f0].size());
  for (size_t i = 0; i < n; ++i) {
    const BonePose& a = clip.avatar[f0][i];
    const BonePose& b = clip.avatar[f1][i];
    Vec3& p = pose->translation[i];
    p.x += a.translation.x + (b.translation.x - a.translation.x) * t;
    p.y += a.translation.y + (b.translation.y - a.translation.y) * t;
    p.z += a.translation.z + (b.translation.z - a.translation.z) * t;
    pose->rotation[i] = QuatSlerp(a.rotation, b.rotation, t);
  }
  if (f0 < clip.expressions.size()) pose->face = clip.expressions[f0];
}

}  // namespace avatar
}  // namespace ui
}  // namespace xe
