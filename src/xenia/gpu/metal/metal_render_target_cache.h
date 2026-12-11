/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_RENDER_TARGET_CACHE_H_
#define XENIA_GPU_METAL_METAL_RENDER_TARGET_CACHE_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "xenia/gpu/register_file.h"
#include "xenia/gpu/render_target_cache.h"
#include "xenia/gpu/trace_writer.h"
#include "xenia/gpu/xenos.h"
#include "xenia/memory.h"

#include "third_party/metal-cpp/Metal/Metal.hpp"

namespace xe {
namespace gpu {
namespace metal {

class MetalCommandProcessor;
class MetalHeapPool;

class MetalRenderTargetCache final : public gpu::RenderTargetCache {
 public:
  // Metal-specific render target - defined inside cache class to access
  // protected RenderTarget
  class MetalRenderTarget final : public RenderTarget {
   public:
    ~MetalRenderTarget() override;

    MTL::Texture* texture() const { return texture_; }
    MTL::Texture* msaa_texture() const { return msaa_texture_; }
    MTL::Texture* draw_texture() const {
      return draw_texture_ ? draw_texture_ : texture_;
    }
    MTL::Texture* transfer_texture() const {
      return transfer_texture_ ? transfer_texture_ : texture_;
    }
    MTL::Texture* msaa_draw_texture() const {
      return msaa_draw_texture_ ? msaa_draw_texture_ : msaa_texture_;
    }
    MTL::Texture* msaa_transfer_texture() const {
      return msaa_transfer_texture_ ? msaa_transfer_texture_ : msaa_texture_;
    }
    MTL::Texture* stencil_view() const { return stencil_view_; }
    void SetStencilView(MTL::Texture* view) { stencil_view_ = view; }

    void SetTemporarySortIndex(uint32_t index) {
      temporary_sort_index_ = index;
    }
    uint32_t temporary_sort_index() const { return temporary_sort_index_; }

    void SetTexture(MTL::Texture* texture) {
      if (texture_ != texture) {
        if (stencil_view_) {
          stencil_view_->release();
          stencil_view_ = nullptr;
        }
        texture_ = texture;
      }
    }
    void SetMsaaTexture(MTL::Texture* texture) { msaa_texture_ = texture; }
    void SetDrawTexture(MTL::Texture* texture) { draw_texture_ = texture; }
    void SetTransferTexture(MTL::Texture* texture) {
      transfer_texture_ = texture;
    }
    void SetMsaaDrawTexture(MTL::Texture* texture) {
      msaa_draw_texture_ = texture;
    }
    void SetMsaaTransferTexture(MTL::Texture* texture) {
      msaa_transfer_texture_ = texture;
    }
    bool needs_initial_clear() const { return needs_initial_clear_; }
    void SetNeedsInitialClear(bool needs_initial_clear) {
      needs_initial_clear_ = needs_initial_clear;
    }

    // Public constructor for creating render targets
    MetalRenderTarget(RenderTargetKey key) : RenderTarget(key) {}

   private:
    MTL::Texture* texture_ = nullptr;
    MTL::Texture* msaa_texture_ = nullptr;  // If MSAA is enabled
    MTL::Texture* draw_texture_ = nullptr;
    MTL::Texture* transfer_texture_ = nullptr;
    MTL::Texture* msaa_draw_texture_ = nullptr;
    MTL::Texture* msaa_transfer_texture_ = nullptr;
    MTL::Texture* stencil_view_ = nullptr;
    uint32_t temporary_sort_index_ = UINT32_MAX;
    bool needs_initial_clear_ = true;
  };

 public:
  MetalRenderTargetCache(const RegisterFile& register_file,
                         const Memory& memory, TraceWriter* trace_writer,
                         uint32_t draw_resolution_scale_x,
                         uint32_t draw_resolution_scale_y,
                         MetalCommandProcessor& command_processor);
  ~MetalRenderTargetCache() override;

  bool Initialize();
  void Shutdown(bool from_destructor = false);

  // RenderTargetCache implementation
  Path GetPath() const override;

  // Fixed-point render targets (k_16_16 / k_16_16_16_16) are backed by *_SNORM
  // formats in the host render targets path, which are -1...1 rather than the
  // Xbox 360's -32...32 range. When this is true, resolve/copy must compensate
  // to match the guest packing expectations.
  bool IsFixedRG16TruncatedToMinus1To1() const {
    return !cvars::snorm16_render_target_full_range;
  }
  bool IsFixedRGBA16TruncatedToMinus1To1() const {
    return !cvars::snorm16_render_target_full_range;
  }

