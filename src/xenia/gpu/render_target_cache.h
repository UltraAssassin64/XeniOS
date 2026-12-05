/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_RENDER_TARGET_CACHE_H_
#define XENIA_GPU_RENDER_TARGET_CACHE_H_

#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include "third_party/fmt/include/fmt/format.h"
#include "xenia/base/assert.h"
#include "xenia/base/cvar.h"
#include "xenia/gpu/draw_extent_estimator.h"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/register_file.h"
#include "xenia/gpu/registers.h"
#include "xenia/gpu/shader.h"
#include "xenia/gpu/strip_merge.h"
#include "xenia/gpu/xenos.h"

DECLARE_bool(depth_transfer_not_equal_test);
DECLARE_bool(depth_float24_round);
DECLARE_bool(depth_float24_convert_in_pixel_shader);
DECLARE_bool(draw_resolution_scaled_texture_offsets);
DECLARE_bool(gamma_render_target_as_unorm16);
DECLARE_bool(msaa_samples_as_pixels);
DECLARE_bool(native_2x_msaa);
DECLARE_bool(native_stencil_value_output);
DECLARE_bool(snorm16_render_target_full_range);

namespace xe {
namespace gpu {

class RenderTargetCache {
 public:
  // High-level emulation logic implementation path.
  enum class Path {
    // Approximate method using conventional host render targets and copying
    // ("transferring ownership" of tiles) between render targets to support
    // aliasing.
    //
    // May be irreparably inaccurate, completely at the mercy of the host API's
    // fixed-function output-merger, primarily because it has to perform
    // blending - and when using a different pixel format, it will behave
    // differently (the most important factor here is the range - it's clamped
    // for normalized formats, but not for floating-point ones).
    //
    // On a Direct3D 11-level device, formats which can be mapped directly
    // (disregarding things like blending internal precision details):
    // - 8_8_8_8
    // - 2_10_10_10
    // - 32_FLOAT
    // - 32_32_FLOAT
    // - D24S8
    // Can be mapped directly, but require handling in shaders:
    // - D24FS8 with truncated SV_DepthLessEqual output (or SV_Depth, which is
    //   suboptimal, as it prevents early depth / stencil from working). To
    //   support bit-exact reinterpretation to and from D24F for unmodified
    //   areas using pixel shader depth output without unrestricted depth range,
    //   0...1 of the guest depth should be mapped to 0...0.5 on the host in the
    //   viewport and conversion.
    // Can be mapped directly, but not supporting rare edge cases:
    // - 16_16_FLOAT, k_16_16_16_16_FLOAT - the Xenos float16 doesn't have
    //   special values.
    // Significant differences:
    // - 8_8_8_8_GAMMA - the piecewise linear gamma precision distribution
    //   encoding is very different from sRGB. Linear space blending can be
    //   obtained by promoting to R16G16B16A16_UNORM, but for compact storage,
    //   conversion in pixel shader output may be done, though it results in
    //   incorrect blending, especially visible on decals in 4D5307E6. Emulating
    //   by replacing the encoding with sRGB for render target writes and
    //   resolved texture reads could work for some games, but certain games,
    //   such as 4541080F, perform piecewise gamma encoding calculations in
    //   their code, and that produces noticeably incorrect results if the
    //   encoding is changed in guest texture memory.
    // - 2_10_10_10_FLOAT - ranges significantly different than in float16, much
    //   smaller RGB range, and alpha is fixed-point and has only 2 bits.
    // - 16_16, 16_16_16_16 - has -32 to 32 range, not -1 to 1 - need either to
    //   truncate the range for blending to work correctly, or divide by 32 in
    //   shaders breaking multiplication in blending.
    kHostRenderTargets,

    // Custom output-merger implementation, with full per-pixel and per-sample
    // control, however, only available on hosts with raster-ordered writes from
    // pixel shaders.
    kPixelShaderInterlock,
  };

  // Pixel shader interlock implementation helpers.

  // Appended to the format in the format constant via bitwise OR.
  enum : uint32_t {
    kPSIColorFormatFlag_64bpp_Shift = xenos::kColorRenderTargetFormatBits,
    // Requires clamping of blending sources and factors.
    kPSIColorFormatFlag_FixedPointColor_Shift,
    kPSIColorFormatFlag_FixedPointAlpha_Shift,

    kPSIColorFormatFlag_64bpp = uint32_t(1) << kPSIColorFormatFlag_64bpp_Shift,
    kPSIColorFormatFlag_FixedPointColor =
        uint32_t(1) << kPSIColorFormatFlag_FixedPointColor_Shift,
    kPSIColorFormatFlag_FixedPointAlpha =
        uint32_t(1) << kPSIColorFormatFlag_FixedPointAlpha_Shift,
  };

  static constexpr uint32_t AddPSIColorFormatFlags(
      xenos::ColorRenderTargetFormat format) {
    uint32_t format_flags = uint32_t(format);
    if (format == xenos::ColorRenderTargetFormat::k_16_16_16_16 ||
        format == xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT ||
        format == xenos::ColorRenderTargetFormat::k_32_32_FLOAT) {
      format_flags |= kPSIColorFormatFlag_64bpp;
    }
    if (format == xenos::ColorRenderTargetFormat::k_8_8_8_8 ||
        format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA ||
        format == xenos::ColorRenderTargetFormat::k_2_10_10_10 ||
        format == xenos::ColorRenderTargetFormat::k_16_16 ||
        format == xenos::ColorRenderTargetFormat::k_16_16_16_16 ||
        format == xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10) {
      format_flags |= kPSIColorFormatFlag_FixedPointColor |
                      kPSIColorFormatFlag_FixedPointAlpha;
    } else if (format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT ||
               format == xenos::ColorRenderTargetFormat::
                             k_2_10_10_10_FLOAT_AS_16_16_16_16) {
      format_flags |= kPSIColorFormatFlag_FixedPointAlpha;
    }
    return format_flags;
  }

  static void GetPSIColorFormatInfo(xenos::ColorRenderTargetFormat format,
                                    uint32_t write_mask, float& clamp_rgb_low,
                                    float& clamp_alpha_low,
                                    float& clamp_rgb_high,
                                    float& clamp_alpha_high,
                                    uint32_t& keep_mask_low,
                                    uint32_t& keep_mask_high);

