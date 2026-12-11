/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Compiled under MRC (manual reference counting), like the rest of the iOS
// app.

#import "xenia/ui/avatar/avatar_view_ios.h"

#import <QuartzCore/QuartzCore.h>
#import <SceneKit/SceneKit.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "xenia/cpu/lzx.h"
#include "xenia/ui/avatar/avatar_compose.h"
#include "xenia/ui/avatar/avatar_data.h"
#include "xenia/ui/avatar/system_update.h"

namespace avatar = xe::ui::avatar;

namespace xe {
namespace ui {
namespace avatar {
bool LzxDecompress(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_size,
                   uint32_t window_bytes) {
  return lzx_decompress(src, src_size, dst, dst_size, window_bytes, nullptr, 0) == 0;
}
}  // namespace avatar
}  // namespace ui
}  // namespace xe

namespace {

std::mutex g_library_mutex;
std::shared_ptr<avatar::AssetLibrary> g_library;
bool g_library_failed = false;

dispatch_queue_t BuildQueue() {
  static dispatch_queue_t queue;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    queue = dispatch_queue_create("xenios.avatar.build", DISPATCH_QUEUE_SERIAL);
  });
  return queue;
}

// The imported asset pack, loaded once (on the build queue).
std::shared_ptr<avatar::AssetLibrary> Library() {
  std::lock_guard<std::mutex> lock(g_library_mutex);
  if (!g_library && !g_library_failed) {
    auto library = std::make_shared<avatar::AssetLibrary>();
    std::string error;
    if (library->Open([XeniaAvatarView systemUpdateDirectory].UTF8String, &error)) {
      g_library = library;
    } else {
      g_library_failed = true;
    }
  }
  return g_library;
}

UIImage* ImageFrom(const avatar::Image& image) {
  if (!image.width || !image.height || image.rgba.size() < size_t(image.width) * image.height * 4) {
    return nil;
  }
  NSData* data = [NSData dataWithBytes:image.rgba.data() length:image.rgba.size()];
  CGDataProviderRef provider = CGDataProviderCreateWithCFData((CFDataRef)data);
  CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
  CGImageRef cg = CGImageCreate(image.width, image.height, 8, 32, image.width * 4, space,
                                kCGBitmapByteOrderDefault | kCGImageAlphaLast, provider, nullptr,
                                false, kCGRenderingIntentDefault);
  CGColorSpaceRelease(space);
  CGDataProviderRelease(provider);
  if (!cg) {
    return nil;
  }
  UIImage* result = [UIImage imageWithCGImage:cg];
  CGImageRelease(cg);
  return result;
}

// What the build queue hands the view.
struct Built {
  std::shared_ptr<avatar::AssetLibrary> library;
  std::shared_ptr<avatar::Avatar> avatar;
  std::shared_ptr<avatar::Clip> idle, wave;
};

}  // namespace

@implementation XeniaAvatarView {
  SCNView* scene_view_;
  CADisplayLink* link_;
  uint64_t request_;
  std::shared_ptr<avatar::AssetLibrary> library_;
  std::shared_ptr<avatar::Avatar> avatar_;
  std::shared_ptr<avatar::Clip> idle_, wave_;
  NSMutableArray<SCNNode*>* bones_;
  // Head parts: (part index, material).
  std::vector<std::pair<size_t, SCNMaterial*>> heads_;
  std::vector<avatar::FaceKey> head_keys_;
  NSMutableDictionary<NSString*, UIImage*>* face_images_;
  CFTimeInterval clip_start_;
  BOOL waving_;
  void (^wave_done_)(void);
}

+ (NSString*)systemUpdateDirectory {
  NSURL* support = [[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory
                                                          inDomains:NSUserDomainMask]
                       .firstObject;
  return [[support.path stringByAppendingPathComponent:@"XeniOS"]
      stringByAppendingPathComponent:@"system_update"];
}

+ (BOOL)systemUpdateInstalled {
  return avatar::ReadSystemUpdateInfo([self systemUpdateDirectory].UTF8String, nullptr);
}

+ (NSString*)systemUpdateDescription {
  avatar::SystemUpdateInfo info;
  if (!avatar::ReadSystemUpdateInfo([self systemUpdateDirectory].UTF8String, &info)) {
    return nil;
  }
  NSNumberFormatter* f = [[[NSNumberFormatter alloc] init] autorelease];
  f.numberStyle = NSNumberFormatterDecimalStyle;
  return [NSString
      stringWithFormat:@"Dashboard %s: %@ records, %@ animations",
                       avatar::FormatXexVersion(info.dash_version).c_str(),
                       [f stringFromNumber:@(info.toc_records)], [f stringFromNumber:@(info.clips)]];
}

+ (void)reloadLibrary {
  std::lock_guard<std::mutex> lock(g_library_mutex);
  g_library.reset();
  g_library_failed = false;
}

- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    self.backgroundColor = [UIColor clearColor];
    self.userInteractionEnabled = NO;
    scene_view_ = [[SCNView alloc] initWithFrame:self.bounds options:nil];
    scene_view_.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    scene_view_.backgroundColor = [UIColor clearColor];
    scene_view_.antialiasingMode = SCNAntialiasingModeMultisampling4X;
    scene_view_.preferredFramesPerSecond = 60;
    scene_view_.rendersContinuously = YES;
    scene_view_.hidden = YES;
    [self addSubview:scene_view_];
    bones_ = [[NSMutableArray alloc] init];
    face_images_ = [[NSMutableDictionary alloc] init];
  }
  return self;
}