  // Whether 2x MSAA is supported on this device.
  bool msaa_2x_supported() const { return msaa_2x_supported_; }

  // Whether gamma render targets use UNORM16 storage (separate from sRGB).
  // When true, gamma correction is done in shaders rather than via sRGB format.
  bool gamma_render_target_as_unorm16() const {
    return gamma_render_target_as_unorm16_;
  }

  bool IsGammaFormatHostStorageSeparate() const override;
  bool SupportsMsaaSamplesAsPixels() const override;
  bool SupportsConstantFills() const override { return true; }

  // Check if the render target key uses a 64bpp format.
  bool IsKey64bpp(RenderTargetKey key) const;

  void ClearCache() override;
  void BeginFrame() override;

  bool Update(bool is_rasterization_done,
              reg::RB_DEPTHCONTROL normalized_depth_control,
              uint32_t normalized_color_mask,
              const Shader& vertex_shader) override;

  // Metal-specific methods
  MTL::RenderPassDescriptor* GetRenderPassDescriptor(
      uint32_t expected_sample_count = 1);
  // clear_quad_dontcare_loads: for the encoder about to be created from
  // pass_descriptor (the cache's own) to begin with the last Update's draw,
  // a rectangle overwriting every sample of render targets
  // (last_update_clear_quad_overwrites): sets a DontCare load action instead
  // of Load on the attachments it writes in full, if it covers the whole
  // render area (area_width and area_height, 0 for the attachments' size).
  // Returns them (bit 0 depth and stencil, 1 to 4 color), for
  // RestoreClearQuadLoadActions right after the encoder is created, as the
  // descriptor is reused for passes that have to load.
  uint32_t SetClearQuadLoadActions(MTL::RenderPassDescriptor* pass_descriptor,
                                   uint32_t area_width, uint32_t area_height);
  void RestoreClearQuadLoadActions(MTL::RenderPassDescriptor* pass_descriptor,
                                   uint32_t attachment_mask);
  // Whether the last Update's rectangle covers the whole texture of a render
  // target it overwrites, one that is loaded rather than cleared on its first
  // bind: only then can SetClearQuadLoadActions give the pass a DontCare load,
  // so only then is the pass begin deferred to the draw (IssueDraw).
  bool ClearQuadDontCareCandidate();
  // Passes begun with DontCare loads (SetClearQuadLoadActions) since the
  // last call.
  uint64_t TakeClearQuadDontCarePasses() {
    uint64_t passes = clear_quad_dontcare_passes_;
    clear_quad_dontcare_passes_ = 0;
    return passes;
  }

  // metal_transfer_in_draw_pass: whether the next Update may leave the
  // transfers into the render targets it binds to the render pass of the
  // draw it's for (EncodePendingDrawPassTransfers), instead of performing them
  // in passes of their own. Set before each Update.
  void SetDrawPassTransfersAllowed(bool allowed) {
    draw_pass_transfers_allowed_ = allowed;
  }
  bool HasPendingDrawPassTransfers() const {
    return draw_pass_transfers_pending_;
  }
  // The right and bottom edges (host pixels) of what the pending transfers
  // draw, for the render area of the pass they go into.
  uint32_t pending_draw_pass_transfers_right() const {
    return draw_pass_transfers_right_;
  }
  uint32_t pending_draw_pass_transfers_bottom() const {
    return draw_pass_transfers_bottom_;
  }
  // Encodes the pending transfers at the current point of the open render
  // pass of the draw (begun from descriptor, its render area area_width x
  // area_height, 0 for the attachments' size), binding transfer state the
  // caller has to bind again for the draw. False, leaving them pending, if
  // the pass isn't one they can be drawn in.
  bool EncodePendingDrawPassTransfers(MTL::RenderCommandEncoder* encoder,
                                      MTL::RenderPassDescriptor* descriptor,
                                      uint32_t area_width,
                                      uint32_t area_height);
  // Performs the pending transfers in passes of their own, ending the open
  // render encoder (the draw they were for wasn't encoded).
  void FlushPendingDrawPassTransfers();
  // Transfers drawn in draw passes and in passes of their own since the last
  // call (counted per destination render target).
  void TakeDrawPassTransferCounts(uint64_t& in_draw_pass, uint64_t& own_pass) {
    in_draw_pass = draw_pass_transfer_count_;
    own_pass = own_pass_transfer_count_;
    draw_pass_transfer_count_ = 0;
    own_pass_transfer_count_ = 0;
  }
  // Constant fills (clear_quad_constant_fills) drawn in draw passes and in
  // passes of their own since the last call.
  void TakeDrawPassFillCounts(uint64_t& in_draw_pass, uint64_t& own_pass) {
    in_draw_pass = draw_pass_fill_count_;
    own_pass = own_pass_fill_count_;
    draw_pass_fill_count_ = 0;
    own_pass_fill_count_ = 0;
  }
  // Why transfers and fills went to passes of their own, since the last call:
  // "reason count, ..." for the reasons counted.
  std::string TakeDrawPassRefusals();
  // Transfers outside draw passes done as blits since the last call.
  uint64_t TakeBlitTransferCount() {
    uint64_t count = blit_transfer_count_;
    blit_transfer_count_ = 0;
    return count;
  }
  // Why the others weren't: "reason count, ..." or "none".
  std::string TakeBlitTransferRefusals();

