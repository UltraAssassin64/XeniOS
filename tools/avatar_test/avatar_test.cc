// Checks the C++ avatar decoders (src/xenia/ui/avatar) against a real
// $SystemUpdate folder and prints the numbers that
// tools/avatar_reference/test_vectors.py prints (branch claude/avatar-reference),
// plus whole-pack decode counts. Reads the inputs; writes only to [out_dir].
//
// usage: avatar_test <$SystemUpdate folder> [avatar_manifest.bin] [out_dir]

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "xenia/ui/avatar/avatar_compose.h"
#include "xenia/ui/avatar/avatar_data.h"
#include "xenia/ui/avatar/system_update.h"

using namespace xe::ui::avatar;
namespace fs = std::filesystem;

namespace {

bool ReadAll(const fs::path& path, std::vector<uint8_t>* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

// SHA-1, for the checksums the Python vectors print.
std::string Sha1(const uint8_t* data, size_t size) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::vector<uint8_t> m(data, data + size);
  uint64_t bits = uint64_t(size) * 8;
  m.push_back(0x80);
  while (m.size() % 64 != 56) m.push_back(0);
  for (int i = 7; i >= 0; --i) m.push_back(uint8_t(bits >> (8 * i)));
  auto rol = [](uint32_t v, int s) { return (v << s) | (v >> (32 - s)); };
  for (size_t c = 0; c < m.size(); c += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = (uint32_t(m[c + 4 * i]) << 24) | (uint32_t(m[c + 4 * i + 1]) << 16) |
             (uint32_t(m[c + 4 * i + 2]) << 8) | m[c + 4 * i + 3];
    }
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      uint32_t f, k;
      if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999; }
      else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1; }
      else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDC; }
      else { f = b ^ cc ^ d; k = 0xCA62C1D6; }
      uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = cc; cc = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e;
  }
  char out[41];
  for (int i = 0; i < 5; ++i) std::snprintf(out + 8 * i, 9, "%08x", h[i]);
  return out;
}

void WriteTga(const fs::path& path, const Image& img) {
  std::ofstream f(path, std::ios::binary);
  uint8_t hdr[18] = {};
  hdr[2] = 2;
  hdr[12] = uint8_t(img.width);
  hdr[13] = uint8_t(img.width >> 8);
  hdr[14] = uint8_t(img.height);
  hdr[15] = uint8_t(img.height >> 8);
  hdr[16] = 32;
  hdr[17] = 0x28;  // Top-left origin, 8 alpha bits.
  f.write(reinterpret_cast<char*>(hdr), 18);
  for (size_t i = 0; i < size_t(img.width) * img.height; ++i) {
    const uint8_t* p = &img.rgba[i * 4];
    uint8_t bgra[4] = {p[2], p[1], p[0], p[3]};
    f.write(reinterpret_cast<char*>(bgra), 4);
  }
}