  virtual ~RenderTargetCache();

  virtual Path GetPath() const = 0;

  // Resolution scaling on the EDRAM side is performed by multiplying the EDRAM
  // tile size by the resolution scale.
  // Note: Only integer scaling factors are provided because fractional ones,
  // even with 0.5 granularity, cause significant issues in addition to the ones
  // already present with integer scaling. 1.5 (from 1280x720 to 1920x1080) may
  // be useful, but it would cause pixel coverage issues with odd dimensions of
  // screen-space geometry, most importantly 1x1 that is often the final step in
  // reduction algorithms such as average luminance computation in HDR. A
  // single-pixel quad, either 0...1 without half-pixel offset or 0.5...1.5 with
  // it (covers only the first pixel according the top-left rule), with 1.5x
  // resolution scaling, would become 0...1.5 (only the first pixel covered) or
  // 0.75...2.25 (only the second). The workaround used in Xenia for 2x and 3x
  // resolution scaling for filling the gap caused by the half-pixel offset
  // becoming whole-pixel - stretching the second column / row of pixels into
  // the first - will not work in this case, as for one-pixel primitives without
  // half-pixel offset (covering only the first pixel, but not the second, with
  // 1.5x), it will actually cause the pixel to be erased with 1.5x scaling. As
  // within one pass there can be geometry both with and without the half-pixel
  // offset (not only depending on PA_SU_VTX_CNTL::PIX_CENTER, but also with the
  // half-pixel offset possibly reverted manually), the emulator can't decide
  // whether the stretching workaround actually needs to be used. So, with 1.5x,
  // depending on how the game draws its screen-space effects and on whether the
  // workaround is used, in some cases, nothing will just be drawn to the first
  // pixel, while in other cases, the effect will be drawn to it, but the
  // stretching workaround will replace it with the undefined value in the
  // second pixel. Also, with 1.5x, rounding of integer coordinates becomes
  // complicated, also in part due to the half-pixel offset. Odd texture sizes
  // would need to be rounded down, as according to the top-left rule, a 1.5x1.5
  // quad at the 0 or 0.75 origin (after the scaling) will cover only 1 pixel -
  // so, if the resulting texture was 2x2 rather than 1x1, undefined pixels
  // would participate in filtering. However, 1x1 scissor rounded to 1x1, with
  // the half-pixel offset of vertices, would cause the entire 0.75...2.25 quad
  // to be discarded.
  uint32_t draw_resolution_scale_x() const { return draw_resolution_scale_x_; }
  uint32_t draw_resolution_scale_y() const { return draw_resolution_scale_y_; }
  bool IsDrawResolutionScaled() const {
    return draw_resolution_scale_x() > 1 || draw_resolution_scale_y() > 1;
  }

  // Virtual (both the common code and the implementation may do something
  // here), don't call from destructors (does work not needed for shutdown
  // also).
  virtual void ClearCache();

  virtual void BeginFrame();

  virtual bool Update(bool is_rasterization_done,
                      reg::RB_DEPTHCONTROL normalized_depth_control,
                      uint32_t normalized_color_mask,
                      const Shader& vertex_shader);

  // depth_clear_retarget_4x. For the next Update only: whether the draw is a
  // rasterized rectangle list with no pixel shader, memory export or
  // tessellation, counted by no occlusion query, which only the command
  // processor knows.
  void SetDepthClearRetargetCandidate(bool candidate) {
    depth_clear_retarget_candidate_ = candidate;
  }
  // clear_quad_skip_transfers. For the next Update only: whether the draw is
  // a rasterized rectangle list with no memory export or tessellation whose
  // pixel shader, if any, doesn't kill pixels, which only the command
  // processor knows, and whether that pixel shader writes depth.
  void SetClearQuadCandidate(bool candidate, bool pixel_shader_writes_depth) {
    clear_quad_candidate_ = candidate;
    clear_quad_pixel_shader_writes_depth_ = pixel_shader_writes_depth;
  }
  // Strip merge (strip_merge.h): Update runs the learning checks of the
  // render targets a tiling session's draws claim.
  void SetStripMerge(StripMerge* strip_merge) { strip_merge_ = strip_merge; }
  // Strip merge, called by the backend (StripMerge::Backend). Begin: draws at
  // the strip surface go to strip-merged render targets (RenderTargetKey::
  // strip_merged), band_count bands of band_tile_rows tile rows each, the
  // first band owning the first strip's tiles. Null if merging, else why not.
  const char* BeginStripMerge(uint32_t band_count, uint32_t band_tile_rows,
                              uint32_t pitch_tiles_at_32bpp,
                              xenos::MsaaSamples msaa_samples,
                              uint32_t frame_rows);
  // Band `band` of every strip-merged render target in the EDRAM ownership
  // becomes the EDRAM: it's copied into the ordinary twin, which takes its
  // place. With band_tile_rows nonzero (band > 0), only its first
  // band_tile_rows tile rows, band - 1 below them (a last strip the frame
  // clips leaves the rows past it as the strip before did). The later bands
  // stay in the strip-merged render targets: the next merged session's later
  // strips start from them (each band from its own state a session before,
  // instead of the previous band's: exact when every strip clears or
  // overwrites what it draws over). The backend has ended its passes.
  void EndStripMerge(uint32_t band, uint32_t band_tile_rows);
  // Strip `band` (not the last) of an unmerged session ended: what the render
  // targets at the strip surface hold of the EDRAM is copied into band
  // band + 1 of their strip-merged counterparts, what the next strip starts
  // with, for the first merged session. False if it can't be done. The
  // backend has ended its passes.
  bool SeedStripMergeCarry(uint32_t band, uint32_t band_count,
                           uint32_t band_tile_rows,
                           uint32_t pitch_tiles_at_32bpp,
                           xenos::MsaaSamples msaa_samples);
  // A strip-own resolve of the merged first strip, which covers the rows of
  // every strip down to this frame row; 0 otherwise. Its clear (if it
  // clears) covers the bands down to clear_bottom.
  void SetStripMergeResolveBottom(uint32_t bottom, uint32_t clear_bottom = 0) {
    strip_merge_resolve_bottom_ = bottom;
    strip_merge_resolve_clear_bottom_ = clear_bottom;
  }
  uint32_t strip_merge_resolve_bottom() const {
    return strip_merge_resolve_bottom_;
  }
  uint32_t strip_merge_resolve_clear_bottom() const {
    return strip_merge_resolve_clear_bottom_;
  }
  bool strip_merge_active() const { return strip_merge_active_; }
  // Whether the last Update wrote the draw's depth or stencil into the 1x or
  // 2x render target owning the tiles instead of binding the 4x view the guest
  // set up: the update changed nothing else, and the draw must not be drawn.
  bool last_update_depth_clear_retargeted() const {
    return last_update_depth_clear_retargeted_;
  }