  bool IsRenderPassDescriptorDirty() const {
    return render_pass_descriptor_dirty_;
  }
  // The descriptor GetRenderPassDescriptor last built, without building one
  // (which has side effects: render targets' first-use clears).
  MTL::RenderPassDescriptor* cached_render_pass_descriptor() const {
    return cached_render_pass_descriptor_;
  }

  // With xenos_sample_positions, a pass with 2x or 4x MSAA attachments
  // rasterizes at the Xenos sample positions (draw_util::
  // GetHostSampleXenosPositions), and its depth is stored independently of
  // them; otherwise the descriptor is reset to the default positions.
  void ApplyXenosSamplePositions(MTL::RenderPassDescriptor* descriptor) const;

  // Get current render targets for capture
  MTL::Texture* GetColorTarget(uint32_t index) const;
  MTL::Texture* GetDepthTarget() const;
  MTL::Texture* GetDummyColorTarget() const;
  MetalRenderTarget* GetColorRenderTarget(uint32_t index) const;
  // Get current render targets for pipeline attachment formats.
  MTL::Texture* GetColorTargetForDraw(uint32_t index) const;
  MTL::Texture* GetDepthTargetForDraw() const;
  MTL::Texture* GetDummyColorTargetForDraw() const;

  // Get the last REAL (non-dummy) render targets for capture
  MTL::Texture* GetLastRealColorTarget(uint32_t index) const;
  MTL::Texture* GetLastRealDepthTarget() const;

  // Look up a render target texture by key for debug/trace viewer use.
  MTL::Texture* GetRenderTargetTexture(RenderTargetKey key) const;
  // Look up a color render target texture by key components for the trace
  // viewer without exposing RenderTargetKey.
  MTL::Texture* GetColorRenderTargetTexture(
      uint32_t pitch, xenos::MsaaSamples samples, uint32_t base,
      xenos::ColorRenderTargetFormat format) const;

  // Restore EDRAM contents from snapshot (for trace playback), matching
  // D3D12RenderTargetCache::RestoreEdramSnapshot.
  void RestoreEdramSnapshot(const void* snapshot);

  MTL::Buffer* GetEdramBuffer() const { return edram_buffer_; }

  // Writes contents of host render targets within rectangles from
  // ResolveInfo::GetCopyEdramTileSpan to edram_buffer_.
  void DumpRenderTargets(uint32_t dump_base, uint32_t dump_row_length_used,
                         uint32_t dump_rows, uint32_t dump_pitch,
                         MTL::CommandBuffer* command_buffer = nullptr,
                         MTL::ComputeCommandEncoder* open_encoder = nullptr);

  // Resolve (copy) render targets to shared memory
  bool Resolve(Memory& memory, uint32_t& written_address,
               uint32_t& written_length,
               MTL::CommandBuffer* command_buffer = nullptr);

 protected:
  // Virtual methods from RenderTargetCache
  uint32_t GetMaxRenderTargetWidth() const override;
  uint32_t GetMaxRenderTargetHeight() const override;

  RenderTarget* CreateRenderTarget(RenderTargetKey key) override;

  bool IsHostDepthEncodingDifferent(
      xenos::DepthRenderTargetFormat format) const override;

  // depth_clear_retarget_4x: draws the constant into the owner in a pass of
  // its own.
  bool PerformDepthClearRetarget(const DepthClearRetarget& retarget) override;
  bool PerformStripMergeCopies(
      RenderTarget* source, RenderTarget* dest,
      const std::vector<StripMergeCopy>& copies) override;
  // Clears the whole render target in a pass of its own now (ending the open
  // render encoder), as its first bind would. False if it couldn't.
  bool ClearRenderTargetNow(MetalRenderTarget* render_target);