// CPU skinning of the posed avatar into an OBJ, for a quick visual check.
void WriteObj(const fs::path& dir, const std::string& stem, Avatar& avatar, const Pose& pose) {
  const auto& sk = avatar.skeleton();
  std::vector<Vec3> wp(sk.size());
  std::vector<Quat> wq(sk.size());
  for (size_t i = 0; i < sk.size(); ++i) {
    if (sk[i].parent < 0) {
      wp[i] = pose.translation[i];
      wq[i] = pose.rotation[i];
    } else {
      Vec3 r = QuatRotate(wq[sk[i].parent], pose.translation[i]);
      const Vec3& pp = wp[sk[i].parent];
      wp[i] = Vec3{pp.x + r.x, pp.y + r.y, pp.z + r.z};
      wq[i] = QuatMul(wq[sk[i].parent], pose.rotation[i]);
    }
  }
  std::ofstream obj(dir / (stem + ".obj"));
  std::ofstream mtl(dir / (stem + ".mtl"));
  obj << "mtllib " << stem << ".mtl\n";
  size_t base = 1;
  for (size_t p = 0; p < avatar.parts().size(); ++p) {
    const Part& part = avatar.parts()[p];
    std::string tex = stem + "_part" + std::to_string(p) + ".tga";
    Image img = part.head ? avatar.HeadTexture(p, avatar.FaceFor(p, pose.face)) : part.texture;
    WriteTga(dir / tex, img);
    mtl << "newmtl m" << p << "\nKd 1 1 1\nmap_Kd " << tex << "\n";
    obj << "o part" << p << "\nusemtl m" << p << "\n";
    for (const Vertex& v : part.vertices) {
      Vec3 acc;
      for (int k = 0; k < 4; ++k) {
        float w = ((v.weights >> (8 * k)) & 255) / 255.0f;
        if (!w) continue;
        uint32_t b = (v.bones >> (8 * k)) & 255;
        if (b >= sk.size()) continue;
        const Vec3& bw = avatar.bind_world()[b];
        Vec3 r = QuatRotate(wq[b], Vec3{v.position.x - bw.x, v.position.y - bw.y,
                                        v.position.z - bw.z});
        acc.x += w * (wp[b].x + r.x);
        acc.y += w * (wp[b].y + r.y);
        acc.z += w * (wp[b].z + r.z);
      }
      obj << "v " << acc.x << " " << acc.y << " " << acc.z << "\n";
    }
    for (const Vertex& v : part.vertices) {
      obj << "vt " << HalfToFloat(v.uv[part.uv_set * 2]) << " "
          << 1.0f - HalfToFloat(v.uv[part.uv_set * 2 + 1]) << "\n";
    }
    for (size_t i = 0; i + 2 < part.indices.size(); i += 3) {
      obj << "f";
      for (int k = 0; k < 3; ++k) {
        size_t n = base + part.indices[i + k];
        obj << " " << n << "/" << n;
      }
      obj << "\n";
    }
    base += part.vertices.size();
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: avatar_test <$SystemUpdate folder> [manifest.bin] [out_dir]\n");
    return 2;
  }
  fs::path su = fs::u8path(argv[1]);
  int failures = 0;

  std::vector<uint8_t> package;
  if (!ReadAll(su / "FFFE07DF00000002", &package)) {
    std::printf("FFFE07DF00000002 not found\n");
    return 1;
  }
  Stfs stfs;
  if (!stfs.Open(&package)) {
    std::printf("STFS open failed\n");
    return 1;
  }
  std::printf("[stfs] FFFE07DF00000002 files:");
  for (const auto& e : stfs.entries()) {
    if (!e.directory) std::printf(" %s", e.name.c_str());
  }
  std::printf("\n");
  std::vector<uint8_t> toc_bytes;
  const Stfs::Entry* te = stfs.Find("AvatarAssetPack.toc");
  if (!te || !stfs.Read(*te, &toc_bytes)) {
    std::printf("TOC read failed\n");
    return 1;
  }
  std::printf("[toc] size %zu sha1 %s\n", toc_bytes.size(),
              Sha1(toc_bytes.data(), toc_bytes.size()).c_str());
  uint32_t langs = toc_bytes.size() > 0x2C
                       ? (uint32_t(toc_bytes[0x28]) << 24 | uint32_t(toc_bytes[0x29]) << 16 |
                          uint32_t(toc_bytes[0x2A]) << 8 | toc_bytes[0x2B])
                       : 0;
  Toc toc;
  std::string error;
  if (!toc.Load(toc_bytes, &error)) {
    std::printf("TOC load failed: %s\n", error.c_str());
    return 1;
  }
  size_t items = 0, blobs = 0;
  for (const auto& r : toc.records()) {
    items += !r.data_only;
    blobs += r.offset != 0;
  }
  std::printf("[toc] version %u records %zu languages %u named items %zu data-only %zu blobs %zu\n",
              toc.version(), toc.records().size(), langs, items,
              toc.records().size() - items, blobs);

  auto blob = [&](const char* name, const uint8_t** d, size_t* s) {
    int i = toc.Find(name);
    return i >= 0 && toc.Blob(size_t(i), d, s);
  };

  if (argc > 2) {
    std::vector<uint8_t> man;
    Manifest manifest;
    if (ReadAll(fs::u8path(argv[2]), &man) && ParseManifest(man.data(), man.size(), &manifest)) {
      size_t ok = 0;
      std::printf("[manifest] items:");
      for (const auto& it : manifest.items) {
        bool match = it.index < toc.records().size() && toc.records()[it.index].mask == it.mask;
        ok += match;
        std::printf(" '%s'", it.index < toc.records().size()
                                 ? toc.records()[it.index].name.c_str() : "?");
      }
      std::printf("\n[manifest] asset ids %zu mask matches %zu\n", manifest.items.size(), ok);
      std::printf("[manifest] colours @0xFC:");
      for (uint32_t c : manifest.colors) std::printf(" %08x", c);
      std::printf("\n");
    } else {
      std::printf("[manifest] could not read\n");
    }
  }

  // Wave clip.
  const uint8_t* d;
  size_t s;
  if (blob("Animation Generic Wave", &d, &s)) {
    Clip clip;
    if (DecodeClip(d, s, &clip, &error)) {
      double q[4] = {}, t[3] = {};
      for (const auto& b : clip.avatar[0]) {
        q[0] += b.rotation.x; q[1] += b.rotation.y; q[2] += b.rotation.z; q[3] += b.rotation.w;
        t[0] += b.translation.x; t[1] += b.translation.y; t[2] += b.translation.z;
      }
      double worst = 0;
      for (const auto& f : clip.avatar) {
        for (const auto& b : f) {
          const Quat& r = b.rotation;
          worst = std::max(worst, std::fabs(std::sqrt(double(r.x) * r.x + double(r.y) * r.y +
                                                       double(r.z) * r.z + double(r.w) * r.w) - 1));
        }
      }
      std::printf("[clip Wave] frames %u fps %.4f bones %zu bits/frame %u end byte 0x%zx\n",
                  clip.frames, clip.fps, clip.avatar[0].size(), clip.bits_per_frame,
                  clip.end_byte);
      std::printf("[clip Wave] frame0 sum(qx,qy,qz,qw) = (%.6f, %.6f, %.6f, %.6f)  sum(T) = (%.6f, %.6f, %.6f)\n",
                  q[0], q[1], q[2], q[3], t[0], t[1], t[2]);
      std::printf("[clip Wave] max |q|-1 over all frames: %.2e (float32)\n", worst);
      std::printf("[clip Wave] expression frames %zu, prop bones %zu\n", clip.expressions.size(),
                  clip.prop.empty() ? size_t(0) : clip.prop[0].size());
    } else {
      std::printf("[clip Wave] decode failed: %s\n", error.c_str());
      ++failures;
    }
  }

  for (const char* name : {"MaleBody", "Head", "Male Suit and Tie"}) {
    if (!blob(name, &d, &s)) {
      std::printf("[mesh %s] not found\n", name);
      ++failures;
      continue;
    }
    std::vector<StrbBlock> blocks;
    WalkStrb(d, s, &blocks);
    std::printf("[mesh %s] blocks [", name);
    for (size_t i = 0; i < blocks.size(); ++i) std::printf("%s%u", i ? ", " : "", blocks[i].type);
    std::printf("]");
    for (const auto& b : blocks) {
      if (b.type != 3) continue;
      std::vector<uint8_t> u;
      Mesh mesh;
      if (!Unchunk(d + b.data, b.size, &u) || !DecodeMesh(u, &mesh, &error)) {
        std::printf(" decode failed: %s\n", error.c_str());
        ++failures;
        break;
      }
      std::printf(" payload %zu sha1 %.16s\n", u.size(), Sha1(u.data(), u.size()).c_str());
      for (size_t si = 0; si < mesh.submeshes.size(); ++si) {
        const auto& sm = mesh.submeshes[si];
        double p[3] = {};
        std::vector<uint32_t> sums;
        for (const auto& v : sm.vertices) {
          p[0] += v.position.x; p[1] += v.position.y; p[2] += v.position.z;
          uint32_t w = 0;
          for (int k = 0; k < 4; ++k) w += (v.weights >> (8 * k)) & 255;
          if (std::find(sums.begin(), sums.end(), w) == sums.end()) sums.push_back(w);
        }
        std::printf("   submesh %zu: fmt %u stride 0x%X verts %zu tris %zu indices %zu weight sums [",
                    si, sm.format, sm.stride, sm.vertices.size(), sm.indices.size() / 3,
                    sm.indices.size());
        for (size_t k = 0; k < sums.size(); ++k) std::printf("%s%u", k ? ", " : "", sums[k]);
        std::printf("] pos-sum (%.4f, %.4f, %.4f)\n", p[0], p[1], p[2]);
      }
      std::printf("   textures:");
      for (const auto& t : mesh.textures) {
        std::printf(" (%u, %u, fmt 0x%X, slices %u, %s)", t.width, t.height, t.format, t.count,
                    t.empty ? "empty" : "data");
      }
      std::printf("\n");
    }
  }

  // Whole pack: every mesh, face texture, patch and clip must decode.
  size_t meshes = 0, mesh_fail = 0, faces = 0, face_fail = 0, patches = 0, patch_fail = 0,
         clips = 0, clip_fail = 0;
  for (size_t i = 0; i + 1 < toc.records().size(); ++i) {
    if (!toc.Blob(i, &d, &s)) continue;
    std::vector<StrbBlock> blocks;
    if (!WalkStrb(d, s, &blocks)) continue;
    const auto& rec = toc.records()[i];
    if (!rec.data_only && (rec.mask & kMaskAnimation)) {
      Clip clip;
      bool has_clip = false;
      for (const auto& b : blocks) has_clip |= b.type == 1;
      if (has_clip) {
        ++clips;
        if (!DecodeClip(d, s, &clip, &error)) {
          ++clip_fail;
          std::printf("  clip fail %zu '%s': %s\n", i, rec.name.c_str(), error.c_str());
        }
      }
    }
    for (const auto& b : blocks) {
      std::vector<uint8_t> u;
      if (b.type == 3) {
        ++meshes;
        Mesh mesh;
        if (!Unchunk(d + b.data, b.size, &u) || !DecodeMesh(u, &mesh, &error)) {
          ++mesh_fail;
          std::printf("  mesh fail %zu '%s': %s\n", i, rec.name.c_str(), error.c_str());
        }
      } else if (b.type == 2) {
        ++faces;
        Texture t;
        std::vector<uint8_t> rgba;
        if (!Unchunk(d + b.data, b.size, &u) || !DecodeFaceTexture(u, &t) ||
            (!t.empty && !DecodeTexture(t, 0, &rgba))) {
          ++face_fail;
          std::printf("  face fail %zu '%s'\n", i, rec.name.c_str());
        }
      } else if (b.type == 4) {
        ++patches;
        std::vector<PatchEntry> e;
        if (!DecodePatch(d + b.data, b.size, &e)) {
          ++patch_fail;
          std::printf("  patch fail %zu '%s'\n", i, rec.name.c_str());
        }
      }
    }
  }
  std::printf("[pack] meshes %zu (failed %zu) face textures %zu (failed %zu) patches %zu (failed %zu) clips %zu (failed %zu)\n",
              meshes, mesh_fail, faces, face_fail, patches, patch_fail, clips, clip_fail);
  failures += int(mesh_fail + face_fail + patch_fail + clip_fail);

  if (argc > 3) {
    fs::path out = fs::u8path(argv[3]);
    fs::path imported = out / "system_update";
    SystemUpdateReader reader = [&](const std::string& name, std::vector<uint8_t>* data) {
      return ReadAll(su / name, data);
    };
    SystemUpdateInfo info;
    if (!ImportSystemUpdate(reader, imported.u8string(), &info, &error)) {
      std::printf("[import] failed: %s\n", error.c_str());
      return 1;
    }
    std::printf("[import] dash %s records %zu clips %zu dashpack files %zu bootanim %s\n",
                FormatXexVersion(info.dash_version).c_str(), info.toc_records, info.clips,
                info.dashpack_files, info.has_bootanim ? "yes" : "no");
    AssetLibrary lib;
    if (!lib.Open(imported.u8string(), &error)) {
      std::printf("[library] %s\n", error.c_str());
      return 1;
    }
    const Bone& b1 = lib.skeleton()[1];
    std::printf("[skeleton] bones %zu bone1 parent %d pos (%.4f, %.4f, %.4f)\n",
                lib.skeleton().size(), b1.parent, b1.position.x, b1.position.y, b1.position.z);
    size_t dp = 0, dp_fail = 0;
    for (const auto& e : fs::directory_iterator(imported / "dashpack")) {
      std::string n = e.path().filename().u8string();
      if (n.rfind("Sleep", 0) != 0) continue;
      Clip c;
      ++dp;
      if (!lib.LoadDashPackClip(n, &c)) {
        ++dp_fail;
        std::printf("  dashpack clip fail %s\n", n.c_str());
      }
    }
    std::printf("[dashpack] sleep clips %zu (failed %zu)\n", dp, dp_fail);
    failures += int(dp_fail);
    if (argc > 2) {
      std::vector<uint8_t> man;
      Manifest manifest;
      Avatar avatar;
      if (ReadAll(fs::u8path(argv[2]), &man) &&
          ParseManifest(man.data(), man.size(), &manifest) &&
          avatar.Build(lib, manifest, &error)) {
        std::printf("[avatar] parts %zu:", avatar.parts().size());
        for (const auto& p : avatar.parts()) {
          std::printf(" '%s'%s(%zu v, %zu t)", p.name.c_str(),
                      p.head ? (p.left ? "[head L]" : "[head R]") : "", p.vertices.size(),
                      p.indices.size() / 3);
        }
        std::printf("\n");
        Pose pose;
        avatar.BindPose(&pose);
        WriteObj(out, "avatar_bind", avatar, pose);
        Clip wave;
        if (lib.LoadClip("Animation Generic Wave", &wave)) {
          avatar.Sample(wave, 30 / wave.fps, false, &pose);
          WriteObj(out, "avatar_wave_f30", avatar, pose);
        }
        std::printf("[avatar] wrote OBJ/TGA files to %s\n", out.u8string().c_str());
      } else {
        std::printf("[avatar] build failed: %s\n", error.c_str());
        ++failures;
      }
    }
  }
  std::printf(failures ? "RESULT: %d failure(s)\n" : "RESULT: all decoded\n", failures);
  return failures ? 1 : 0;
}