- (void)dealloc {
  [link_ invalidate];
  [link_ release];
  [scene_view_ release];
  [bones_ release];
  [face_images_ release];
  [wave_done_ release];
  [super dealloc];
}

- (BOOL)hasAvatar {
  return avatar_ != nullptr;
}

- (void)setPaused:(BOOL)paused {
  _paused = paused;
  link_.paused = paused || !avatar_;
  scene_view_.rendersContinuously = !paused;
}

- (void)willMoveToWindow:(UIWindow*)window {
  [super willMoveToWindow:window];
  if (!window) {
    [link_ invalidate];
    [link_ release];
    link_ = nil;
  }
}

- (void)didMoveToWindow {
  [super didMoveToWindow];
  if (self.window && avatar_) {
    [self startLink];
  }
}

- (void)startLink {
  if (link_) {
    return;
  }
  // The link retains its target; it is invalidated as the view leaves the
  // window.
  link_ = [[CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)] retain];
  link_.preferredFramesPerSecond = 60;
  link_.paused = self.paused;
  [link_ addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
}

- (void)clear {
  avatar_.reset();
  idle_.reset();
  wave_.reset();
  library_.reset();
  heads_.clear();
  head_keys_.clear();
  [bones_ removeAllObjects];
  [face_images_ removeAllObjects];
  scene_view_.scene = nil;
  scene_view_.hidden = YES;
  link_.paused = YES;
  [self finishWave];
}

- (void)showManifest:(NSData*)manifest completion:(void (^)(BOOL shown))completion {
  const uint64_t request = ++request_;
  void (^done)(BOOL) = [[completion copy] autorelease];
  if (!manifest.length || ![XeniaAvatarView systemUpdateInstalled]) {
    [self clear];
    if (done) {
      done(NO);
    }
    return;
  }
  std::vector<uint8_t> bytes((const uint8_t*)manifest.bytes,
                             (const uint8_t*)manifest.bytes + manifest.length);
  [self retain];
  [done retain];
  dispatch_async(BuildQueue(), ^{
    auto built = std::make_shared<Built>();
    built->library = Library();
    avatar::Manifest parsed;
    if (built->library && avatar::ParseManifest(bytes.data(), bytes.size(), &parsed)) {
      auto a = std::make_shared<avatar::Avatar>();
      std::string error;
      if (a->Build(*built->library, parsed, &error)) {
        built->avatar = a;
        auto idle = std::make_shared<avatar::Clip>();
        for (const char* name : {"Generic Idle", "Generic Stand"}) {
          if (built->library->LoadClip(name, idle.get())) {
            built->idle = idle;
            break;
          }
        }
        auto wave = std::make_shared<avatar::Clip>();
        if (built->library->LoadClip("Animation Generic Wave", wave.get())) {
          built->wave = wave;
        }
      } else {
        NSLog(@"XeniOS: avatar build failed: %s", error.c_str());
      }
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      if (request == request_) {
        if (built->avatar) {
          [self install:*built];
        } else {
          [self clear];
        }
        if (done) {
          done(built->avatar != nullptr);
        }
      }
      [done release];
      [self release];
    });
  });
}