  // Returns bits where 0 is whether a depth render target is currently bound on
  // the host and 1... are whether the same applies to color render targets, and
  // formats (resource formats, but if needed, with gamma taken into account) of
  // each.
  uint32_t GetLastUpdateBoundRenderTargets(
      uint32_t* depth_and_color_formats_out = nullptr) const;

  // The height, in guest pixels before resolution scaling, the last Update
  // estimated the draw uses (what the render targets' EDRAM ownership is
  // based on), or 0 if it didn't get to estimate it.
  uint32_t last_update_height_used() const { return last_update_height_used_; }

  // clear_quad_skip_transfers: the render targets (bit 0 depth and stencil,
  // 1 to 4 color) the last Update's draw overwrites in every sample of its
  // rows from 0 to last_update_clear_quad_rows (guest pixels) across the whole
  // surface width, 0 if it isn't such a rectangle.
  uint32_t last_update_clear_quad_overwrites() const {
    return last_update_clear_quad_overwrites_;
  }
  uint32_t last_update_clear_quad_rows() const {
    return last_update_clear_quad_rows_;
  }

  // msaa_samples_as_pixels: how many times (log2) draws to the render targets
  // the last Update bound are scaled horizontally and vertically, on top of
  // the resolution scale, because those render targets keep an MSAA surface's
  // samples as pixels - 1 and 1 at 4x MSAA, 0 and 1 at 2x, 0 and 0 otherwise.
  uint32_t last_update_samples_as_pixels_x_log2() const {
    return uint32_t(last_update_samples_as_pixels_ >= xenos::MsaaSamples::k4X);
  }
  uint32_t last_update_samples_as_pixels_y_log2() const {
    return uint32_t(last_update_samples_as_pixels_ >= xenos::MsaaSamples::k2X);
  }

  // Ownership transfers whose destination still held the range's contents
  // (nothing written to the range since that render target last owned it),
  // and how many of them skip_unchanged_render_target_transfers skipped,
  // since the last call; resets both.
  void TakeUnchangedTransferCounts(uint64_t& unchanged_out,
                                   uint64_t& skipped_out) {
    unchanged_out = unchanged_transfers_;
    skipped_out = skipped_transfers_;
    unchanged_transfers_ = 0;
    skipped_transfers_ = 0;
  }
  // Since the last call, resetting both: ownership changes whose copies were
  // skipped because the draw overwrote every sample of the tiles
  // (clear_quad_skip_transfers), and ranges filled with the constant a clear
  // left in them instead of copied (clear_quad_constant_fills).
  void TakeClearQuadCounts(uint64_t& skipped_out, uint64_t& filled_out) {
    skipped_out = clear_quad_skipped_transfers_;
    filled_out = clear_quad_constant_fills_;
    clear_quad_skipped_transfers_ = 0;
    clear_quad_constant_fills_ = 0;
  }

 protected:
  RenderTargetCache(const RegisterFile& register_file, const Memory& memory,
                    TraceWriter* trace_writer, uint32_t draw_resolution_scale_x,
                    uint32_t draw_resolution_scale_y)
      : register_file_(register_file),
        draw_resolution_scale_x_(draw_resolution_scale_x),
        draw_resolution_scale_y_(draw_resolution_scale_y),
        draw_extent_estimator_(register_file, memory, trace_writer) {
    assert_not_zero(draw_resolution_scale_x);
    assert_not_zero(draw_resolution_scale_y);
  }

  const RegisterFile& register_file() const { return register_file_; }

  virtual bool IsGammaFormatHostStorageSeparate() const = 0;

  // Whether the implementation scales draws by the sample grid when
  // msaa_samples_as_pixels is on.
  virtual bool SupportsMsaaSamplesAsPixels() const { return false; }

  // Call last in implementation-specific initialization (when things like path
  // are initialized by the implementation).
  void InitializeCommon();
  // May be called from the destructor, or from the implementation shutdown to
  // destroy all render targets before destroying what they depend on in the
  // implementation.
  void DestroyAllRenderTargets(bool shutting_down);
  // Call last in implementation-specific shutdown, also callable from the
  // destructor.
  void ShutdownCommon();

  // For host render targets, implemented via transfer of ownership of EDRAM
  // 80x16-sample tiles between host render targets. When a range is
  // transferred, its data is copied, bit-exactly from the guest's perspective
  // (when dangerous, such as because of non-propagated NaN, primarily in the
  // float16 case, by drawing to an integer view of the render target texture),
  // from the previous host render target to the new one, by drawing rectangles
  // with a pixel shader converting the previous host render target to a guest
  // bit pattern, reinterpreting it in the new format. If depth is emulated with
  // float32, this may lead to loss of data - specifically for depth, both guest
  // format ownership and float32 ownership are tracked, and to let color data
  // overwrite depth data, loading during ownership transfer is done from
  // intersections of the current guest ownership ranges and float32 ownership
  // ranges. Ownership transfer happens when a render target is needed - based
  // on the current viewport; or, if no viewport is available, ownership of the
  // rest of the EDRAM is transferred.

