#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "./descriptor_tracker.hpp"

namespace tlou::runtime_state {

struct NativeToneMapConstants {
  float lut_enabled = 0.f;
  float lut_scale = 0.f;
  float lut_offset = 0.f;
  float post_lut_amount = 0.f;
  float lut_compression = 0.f;
  float curve_enabled = 0.f;
  float curve_a = 0.f;
  float curve_b = 0.f;
  float curve_c = 0.f;
  float curve_d = 0.f;
  float curve_e = 0.f;
  float untonemapped_amount = 0.f;
  int output_mode = 0;
};

struct LutDirtyKey {
  int tone_map_type = 0;
  float peak_white_nits = 0.f;
  float diffuse_white_nits = 0.f;
  float cone_response = 0.f;
  float exposure_match = 0.f;
  float vanilla_slope_amount = 0.f;
  float lut_scale = 0.f;
  float lut_offset = 0.f;
  float lut_compression = 0.f;
  float post_lut_amount = 0.f;
  float native_curve_enabled = 0.f;
  float native_curve_a = 0.f;
  float native_curve_b = 0.f;
  float native_curve_c = 0.f;
  float native_curve_d = 0.f;
  float native_curve_e = 0.f;
  uint64_t t7_view_signature = 0u;
  uint64_t t7_resource = 0u;
  uint64_t t7_generation = 0u;
  uint64_t t8_view_signature = 0u;
  uint64_t t8_resource = 0u;
  uint64_t t8_generation = 0u;

  bool operator==(const LutDirtyKey&) const = default;
};

inline constexpr std::array<const char*, 22> LUT_DIRTY_FIELD_NAMES = {
    "type",
    "peak",
    "diffuse",
    "cone",
    "exposure",
    "slope",
    "scale",
    "offset",
    "compression",
    "post",
    "curve_on",
    "curve_a",
    "curve_b",
    "curve_c",
    "curve_d",
    "curve_e",
    "t7_view",
    "t7_resource",
    "t7_generation",
    "t8_view",
    "t8_resource",
    "t8_generation",
};

inline uint64_t LutDirtyFieldMask(
    const LutDirtyKey& previous,
    const LutDirtyKey& current) noexcept {
  uint64_t mask = 0u;
  const auto record = [&](size_t index, bool changed) {
    if (changed) mask |= 1ull << index;
  };
  record(0u, previous.tone_map_type != current.tone_map_type);
  record(1u, previous.peak_white_nits != current.peak_white_nits);
  record(2u, previous.diffuse_white_nits != current.diffuse_white_nits);
  record(3u, previous.cone_response != current.cone_response);
  record(4u, previous.exposure_match != current.exposure_match);
  record(5u, previous.vanilla_slope_amount != current.vanilla_slope_amount);
  record(6u, previous.lut_scale != current.lut_scale);
  record(7u, previous.lut_offset != current.lut_offset);
  record(8u, previous.lut_compression != current.lut_compression);
  record(9u, previous.post_lut_amount != current.post_lut_amount);
  record(10u, previous.native_curve_enabled != current.native_curve_enabled);
  record(11u, previous.native_curve_a != current.native_curve_a);
  record(12u, previous.native_curve_b != current.native_curve_b);
  record(13u, previous.native_curve_c != current.native_curve_c);
  record(14u, previous.native_curve_d != current.native_curve_d);
  record(15u, previous.native_curve_e != current.native_curve_e);
  record(16u, previous.t7_view_signature != current.t7_view_signature);
  record(17u, previous.t7_resource != current.t7_resource);
  record(18u, previous.t7_generation != current.t7_generation);
  record(19u, previous.t8_view_signature != current.t8_view_signature);
  record(20u, previous.t8_resource != current.t8_resource);
  record(21u, previous.t8_generation != current.t8_generation);
  return mask;
}

inline LutDirtyKey NormalizeLutDirtyKey(LutDirtyKey key) {
  if (key.post_lut_amount <= 0.f) {
    key.t8_view_signature = 0u;
    key.t8_resource = 0u;
    key.t8_generation = 0u;
  }
  return key;
}

inline bool NeedsLutRebuild(
    const std::optional<LutDirtyKey>& previous,
    const LutDirtyKey& current) {
  return !previous.has_value() || previous.value() != current;
}

struct NativePatchKey {
  reshade::api::resource buffer = {0u};
  uint64_t offset = 0u;

  bool operator==(const NativePatchKey&) const = default;
};

struct NativePatchKeyHash {
  size_t operator()(const NativePatchKey& key) const noexcept {
    size_t hash = std::hash<uint64_t>{}(key.buffer.handle);
    hash ^= std::hash<uint64_t>{}(key.offset)
            + 0x9e3779b9u + (hash << 6u) + (hash >> 2u);
    return hash;
  }
};

struct NativePatchState {
  descriptor_tracker::DescriptorKey descriptor_key = {};
  uint64_t write_revision = 0u;
  uint64_t last_used_sequence = 0u;
  float post_lut_amount = 0.f;
  float untonemapped_amount = 0.f;
};

using NativePatchMap =
    std::unordered_map<NativePatchKey, NativePatchState, NativePatchKeyHash>;

inline NativePatchKey MakeNativePatchKey(
    const descriptor_tracker::BufferBinding& binding) {
  return {
      .buffer = binding.range.buffer,
      .offset = binding.range.offset,
  };
}

inline bool RestoreSavedNativeValues(
    const descriptor_tracker::BufferBinding& binding,
    NativePatchMap& patches,
    NativeToneMapConstants& constants) {
  auto patch = patches.find(MakeNativePatchKey(binding));
  if (patch == patches.end()) return false;
  // The add-on writes the pair atomically under the per-device LUT mutex. A
  // non-zero member proves that the game refreshed this upload-buffer range.
  if (constants.post_lut_amount != 0.f
      || constants.untonemapped_amount != 0.f) {
    return false;
  }
  constants.post_lut_amount = patch->second.post_lut_amount;
  constants.untonemapped_amount = patch->second.untonemapped_amount;
  patch->second.descriptor_key = binding.key;
  patch->second.write_revision = binding.write_revision;
  return true;
}

inline void DecrementCounter(std::atomic_uint32_t& counter) {
  uint32_t count = counter.load(std::memory_order_relaxed);
  while (count != 0u
         && !counter.compare_exchange_weak(
             count,
             count - 1u,
             std::memory_order_acq_rel,
             std::memory_order_relaxed)) {
  }
}

inline bool ActivateCustom(
    bool& custom_active,
    std::atomic_uint32_t& active_device_count) {
  if (custom_active) return false;
  custom_active = true;
  active_device_count.fetch_add(1u, std::memory_order_acq_rel);
  return true;
}

inline bool DeactivateCustom(
    bool& custom_active,
    std::atomic_uint32_t& active_device_count) {
  if (!custom_active) return false;
  custom_active = false;
  DecrementCounter(active_device_count);
  return true;
}

inline bool DeactivateCustomIfUnpatched(
    bool& custom_active,
    size_t descriptor_patch_count,
    size_t native_patch_count,
    std::atomic_uint32_t& active_device_count) {
  if (descriptor_patch_count != 0u || native_patch_count != 0u) return false;
  return DeactivateCustom(custom_active, active_device_count);
}

}  // namespace tlou::runtime_state