- (void)install:(const Built&)built {
  [self clear];
  library_ = built.library;
  avatar_ = built.avatar;
  idle_ = built.idle;
  wave_ = built.wave;
  avatar::Avatar& a = *avatar_;
  const auto& skeleton = a.skeleton();

  SCNScene* scene = [SCNScene scene];
  SCNNode* root = [SCNNode node];
  [scene.rootNode addChildNode:root];
  avatar::Pose bind;
  a.BindPose(&bind);
  NSMutableArray<NSValue*>* inverse = [NSMutableArray array];
  for (size_t i = 0; i < skeleton.size(); ++i) {
    SCNNode* bone = [SCNNode node];
    bone.simdPosition = simd_make_float3(bind.translation[i].x, bind.translation[i].y,
                                         bind.translation[i].z);
    SCNNode* parent = skeleton[i].parent >= 0 ? bones_[skeleton[i].parent] : root;
    [parent addChildNode:bone];
    [bones_ addObject:bone];
    const avatar::Vec3& w = a.bind_world()[i];
    [inverse addObject:[NSValue valueWithSCNMatrix4:SCNMatrix4MakeTranslation(-w.x, -w.y, -w.z)]];
  }

  float min_y = 1e9f, max_y = -1e9f;
  for (size_t p = 0; p < a.parts().size(); ++p) {
    const avatar::Part& part = a.parts()[p];
    const size_t n = part.vertices.size();
    if (!n || part.indices.empty()) {
      continue;
    }
    std::vector<float> pos(n * 3), nrm(n * 3), uv(n * 2), weights(n * 4);
    std::vector<uint16_t> joints(n * 4);
    for (size_t i = 0; i < n; ++i) {
      const avatar::Vertex& v = part.vertices[i];
      pos[i * 3] = v.position.x;
      pos[i * 3 + 1] = v.position.y;
      pos[i * 3 + 2] = v.position.z;
      min_y = std::min(min_y, v.position.y);
      max_y = std::max(max_y, v.position.y);
      avatar::Vec3 nv = avatar::DecodeNormal(v.normal);
      float len = std::sqrt(nv.x * nv.x + nv.y * nv.y + nv.z * nv.z);
      if (len < 1e-6f) {
        len = 1;
      }
      nrm[i * 3] = nv.x / len;
      nrm[i * 3 + 1] = nv.y / len;
      nrm[i * 3 + 2] = nv.z / len;
      uint32_t set = std::min<uint32_t>(part.uv_set, 5);
      uv[i * 2] = avatar::HalfToFloat(v.uv[set * 2]);
      uv[i * 2 + 1] = avatar::HalfToFloat(v.uv[set * 2 + 1]);
      float sum = 0;
      for (int k = 0; k < 4; ++k) {
        sum += (v.weights >> (8 * k)) & 255;
      }
      for (int k = 0; k < 4; ++k) {
        uint32_t w = (v.weights >> (8 * k)) & 255;
        uint32_t b = (v.bones >> (8 * k)) & 255;
        weights[i * 4 + k] = sum > 0 ? w / sum : (k == 0 ? 1.f : 0.f);
        joints[i * 4 + k] = (w && b < skeleton.size()) ? uint16_t(b) : 0;
      }
    }
    auto source = [](const void* data, size_t bytes, SCNGeometrySourceSemantic semantic,
                     NSInteger count, NSInteger components, BOOL is_float, NSInteger size) {
      return [SCNGeometrySource geometrySourceWithData:[NSData dataWithBytes:data length:bytes]
                                              semantic:semantic
                                           vectorCount:count
                                       floatComponents:is_float
                                   componentsPerVector:components
                                     bytesPerComponent:size
                                            dataOffset:0
                                            dataStride:components * size];
    };
    NSArray* sources = @[
      source(pos.data(), pos.size() * 4, SCNGeometrySourceSemanticVertex, n, 3, YES, 4),
      source(nrm.data(), nrm.size() * 4, SCNGeometrySourceSemanticNormal, n, 3, YES, 4),
      source(uv.data(), uv.size() * 4, SCNGeometrySourceSemanticTexcoord, n, 2, YES, 4),
    ];
    NSData* index_data = [NSData dataWithBytes:part.indices.data()
                                        length:part.indices.size() * 4];
    SCNGeometryElement* element =
        [SCNGeometryElement geometryElementWithData:index_data
                                      primitiveType:SCNGeometryPrimitiveTypeTriangles
                                     primitiveCount:part.indices.size() / 3
                                      bytesPerIndex:4];
    SCNGeometry* geometry = [SCNGeometry geometryWithSources:sources elements:@[ element ]];
    SCNMaterial* material = [SCNMaterial material];
    material.lightingModelName = SCNLightingModelLambert;
    material.doubleSided = YES;
    material.diffuse.contents = ImageFrom(part.texture);
    material.diffuse.wrapS = SCNWrapModeRepeat;
    material.diffuse.wrapT = SCNWrapModeRepeat;
    geometry.materials = @[ material ];
    SCNNode* node = [SCNNode nodeWithGeometry:geometry];
    SCNGeometrySource* weight_source =
        source(weights.data(), weights.size() * 4, SCNGeometrySourceSemanticBoneWeights, n, 4,
               YES, 4);
    SCNGeometrySource* joint_source =
        source(joints.data(), joints.size() * 2, SCNGeometrySourceSemanticBoneIndices, n, 4, NO,
               2);
    SCNSkinner* skinner = [SCNSkinner skinnerWithBaseGeometry:geometry
                                                        bones:bones_
                                    boneInverseBindTransforms:inverse
                                                  boneWeights:weight_source
                                                  boneIndices:joint_source];
    skinner.skeleton = bones_.firstObject;
    node.skinner = skinner;
    [root addChildNode:node];
    if (part.head) {
      heads_.emplace_back(p, material);
      head_keys_.push_back(avatar::FaceKey());
    }
  }

  // Camera on the whole avatar; it faces +z.
  if (min_y > max_y) {
    min_y = 0;
    max_y = 1.8f;
  }
  const float height = max_y - min_y;
  const float fov = 26.0f;
  SCNNode* camera = [SCNNode node];
  camera.camera = [SCNCamera camera];
  camera.camera.fieldOfView = fov;
  camera.camera.zNear = 0.05;
  camera.camera.zFar = 50;
  const float distance = height * 0.62f / std::tan(fov * 0.5f * float(M_PI) / 180.0f);
  camera.simdPosition = simd_make_float3(0, min_y + height * 0.52f, distance);
  [scene.rootNode addChildNode:camera];
  SCNNode* ambient = [SCNNode node];
  ambient.light = [SCNLight light];
  ambient.light.type = SCNLightTypeAmbient;
  ambient.light.intensity = 550;
  [scene.rootNode addChildNode:ambient];
  SCNNode* key = [SCNNode node];
  key.light = [SCNLight light];
  key.light.type = SCNLightTypeDirectional;
  key.light.intensity = 750;
  key.simdEulerAngles = simd_make_float3(-0.5f, 0.35f, 0);
  [scene.rootNode addChildNode:key];

  scene_view_.scene = scene;
  scene_view_.pointOfView = camera;
  scene_view_.hidden = NO;
  clip_start_ = CACurrentMediaTime();
  waving_ = NO;
  [self applyPose:0];
  if (self.window) {
    [self startLink];
  }
  link_.paused = self.paused;
}