  union RenderTargetKey {
    uint32_t key;
    struct {
      uint32_t base_tiles : xenos::kEdramBaseTilesBits;  // 11
      // At 4x MSAA (2 horizontal samples), max. align(8192 * 2, 80) / 80 = 205.
      // For pitch at 64bpp, multiply by 2 (or use GetPitchTiles).
      uint32_t pitch_tiles_at_32bpp : 8;                          // 19
      xenos::MsaaSamples msaa_samples : xenos::kMsaaSamplesBits;  // 21
      uint32_t is_depth : 1;                                      // 22
      // Ignoring the blending precision.
      uint32_t resource_format : xenos::kRenderTargetFormatBits;  // 26
      // Strip merge (strip_merge.h): the render target holds every strip of
      // a merged predicated tiling session, a band of rows per strip, while
      // owning the first strip's tiles. Only while merging (EndStripMerge
      // moves its last band into its ordinary twin).
      uint32_t strip_merged : 1;  // 27
    };

    RenderTargetKey() : key(0) { static_assert_size(*this, sizeof(key)); }

    struct Hasher {
      size_t operator()(const RenderTargetKey& render_target_key) const {
        return std::hash<uint32_t>{}(render_target_key.key);
      }
    };
    bool operator==(const RenderTargetKey& other_key) const {
      return key == other_key.key;
    }
    bool operator!=(const RenderTargetKey& other_key) const {
      return !(*this == other_key);
    }

    bool IsEmpty() const {
      // Meaningless when pitch_tiles_at_32bpp == 0, but for comparison
      // purposes, only treat everything being 0 as a special case.
      return key == 0;
    }

    xenos::ColorRenderTargetFormat GetColorFormat() const {
      assert_false(is_depth);
      return xenos::ColorRenderTargetFormat(resource_format);
    }
    xenos::DepthRenderTargetFormat GetDepthFormat() const {
      assert_true(is_depth);
      return xenos::DepthRenderTargetFormat(resource_format);
    }
    bool Is64bpp() const {
      if (is_depth) {
        return false;
      }
      return xenos::IsColorRenderTargetFormat64bpp(GetColorFormat());
    }
    const char* GetFormatName() const {
      return is_depth ? xenos::GetDepthRenderTargetFormatName(GetDepthFormat())
                      : xenos::GetColorRenderTargetFormatName(GetColorFormat());
    }

    uint32_t GetPitchTiles() const {
      return pitch_tiles_at_32bpp << uint32_t(Is64bpp());
    }
    static constexpr uint32_t GetWidth(uint32_t pitch_tiles_at_32bpp,
                                       xenos::MsaaSamples msaa_samples) {
      return pitch_tiles_at_32bpp *
             (xenos::kEdramTileWidthSamples >>
              uint32_t(msaa_samples >= xenos::MsaaSamples::k4X));
    }
    uint32_t GetWidth() const {
      return GetWidth(pitch_tiles_at_32bpp, msaa_samples);
    }

    std::string GetDebugName() const {
      return fmt::format("RT @ {}t, <{}t>, {}xMSAA, {}{}", base_tiles,
                         GetPitchTiles(), uint32_t(1) << uint32_t(msaa_samples),
                         GetFormatName(), strip_merged ? ", strip merged" : "");
    }
  };

  class RenderTarget {
   public:
    virtual ~RenderTarget() = default;
    // Exclusive ownership, plus no point in moving (only allocated via new).
    RenderTarget(const RenderTarget& render_target) = delete;
    RenderTarget& operator=(const RenderTarget& render_target) = delete;
    RenderTarget(RenderTarget&& render_target) = delete;
    RenderTarget& operator=(RenderTarget&& render_target) = delete;
    RenderTargetKey key() const { return key_; }

   protected:
    RenderTarget(RenderTargetKey key) : key_(key) {}

   private:
    RenderTargetKey key_;
  };

  struct Transfer {
    uint32_t start_tiles;
    uint32_t end_tiles;
    RenderTarget* source;
    RenderTarget* host_depth_source;
    Transfer(uint32_t start_tiles, uint32_t end_tiles, RenderTarget* source,
             RenderTarget* host_depth_source)
        : start_tiles(start_tiles),
          end_tiles(end_tiles),
          source(source),
          host_depth_source(host_depth_source) {
      assert_true(start_tiles < end_tiles);
    }
    struct Rectangle {
      uint32_t x_pixels;
      uint32_t y_pixels;
      uint32_t width_pixels;
      uint32_t height_pixels;
    };
    static constexpr uint32_t kMaxRectanglesWithoutCutout = 3;
    static constexpr uint32_t kMaxCutoutBorderRectangles = 4;
    static constexpr uint32_t kMaxRectanglesWithCutout =
        kMaxRectanglesWithoutCutout * kMaxCutoutBorderRectangles;
    // Cutout can be specified for resolve clears - not to transfer areas that
    // will be cleared to a single value anyway.
    static uint32_t GetRangeRectangles(uint32_t start_tiles, uint32_t end_tiles,
                                       uint32_t base_tiles,
                                       uint32_t pitch_tiles,
                                       xenos::MsaaSamples msaa_samples,
                                       bool is_64bpp, Rectangle* rectangles_out,
                                       const Rectangle* cutout = nullptr);
    uint32_t GetRectangles(uint32_t base_tiles, uint32_t pitch_tiles,
                           xenos::MsaaSamples msaa_samples, bool is_64bpp,
                           Rectangle* rectangles_out,
                           const Rectangle* cutout = nullptr) const {
      return GetRangeRectangles(start_tiles, end_tiles, base_tiles, pitch_tiles,
                                msaa_samples, is_64bpp, rectangles_out, cutout);
    }
    bool AreSourcesSame(const Transfer& other_transfer) const {
      return source == other_transfer.source &&
             host_depth_source == other_transfer.host_depth_source;
    }

   private:
    static uint32_t AddRectangle(const Rectangle& rectangle,
                                 Rectangle* rectangles_out,
                                 const Rectangle* cutout = nullptr);
  };

  // clear_quad_constant_fills: EDRAM tiles a render target takes whose every
  // sample holds one guest 32-bit value (depth << 8 | stencil, as a depth
  // clear leaves it), to be written into the render target as a resolve clear
  // with that value (in both halves for a 64bpp one) instead of copied from
  // the previous owner.
  struct ConstantFill {
    uint32_t start_tiles;
    uint32_t end_tiles;
    uint32_t value;
    ConstantFill(uint32_t start_tiles, uint32_t end_tiles, uint32_t value)
        : start_tiles(start_tiles), end_tiles(end_tiles), value(value) {}
  };