 private:
  void RecordRenderTargetViewCreated();

  // Sets the load action of the attachments in attachment_mask (bit 0 depth
  // and stencil, 1 to 4 color).
  static void SetPassLoadActions(MTL::RenderPassDescriptor* pass_descriptor,
                                 uint32_t attachment_mask,
                                 MTL::LoadAction load_action);
  uint64_t clear_quad_dontcare_passes_ = 0;

  static uint32_t GetMetalEdramDumpFormat(RenderTargetKey key);
  MTL::Library* GetOrCreateEdramLoadLibrary(bool msaa);
  MTL::RenderPipelineState* GetOrCreateEdramLoadPipeline(
      MTL::PixelFormat dest_format, uint32_t sample_count);

  MetalCommandProcessor& command_processor_;
  TraceWriter* trace_writer_;

  std::atomic<uint64_t> render_target_views_created_{0};

  // Metal device reference
  MTL::Device* device_ = nullptr;
  bool gamma_render_target_as_srgb_ = false;
  bool gamma_render_target_as_unorm16_ = false;

  std::unique_ptr<MetalHeapPool> render_target_heap_pool_;

  // EDRAM buffer (10MB embedded DRAM)
  MTL::Buffer* edram_buffer_ = nullptr;

  // EDRAM compute shaders for tile operations
  MTL::ComputePipelineState* edram_load_pipeline_ = nullptr;   // Tiled → Linear
  MTL::ComputePipelineState* edram_store_pipeline_ = nullptr;  // Linear → Tiled
  std::unordered_map<uint64_t, MTL::RenderPipelineState*> edram_load_pipelines_;
  MTL::Library* edram_load_library_ = nullptr;
  MTL::Library* edram_load_library_msaa_ = nullptr;

  // EDRAM dump compute shaders for host render target → EDRAM copies.
  // Color, 32bpp.
  MTL::ComputePipelineState* edram_dump_color_32bpp_1xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* edram_dump_color_32bpp_2xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* edram_dump_color_32bpp_4xmsaa_pipeline_ = nullptr;
  // Color, 64bpp.
  MTL::ComputePipelineState* edram_dump_color_64bpp_1xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* edram_dump_color_64bpp_2xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* edram_dump_color_64bpp_4xmsaa_pipeline_ = nullptr;
  // Depth (D24x / D24FS8 encoded as 32bpp in EDRAM snapshot).
  MTL::ComputePipelineState* edram_dump_depth_32bpp_1xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* edram_dump_depth_32bpp_2xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* edram_dump_depth_32bpp_4xmsaa_pipeline_ = nullptr;

  // Resolve compute shaders (Metal XeSL → MSL metallib)
  MTL::ComputePipelineState* resolve_full_8bpp_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_16bpp_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_32bpp_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_64bpp_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_128bpp_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_fast_32bpp_1x2xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_fast_32bpp_4xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_fast_64bpp_1x2xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_fast_64bpp_4xmsaa_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_8bpp_scaled_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_16bpp_scaled_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_32bpp_scaled_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_64bpp_scaled_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_full_128bpp_scaled_pipeline_ = nullptr;
  MTL::ComputePipelineState* resolve_fast_32bpp_1x2xmsaa_scaled_pipeline_ =
      nullptr;
  MTL::ComputePipelineState* resolve_fast_32bpp_4xmsaa_scaled_pipeline_ =
      nullptr;
  MTL::ComputePipelineState* resolve_fast_64bpp_1x2xmsaa_scaled_pipeline_ =
      nullptr;
  MTL::ComputePipelineState* resolve_fast_64bpp_4xmsaa_scaled_pipeline_ =
      nullptr;

  // Host depth store compute shaders (1x/2x/4x MSAA).
  MTL::ComputePipelineState* host_depth_store_pipelines_[3] = {};

  // Transfer shaders (host RT ownership transfers) - modeled after D3D12.

  // TransferMode list mirrors D3D12RenderTargetCache::TransferMode so logs and
  // structure stay in sync, even if many modes are not implemented yet.
  enum class TransferMode {
    kColorToColor,
    kColorToDepth,
    kDepthToColor,
    kDepthToDepth,
    kColorToStencilBit,
    kDepthToStencilBit,
    kColorAndHostDepthToDepth,
    kDepthAndHostDepthToDepth,
  };

