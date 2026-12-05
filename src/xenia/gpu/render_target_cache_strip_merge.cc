/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// RenderTargetCache's side of strip merge (strip_merge.h): strip-merged
// render targets, which hold every strip of a merged predicated tiling session
// as bands of rows, the first band in the EDRAM ownership of the first strip's
// tiles, and their ordinary twins, which take the last band at the end.

#include <algorithm>
#include <cstring>
#include <vector>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/gpu/render_target_cache.h"
#include "xenia/gpu/xenos.h"

DECLARE_bool(strip_merge_log);

namespace xe {
namespace gpu {

const char* RenderTargetCache::BeginStripMerge(uint32_t band_count,
                                               uint32_t band_tile_rows,
                                               uint32_t pitch_tiles_at_32bpp,
                                               xenos::MsaaSamples msaa_samples,
                                               uint32_t frame_rows) {
  if (GetPath() != Path::kHostRenderTargets) {
    return "the render targets aren't host ones";
  }
  if (band_count < 2 || !band_tile_rows || !pitch_tiles_at_32bpp) {
    return "no bands";
  }
  if (band_count > StripMerge::kMaxStrips) {
    return "more strips than merged render targets have bands";
  }
  if (draw_resolution_scale_x() != 1 || draw_resolution_scale_y() != 1) {
    return "the draw resolution is scaled";
  }
  uint32_t tile_height = xenos::kEdramTileHeightSamples >>
                         uint32_t(msaa_samples >= xenos::MsaaSamples::k2X);
  if (uint64_t(band_count) * band_tile_rows * tile_height >
      GetRenderTargetHeight(pitch_tiles_at_32bpp, msaa_samples)) {
    return "the bands don't fit in a render target";
  }
  // A merged resolve dumps every strip's rows into the EDRAM buffer at once.
  if (uint64_t((frame_rows + tile_height - 1) / tile_height) *
          pitch_tiles_at_32bpp >
      xenos::kEdramTileCount) {
    return "the frame's rows don't fit in the EDRAM";
  }
  strip_merge_band_count_ = band_count;
  strip_merge_band_tile_rows_ = band_tile_rows;
  strip_merge_active_ = true;
  // Nothing bound before may stay bound: the strip surface's render targets
  // are other ones now.
  are_accumulated_render_targets_valid_ = false;
  return nullptr;
}

void RenderTargetCache::AppendStripMergeCopies(
    RenderTargetKey key, uint32_t start_tiles, uint32_t end_tiles,
    uint32_t source_band, uint32_t source_band_tile_rows, uint32_t dest_band,
    std::vector<StripMergeCopy>& copies_out) const {
  uint32_t band_rows = GetStripMergeBandRows(key.msaa_samples);
  uint32_t tile_height = xenos::kEdramTileHeightSamples >>
                         uint32_t(key.msaa_samples >= xenos::MsaaSamples::k2X);
  // Rows of the first band from which source_band - 1 is read.
  uint32_t split_row = source_band && source_band_tile_rows
                           ? source_band_tile_rows * tile_height
                           : band_rows;
  auto append = [&](uint32_t range_start, uint32_t range_end) {
    Transfer::Rectangle rectangles[Transfer::kMaxRectanglesWithoutCutout];
    uint32_t rectangle_count = Transfer::GetRangeRectangles(
        range_start, range_end, key.base_tiles, key.GetPitchTiles(),
        key.msaa_samples, key.Is64bpp(), rectangles);
    for (uint32_t i = 0; i < rectangle_count; ++i) {
      Transfer::Rectangle rectangle = rectangles[i];
      // Only the first band's rows are in the EDRAM.
      if (rectangle.y_pixels >= band_rows) {
        continue;
      }
      rectangle.height_pixels =
          std::min(rectangle.height_pixels, band_rows - rectangle.y_pixels);
      uint32_t rectangle_bottom = rectangle.y_pixels + rectangle.height_pixels;
      if (rectangle.y_pixels < split_row) {
        StripMergeCopy& copy = copies_out.emplace_back();
        copy.rectangle = rectangle;
        copy.rectangle.height_pixels =
            std::min(rectangle_bottom, split_row) - rectangle.y_pixels;
        copy.source_y_offset = source_band * band_rows;
        copy.dest_y_offset = dest_band * band_rows;
      }
      if (rectangle_bottom > split_row) {
        StripMergeCopy& copy = copies_out.emplace_back();
        copy.rectangle = rectangle;
        copy.rectangle.y_pixels = std::max(rectangle.y_pixels, split_row);
        copy.rectangle.height_pixels =
            rectangle_bottom - copy.rectangle.y_pixels;
        copy.source_y_offset = (source_band - 1) * band_rows;
        copy.dest_y_offset = dest_band * band_rows;
      }
    }
  };
  // Ranges past the EDRAM end are the tail after addressing wrapping, given
  // as two by the ownership map.
  append(start_tiles, end_tiles);
}

void RenderTargetCache::ReplaceOwnershipKey(RenderTargetKey key,
                                            RenderTargetKey replacement) {
  for (auto& range_pair : ownership_ranges_) {
    OwnershipRange& range = range_pair.second;
    bool replaced = false;
    for (RenderTargetKey* range_key :
         {&range.render_target, &range.host_depth_render_target_unorm24,
          &range.host_depth_render_target_float24}) {
      if (*range_key == key) {
        *range_key = replacement;
        replaced = true;
      }
    }
    if (range.intact_render_target == key ||
        (replaced && range.intact_render_target == replacement)) {
      range.intact_render_target = RenderTargetKey();
    }
    if (replaced) {
      // Nothing else is known to hold what the replacement now does.
      range.intact_render_target = RenderTargetKey();
    }
  }
  for (auto it = ownership_ranges_.begin(); it != ownership_ranges_.end();) {
    auto it_next = std::next(it);
    if (it_next != ownership_ranges_.end() &&
        it->second.end_tiles == it_next->first &&
        it_next->second.AreOwnersSame(it->second)) {
      it->second.end_tiles = it_next->second.end_tiles;
      ownership_ranges_.erase(it_next);
      continue;
    }
    it = it_next;
  }
}

void RenderTargetCache::EndStripMerge(uint32_t band, uint32_t band_tile_rows) {
  if (!strip_merge_active_) {
    return;
  }
  strip_merge_active_ = false;
  // Every strip-merged render target referenced by the ownership.
  std::vector<RenderTargetKey> merged_keys;
  auto note_key = [&](RenderTargetKey key) {
    if (key.strip_merged && std::find(merged_keys.cbegin(), merged_keys.cend(),
                                      key) == merged_keys.cend()) {
      merged_keys.push_back(key);
    }
  };
  for (const auto& range_pair : ownership_ranges_) {
    note_key(range_pair.second.render_target);
    note_key(range_pair.second.host_depth_render_target_unorm24);
    note_key(range_pair.second.host_depth_render_target_float24);
  }
  std::vector<StripMergeCopy> copies;
  for (RenderTargetKey key : merged_keys) {
    RenderTargetKey twin_key = key;
    twin_key.strip_merged = 0;
    auto source_it = render_targets_.find(key);
    RenderTarget* source =
        source_it != render_targets_.end() ? source_it->second : nullptr;
    RenderTarget* twin = source ? GetOrCreateRenderTarget(twin_key) : nullptr;
    // The ranges it owns (as the host depth of others, its own copy is what
    // the twin gets too).
    copies.clear();
    uint32_t tile_count = 0;
    for (const auto& range_pair : ownership_ranges_) {
      const OwnershipRange& range = range_pair.second;
      if (range.render_target != key &&
          range.host_depth_render_target_unorm24 != key &&
          range.host_depth_render_target_float24 != key) {
        continue;
      }
      tile_count += range.end_tiles - range_pair.first;
      AppendStripMergeCopies(key, range_pair.first, range.end_tiles, band,
                             band_tile_rows, 0, copies);
    }
    bool copied = twin && (copies.empty() ||
                           PerformStripMergeCopies(source, twin, copies));
    if (!copied) {
      XELOGE("Strip merge: failed to move {} into its twin",
             key.GetDebugName());
    }
    if (cvars::strip_merge_log) {
      XELOGI("Strip merge: band {} of {} moves into its twin, {} tiles", band,
             key.GetDebugName(), tile_count);
    }
    // The twin takes the strip-merged render target's place (or nothing, if
    // it couldn't, then the tiles are someone else's to fill).
    ReplaceOwnershipKey(key, copied ? twin_key : RenderTargetKey());
  }
  // Nothing bound may still refer to a strip-merged render target.
  are_accumulated_render_targets_valid_ = false;
  std::memset(last_update_accumulated_render_targets_, 0,
              sizeof(last_update_accumulated_render_targets_));
  std::memset(last_update_used_render_targets_, 0,
              sizeof(last_update_used_render_targets_));
}

bool RenderTargetCache::SeedStripMergeCarry(uint32_t band, uint32_t band_count,
                                            uint32_t band_tile_rows,
                                            uint32_t pitch_tiles_at_32bpp,
                                            xenos::MsaaSamples msaa_samples) {
  if (strip_merge_active_ || GetPath() != Path::kHostRenderTargets ||
      band_count < 2 || !band_tile_rows ||
      band_count > StripMerge::kMaxStrips || band + 1 >= band_count) {
    return false;
  }
  strip_merge_band_count_ = band_count;
  strip_merge_band_tile_rows_ = band_tile_rows;
  // The ranges the strip leaves to the strip surface's render targets, by
  // render target.
  std::vector<RenderTargetKey> keys;
  for (const auto& range_pair : ownership_ranges_) {
    RenderTargetKey key = range_pair.second.render_target;
    if (key.IsEmpty() || key.strip_merged ||
        key.pitch_tiles_at_32bpp != pitch_tiles_at_32bpp ||
        key.msaa_samples != msaa_samples || key.Is64bpp()) {
      continue;
    }
    if (std::find(keys.cbegin(), keys.cend(), key) == keys.cend()) {
      keys.push_back(key);
    }
  }
  std::vector<StripMergeCopy> copies;
  for (RenderTargetKey key : keys) {
    auto source_it = render_targets_.find(key);
    if (source_it == render_targets_.end() || !source_it->second) {
      continue;
    }
    RenderTargetKey merged_key = key;
    merged_key.strip_merged = 1;
    RenderTarget* merged = GetOrCreateRenderTarget(merged_key);
    if (!merged) {
      return false;
    }
    copies.clear();
    for (const auto& range_pair : ownership_ranges_) {
      if (range_pair.second.render_target != key) {
        continue;
      }
      AppendStripMergeCopies(key, range_pair.first, range_pair.second.end_tiles,
                             0, 0, band + 1, copies);
    }
    if (!copies.empty() &&
        !PerformStripMergeCopies(source_it->second, merged, copies)) {
      XELOGE("Strip merge: failed to seed band {} of {}", band + 1,
             merged_key.GetDebugName());
      return false;
    }
  }
  return true;
}

}  // namespace gpu
}  // namespace xe