- (void)waveWithCompletion:(void (^)(void))done {
  [self finishWave];
  if (!avatar_ || !wave_) {
    if (done) {
      done();
    }
    return;
  }
  wave_done_ = [done copy];
  waving_ = YES;
  clip_start_ = CACurrentMediaTime();
}

- (void)finishWave {
  waving_ = NO;
  void (^done)(void) = wave_done_;
  wave_done_ = nil;
  if (done) {
    done();
    [done release];
  }
}

- (void)tick:(CADisplayLink*)link {
  if (!avatar_) {
    return;
  }
  double t = CACurrentMediaTime() - clip_start_;
  if (waving_ && wave_ && t * wave_->fps >= double(wave_->frames - 1)) {
    clip_start_ = CACurrentMediaTime();
    t = 0;
    [self finishWave];
  }
  [self applyPose:t];
}

- (void)applyPose:(double)t {
  if (!avatar_) {
    return;
  }
  avatar::Pose pose;
  const avatar::Clip* clip = waving_ && wave_ ? wave_.get() : idle_.get();
  if (clip) {
    avatar_->Sample(*clip, t, !waving_, &pose);
  } else {
    avatar_->BindPose(&pose);
  }
  [SCNTransaction begin];
  [SCNTransaction setDisableActions:YES];
  const NSUInteger count = std::min<NSUInteger>(bones_.count, pose.translation.size());
  for (NSUInteger i = 0; i < count; ++i) {
    SCNNode* bone = bones_[i];
    const avatar::Vec3& p = pose.translation[i];
    const avatar::Quat& q = pose.rotation[i];
    bone.simdPosition = simd_make_float3(p.x, p.y, p.z);
    bone.simdOrientation = simd_quaternion(q.x, q.y, q.z, q.w);
  }
  for (size_t h = 0; h < heads_.size(); ++h) {
    const avatar::FaceKey key = avatar_->FaceFor(heads_[h].first, pose.face);
    if (key == head_keys_[h]) {
      continue;
    }
    head_keys_[h] = key;
    NSString* name = [NSString stringWithFormat:@"%zu:%u:%u:%u", heads_[h].first, key.mouth,
                                                key.brow, key.eye];
    UIImage* image = face_images_[name];
    if (!image) {
      image = ImageFrom(avatar_->HeadTexture(heads_[h].first, key));
      if (image) {
        face_images_[name] = image;
      }
    }
    if (image) {
      heads_[h].second.diffuse.contents = image;
    }
  }
  [SCNTransaction commit];
}

@end