  union HostDepthStoreRectangleConstant {
    uint32_t constant;
    struct {
      // - 1 because the maximum is 0x1FFF / 8, not 0x2000 / 8.
      uint32_t x_pixels_div_8 : xenos::kResolveSizeBits - 1 -
                                xenos::kResolveAlignmentPixelsLog2;
      uint32_t y_pixels_div_8 : xenos::kResolveSizeBits - 1 -
                                xenos::kResolveAlignmentPixelsLog2;
      uint32_t width_pixels_div_8_minus_1 : xenos::kResolveSizeBits - 1 -
                                            xenos::kResolveAlignmentPixelsLog2;
    };
    HostDepthStoreRectangleConstant() : constant(0) {
      static_assert_size(*this, sizeof(constant));
    }
  };

  union HostDepthStoreRenderTargetConstant {
    uint32_t constant;
    struct {
      uint32_t pitch_tiles : xenos::kEdramPitchTilesBits;
      uint32_t resolution_scale_x : 3;
      uint32_t resolution_scale_y : 3;
      // Whether 2x MSAA is supported natively rather than through 4x.
      uint32_t msaa_2x_supported : 1;
    };
    HostDepthStoreRenderTargetConstant() : constant(0) {
      static_assert_size(*this, sizeof(constant));
    }
  };

  struct HostDepthStoreConstants {
    HostDepthStoreRectangleConstant rectangle;
    HostDepthStoreRenderTargetConstant render_target;
  };

  struct ResolveCopyDumpRectangle {
    RenderTarget* render_target;
    // If rows == 1:
    //   Row row_first span:
    //     [row_first_start, row_last_end)
    // If rows > 1:
    //   Row row_first + row span:
    //     [row_first_start, row_length_used)
    //   Rows [row_first + 1, row_first + rows - 1) span:
    //     [row * pitch, row * pitch + row_length_used)
    //   Row row_first + rows - 1 span:
    //     [row * pitch, row * pitch + row_last_end)
    uint32_t row_first;
    uint32_t rows;
    uint32_t row_first_start;
    uint32_t row_last_end;
    ResolveCopyDumpRectangle(RenderTarget* render_target, uint32_t row_first,
                             uint32_t rows, uint32_t row_first_start,
                             uint32_t row_last_end)
        : render_target(render_target),
          row_first(row_first),
          rows(rows),
          row_first_start(row_first_start),
          row_last_end(row_last_end) {}
    struct Dispatch {
      // Base plus offset may exceed the EDRAM tile count in case of EDRAM
      // addressing wrapping.
      uint32_t offset;
      uint32_t width_tiles;
      uint32_t height_tiles;
    };
    static constexpr uint32_t kMaxDispatches = 3;
    uint32_t GetDispatches(uint32_t pitch_tiles, uint32_t row_length_used,
                           Dispatch* dispatches_out) const {
      if (!rows) {
        return 0;
      }
      // If the first and / or the last rows have the same X spans as the middle
      // part, merge them with it.
      uint32_t dispatch_count = 0;
      if (rows == 1 || row_first_start) {
        Dispatch& dispatch_first = dispatches_out[dispatch_count++];
        dispatch_first.offset = row_first * pitch_tiles + row_first_start;
        dispatch_first.width_tiles =
            (rows == 1 ? row_last_end : row_length_used) - row_first_start;
        dispatch_first.height_tiles = 1;
        if (rows == 1) {
          return dispatch_count;
        }
      }
      uint32_t mid_row_first = row_first + 1;
      uint32_t mid_rows = rows - 2;
      if (!row_first_start) {
        --mid_row_first;
        ++mid_rows;
      }
      if (row_last_end == row_length_used) {
        ++mid_rows;
      }
      if (mid_rows) {
        Dispatch& dispatch_mid = dispatches_out[dispatch_count++];
        dispatch_mid.offset = mid_row_first * pitch_tiles;
        dispatch_mid.width_tiles = row_length_used;
        dispatch_mid.height_tiles = mid_rows;
      }
      if (row_last_end != row_length_used) {
        Dispatch& dispatch_last = dispatches_out[dispatch_count++];
        dispatch_last.offset = (row_first + rows - 1) * pitch_tiles;
        dispatch_last.width_tiles = row_last_end;
        dispatch_last.height_tiles = 1;
      }
      return dispatch_count;
    }
  };

  virtual uint32_t GetMaxRenderTargetWidth() const = 0;
  virtual uint32_t GetMaxRenderTargetHeight() const = 0;

  // Returns the height of a render target that's needed and can be created,
  // taking guest and host limits into account. EDRAM base and 32bpp/64bpp are
  // not taken into account, the same height is used for all render targets even
  // if the implementation supports mixed-size render targets, so the
  // implementation can freely disable individual render targets and let the
  // other ones use the newly available space without restarting the whole
  // render pass (on Vulkan, the actually used height is specified in
  // VkFramebuffer).
  uint32_t GetRenderTargetHeight(uint32_t pitch_tiles_at_32bpp,
                                 xenos::MsaaSamples msaa_samples) const;

  virtual RenderTarget* CreateRenderTarget(RenderTargetKey key) = 0;

  // Whether depth buffer is encoded differently on the host, thus after
  // aliasing naively, precision may be lost - host depth must only be
  // overwritten if the new guest value is different than the current host depth
  // when converted to the guest format (this catches the usual case of
  // overwriting the depth buffer for clearing it mostly). 534507D6 intro
  // cutscene, for example, has a good example of corruption that happens if
  // this is not handled - the upper 1280x384 pixels are rendered in a very
  // "striped" way if the depth precision is lost (if this is made always return
  // false).
  virtual bool IsHostDepthEncodingDifferent(
      xenos::DepthRenderTargetFormat format) const = 0;

