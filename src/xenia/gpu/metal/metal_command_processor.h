/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_METAL_METAL_COMMAND_PROCESSOR_H_
#define XENIA_GPU_METAL_METAL_COMMAND_PROCESSOR_H_

#include <dispatch/dispatch.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "xenia/base/platform.h"
#include "xenia/base/string_buffer.h"
#include "xenia/gpu/command_processor.h"
#include "xenia/gpu/draw_util.h"
#include "xenia/gpu/gpu_flags.h"
#include "xenia/gpu/metal/metal_primitive_processor.h"
#include "xenia/gpu/metal/metal_render_target_cache.h"
#include "xenia/gpu/metal/metal_shared_memory.h"
#include "xenia/gpu/metal/metal_texture_cache.h"
#include "xenia/gpu/metal/metal_zpd_visibility_pool.h"
#include "xenia/gpu/metal/msl_bindings.h"
#include "xenia/gpu/metal/msl_shader.h"
#include "xenia/gpu/spirv_shader_translator.h"
#if METAL_SHADER_CONVERTER_AVAILABLE
#include "xenia/gpu/dxbc_shader_translator.h"
#include "xenia/gpu/metal/dxbc_to_dxil_converter.h"
#include "xenia/gpu/metal/metal_geometry_shader.h"
#include "xenia/gpu/metal/metal_shader.h"
#include "xenia/gpu/metal/metal_shader_converter.h"
// clang-format off
// Must come after metal_texture_cache.h which includes Metal.hpp
#include "third_party/metal-shader-converter/include/metal_irconverter_runtime.h"
// clang-format on
#endif  // METAL_SHADER_CONVERTER_AVAILABLE
#include "xenia/ui/metal/metal_api.h"
#include "xenia/ui/metal/metal_provider.h"

namespace MTL {
class Heap;
class SharedEvent;
}  // namespace MTL

