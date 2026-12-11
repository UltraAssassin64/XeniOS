/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_UI_AVATAR_AVATAR_COMPOSE_H_
#define XENIA_UI_AVATAR_AVATAR_COMPOSE_H_

// Builds a profile's avatar from its manifest and an imported system update:
// the parts it wears with their textures tinted, face shapes and hiding
// templates applied, the head's face layers baked per expression, plus the
// skeleton and clip sampling. Plain C++17.

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "xenia/ui/avatar/avatar_data.h"

namespace xe {
namespace ui {
namespace avatar {

struct Image {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> rgba;  // Row 0 is v = 0.
};

struct Part {
  std::string name;
  uint32_t mask = 0;
  uint32_t uv_set = 0;  // The UV set the texture uses.
  uint32_t stride = 0;  // Console vertex stride (patch offsets use it).
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  Image texture;
  // Head halves: the side's face layers are baked per expression.
  bool head = false;
  bool left = false;
};

// Face slice indices of one head half.
struct FaceKey {
  uint32_t mouth = 0, brow = 0, eye = 0;
  bool operator<(const FaceKey& o) const {
    return std::tie(mouth, brow, eye) < std::tie(o.mouth, o.brow, o.eye);
  }
  bool operator==(const FaceKey& o) const {
    return mouth == o.mouth && brow == o.brow && eye == o.eye;
  }
};

// Bone local transforms for one moment of a clip, relative to the parent.
struct Pose {
  std::vector<Vec3> translation;
  std::vector<Quat> rotation;
  std::array<uint32_t, 5> face = {};  // Mouth, brow L, brow R, eye L, eye R.
};

class AssetLibrary {
 public:
  // |dir| is an imported system update (see system_update.h).
  bool Open(const std::string& dir, std::string* error);
  const Toc& toc() const { return toc_; }
  const std::vector<Bone>& skeleton() const { return skeleton_; }
  // A clip by TOC record name, or the first animation record whose name
  // contains |name| when there is no exact match.
  bool LoadClip(const std::string& name, Clip* clip) const;
  // A clip from a DashPack bundle (e.g. "Sleep_Sheep_Loop.bin").
  bool LoadDashPackClip(const std::string& file, Clip* clip) const;
  std::vector<std::string> ClipNames() const;
  const std::string& dir() const { return dir_; }

 private:
  std::string dir_;
  Toc toc_;
  std::vector<Bone> skeleton_;
};

class Avatar {
 public:
  bool Build(const AssetLibrary& library, const Manifest& manifest,
             std::string* error);
  const std::vector<Part>& parts() const { return parts_; }
  const std::vector<Bone>& skeleton() const { return *skeleton_; }
  // The baked head texture of a head part for these face slices.
  const Image& HeadTexture(size_t part, const FaceKey& key);
  FaceKey FaceFor(size_t part, const std::array<uint32_t, 5>& face) const;
  // The pose of |clip| at |time| seconds, looping if |loop|.
  void Sample(const Clip& clip, double time, bool loop, Pose* pose) const;
  // The bind pose (no clip).
  void BindPose(Pose* pose) const;
  // World-space bind position of each bone (inverse bind = translate(-p)).
  const std::vector<Vec3>& bind_world() const { return bind_world_; }

 private:
  struct FaceLayer {
    std::vector<Image> slices;
  };
  void BakeHead(const Part& part, const FaceKey& key, Image* out) const;

  const std::vector<Bone>* skeleton_ = nullptr;
  std::vector<Vec3> bind_world_;
  std::vector<Part> parts_;
  std::array<uint32_t, 9> colors_ = {};
  FaceLayer eyes_, brows_, mouth_;
  std::map<std::pair<size_t, FaceKey>, Image> head_cache_;
};

}  // namespace avatar
}  // namespace ui
}  // namespace xe

#endif  // XENIA_UI_AVATAR_AVATAR_COMPOSE_H_