  // A rectangle writing constant depth, stencil or both through a 4x view of
  // tiles a 1x or 2x depth render target of the same format, base and pitch
  // owns, as a write to the owner.
  struct DepthClearRetarget {
    RenderTarget* owner = nullptr;
    // In the owner's pixels, every sample of them.
    Transfer::Rectangle rectangle = {};
    // The 24 guest depth bits every sample in the rectangle gets, and the
    // stencil bits under the write mask.
    bool write_depth = false;
    uint32_t guest_depth = 0;
    bool write_stencil = false;
    uint32_t stencil_value = 0;
    uint32_t stencil_write_mask = 0;
  };
  // Writes them, keeping what isn't written and everything outside the
  // rectangle. False if the backend can't right now: the draw is then done as
  // usual.
  virtual bool PerformDepthClearRetarget(const DepthClearRetarget& retarget) {
    return false;
  }

  void ResetAccumulatedRenderTargets() {
    are_accumulated_render_targets_valid_ = false;
  }
  RenderTarget* const* last_update_accumulated_render_targets() const {
    assert_true(GetPath() == Path::kHostRenderTargets);
    return last_update_accumulated_render_targets_;
  }

  const std::vector<Transfer>* last_update_transfers() const {
    assert_true(GetPath() == Path::kHostRenderTargets);
    return last_update_transfers_;
  }
  // Done by the backend along with last_update_transfers, if it supports them.
  const std::vector<ConstantFill>* last_update_constant_fills() const {
    assert_true(GetPath() == Path::kHostRenderTargets);
    return last_update_constant_fills_;
  }
  // Whether the backend performs last_update_constant_fills: without it, no
  // fills are made, and the ranges are copied as usual.
  virtual bool SupportsConstantFills() const { return false; }

  HostDepthStoreRenderTargetConstant GetHostDepthStoreRenderTargetConstant(
      uint32_t pitch_tiles, bool msaa_2x_supported) const {
    HostDepthStoreRenderTargetConstant constant;
    constant.pitch_tiles = pitch_tiles;
    // 3 bits for each.
    assert_true(draw_resolution_scale_x() <= 7);
    assert_true(draw_resolution_scale_y() <= 7);
    constant.resolution_scale_x = draw_resolution_scale_x();
    constant.resolution_scale_y = draw_resolution_scale_y();
    constant.msaa_2x_supported = uint32_t(msaa_2x_supported);
    return constant;
  }
  void GetHostDepthStoreRectangleInfo(
      const Transfer::Rectangle& transfer_rectangle,
      xenos::MsaaSamples msaa_samples,
      HostDepthStoreRectangleConstant& rectangle_constant_out,
      uint32_t& group_count_x_out, uint32_t& group_count_y_out) const;

  // Returns mappings between ranges within the specified tile rectangle (not
  // render target texture rectangle - textures may have any pitch they need)
  // from ResolveInfo::GetCopyEdramTileSpan and render targets owning them to
  // rectangles_out.
  void GetResolveCopyRectanglesToDump(
      uint32_t base, uint32_t row_length, uint32_t rows, uint32_t pitch,
      std::vector<ResolveCopyDumpRectangle>& rectangles_out) const;

  // Sets up the needed render targets and transfers to perform a clear in a
  // resolve operation via a host render target clear. resolve_info is expected
  // to be obtained via draw_util::GetResolveInfo. Returns whether any clears
  // need to be done (false in both empty and error cases).
  // TODO(Triang3l): Try to defer clears until the first draw in the next pass
  // (if it uses one or both render targets being cleared) for tile-based GPUs.
  bool PrepareHostRenderTargetsResolveClear(
      const draw_util::ResolveInfo& resolve_info,
      Transfer::Rectangle& clear_rectangle_out,
      RenderTarget*& depth_render_target_out,
      std::vector<Transfer>& depth_transfers_out,
      RenderTarget*& color_render_target_out,
      std::vector<Transfer>& color_transfers_out);

  // For restoring EDRAM contents from frame traces, obtains or creates a render
  // target at base 0 with of 1280 (only 1 sample and color because copying
  // between MSAA render targets and buffers is not possible in Direct3D 12, and
  // depth may require additional format conversions, not needed really) and
  // transfers ownership of the entire EDRAM to that render target. If a
  // full-EDRAM render target can't be created (for instance, due to size
  // limitations on the host), nullptr is returned.
  RenderTarget* PrepareFullEdram1280xRenderTargetForSnapshotRestoration(
      xenos::ColorRenderTargetFormat color_format);

  // For pixel shader interlock.

  virtual void RequestPixelShaderInterlockBarrier() {}

  // To be called by the implementation when interlocked writes to all of the
  // EDRAM memory are committed with a memory barrier.
  void PixelShaderInterlockFullEdramBarrierPlaced();

  // Strip merge: copies of rows between render targets of the same format,
  // sample count and EDRAM layout (a strip-merged render target and its
  // twin), each rectangle (in the render targets' pixels, unscaled) read
  // source_y_offset rows lower in the source and written dest_y_offset rows
  // lower in the destination. The backend has ended its passes. False if the
  // backend can't.
  struct StripMergeCopy {
    Transfer::Rectangle rectangle;
    uint32_t source_y_offset;
    uint32_t dest_y_offset;
  };
  virtual bool PerformStripMergeCopies(
      RenderTarget* source, RenderTarget* dest,
      const std::vector<StripMergeCopy>& copies) {
    return false;
  }
  // The band rows of strip-merged render targets of the key's MSAA, 0 if no
  // session has merged.
  uint32_t GetStripMergeBandRows(xenos::MsaaSamples msaa_samples) const {
    return strip_merge_band_tile_rows_ *
           (xenos::kEdramTileHeightSamples >>
            uint32_t(msaa_samples >= xenos::MsaaSamples::k2X));
  }
  uint32_t strip_merge_band_count() const { return strip_merge_band_count_; }

 private:
  const RegisterFile& register_file_;
  uint32_t draw_resolution_scale_x_;
  uint32_t draw_resolution_scale_y_;