  struct TransferShaderKey {
    TransferMode mode;
    xenos::MsaaSamples source_msaa_samples;
    xenos::MsaaSamples dest_msaa_samples;
    xenos::MsaaSamples host_depth_source_msaa_samples;
    uint32_t source_resource_format;
    uint32_t dest_resource_format;
    uint32_t dest_sample_id_from_sample;
    uint32_t host_depth_source_is_copy;
    // Depth output also writes the guest stencil through the pixel shader's
    // stencil output, in place of the clear and eight per-bit draws.
    uint32_t native_stencil_output;

    bool operator==(const TransferShaderKey& other) const {
      return mode == other.mode &&
             source_msaa_samples == other.source_msaa_samples &&
             dest_msaa_samples == other.dest_msaa_samples &&
             host_depth_source_msaa_samples ==
                 other.host_depth_source_msaa_samples &&
             source_resource_format == other.source_resource_format &&
             dest_resource_format == other.dest_resource_format &&
             dest_sample_id_from_sample == other.dest_sample_id_from_sample &&
             host_depth_source_is_copy == other.host_depth_source_is_copy &&
             native_stencil_output == other.native_stencil_output;
    }
    bool operator!=(const TransferShaderKey& other) const {
      return !(*this == other);
    }
    bool operator<(const TransferShaderKey& other) const {
      if (mode != other.mode) {
        return mode < other.mode;
      }
      if (source_msaa_samples != other.source_msaa_samples) {
        return source_msaa_samples < other.source_msaa_samples;
      }
      if (dest_msaa_samples != other.dest_msaa_samples) {
        return dest_msaa_samples < other.dest_msaa_samples;
      }
      if (host_depth_source_msaa_samples !=
          other.host_depth_source_msaa_samples) {
        return host_depth_source_msaa_samples <
               other.host_depth_source_msaa_samples;
      }
      if (source_resource_format != other.source_resource_format) {
        return source_resource_format < other.source_resource_format;
      }
      if (dest_resource_format != other.dest_resource_format) {
        return dest_resource_format < other.dest_resource_format;
      }
      if (dest_sample_id_from_sample != other.dest_sample_id_from_sample) {
        return dest_sample_id_from_sample < other.dest_sample_id_from_sample;
      }
      if (host_depth_source_is_copy != other.host_depth_source_is_copy) {
        return host_depth_source_is_copy < other.host_depth_source_is_copy;
      }
      return native_stencil_output < other.native_stencil_output;
    }

    struct Hasher {
      size_t operator()(const TransferShaderKey& key) const {
        size_t h = size_t(key.mode);
        h ^= (size_t(key.source_msaa_samples) << 4);
        h ^= (size_t(key.dest_msaa_samples) << 8);
        h ^= (size_t(key.host_depth_source_msaa_samples) << 12);
        h ^= (size_t(key.source_resource_format) << 16);
        h ^= (size_t(key.dest_resource_format) << 24);
        h ^= (size_t(key.dest_sample_id_from_sample) << 28);
        h ^= (size_t(key.host_depth_source_is_copy) << 29);
        h ^= (size_t(key.native_stencil_output) << 30);
        return h ^ (h >> 16);
      }
    };
  };

  struct TransferInvocation {
    Transfer transfer;
    TransferShaderKey shader_key;
    TransferInvocation(const Transfer& transfer,
                       const TransferShaderKey& shader_key)
        : transfer(transfer), shader_key(shader_key) {}
    bool operator<(const TransferInvocation& other) const {
      if (shader_key != other.shader_key) {
        return shader_key < other.shader_key;
      }
      assert_not_null(transfer.source);
      assert_not_null(other.transfer.source);
      uint32_t source_index =
          static_cast<const MetalRenderTarget*>(transfer.source)
              ->temporary_sort_index();
      uint32_t other_source_index =
          static_cast<const MetalRenderTarget*>(other.transfer.source)
              ->temporary_sort_index();
      if (source_index != other_source_index) {
        return source_index < other_source_index;
      }
      return transfer.start_tiles < other.transfer.start_tiles;
    }
    bool CanBeMergedIntoOneDraw(const TransferInvocation& other) const {
      return shader_key == other.shader_key &&
             transfer.AreSourcesSame(other.transfer);
    }
  };