namespace xe {
namespace gpu {
namespace metal {

class MetalGraphicsSystem;
struct MetalGpuPassRecord;

class MetalCommandProcessor : public CommandProcessor,
                              public StripMerge::Backend {
 protected:
#define OVERRIDING_BASE_CMDPROCESSOR
#include "../pm4_command_processor_declare.h"
#undef OVERRIDING_BASE_CMDPROCESSOR

 public:
  explicit MetalCommandProcessor(MetalGraphicsSystem* graphics_system,
                                 kernel::KernelState* kernel_state);
  ~MetalCommandProcessor();

  void TracePlaybackWroteMemory(uint32_t base_ptr, uint32_t length) override;
  void RestoreEdramSnapshot(const void* snapshot) override;
  void ClearCaches() override;
  void InvalidateGpuMemory() override;
  void ClearReadbackBuffers() override;

  // Track memory regions written by IssueCopy (resolve) so trace playback
  // can skip overwriting them with stale data from the trace file.
  void MarkResolvedMemory(uint32_t base_ptr, uint32_t length);
  bool IsResolvedMemory(uint32_t base_ptr, uint32_t length) const;
  void ClearResolvedMemory();

  ui::metal::MetalProvider& GetMetalProvider() const;

  // Get the Metal device and command queue
  MTL::Device* GetMetalDevice() const { return device_; }
  MTL::CommandQueue* GetMetalCommandQueue() const { return command_queue_; }
  MTL::CommandBuffer* GetCurrentCommandBuffer() const {
    return current_command_buffer_;
  }
  bool HasActiveRenderEncoder() const {
    return current_render_encoder_ != nullptr;
  }
  uint32_t current_draw_index() const { return current_draw_index_; }
  uint64_t GetCurrentSubmission() const;
  uint64_t GetCompletedSubmission() const;
  MTL::CommandBuffer* EnsureCommandBuffer();
  void EndRenderEncoder();
  void ResetRenderEncoderResourceUsage();
  void UseRenderEncoderResource(MTL::Resource* resource,
                                MTL::ResourceUsage usage);
  void EnsureCommandBufferAutoreleasePool();
  void DrainCommandBufferAutoreleasePool();

  // Get current render pass descriptor (for render target binding)
  MTL::RenderPassDescriptor* GetCurrentRenderPassDescriptor();

  // Force issue a swap to push render target to presenter (for trace dumps)
  void ForceIssueSwap();
  bool HasSeenSwap() const { return saw_swap_; }
  void SetSwapDestSwap(uint32_t dest_base, bool swap);
  bool ConsumeSwapDestSwap(uint32_t dest_base, bool* swap_out);

 protected:
  bool SetupContext() override;
  void ShutdownContext() override;
  void InitializeShaderStorage(
      const std::filesystem::path& cache_root, uint32_t title_id, bool blocking,
      std::function<void()> completion_callback = nullptr) override;

  // Flush pending GPU work before entering wait state.
  // This ensures Metal command buffers are submitted and completed before
  // the autorelease pool is drained, preventing hangs from deferred
  // deallocation.
  void PrepareForWait() override;
  // Commits the open command buffer if shader-done fences wait on it (as in
  // XeniOS, which commits it whatever it holds).
  void SubmitBeforeShortMemoryPoll() override;
  // With shared memory aliasing guest RAM, a shader-done fence
  // (EVENT_WRITE_SHD) reaches guest memory only once the GPU has completed the
  // work recorded before it: the guest reuses memory the fence says the GPU is
  // done with. Same name and role as XeniOS's; there the value is copied on the
  // GPU timeline, here the command buffer's completion handler stores it.
  bool TryWriteShaderDoneFence(uint32_t address, uint32_t value);

  // Use base class WriteRegister - don't override with empty implementation!
  // The base class stores values in register_file_->values[] which we need.
  void OnPrimaryBufferEnd() override;
  void OnGammaRamp256EntryTableValueWritten() override;
  void OnGammaRampPWLValueWritten() override;

  void IssueSwap(uint32_t frontbuffer_ptr, uint32_t frontbuffer_width,
                 uint32_t frontbuffer_height) override;

  Shader* LoadShader(xenos::ShaderType shader_type, uint32_t guest_address,
                     const uint32_t* host_address,
                     uint32_t dword_count) override;

  bool IssueDraw(xenos::PrimitiveType primitive_type, uint32_t index_count,
                 IndexBufferInfo* index_buffer_info,
                 bool major_mode_explicit) override;
  // SPIRV-Cross draw path — called from IssueDraw when metal_use_spirvcross is
  // enabled. Handles shader translation, pipeline creation, resource binding,
  // and draw dispatch using native Metal encoder calls.
  bool IssueDrawMsl(
      Shader* vertex_shader, Shader* pixel_shader,
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      bool primitive_polygonal, bool is_rasterization_done, bool memexport_used,
      uint32_t normalized_color_mask, const RegisterFile& regs);
  bool IssueCopy() override;
  void WriteRegister(uint32_t index, uint32_t value) override;
  // metal_bulk_register_writes: shader constant ranges (float, fetch, bool
  // and loop) are stored in one loop and marked dirty once, instead of a
  // virtual WriteRegister call per register.
  void WriteRegistersFromMem(uint32_t start_index, uint32_t* base,
                             uint32_t num_registers) override;
  void WriteRegisterRangeFromRing(xe::RingBuffer* ring, uint32_t base,
                                  uint32_t num_registers) override;
  // Which shader constant block [first, first + count) lies wholly in, or
  // kNone (then the per-register path is used).
  enum class ConstantBlock { kNone, kFloat, kFetch, kBoolLoop };
  static ConstantBlock GetConstantBlock(uint32_t first, uint32_t count);
  // What WriteRegister does after storing, for a whole block range.
  void MarkConstantsWritten(ConstantBlock block, uint32_t first,
                            uint32_t count);

  // StripMerge::Backend (strip_merge.h): a merged session's first strip draws
  // every strip into strip-merged render targets (RenderTargetCache), a band
  // of rows per strip.
  const char* StripMergeBegin(const StripMerge::Layout& layout) override;
  bool StripMergeSeedCarry(const StripMerge::Layout& layout,
                           uint32_t band) override;
  void StripMergeDropCarry() override {}
  bool StripMergeMemoryUnfinished(uint32_t address, uint32_t length) override {
    // Verification compares vertices and constants read from guest memory.
    // GPU writes still in flight are not tracked per range here; a session
    // compared against stale data only fails or passes learning.
    return false;
  }
  void StripMergeEnd(uint32_t band, bool carry,
                     uint32_t band_tile_rows) override;
  // Issues a draw, in every band of the strip-merged render targets if it
  // addresses the strip's band (strip_merge_replicate_draw_): the viewport
  // moved down by the band's top and the scissor clamped to the band.
  void DrawStripMergeBands(const std::function<void()>& draw);
  bool strip_merge_replicate_draw_ = false;
  bool strip_merge_first_band_only_ = false;
  // Swaps since strip merge last merged a session (UINT32_MAX: never). While
  // merging, passes don't begin with DontCare loads (clear_quad_dontcare_loads
  // gave GTA IV's loading screen garbage with Merge Tiled Strips on; GTA IV
  // has no such passes unmerged).
  uint32_t strip_merge_swaps_since_merge_ = UINT32_MAX;
  // Merging, within 2 swaps of a merged session, or with strip-merged render
  // targets bound: no DontCare loads then (clear_quad_dontcare_loads).
  bool StripMergeRecent() const {
    return strip_merge_.merging() || strip_merge_swaps_since_merge_ <= 2 ||
           (render_target_cache_ && render_target_cache_->strip_merge_active());
  }
  // The render target height the last IssueDrawMsl clamped the scissor to
  // (with msl_viewport_ and msl_scissor_, what it set).
  uint32_t msl_render_height_ = 0;
  // clear_quad_dontcare_loads: BeginCommandBuffer is called right before the
  // draw of the last render target cache Update is encoded, as the first in
  // the pass it may begin.
  bool clear_quad_pass_begin_ = false;
  // The last layout logged as verified.
  StripMerge::Layout strip_merge_logged_layout_;

 private:
  // Initialize shader translation pipeline
  bool InitializeShaderTranslation();

#if METAL_SHADER_CONVERTER_AVAILABLE
  // Request shared-memory ranges needed for the current draw, mirroring
  // D3D12/Vulkan behavior (vertex buffers, memexport streams).
  bool RequestSharedMemoryRangesForCurrentDraw(MetalShader* vertex_shader,
                                               MetalShader* pixel_shader,
                                               bool memexport_used_vertex,
                                               bool memexport_used_pixel,
                                               bool* any_data_resolved_out);
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  // Command buffer management
  void BeginCommandBuffer();
  void EndCommandBuffer();
  // Reset per-render-encoder cached bindings/state for the SPIRV-Cross (MSL)
  // path. Safe to call when no render encoder is active.
  void ResetMslRenderEncoderStateCache();
  // Reset cross-encoder SPIRV-Cross reuse caches at command-buffer boundaries.
  void ResetMslCrossEncoderReuseCaches();
  bool CanEndSubmissionImmediately();
  void WaitForPendingCompletionHandlers();
  void ProcessCompletedSubmissions();
  // occlusion_query: resolves and writes the reports whose command buffers
  // completed.
  void ProcessCompletedZPDQueries();
  // metal_frame_detail_log: logs the sampled values of resolve_probes_ whose
  // command buffers completed.
  void LogResolveProbes();
  bool EnsureDrawRingCapacity();
  void UseRenderEncoderAttachmentHeaps(MTL::RenderPassDescriptor* descriptor);
  void UseRenderEncoderHeap(MTL::Heap* heap);
#if !METAL_SHADER_CONVERTER_AVAILABLE
  // SPIRV-Cross path only: uniforms buffer is command-buffer scoped to avoid
  // CPU writes racing ahead of in-flight GPU reads.
  bool EnsureSpirvUniformBuffer();
  bool EnsureSpirvUniformBufferCapacity();
  void ScheduleSpirvUniformBufferRelease(MTL::CommandBuffer* command_buffer);
  // SPIR-V path pipeline binary archive: compiled render pipelines are kept
  // in an MTLBinaryArchive per title, so a later launch looks them up instead
  // of compiling them again.
  void InitializeMslPipelineArchive(const std::filesystem::path& title_root);
  // Saves the archive when it has new pipelines. Only at shutdown: a save
  // writes the whole archive (seconds once it holds a few hundred).
  void SaveMslPipelineArchive();
  void ShutdownMslPipelineArchive();
#endif  // !METAL_SHADER_CONVERTER_AVAILABLE
  bool AcquireSpirvArgumentBufferSlice(uint32_t bytes, uint32_t alignment,
                                       MTL::Buffer** buffer_out,
                                       NS::UInteger* offset_out);
  void ScheduleSpirvArgumentBufferRelease(MTL::CommandBuffer* command_buffer);

#if METAL_SHADER_CONVERTER_AVAILABLE
  // Pipeline state management (MSC path)
  MTL::RenderPipelineState* GetOrCreatePipelineState(
      MetalShader::MetalTranslation* vertex_translation,
      MetalShader::MetalTranslation* pixel_translation,
      const RegisterFile& regs);

  struct GeometryVertexStageState {
    MTL::Library* library = nullptr;
    MTL::Library* stage_in_library = nullptr;
    std::string function_name;
    uint32_t vertex_output_size_in_bytes = 0;
  };

  struct GeometryShaderStageState {
    MTL::Library* library = nullptr;
    std::string function_name;
    uint32_t max_input_primitives_per_mesh_threadgroup = 0;
    std::vector<MetalShaderFunctionConstant> function_constants;
  };

  struct GeometryPipelineState {
    MTL::RenderPipelineState* pipeline = nullptr;
    uint32_t gs_vertex_size_in_bytes = 0;
    uint32_t gs_max_input_primitives_per_mesh_threadgroup = 0;
  };

  struct TessellationVertexStageState {
    MTL::Library* library = nullptr;
    MTL::Library* stage_in_library = nullptr;
    std::string function_name;
    uint32_t vertex_output_size_in_bytes = 0;
  };

  struct TessellationHullStageState {
    MTL::Library* library = nullptr;
    std::string function_name;
    MetalShaderReflectionInfo reflection;
  };

  struct TessellationDomainStageState {
    MTL::Library* library = nullptr;
    std::string function_name;
    MetalShaderReflectionInfo reflection;
  };

  struct TessellationPipelineState {
    MTL::RenderPipelineState* pipeline = nullptr;
    IRRuntimeTessellationPipelineConfig config = {};
    IRRuntimePrimitiveType primitive = IRRuntimePrimitiveTypeTriangle;
  };

  struct DrawRingBuffers {
    MTL::Buffer* res_heap_ab = nullptr;
    MTL::Buffer* smp_heap_ab = nullptr;
    MTL::Buffer* cbv_heap_ab = nullptr;
    MTL::Buffer* uniforms_buffer = nullptr;
    MTL::Buffer* top_level_ab = nullptr;
    MTL::Buffer* draw_args_buffer = nullptr;
    uint64_t total_bytes = 0;

    ~DrawRingBuffers();
  };

  GeometryPipelineState* GetOrCreateGeometryPipelineState(
      MetalShader::MetalTranslation* vertex_translation,
      MetalShader::MetalTranslation* pixel_translation,
      GeometryShaderKey geometry_shader_key, const RegisterFile& regs);

  TessellationPipelineState* GetOrCreateTessellationPipelineState(
      MetalShader::MetalTranslation* domain_translation,
      MetalShader::MetalTranslation* pixel_translation,
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      const RegisterFile& regs);
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  // Fixed-function depth/stencil state (mirrors Vulkan/D3D12 dynamic state).
  void ApplyDepthStencilState(bool primitive_polygonal,
                              reg::RB_DEPTHCONTROL normalized_depth_control);
  void ApplyRasterizerState(bool primitive_polygonal);

  // Constants shared between MSC and SPIRV-Cross paths.
  static constexpr size_t kStageCount = 2;  // Vertex + pixel.
  static constexpr size_t kNullBufferSize = 4096;
  static constexpr size_t kCbvSizeBytes = 4096;
  static constexpr size_t kUniformsBytesPerTable = 6 * kCbvSizeBytes;

  struct SpirvArgumentBufferPage {
    MTL::Buffer* buffer = nullptr;
    size_t bytes = 0;
    size_t offset = 0;

    ~SpirvArgumentBufferPage();
  };

#if METAL_SHADER_CONVERTER_AVAILABLE
  bool EnsureDepthOnlyPixelShader();

  struct PipelineDiskCacheVertexAttribute {
    uint32_t attribute_index;
    uint32_t format;
    uint32_t offset;
    uint32_t buffer_index;
  };

  struct PipelineDiskCacheVertexLayout {
    uint32_t buffer_index;
    uint32_t stride;
    uint32_t step_function;
    uint32_t step_rate;
  };

  struct PipelineDiskCacheEntry {
    uint64_t pipeline_key = 0;
    uint64_t vertex_shader_cache_key = 0;
    uint64_t pixel_shader_cache_key = 0;
    uint32_t sample_count = 1;
    uint32_t depth_format = 0;
    uint32_t stencil_format = 0;
    uint32_t color_formats[4] = {};
    uint32_t normalized_color_mask = 0;
    uint32_t alpha_to_mask_enable = 0;
    uint32_t blendcontrol[4] = {};
    std::vector<PipelineDiskCacheVertexAttribute> vertex_attributes;
    std::vector<PipelineDiskCacheVertexLayout> vertex_layouts;
  };

  bool InitializeShaderStorageInternal(const std::filesystem::path& cache_root,
                                       uint32_t title_id, bool blocking);
  void ShutdownShaderStorage();
  std::string GetShaderStorageDeviceTag() const;
  bool LoadPipelineDiskCache(const std::filesystem::path& path,
                             std::vector<PipelineDiskCacheEntry>* entries);
  bool AppendPipelineDiskCacheEntry(const PipelineDiskCacheEntry& entry);
  bool InitializePipelineBinaryArchive(
      const std::filesystem::path& archive_path);
  void SerializePipelineBinaryArchive();
  void PrewarmPipelineBinaryArchive(
      const std::vector<PipelineDiskCacheEntry>& entries);

  // Constants for MSC descriptor heap sizes.
  static constexpr size_t kResourceHeapSlotsPerTable = 1025 + 2;
  static constexpr size_t kSamplerHeapSlotsPerTable = 257 + 2;
  static constexpr size_t kCbvHeapSlotsPerTable = 5 + 2;
  static constexpr size_t kTopLevelABSlotsPerTable = 32;
  static constexpr size_t kTopLevelABBytesPerTable =
      kTopLevelABSlotsPerTable * sizeof(uint64_t);

  // IR Converter runtime resource binding
  bool CreateIRConverterBuffers();
  void PopulateIRConverterBuffers();
  std::shared_ptr<DrawRingBuffers> CreateDrawRingBuffers();
  uint64_t GetDrawRingAllocationSizeBytes() const;
  std::shared_ptr<DrawRingBuffers> AcquireDrawRingBuffers();
  void SetActiveDrawRing(const std::shared_ptr<DrawRingBuffers>& ring);
  void EnsureActiveDrawRing();
  void ScheduleDrawRingRelease(MTL::CommandBuffer* command_buffer);
  void FlushPendingDrawRingReleasesLocked();

  // System constants population (mirrors D3D12 implementation)
  void UpdateSystemConstantValues(bool shared_memory_is_uav,
                                  bool primitive_polygonal,
                                  uint32_t line_loop_closing_index,
                                  xenos::Endian index_endian,
                                  const draw_util::ViewportInfo& viewport_info,
                                  uint32_t used_texture_mask,
                                  reg::RB_DEPTHCONTROL normalized_depth_control,
                                  uint32_t normalized_color_mask);

  // Shader modification selection (mirrors D3D12 PipelineCache logic).
  DxbcShaderTranslator::Modification GetCurrentVertexShaderModification(
      const Shader& shader,
      Shader::HostVertexShaderType host_vertex_shader_type,
      uint32_t interpolator_mask) const;
  DxbcShaderTranslator::Modification GetCurrentPixelShaderModification(
      const Shader& shader, uint32_t interpolator_mask, uint32_t param_gen_pos,
      reg::RB_DEPTHCONTROL normalized_depth_control) const;
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  // SPIRV-Cross (MSL) path - shader modification and pipeline helpers.
  SpirvShaderTranslator::Modification GetCurrentSpirvVertexShaderModification(
      const Shader& shader,
      Shader::HostVertexShaderType host_vertex_shader_type,
      uint32_t interpolator_mask) const;
  SpirvShaderTranslator::Modification GetCurrentSpirvPixelShaderModification(
      const Shader& shader, uint32_t interpolator_mask, uint32_t param_gen_pos,
      reg::RB_DEPTHCONTROL normalized_depth_control,
      uint32_t normalized_color_mask) const;
  void UpdateSpirvSystemConstantValues(
      const PrimitiveProcessor::ProcessingResult& primitive_processing_result,
      bool primitive_polygonal, uint32_t line_loop_closing_index,
      xenos::Endian index_endian, const draw_util::ViewportInfo& viewport_info,
      uint32_t used_texture_mask, reg::RB_DEPTHCONTROL normalized_depth_control,
      uint32_t normalized_color_mask);
  enum class MslShaderCompileStatus {
    kReady,
    kPending,
    kFailed,
    kNotQueued,
  };
  enum class MslPipelineCompileStatus {
    kReady,
    kPending,
    kFailed,
  };
  struct MslPipelineCompileRequest;
  void InitializeMslAsyncCompilation();
  void ShutdownMslAsyncCompilation();
  MslShaderCompileStatus GetMslShaderCompileStatus(
      MslShader::MslTranslation* translation);
  bool EnqueueMslShaderCompilation(MslShader::MslTranslation* translation,
                                   bool is_ios, uint8_t priority);
  bool EnqueueMslPipelineCompilation(const MslPipelineCompileRequest& request);
  MTL::RenderPipelineState* CreateMslPipelineState(
      const MslPipelineCompileRequest& request, std::string* error_out);
  void MslShaderCompileThread(size_t thread_index);
  // spirv2air: the pipeline takes the shaders' spirv2air functions instead of
  // the Metal Shading Language ones.
  MTL::RenderPipelineState* GetOrCreateMslPipelineState(
      MslShader::MslTranslation* vertex_translation,
      MslShader::MslTranslation* pixel_translation, const RegisterFile& regs,
      bool spirv2air, MslPipelineCompileStatus* compile_status_out = nullptr);
  // Whether a draw using these textures reads what a resolve still in the open
  // command buffer wrote (copy_resolve_writes_pending_), and the split that
  // makes it see it: the render pass ended and the textures loaded
  // (metal_resolve_keep_command_buffer), or the command buffer committed.
  bool DrawReadsPendingResolveOutput(uint32_t used_texture_mask,
                                     const RegisterFile& regs);
  void SplitForPendingResolveOutput(uint32_t used_texture_mask);

  // Metal device and command queue (from provider)
  MTL::Device* device_ = nullptr;
  MTL::CommandQueue* command_queue_ = nullptr;
  MTL::SharedEvent* wait_shared_event_ = nullptr;
  uint64_t wait_shared_event_value_ = 0;

  // Render targets
  MTL::Texture* render_target_texture_ = nullptr;
  MTL::Texture* depth_stencil_texture_ = nullptr;
  MTL::RenderPassDescriptor* render_pass_descriptor_ = nullptr;
  uint32_t render_target_width_ = 1280;
  uint32_t render_target_height_ = 720;

  // Current command buffer and encoder
  MTL::CommandBuffer* current_command_buffer_ = nullptr;
  MTL::RenderCommandEncoder* current_render_encoder_ = nullptr;
  MTL::RenderPassDescriptor* current_render_pass_descriptor_ = nullptr;
  // GPU pass timing record of the current render encoder, for its draw count.
  MetalGpuPassRecord* metal_gpu_pass_record_ = nullptr;
  // metal_render_pass_area_from_scissor: the render area the current draw
  // needs (its scissor's right edge, and the lower of its scissor's bottom
  // and the height the render target cache estimates it uses; 0 for the whole
  // target), the area of the current render encoder (0 for the whole
  // target), and per set of attachments the largest area in this frame and
  // in the previous one ({width, height, previous width, previous height}),
  // so steady-state frames rarely restart passes to grow them.
  uint32_t render_area_needed_width_ = 0;
  uint32_t render_area_needed_height_ = 0;
  uint32_t current_render_area_width_ = 0;
  uint32_t current_render_area_height_ = 0;
  // Keyed by the textures of color attachments 0-3, depth and stencil.
  std::map<std::array<MTL::Texture*, 6>, std::array<uint32_t, 4>>
      render_area_by_attachments_;
  // occlusion_query (SPIRV-Cross path), as upstream XeniOS: every
  // EVENT_WRITE_ZPD is a report of a running sample counter (D3D subtracts
  // the report at a query's begin from the one at its end, and QueryBatch
  // subtracts adjacent reports). A report counts the draws since the previous
  // one, until the frame ends, in one visibility pool slot per render pass,
  // and reports retire in order. Fake walks a made-up count; fast and
  // fast-alt write a guess at once and correct it when the GPU is done;
  // strict writes only real counts, and the command processor waits for one
  // the guest is waiting on.
  struct MetalZPDReport {
    // Guest report address.
    uint32_t address = 0;
    // The command buffer of its last slot.
    uint64_t submission = 0;
    // Samples counted, once resolved.
    uint64_t delta = 0;
    bool resolved = false;
    // A draw it counts was skipped for a pending compile or found no slot.
    bool inexact = false;
    // Strict: the guest put D3D's pending sentinel in the report.
    bool awaited = false;
    // Fast modes: the guess written at once.
    bool speculative = false;
    uint64_t speculative_delta = 0;
    uint64_t speculative_value = 0;
    // Its place among the frame's reports, and what the last count at its
    // address and at its place predicted (UINT64_MAX: none yet), to keep
    // whichever has been closer (zpd_ordinal_score_).
    uint32_t ordinal = 0;
    uint64_t address_guess = UINT64_MAX;
    uint64_t ordinal_guess = UINT64_MAX;
    // {index, generation} of each slot.
    std::vector<std::pair<uint32_t, uint32_t>> slots;
  };
  // Re-reads occlusion_query at a frame boundary (and the first report);
  // a change retires every queued report under the old mode.
  void UpdateZPDMode();
  // The current report counts the draw being issued.
  bool IsZPDCounting() const {
    return zpd_mode_ != OcclusionQueryMode::kFake && zpd_measuring_ &&
           !zpd_current_.inexact;
  }
  // A draw was skipped while its shaders compile: counts it, and the current
  // report can't be counted exactly.
  void NoteDrawSkippedForCompile() {
    ++draw_stats_.compile_pending;
    if (IsZPDCounting()) {
      zpd_current_.inexact = true;
    }
  }
  // Strict: a counted draw waits for its shaders to compile.
  bool ZPDNeedsExactShaders() const {
    return zpd_mode_ == OcclusionQueryMode::kStrict && IsZPDCounting();
  }
  // Waits for a shader or pipeline compile to finish (up to 2 s), for
  // ZPDNeedsExactShaders.
  bool WaitForMslCompileDone(MslShader::MslTranslation* shader,
                             uint64_t pipeline_key);
  // Closes the open slot of the current report, if any.
  void CloseZPDSegment();
  // Reads the slots of the queued reports whose command buffers completed.
  void ResolveZPDReports();
  // Writes the queued reports that can be written, in order.
  void RetireZPDReports();
  // Strict: waits for the GPU to count a report the guest is waiting on.
  void AwaitZPDReports();
  // Drops every slot and report, writing what is known (at least one visible
  // sample) for those not counted yet.
  void FlushZPDReports();
  void WriteZPDReport(uint32_t address, uint64_t value);
  MetalZPDVisibilityPool zpd_visibility_pool_;
  // The current render encoder was created with the pool's buffer.
  bool render_encoder_has_zpd_visibility_ = false;
  OcclusionQueryMode zpd_mode_ = OcclusionQueryMode::kFake;
  bool zpd_mode_known_ = false;
  // Visibility results aren't available: fake for the session.
  bool zpd_force_fake_ = false;
  // Between a report and the end of the frame: draws are counted.
  bool zpd_measuring_ = false;
  // A slot is counting in the current render encoder.
  bool zpd_segment_open_ = false;
  MetalZPDReport zpd_current_;
  std::deque<MetalZPDReport> zpd_reports_;
  // Queued reports the guest is waiting on (strict).
  uint32_t zpd_awaited_reports_ = 0;
  // The counter after the last retired report, and after the last guess.
  uint64_t zpd_sample_counter_ = 0;
  uint64_t zpd_speculative_counter_ = 0;
  // Fake mode's made-up count per report.
  uint32_t zpd_fake_samples_ = 0;
  // Queued reports per guest address, to write only the last one's value.
  std::unordered_map<uint32_t, uint32_t> zpd_queued_by_address_;
  // Per guest report address: the last counted delta.
  std::unordered_map<uint32_t, uint64_t> zpd_deltas_by_address_;
  // Games that take their queries' reports from a rotating pool (Assassin's
  // Creed Revelations) put a different object's query at an address each
  // frame, so the address's last count is the wrong guess; the query's place
  // in the frame is then the steady key. Reports since the last swap, the
  // last delta per place (UINT64_MAX: none), and which guess has been closer
  // lately (above 0: by place).
  uint32_t zpd_frame_reports_ = 0;
  std::vector<uint64_t> zpd_deltas_by_ordinal_;
  int32_t zpd_ordinal_score_ = 0;
  NS::AutoreleasePool* command_buffer_autorelease_pool_ = nullptr;

  // Tracks resources marked via useResource for the current render encoder
  // to avoid redundant driver calls across draws within the same encoder.
  std::unordered_map<MTL::Resource*, uint32_t> render_encoder_resource_usage_;
  std::unordered_set<MTL::Heap*> render_encoder_heap_usage_;

  // Shared memory for Xbox 360 memory access
  std::unique_ptr<MetalSharedMemory> shared_memory_;
  std::unique_ptr<MetalPrimitiveProcessor> primitive_processor_;
  bool frame_open_ = false;

  bool saw_swap_ = false;
  uint32_t last_swap_ptr_ = 0;
  uint32_t last_swap_width_ = 0;
  uint32_t last_swap_height_ = 0;
  std::unordered_map<uint32_t, bool> swap_dest_swaps_by_base_;

 public:
  MetalSharedMemory* shared_memory() const { return shared_memory_.get(); }
  MetalRenderTargetCache* render_target_cache() const {
    return render_target_cache_.get();
  }
  MetalTextureCache* texture_cache() const { return texture_cache_.get(); }

 private:
#if METAL_SHADER_CONVERTER_AVAILABLE
  // MSC shader translation components
  std::unique_ptr<DxbcShaderTranslator> shader_translator_;
  std::unique_ptr<DxbcToDxilConverter> dxbc_to_dxil_converter_;
  std::unique_ptr<MetalShaderConverter> metal_shader_converter_;
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  // Shared between MSC and SPIRV-Cross paths for AnalyzeUcode.
  StringBuffer ucode_disasm_buffer_;

  // SPIRV-Cross (MSL) path - shader translator and cache.
  std::unique_ptr<SpirvShaderTranslator> spirv_shader_translator_;
  // Framebuffer fetch (Apple GPUs) for metal_fixed16_shader_blend.
  bool fixed16_shader_blend_supported_ = false;
  std::unordered_map<uint64_t, std::unique_ptr<MslShader>> msl_shader_cache_;
  SpirvShaderTranslator::SystemConstants spirv_system_constants_ = {};
  SpirvShaderTranslator::ClipPlaneConstants spirv_clip_plane_constants_ = {};
  SpirvShaderTranslator::TessellationConstants spirv_tessellation_constants_ =
      {};
  struct MslShaderCompileRequest {
    MslShader::MslTranslation* translation = nullptr;
    uint64_t shader_hash = 0;
    uint64_t modification = 0;
    bool is_ios = false;
    uint8_t priority = 0;
    // Queue order within a priority: the latest request first. A shader a draw
    // still waits for in a later frame is queued again (and its older entries
    // dropped), so what the current frame needs runs before what a draw wanted
    // once.
    uint64_t queue_arrival = 0;
  };
  struct MslPipelineCompileRequest {
    uint64_t pipeline_key = 0;
    uint64_t vertex_shader_hash = 0;
    uint64_t vertex_modification = 0;
    uint64_t pixel_shader_hash = 0;
    uint64_t pixel_modification = 0;
    MTL::Function* vertex_function = nullptr;
    MTL::Function* fragment_function = nullptr;
    uint32_t sample_count = 1;
    MTL::PixelFormat color_formats[4] = {
        MTL::PixelFormatInvalid, MTL::PixelFormatInvalid,
        MTL::PixelFormatInvalid, MTL::PixelFormatInvalid};
    MTL::PixelFormat depth_format = MTL::PixelFormatInvalid;
    MTL::PixelFormat stencil_format = MTL::PixelFormatInvalid;
    uint32_t normalized_color_mask = 0;
    uint32_t alpha_to_mask_enable = 0;
    uint32_t blendcontrol[4] = {};
    uint8_t priority = 0;
    uint64_t queue_arrival = 0;
  };
  // Highest priority first, then the latest request (see queue_arrival): a
  // heap ordered by priority alone left some compiles queued for over 10 s
  // while newer ones ran, and oldest first left shaders the current frame
  // draws with queued behind ones only an earlier frame used (Black Ops:
  // 11 s in the queue for a 0.3 s compile).
  struct MslShaderCompileRequestCompare {
    bool operator()(const MslShaderCompileRequest& a,
                    const MslShaderCompileRequest& b) const {
      if (a.priority != b.priority) {
        return a.priority < b.priority;
      }
      return a.queue_arrival < b.queue_arrival;
    }
  };
  struct MslPipelineCompileRequestCompare {
    bool operator()(const MslPipelineCompileRequest& a,
                    const MslPipelineCompileRequest& b) const {
      if (a.priority != b.priority) {
        return a.priority < b.priority;
      }
      return a.queue_arrival > b.queue_arrival;
    }
  };
  std::priority_queue<MslShaderCompileRequest,
                      std::vector<MslShaderCompileRequest>,
                      MslShaderCompileRequestCompare>
      msl_shader_compile_queue_;
  std::priority_queue<MslPipelineCompileRequest,
                      std::vector<MslPipelineCompileRequest>,
                      MslPipelineCompileRequestCompare>
      msl_pipeline_compile_queue_;
  // Pending shader compiles, with the queue_arrival of their latest entry (the
  // only one compiled).
  std::unordered_map<MslShader::MslTranslation*, uint64_t>
      msl_shader_compile_pending_;
  std::unordered_set<MslShader::MslTranslation*> msl_shader_compile_failed_;
  std::unordered_set<uint64_t> msl_pipeline_compile_pending_;
  // Pipelines a compile thread is building now (a subset of the pending ones).
  std::unordered_set<uint64_t> msl_pipeline_compile_running_;
  // The pipeline GetOrCreateMslPipelineState last found pending (command
  // processor thread only), for WaitForMslCompileProgress.
  uint64_t msl_last_pending_pipeline_key_ = 0;
  std::unordered_set<uint64_t> msl_pipeline_compile_failed_;
  std::mutex msl_shader_compile_mutex_;
  std::condition_variable msl_shader_compile_cv_;
  std::vector<std::thread> msl_shader_compile_threads_;
  size_t msl_shader_compile_busy_ = 0;
  bool msl_shader_compile_shutdown_ = false;
  // Compiles queued so far (the next queue_arrival) and finished so far, under
  // msl_shader_compile_mutex_; msl_compile_done_cv_ is notified on each
  // finish, for draws waiting on a compile (metal_async_compile_wait_ms).
  uint64_t msl_compile_arrivals_ = 0;
  uint64_t msl_compile_completions_ = 0;
  // msl_compile_arrivals_ when the current frame began: a pending shader whose
  // latest entry is older is queued again when a draw asks for it.
  uint64_t msl_compile_frame_arrival_ = 0;
  std::condition_variable msl_compile_done_cv_;
  // Time draws spent waiting for compiles in the current frame.
  uint64_t msl_compile_wait_used_us_ = 0;
  // Compiles a draw already waited for once (metal_async_compile_wait_once).
  // GPU thread only.
  std::unordered_set<const void*> msl_compile_waited_shaders_;
  std::unordered_set<uint64_t> msl_compile_waited_pipelines_;
  // Waits up to the rest of this frame's metal_async_compile_wait_ms budget
  // for any compile to finish; false when there is no budget (left).
  // With metal_async_compile_wait_started_only, no wait for a shader
  // (shader set) or pipeline (pipeline_key) still queued behind others.
  bool WaitForMslCompileProgress(MslShader::MslTranslation* shader,
                                 uint64_t pipeline_key);
  std::atomic<int64_t> msl_shader_compile_failure_last_log_ns_{0};
  std::atomic<int64_t> msl_pipeline_compile_failure_last_log_ns_{0};
  std::atomic<int64_t> msl_pipeline_pending_last_log_ns_{0};

  // Draw-path diagnostics: what happened to every guest draw since the last
  // report. Logged from IssueSwap every kDrawStatsFrames presented frames and
  // only touched on the command processor thread.
  static constexpr uint32_t kDrawStatsFrames = 120;
  struct DrawStats {
    uint32_t frames = 0;
    uint32_t issued = 0;            // IssueDraw calls, resolves included.
    uint32_t copies = 0;            // EDRAM resolves (IssueCopy).
    uint32_t no_rasterization = 0;  // Guest state rasterizes nothing.
    uint32_t no_vertices = 0;       // Primitive processing left no vertices.
    uint32_t compile_pending = 0;   // Shader or pipeline still compiling.
    // Depth clears through a 4x view written into the owner of the tiles
    // instead (depth_clear_retarget_4x).
    uint32_t depth_clear_retargets = 0;
    uint32_t encoded = 0;  // Reached a Metal draw call.
    uint64_t encoded_vertices = 0;
    // Host time between guest swaps (performance diagnostics).
    uint64_t frame_us_total = 0;
    uint64_t frame_us_max = 0;
    uint32_t frames_over_33ms = 0;
    uint32_t frames_over_50ms = 0;
  };
  DrawStats draw_stats_;
  // metal_frame_detail_log: its value when last seen (a change starts a
  // capture), and the passes, draws and draw_stats_ at the frame start.
  int32_t frame_detail_setting_ = 0;
  // metal_gpu_trace_frames: its value when last seen, and the frames of the
  // current recording still to write.
  int32_t gpu_trace_setting_ = 0;
  uint32_t gpu_trace_frames_left_ = 0;
  uint32_t frame_detail_passes_ = 0;
  uint32_t frame_detail_draws_ = 0;
  DrawStats frame_detail_stats_;
  // metal_frame_detail_log: depth resolves whose results are sampled on a
  // grid once their command buffer completes (LogResolveProbes).
  struct MetalResolveProbe {
    uint32_t address = 0;  // RB_COPY_DEST_BASE.
    // What the resolve wrote.
    uint32_t written_begin = 0;
    uint32_t written_end = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    xenos::Endian endian = xenos::Endian::kNone;
    // D24FS8 (20e4) rather than 24-bit unorm depth.
    bool is_float = false;
    uint32_t draw = 0;
    uint64_t submission = 0;
    // Copies made right after the resolve, as later resolves to the same
    // address overwrite it before its command buffer completes: the range it
    // wrote (from written_begin), and the EDRAM tiles of the 1x depth surface
    // it read (from edram_base_tiles).
    MTL::Buffer* snapshot = nullptr;
    MTL::Buffer* edram_snapshot = nullptr;
    uint32_t edram_base_tiles = 0;
    uint32_t edram_pitch_tiles = 0;
    // Not 0: not a resolve but the EDRAM of a 24-bit unorm depth target at the
    // start of this frame detail pass (width and height in EDRAM samples).
    uint32_t pass = 0;
    // A color resolve (the destination format, a xenos::ColorFormat) rather
    // than depth.
    bool is_color = false;
    bool color_swap = false;
    uint32_t color_format = 0;
    int32_t color_exp_bias = 0;
    uint32_t color_endian128 = 0;
  };
  std::vector<MetalResolveProbe> resolve_probes_;
  void LogColorResolveProbe(const MetalResolveProbe& probe,
                            const uint8_t* probe_memory,
                            uint32_t probe_memory_base);
  std::chrono::steady_clock::time_point metal_perf_last_swap_{};
  std::unordered_map<uint64_t, MTL::RenderPipelineState*> msl_pipeline_cache_;

  // SPIRV-Cross tessellation support.
  MTL::ComputePipelineState* tess_factor_pipeline_tri_ = nullptr;
  MTL::ComputePipelineState* tess_factor_pipeline_quad_ = nullptr;
  // Adaptive tessellation factor pipelines (read per-edge factors from shared
  // memory instead of using a uniform value).
  MTL::ComputePipelineState* tess_factor_pipeline_adaptive_tri_ = nullptr;
  MTL::ComputePipelineState* tess_factor_pipeline_adaptive_quad_ = nullptr;
  MTL::Buffer* tess_factor_buffer_ = nullptr;
  uint32_t tess_factor_buffer_patch_capacity_ = 0;
  std::unordered_map<uint64_t, MTL::RenderPipelineState*>
      msl_tess_pipeline_cache_;
  bool InitializeMslTessellation();
  void ShutdownMslTessellation();
  MTL::RenderPipelineState* GetOrCreateMslTessPipelineState(
      MslShader::MslTranslation* domain_translation,
      MslShader::MslTranslation* pixel_translation,
      Shader::HostVertexShaderType host_vertex_shader_type,
      const RegisterFile& regs);
  bool EnsureTessFactorBuffer(uint32_t patch_count);

#if METAL_SHADER_CONVERTER_AVAILABLE
  // MSC shader cache (keyed by ucode hash)
  std::unordered_map<uint64_t, std::unique_ptr<MetalShader>> shader_cache_;

  // MSC pipeline caches (keyed by shader combination)
  std::unordered_map<uint64_t, MTL::RenderPipelineState*> pipeline_cache_;
  std::unordered_map<uint64_t, GeometryPipelineState> geometry_pipeline_cache_;
  std::unordered_map<MetalShader::MetalTranslation*, GeometryVertexStageState>
      geometry_vertex_stage_cache_;
  std::unordered_map<GeometryShaderKey, GeometryShaderStageState,
                     GeometryShaderKey::Hasher>
      geometry_shader_stage_cache_;
  std::unordered_map<uint32_t, TessellationVertexStageState>
      tessellation_vertex_stage_cache_;
  std::unordered_map<uint64_t, TessellationHullStageState>
      tessellation_hull_stage_cache_;
  std::unordered_map<uint64_t, TessellationDomainStageState>
      tessellation_domain_stage_cache_;
  std::unordered_map<uint64_t, TessellationPipelineState>
      tessellation_pipeline_cache_;
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  struct DepthStencilStateKey {
    uint32_t depth_control;
    uint32_t stencil_ref_mask_front;
    uint32_t stencil_ref_mask_back;
    uint32_t polygonal_and_backface;
    bool operator==(const DepthStencilStateKey& other) const {
      return depth_control == other.depth_control &&
             stencil_ref_mask_front == other.stencil_ref_mask_front &&
             stencil_ref_mask_back == other.stencil_ref_mask_back &&
             polygonal_and_backface == other.polygonal_and_backface;
    }
    struct Hasher {
      size_t operator()(const DepthStencilStateKey& key) const {
        size_t h = size_t(key.depth_control);
        h ^= size_t(key.stencil_ref_mask_front) << 1;
        h ^= size_t(key.stencil_ref_mask_back) << 2;
        h ^= size_t(key.polygonal_and_backface) << 3;
        return h;
      }
    };
  };

  std::unordered_map<DepthStencilStateKey, MTL::DepthStencilState*,
                     DepthStencilStateKey::Hasher>
      depth_stencil_state_cache_;

  bool mesh_shader_supported_ = false;

  // Texture cache for guest texture uploads
  std::unique_ptr<MetalTextureCache> texture_cache_;

  // Render target cache for framebuffer management
  std::unique_ptr<MetalRenderTargetCache> render_target_cache_;

  // Null resources for unbound slots (shared between MSC and SPIRV-Cross)
  MTL::Buffer* null_buffer_ = nullptr;
  // {binding, binding} index records for spirv2air shaders (Spirv2airLayout).
  MTL::Buffer* spirv2air_texture_indices_ = nullptr;
  MTL::Texture* null_texture_ = nullptr;
  MTL::SamplerState* null_sampler_ = nullptr;

  // Uniforms buffer and draw ring count (shared between MSC and SPIRV-Cross)
  MTL::Buffer* uniforms_buffer_ = nullptr;
  // SPIRV path may rotate through multiple uniforms buffers within a single
  // Metal command buffer (at ring wrap boundaries). Track all of them so
  // completion handlers can return every buffer to the available pool.
  std::vector<MTL::Buffer*> command_buffer_spirv_uniform_buffers_;
  size_t draw_ring_count_ = 0;
#if !METAL_SHADER_CONVERTER_AVAILABLE
  // Owning storage for all SPIRV-Cross uniforms buffers allocated for the
  // current context.
  std::vector<MTL::Buffer*> spirv_uniforms_pool_;
  // Reusable SPIRV-Cross uniforms buffers returned from completed command
  // buffers to reduce iOS allocation churn.
  std::vector<MTL::Buffer*> spirv_uniforms_available_;
  std::mutex spirv_uniforms_mutex_;
  dispatch_semaphore_t spirv_uniforms_available_semaphore_ = nullptr;
  bool spirv_uniforms_pool_initialized_ = false;
  // Guarded by msl_pipeline_archive_mutex_.
  std::mutex msl_pipeline_archive_mutex_;
  MTL::BinaryArchive* msl_pipeline_archive_ = nullptr;
  std::filesystem::path msl_pipeline_archive_path_;
  uint32_t msl_pipeline_archive_unsaved_ = 0;
  uint64_t msl_pipeline_archive_hits_ = 0;
  uint64_t msl_pipeline_archive_misses_ = 0;
#endif  // !METAL_SHADER_CONVERTER_AVAILABLE
  std::vector<std::shared_ptr<SpirvArgumentBufferPage>> spirv_argbuf_pool_;
  std::vector<std::shared_ptr<SpirvArgumentBufferPage>>
      command_buffer_spirv_argbuf_pages_;
  std::unordered_map<MTL::CommandBuffer*,
                     std::vector<std::shared_ptr<SpirvArgumentBufferPage>>>
      pending_spirv_argbuf_releases_;
  std::mutex spirv_argbuf_mutex_;

#if METAL_SHADER_CONVERTER_AVAILABLE
  // IR Converter runtime buffers for shader resource binding (MSC path)
  MTL::Buffer* res_heap_ab_ = nullptr;
  MTL::Buffer* smp_heap_ab_ = nullptr;
  MTL::Buffer* cbv_heap_ab_ = nullptr;
  MTL::Buffer* top_level_ab_ = nullptr;
  MTL::Buffer* draw_args_buffer_ = nullptr;
  MTL::Buffer* tessellator_tables_buffer_ = nullptr;
  std::shared_ptr<DrawRingBuffers> active_draw_ring_;
  std::vector<std::shared_ptr<DrawRingBuffers>> draw_ring_pool_;
  std::vector<std::shared_ptr<DrawRingBuffers>> command_buffer_draw_rings_;
  std::unordered_map<MTL::CommandBuffer*,
                     std::vector<std::shared_ptr<DrawRingBuffers>>>
      pending_draw_ring_releases_;
  std::mutex draw_ring_mutex_;
  std::condition_variable draw_ring_pool_cv_;
  uint64_t draw_ring_pool_max_bytes_ = 0;
  uint64_t draw_ring_pool_total_bytes_ = 0;
  uint32_t draw_ring_pool_in_use_count_ = 0;
  uint64_t draw_ring_pool_wait_count_ = 0;
  uint64_t draw_ring_pool_timeout_count_ = 0;
  std::atomic<int64_t> draw_ring_pool_last_log_ns_{0};
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  MTL::Library* depth_only_pixel_library_ = nullptr;
  std::string depth_only_pixel_function_name_;

#if METAL_SHADER_CONVERTER_AVAILABLE
  // System constants - matches DxbcShaderTranslator::SystemConstants layout
  DxbcShaderTranslator::SystemConstants system_constants_;
  bool system_constants_dirty_ = true;
#endif  // METAL_SHADER_CONVERTER_AVAILABLE
  bool logged_missing_texture_warning_ = false;
  // SPIRV-Cross system/clip/tess constants versioning.
  // Each ring-table slot tracks the last source version copied into it so
  // draws can skip per-draw memcmp/copy churn for unchanged constants.
  uint64_t msl_system_constants_version_ = 1;
  uint64_t msl_clip_plane_constants_version_ = 1;
  uint64_t msl_tessellation_constants_version_ = 1;
  MTL::Buffer* msl_constants_versioned_uniform_buffer_ = nullptr;
  std::vector<uint64_t> msl_system_constants_written_vertex_versions_;
  std::vector<uint64_t> msl_system_constants_written_pixel_versions_;
  std::vector<uint64_t> msl_clip_plane_constants_written_vertex_versions_;
  std::vector<uint64_t> msl_tessellation_constants_written_vertex_versions_;
  std::vector<uint64_t> msl_tessellation_constants_written_pixel_versions_;
  // SPIRV-Cross path: highest texture/sampler slot counts bound on the current
  // render encoder. Used to clear trailing slots when a later draw uses fewer
  // resources, preventing stale state leakage between draws.
  uint32_t msl_bound_vertex_texture_count_ = 0;
  uint32_t msl_bound_pixel_texture_count_ = 0;
  uint32_t msl_bound_vertex_sampler_count_ = 0;
  uint32_t msl_bound_pixel_sampler_count_ = 0;
  uint64_t msl_bound_vertex_texture_binding_uid_ = 0;
  uint64_t msl_bound_pixel_texture_binding_uid_ = 0;
  uint64_t msl_bound_vertex_sampler_binding_uid_ = 0;
  uint64_t msl_bound_pixel_sampler_binding_uid_ = 0;
  std::array<MTL::Texture*, MslTextureIndex::kMaxPerStage>
      msl_bound_vertex_textures_{};
  std::array<MTL::Texture*, MslTextureIndex::kMaxPerStage>
      msl_bound_pixel_textures_{};
  std::array<MTL::SamplerState*, MslSamplerIndex::kMaxPerStage>
      msl_bound_vertex_samplers_{};
  std::array<MTL::SamplerState*, MslSamplerIndex::kMaxPerStage>
      msl_bound_pixel_samplers_{};
  MTL::Buffer* msl_bound_vertex_argument_buffer_ = nullptr;
  MTL::Buffer* msl_bound_pixel_argument_buffer_ = nullptr;
  NS::UInteger msl_bound_vertex_argument_buffer_offset_ = 0;
  NS::UInteger msl_bound_pixel_argument_buffer_offset_ = 0;
  bool msl_bound_vertex_argument_buffer_offset_valid_ = false;
  bool msl_bound_pixel_argument_buffer_offset_valid_ = false;
  MTL::Buffer* msl_bound_shared_memory_buffer_ = nullptr;
  MTL::Buffer* msl_bound_null_buffer_ = nullptr;
  // Cached argument buffer content for change detection — skip re-encoding
  // when textures/samplers haven't changed between draws.
  std::array<const MTL::Texture*, MslTextureIndex::kMaxPerStage>
      msl_last_argbuf_vertex_textures_{};
  uint32_t msl_last_argbuf_vertex_texture_count_ = 0;
  std::array<const MTL::SamplerState*, MslSamplerIndex::kMaxPerStage>
      msl_last_argbuf_vertex_samplers_{};
  uint32_t msl_last_argbuf_vertex_sampler_count_ = 0;
  MTL::Buffer* msl_last_argbuf_vertex_buffer_ = nullptr;
  NS::UInteger msl_last_argbuf_vertex_offset_ = 0;
  const MslShader::MslTranslation* msl_last_argbuf_vertex_translation_ =
      nullptr;
  uint32_t msl_last_argbuf_vertex_encoded_length_ = 0;
  uint64_t msl_last_argbuf_vertex_layout_uid_ = 0;
  std::array<const MTL::Texture*, MslTextureIndex::kMaxPerStage>
      msl_last_argbuf_pixel_textures_{};
  uint32_t msl_last_argbuf_pixel_texture_count_ = 0;
  std::array<const MTL::SamplerState*, MslSamplerIndex::kMaxPerStage>
      msl_last_argbuf_pixel_samplers_{};
  uint32_t msl_last_argbuf_pixel_sampler_count_ = 0;
  MTL::Buffer* msl_last_argbuf_pixel_buffer_ = nullptr;
  NS::UInteger msl_last_argbuf_pixel_offset_ = 0;
  const MslShader::MslTranslation* msl_last_argbuf_pixel_translation_ = nullptr;
  uint32_t msl_last_argbuf_pixel_encoded_length_ = 0;
  uint64_t msl_last_argbuf_pixel_layout_uid_ = 0;
  // D3D12-style SPIRV constant cache state.
  std::array<uint64_t, 4> msl_current_float_constant_map_vertex_{};
  std::array<uint64_t, 4> msl_current_float_constant_map_pixel_{};
  bool msl_float_constants_dirty_vertex_ = true;
  bool msl_float_constants_dirty_pixel_ = true;
  bool msl_bool_loop_constants_dirty_ = true;
  bool msl_fetch_constants_dirty_ = true;
  // metal_inline_shader_constants: versions of the cached float, bool/loop and
  // fetch constants (bumped when rebuilt), and per constant block slot (system
  // vertex, pixel; float vertex, pixel; bool/loop vertex, pixel; fetch vertex,
  // pixel; clip plane; tessellation vertex, pixel) the version passed with
  // set*Bytes in the current render encoder (0 for none).
  uint64_t msl_float_constants_version_vertex_ = 1;
  uint64_t msl_float_constants_version_pixel_ = 1;
  uint64_t msl_bool_loop_constants_version_ = 1;
  uint64_t msl_fetch_constants_version_ = 1;
  std::array<uint64_t, 11> msl_inline_constants_bound_versions_{};
  std::array<uint8_t, kCbvSizeBytes> msl_cached_float_constants_vertex_{};
  std::array<uint8_t, kCbvSizeBytes> msl_cached_float_constants_pixel_{};
  std::array<uint8_t, kCbvSizeBytes> msl_cached_bool_loop_constants_{};
  std::array<uint8_t, kCbvSizeBytes> msl_cached_fetch_constants_{};
  // Uniforms slot binding dedupe.
  MTL::Buffer* msl_bound_uniforms_buffer_ = nullptr;
  NS::UInteger msl_bound_uniforms_vs_base_offset_ = 0;
  NS::UInteger msl_bound_uniforms_ps_base_offset_ = 0;
  bool msl_bound_uniforms_offsets_valid_ = false;
  MTL::RenderPipelineState* msl_bound_pipeline_state_ = nullptr;
  bool msl_viewport_valid_ = false;
  MTL::Viewport msl_viewport_ = {};
  bool msl_scissor_valid_ = false;
  MTL::ScissorRect msl_scissor_ = {};
  bool msl_rasterizer_state_valid_ = false;
  MTL::CullMode msl_cull_mode_ = MTL::CullModeNone;
  MTL::Winding msl_winding_ = MTL::WindingClockwise;
  MTL::TriangleFillMode msl_fill_mode_ = MTL::TriangleFillModeFill;
  float msl_depth_bias_constant_ = 0.0f;
  float msl_depth_bias_slope_ = 0.0f;
  float msl_depth_bias_clamp_ = 0.0f;
  MTL::DepthClipMode msl_depth_clip_mode_ = MTL::DepthClipModeClip;
  MTL::DepthStencilState* msl_depth_stencil_state_ = nullptr;
  bool msl_stencil_reference_valid_ = false;
  uint32_t msl_stencil_reference_ = 0;

  // Fixed-function dynamic state cached per render encoder.
  float ff_blend_factor_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  bool ff_blend_factor_valid_ = false;

#if METAL_SHADER_CONVERTER_AVAILABLE
  std::filesystem::path shader_storage_root_;
  std::filesystem::path shader_storage_local_root_;
  std::filesystem::path shader_storage_title_root_;
  std::filesystem::path metallib_cache_dir_;
  std::filesystem::path pipeline_disk_cache_path_;
  std::filesystem::path pipeline_binary_archive_path_;
  std::unordered_set<uint64_t> pipeline_disk_cache_keys_;
  std::vector<PipelineDiskCacheEntry> pipeline_disk_cache_entries_;
  FILE* pipeline_disk_cache_file_ = nullptr;
  MTL::BinaryArchive* pipeline_binary_archive_ = nullptr;
  bool pipeline_binary_archive_dirty_ = false;
  std::mutex pipeline_binary_archive_mutex_;
#endif  // METAL_SHADER_CONVERTER_AVAILABLE

  std::atomic<uint64_t> completed_command_buffers_{0};
  std::atomic<uint32_t> pending_completion_handlers_{0};
  // Shader-done fences (guest physical address, value as stored) waiting for
  // the open command buffer, stored by its completion handler.
  std::vector<std::pair<uint32_t, uint32_t>> pending_shader_done_fences_;
  // Adds the completion handler storing pending_shader_done_fences_ to a
  // command buffer about to be committed.
  void AttachShaderDoneFences(MTL::CommandBuffer* command_buffer);
  uint64_t submission_current_ = 0;
  uint64_t submission_completed_processed_ = 0;

  // Draw counter for ring-buffer descriptor heap allocation
  // Each draw uses a different region of the descriptor heap to avoid
  // overwriting previous draws' descriptors before GPU execution
  uint32_t current_draw_index_ = 0;
  bool copy_resolve_writes_pending_ = false;

  // Memexport tracking for shared memory invalidation.
  std::vector<draw_util::MemExportRange> memexport_ranges_;

  bool gamma_ramp_256_entry_table_up_to_date_ = false;
  bool gamma_ramp_pwl_up_to_date_ = false;

  // Track memory regions written by IssueCopy (resolve) during trace playback.

  // This prevents the trace player from overwriting resolved data with stale
  // data from the trace file.
  struct ResolvedRange {
    uint32_t base;
    uint32_t length;
  };
  std::vector<ResolvedRange> resolved_memory_ranges_;
};

}  // namespace metal
}  // namespace gpu
}  // namespace xe

#endif  // XENIA_GPU_METAL_METAL_COMMAND_PROCESSOR_H_