  DrawExtentEstimator draw_extent_estimator_;
  uint32_t last_update_height_used_ = 0;
  StripMerge* strip_merge_ = nullptr;
  bool strip_merge_active_ = false;
  uint32_t strip_merge_band_count_ = 0;
  uint32_t strip_merge_band_tile_rows_ = 0;
  uint32_t strip_merge_resolve_bottom_ = 0;
  uint32_t strip_merge_resolve_clear_bottom_ = 0;
  // Strip merge: the copies of the rectangles of the tiles [start_tiles,
  // end_tiles) of a render target with the key's layout, from source_band of
  // a strip-merged render target (with source_band_tile_rows nonzero, only in
  // its first that many tile rows, source_band - 1 below them), into
  // dest_band.
  void AppendStripMergeCopies(RenderTargetKey key, uint32_t start_tiles,
                              uint32_t end_tiles, uint32_t source_band,
                              uint32_t source_band_tile_rows,
                              uint32_t dest_band,
                              std::vector<StripMergeCopy>& copies_out) const;
  // Replaces the key in every field of every ownership range, dropping what
  // the ranges keep about other copies and constants. Merges ranges left with
  // the same owners.
  void ReplaceOwnershipKey(RenderTargetKey key, RenderTargetKey replacement);
  // A strip-own resolve of the merged first strip
  // (strip_merge_resolve_bottom_): one rectangle, rows past the first band
  // reading the strip-merged render target's later bands. False if the resolve
  // area isn't owned by one strip-merged render target.
  bool GetStripMergedResolveRectangle(
      uint32_t base, uint32_t row_length, uint32_t rows, uint32_t pitch,
      std::vector<ResolveCopyDumpRectangle>& rectangles_out) const;
  // The guest MSAA of the surface the last Update bound as 1x render targets
  // of its samples (msaa_samples_as_pixels), or k1X.
  xenos::MsaaSamples last_update_samples_as_pixels_ = xenos::MsaaSamples::k1X;

  // See SetDepthClearRetargetCandidate. The draw's 4x view is draw_key, and
  // length_tiles of it from its base would be used.
  bool GetDepthClearRetarget(reg::RB_DEPTHCONTROL normalized_depth_control,
                             RenderTargetKey draw_key, uint32_t length_tiles,
                             uint32_t height_used,
                             DepthClearRetarget& retarget_out);
  bool depth_clear_retarget_candidate_ = false;
  bool last_update_depth_clear_retargeted_ = false;

  // See SetClearQuadCandidate. Rows of EDRAM tiles (of pitch_tiles_at_32bpp
  // each at 32bpp), from the base of the draw's render targets, in which the
  // draw writes every sample of the render targets in overwrites_out (bit 0
  // depth and stencil, 1 to 4 color), all of them if a non-zero row count is
  // returned. depth_constant_out (valid if depth_constant_valid_out) is the
  // value written to depth and stencil in the guest layout.
  uint32_t GetClearQuadOverwrite(
      reg::RB_DEPTHCONTROL normalized_depth_control,
      uint32_t normalized_color_mask, uint32_t rts_used_bits,
      xenos::MsaaSamples msaa_samples, uint32_t pitch_tiles_at_32bpp,
      xenos::DepthRenderTargetFormat depth_format, const Shader& vertex_shader,
      uint32_t& overwrites_out, bool& depth_constant_valid_out,
      uint32_t& depth_constant_out, uint32_t& rows_out);
  uint32_t last_update_clear_quad_overwrites_ = 0;
  uint32_t last_update_clear_quad_rows_ = 0;
  // Marks the tiles as holding the guest value in every sample, splitting
  // the ranges at both ends if needed (no wrapping past the EDRAM end).
  void MarkOwnershipRangesConstant(uint32_t start_tiles, uint32_t end_tiles,
                                   uint32_t value);
  bool clear_quad_candidate_ = false;
  bool clear_quad_pixel_shader_writes_depth_ = false;
  uint64_t clear_quad_skipped_transfers_ = 0;
  uint64_t clear_quad_constant_fills_ = 0;
  // The 4x view of the last retargeted clear until the next draw with depth,
  // and the views whose clears aren't retargeted because the guest goes on
  // drawing to them.
  RenderTargetKey depth_clear_retarget_last_;
  std::vector<RenderTargetKey> depth_clear_retarget_stay_;

  // For host render targets.

  struct OwnershipRange {
    uint32_t end_tiles;
    // Need to store keys, not pointers to render targets themselves, because
    // ownership transfer is also what's used to determine when to place
    // barriers with pixel shader interlock, and in this case there are no host
    // render targets.
    // Render target this range is last used by.
    RenderTargetKey render_target;
    // Last host-side depth render targets that used this range even if it has
    // been used by a different render target since then, only used if the
    // respective format has a different encoding on the host. They are tracked
    // separately, overwritten if the host value converted to the guest format
    // becomes out of sync with the guest value. Even if the host uses float32
    // to emulate both unorm24 and float24 (Vulkan on AMD), the unorm24 and
    // float24 render targets are tracked separately from each other, so
    // switching between unorm24 and float24 for the same depth data (clearing
    // of most render targets is done through unorm24 without a viewport - very
    // common) is not destructive as well (f32tof24(host_f32) == guest_f24 does
    // not imply f32tou24(host_f32) == guest_u24, thus aliasing float24 with
    // unorm24 through the same float32 buffer will drop the precision of the
    // float32 value to that of an unorm24 with a totally wrong value). If the
    // range hasn't been used yet (render_target.IsEmpty() == true), these are
    // empty too.
    RenderTargetKey host_depth_render_target_unorm24;
    RenderTargetKey host_depth_render_target_float24;
    // A render target other than render_target whose host copy of this range
    // still holds the current contents: render_target took the range from it
    // by a transfer (or a skipped one) and nothing has been written to the
    // range since. Getting the range back needs no transfer. Empty if none.
    RenderTargetKey intact_render_target;
    // clear_quad_constant_fills: whether every sample of the range holds
    // constant_value (a guest 32-bit EDRAM value), written by a clear that
    // overwrote all of it, and nothing has been written to it since.
    bool constant_valid = false;
    uint32_t constant_value = 0;
    OwnershipRange(uint32_t end_tiles, RenderTargetKey render_target,
                   RenderTargetKey host_depth_render_target_unorm24,
                   RenderTargetKey host_depth_render_target_float24)
        : end_tiles(end_tiles),
          render_target(render_target),
          host_depth_render_target_unorm24(host_depth_render_target_unorm24),
          host_depth_render_target_float24(host_depth_render_target_float24) {}
    const RenderTargetKey& GetHostDepthRenderTarget(
        xenos::DepthRenderTargetFormat resource_format) const {
      assert_true(
          resource_format == xenos::DepthRenderTargetFormat::kD24S8 ||
              resource_format == xenos::DepthRenderTargetFormat::kD24FS8,
          "Illegal resource format");
      return resource_format == xenos::DepthRenderTargetFormat::kD24S8
                 ? host_depth_render_target_unorm24
                 : host_depth_render_target_float24;
    }
    RenderTargetKey& GetHostDepthRenderTarget(
        xenos::DepthRenderTargetFormat resource_format) {
      return const_cast<RenderTargetKey&>(
          const_cast<const OwnershipRange*>(this)->GetHostDepthRenderTarget(
              resource_format));
    }
    bool IsOwnedBy(RenderTargetKey key,
                   bool host_depth_encoding_different) const {
      if (render_target != key) {
        // Last time used for something else. If it's a depth render target with
        // different host depth encoding, might have been overwritten by color,
        // or by a depth render target of a different format.
        return false;
      }
      if (host_depth_encoding_different && !key.is_depth &&
          GetHostDepthRenderTarget(key.GetDepthFormat()) != key) {
        // Depth encoding is the same, but different addressing is needed.
        return false;
      }
      return true;
    }
    bool AreOwnersSame(const OwnershipRange& other_range) const {
      return render_target == other_range.render_target &&
             host_depth_render_target_unorm24 ==
                 other_range.host_depth_render_target_unorm24 &&
             host_depth_render_target_float24 ==
                 other_range.host_depth_render_target_float24 &&
             intact_render_target == other_range.intact_render_target &&
             constant_valid == other_range.constant_valid &&
             (!constant_valid || constant_value == other_range.constant_value);
    }
  };