  std::unordered_map<TransferShaderKey, MTL::RenderPipelineState*,
                     TransferShaderKey::Hasher>
      transfer_pipelines_;
  std::unordered_map<TransferShaderKey, MTL::RenderPipelineState*,
                     TransferShaderKey::Hasher>
      transfer_tile_pipelines_;
  std::vector<TransferInvocation> transfer_invocations_;
  MTL::Library* transfer_library_ = nullptr;
  std::unordered_map<uint32_t, MTL::RenderPipelineState*>
      transfer_clear_pipelines_;
  static constexpr uint32_t kTransferInstanceBufferCount = 3;
  std::array<MTL::Buffer*, kTransferInstanceBufferCount>
      transfer_tile_instance_buffers_ = {};
  std::array<size_t, kTransferInstanceBufferCount>
      transfer_tile_instance_buffer_sizes_ = {};
  std::array<std::vector<MTL::Buffer*>, kTransferInstanceBufferCount>
      transfer_tile_instance_retired_buffers_ = {};
  uint64_t transfer_tile_instance_buffer_frame_id_ = 0;
  size_t transfer_tile_instance_buffer_offset_ = 0;
  MTL::DepthStencilState* transfer_depth_state_ = nullptr;
  MTL::DepthStencilState* transfer_depth_state_none_ = nullptr;
  MTL::DepthStencilState* transfer_depth_clear_state_ = nullptr;
  MTL::DepthStencilState* transfer_stencil_clear_state_ = nullptr;
  // PerformDepthClearRetarget's states by whether depth is written (bit 9),
  // whether stencil is (bit 8) and the stencil write mask.
  std::unordered_map<uint32_t, MTL::DepthStencilState*> retarget_clear_states_;
  MTL::DepthStencilState* transfer_stencil_bit_states_[8] = {};
  // Depth written, and stencil replaced by the pixel shader's stencil output.
  MTL::DepthStencilState* transfer_depth_stencil_output_state_ = nullptr;
  // A pipeline with a pixel shader stencil output could be created.
  bool native_stencil_output_probed_ = false;
  MTL::Buffer* transfer_dummy_buffer_ = nullptr;
  MTL::Texture* transfer_dummy_color_float_[3] = {};
  MTL::Texture* transfer_dummy_color_uint_[3] = {};
  MTL::Texture* transfer_dummy_depth_[3] = {};
  MTL::Texture* transfer_dummy_stencil_[3] = {};
  bool msaa_2x_supported_ = true;
  // MTLDevice areProgrammableSamplePositionsSupported.
  bool programmable_sample_positions_supported_ = false;

  // Current render targets - updated by base class Update() call

  MetalRenderTarget* current_color_targets_[4] = {};
  MetalRenderTarget* current_depth_target_ = nullptr;

  // Track the last REAL (non-dummy) render targets for capture
  MetalRenderTarget* last_real_color_targets_[4] = {};
  MetalRenderTarget* last_real_depth_target_ = nullptr;

  // Track all created render targets so we can find them
  std::unordered_map<uint32_t, MetalRenderTarget*> render_target_map_;

  // Render pass descriptor cache
  MTL::RenderPassDescriptor* cached_render_pass_descriptor_ = nullptr;
  bool render_pass_descriptor_dirty_ = true;
  uint32_t cached_render_pass_descriptor_sample_count_ = 0;

  // Dummy render target for when no render targets are bound
  struct DummyColorTargetEntry {
    std::unique_ptr<MetalRenderTarget> target;
    uint64_t last_used_frame = 0;
    uint64_t last_cleared_frame = 0;
  };
  mutable std::unordered_map<uint64_t, DummyColorTargetEntry>
      dummy_color_targets_;
  mutable MetalRenderTarget* dummy_color_target_ = nullptr;
  uint64_t frame_id_ = 0;

  // Track which render targets have been cleared this frame
  std::unordered_set<uint32_t> cleared_render_targets_this_frame_;

  // Debug helper to log a small region of the current color RT0.
  // Helper methods
  MTL::Texture* CreateColorTexture(uint32_t width, uint32_t height,
                                   xenos::ColorRenderTargetFormat format,
                                   uint32_t samples,
                                   bool transient_render_target_only = false,
                                   bool allow_unpooled_fallback = true);
  MTL::Texture* CreateDepthTexture(uint32_t width, uint32_t height,
                                   xenos::DepthRenderTargetFormat format,
                                   uint32_t samples);
  MTL::Texture* GetStencilTextureView(MetalRenderTarget* render_target);

  MTL::PixelFormat GetColorResourcePixelFormat(
      xenos::ColorRenderTargetFormat format) const;
  MTL::PixelFormat GetColorDrawPixelFormat(
      xenos::ColorRenderTargetFormat format) const;
  MTL::PixelFormat GetColorOwnershipTransferPixelFormat(
      xenos::ColorRenderTargetFormat format, bool* is_integer_out) const;
  MTL::PixelFormat GetDepthPixelFormat(
      xenos::DepthRenderTargetFormat format) const;

  // EDRAM compute shader setup
  bool InitializeEdramComputeShaders();
  void ShutdownEdramComputeShaders();

  // Transfer pipeline setup (host RT ownership transfers) - Metal analogue of
  // D3D12RenderTargetCache::GetOrCreateTransferPipelines.
  // The render pass of a draw that transfers are drawn in
  // (metal_transfer_in_draw_pass): its attachments' formats, which transfer
  // pipelines for it are made for, and its render area.
  struct DrawPassTransferTarget {
    MTL::RenderCommandEncoder* encoder = nullptr;
    // Colors 0 to 3, depth, stencil.
    MTL::PixelFormat formats[6] = {};
    uint32_t sample_count = 1;
    uint32_t area_width = 0;
    uint32_t area_height = 0;
  };
  // With draw_pass, a pipeline for that pass, writing color attachment
  // dest_color_slot (or depth and stencil) and no other.
  MTL::RenderPipelineState* GetOrCreateTransferPipelines(
      const TransferShaderKey& key, MTL::PixelFormat dest_format,
      bool dest_is_uint, bool tile_instanced,
      const DrawPassTransferTarget* draw_pass = nullptr,
      uint32_t dest_color_slot = 0);
  struct DrawPassTransferPipelineKey {
    TransferShaderKey shader_key;
    uint32_t tile_instanced;
    uint32_t dest_color_slot;
    uint32_t sample_count;
    uint32_t formats[6];
    bool operator<(const DrawPassTransferPipelineKey& other) const {
      if (shader_key != other.shader_key) {
        return shader_key < other.shader_key;
      }
      if (tile_instanced != other.tile_instanced) {
        return tile_instanced < other.tile_instanced;
      }
      if (dest_color_slot != other.dest_color_slot) {
        return dest_color_slot < other.dest_color_slot;
      }
      if (sample_count != other.sample_count) {
        return sample_count < other.sample_count;
      }
      return std::memcmp(formats, other.formats, sizeof(formats)) < 0;
    }
  };
  std::map<DrawPassTransferPipelineKey, MTL::RenderPipelineState*>
      draw_pass_transfer_pipelines_;
  // Whether the transfers of the render targets (Update's, indexed as
  // last_update_accumulated_render_targets) can be drawn in the render pass
  // binding them, and the right and bottom edges of what they draw.
  bool CanDrawTransfersInDrawPass(RenderTarget* const* render_targets,
                                  const std::vector<Transfer>* transfers,
                                  uint32_t& right_out,
                                  uint32_t& bottom_out) const;
  bool draw_pass_transfers_allowed_ = false;
  bool draw_pass_transfers_pending_ = false;
  uint32_t draw_pass_transfers_right_ = 0;
  uint32_t draw_pass_transfers_bottom_ = 0;
  std::array<RenderTarget*, 1 + xenos::kMaxColorRenderTargets>
      draw_pass_transfer_targets_ = {};
  std::array<std::vector<Transfer>, 1 + xenos::kMaxColorRenderTargets>
      draw_pass_transfers_;
  uint64_t draw_pass_transfer_count_ = 0;
  uint64_t own_pass_transfer_count_ = 0;
  // Constant fills of the render targets (indexed as accumulated targets) a
  // draw's pass will draw, kept with its transfers.
  struct DrawPassFill {
    uint32_t index;
    uint64_t value;
    Transfer::Rectangle rectangle;
  };
  std::vector<DrawPassFill> draw_pass_fills_;
  uint64_t draw_pass_fill_count_ = 0;
  uint64_t own_pass_fill_count_ = 0;
  enum BlitRefusal : uint32_t {
    kBlitRefusalSource,
    kBlitRefusalFormat,
    kBlitRefusalPitch,
    kBlitRefusalDepth,
    kBlitRefusalMsaa,
    kBlitRefusalBounds,
    kBlitRefusalAlignment,
    kBlitRefusalCount,
  };
  uint64_t blit_transfer_count_ = 0;
  uint64_t blit_transfer_refusals_[kBlitRefusalCount] = {};
  // Whether the constant fills can be drawn in the draw's pass, extending the
  // right and bottom edges of what it draws before the draw.
  bool CanDrawFillsInDrawPass(RenderTarget* const* render_targets,
                              const std::vector<ConstantFill>* fills,
                              uint32_t& right_inout,
                              uint32_t& bottom_inout) const;
  enum class DrawPassRefusal : uint32_t {
    kNotAllowed,
    kTargetTexture,
    kDepthStencilOutput,
    kDepthView,
    kColorUintFormat,
    kColorView,
    kSourceAttached,
    kExtent,
    kFillFormat,
    kEncodeVisibility,
    kEncodeSamples,
    kEncodeAttachment,
    kEncodeExtent,
    kCount,
  };
  mutable std::array<uint64_t, size_t(DrawPassRefusal::kCount)>
      draw_pass_refusals_ = {};
  // Integer color format refusals by destination ColorRenderTargetFormat.
  mutable std::array<uint64_t, 16> draw_pass_uint_format_refusals_ = {};
  // metal_transfer_in_draw_pass_float32: a copy into a render target of this
  // format is drawn in the draw's pass as floats to its float attachment.
  bool IsFloat32TransferInDrawPass(xenos::ColorRenderTargetFormat format) const;
  // Counted for TakeDrawPassRefusals, and logged in frame detail.
  void CountDrawPassRefusal(DrawPassRefusal refusal) const;
  static const char* GetDrawPassRefusalName(DrawPassRefusal refusal);
  // With draw_pass, a pipeline for that pass writing color attachment
  // dest_color_slot (or depth and stencil) and no other.
  MTL::RenderPipelineState* GetOrCreateTransferClearPipeline(
      MTL::PixelFormat dest_format, bool dest_is_uint, bool is_depth,
      uint32_t sample_count, const DrawPassTransferTarget* draw_pass = nullptr,
      uint32_t dest_color_slot = 0);
  struct DrawPassClearPipelineKey {
    uint32_t is_depth;
    uint32_t dest_color_slot;
    uint32_t sample_count;
    uint32_t formats[6];
    bool operator<(const DrawPassClearPipelineKey& other) const {
      return std::memcmp(this, &other, sizeof(*this)) < 0;
    }
  };
  std::map<DrawPassClearPipelineKey, MTL::RenderPipelineState*>
      draw_pass_clear_pipelines_;
  MTL::Library* GetOrCreateTransferLibrary();
  MTL::Texture* GetTransferDummyTexture(MTL::PixelFormat format,
                                        uint32_t sample_count);
  MTL::Texture* GetTransferDummyColorFloatTexture(uint32_t sample_count);
  MTL::Texture* GetTransferDummyColorUintTexture(uint32_t sample_count);
  MTL::Texture* GetTransferDummyDepthTexture(uint32_t sample_count);
  MTL::Texture* GetTransferDummyStencilTexture(uint32_t sample_count);
  MTL::Buffer* GetTransferDummyBuffer();
  MTL::DepthStencilState* GetTransferDepthStencilState(bool depth_write);
  MTL::DepthStencilState* GetTransferNoDepthStencilState();
  MTL::DepthStencilState* GetTransferDepthAndStencilOutputState();
  // Ported from XeniOS (77cc1358).
  bool UseNativeStencilOutputInTransfers() const;
  bool ProbeNativeStencilOutputSupport();
  MTL::DepthStencilState* GetTransferDepthClearState();
  MTL::DepthStencilState* GetTransferStencilClearState();
  MTL::DepthStencilState* GetTransferStencilBitState(uint32_t bit);

  // EDRAM tile operations

  void LoadTiledData(MTL::CommandBuffer* command_buffer, MTL::Texture* texture,
                     uint32_t edram_base, uint32_t pitch_tiles,
                     uint32_t height_tiles, bool is_depth);

  void StoreTiledData(MTL::CommandBuffer* command_buffer, MTL::Texture* texture,
                      uint32_t edram_base, uint32_t pitch_tiles,
                      uint32_t height_tiles, bool is_depth);

  // Ownership transfer support - copies data between render targets when
  // EDRAM regions are aliased between different RT configurations.
  // This mirrors D3D12/Vulkan's PerformTransfersAndResolveClears.
  void PerformTransfersAndResolveClears(
      uint32_t render_target_count, RenderTarget* const* render_targets,
      const std::vector<Transfer>* render_target_transfers,
      const uint64_t* render_target_resolve_clear_values = nullptr,
      const Transfer::Rectangle* resolve_clear_rectangle = nullptr,
      MTL::CommandBuffer* command_buffer = nullptr,
      const DrawPassTransferTarget* draw_pass = nullptr);
};

}  // namespace metal
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_METAL_METAL_RENDER_TARGET_CACHE_H_