  xenos::ColorRenderTargetFormat GetColorResourceFormat(
      xenos::ColorRenderTargetFormat format) const {
    if (format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA &&
        !IsGammaFormatHostStorageSeparate()) {
      return xenos::ColorRenderTargetFormat::k_8_8_8_8;
    }
    return xenos::GetStorageColorFormat(format);
  }

  RenderTarget* GetOrCreateRenderTarget(RenderTargetKey key);

  // Checks if changing ownership of the range to the specified render target
  // would require transferring data - primarily for barrier placement on the
  // pixel shader interlock path (where transfers do not involve copying, but
  // barriers are still needed before accessing ranges written before the
  // barrier and addressed by different target-independent rasterization pixel
  // positions.
  bool WouldOwnershipChangeRequireTransfers(RenderTargetKey dest,
                                            uint32_t start_tiles_base_relative,
                                            uint32_t length_tiles) const;
  // Updates ownership_ranges_, adds the transfers needed for the ownership
  // change to transfers_append_out if it's not null. dest_written: dest's
  // contents in the range will be modified (a draw writing depth, stencil or
  // color, or a resolve clear), so no other render target's copy stays intact.
  void ChangeOwnership(
      RenderTargetKey dest, uint32_t start_tiles_base_relative,
      uint32_t length_tiles, std::vector<Transfer>* transfers_append_out,
      const Transfer::Rectangle* resolve_clear_cutout = nullptr,
      bool dest_written = true,
      std::vector<ConstantFill>* constant_fills_append_out = nullptr);

  // If failed to create, may contain nullptr to prevent attempting to create a
  // render target twice.
  std::unordered_map<RenderTargetKey, RenderTarget*, RenderTargetKey::Hasher>
      render_targets_;

  // Map of host render targets currently containing the most up-to-date version
  // of the tile. Has no gaps, unused parts are represented by empty render
  // target keys.
  // TODO(Triang3l): Pool allocator (or a custom red-black tree with one even),
  // since standard containers use dynamic allocation for elements, though
  // changes to this throughout a frame are pretty rare.
  std::map<uint32_t, OwnershipRange> ownership_ranges_;
  // Whether the render target with the key last used the EDRAM tile.
  bool IsEdramTileOwnedBy(uint32_t tile, RenderTargetKey key) const;
  // For TakeUnchangedTransferCounts, counted per ownership range.
  uint64_t unchanged_transfers_ = 0;
  uint64_t skipped_transfers_ = 0;

  // Render targets actually used by the draw call with the last successful
  // update. 0 is depth, color starting from 1, nullptr if not bound.
  // Only valid for non-pixel-shader-interlock paths.
  RenderTarget*
      last_update_used_render_targets_[1 + xenos::kMaxColorRenderTargets];
  // Render targets used by the draw call with the last successful update or
  // previous updates, unless a different or a totally new one was bound (or
  // surface info was changed), to avoid unneeded render target switching (which
  // is especially undesirable on tile-based GPUs) in the implementation if
  // simply disabling depth / stencil test or color writes and then re-enabling
  // (58410954 does this often with color). Must also be used to determine
  // whether it's safe to enable depth / stencil or writing to a specific color
  // render target in the pipeline for this draw call.
  // Only valid for non-pixel-shader-interlock paths.
  RenderTarget*
      last_update_accumulated_render_targets_[1 +
                                              xenos::kMaxColorRenderTargets];
  // If false, the next update must copy last_update_used_render_targets_ to
  // last_update_accumulated_render_targets_ - it's not beneficial or even
  // incorrect to keep the previously bound render targets.
  bool are_accumulated_render_targets_valid_ = false;
  // After an update (for simplicity, even an unsuccessful update invalidates
  // this), contains needed ownership transfer sources for each of the current
  // render targets. They are reordered so for one source, all transfers are
  // consecutive in the array.
  std::vector<Transfer>
      last_update_transfers_[1 + xenos::kMaxColorRenderTargets];
  // Like last_update_transfers_, for clear_quad_constant_fills.
  std::vector<ConstantFill>
      last_update_constant_fills_[1 + xenos::kMaxColorRenderTargets];
};

}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_RENDER_TARGET_CACHE_H_
