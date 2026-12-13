/*
 * SPDX-License-Identifier: MIT
 */

#define ImTextureID ImU64
#ifndef NDEBUG
#define DEBUG_LEVEL_0
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <d3d12.h>
#include <deps/imgui/imgui.h>
#include <include/reshade.hpp>

#include <embed/shaders.h>

#include "../../utils/bitwise.hpp"
#include "../../utils/hash.hpp"
#include "../../utils/mutex.hpp"
#include "../../utils/pipeline_layout.hpp"
#include "../../utils/settings.hpp"
#include "../../utils/swapchain.hpp"
#include "./descriptor_tracker.hpp"
#include "./profiler.hpp"
#include "./runtime_state.hpp"
#include "./shared.h"

namespace {

using tlou::runtime_state::LutDirtyKey;
using tlou::runtime_state::MakeNativePatchKey;
using tlou::runtime_state::NativePatchKey;
using tlou::runtime_state::NativePatchKeyHash;
using tlou::runtime_state::NativePatchMap;
using tlou::runtime_state::NativePatchState;
using tlou::runtime_state::NativeToneMapConstants;
using tlou::runtime_state::RestoreSavedNativeValues;

constexpr uint32_t TLOU_TONE_MAP_SHADER_HASH = 0x5921B6BB;
constexpr uint32_t TLOU_GUI_SHADER_HASH = 0xECBF2D51;
constexpr uint32_t TLOU_LUT_SIZE = 32u;
constexpr uint32_t TLOU_LUT_GROUP_SIZE = 4u;
constexpr uint32_t TLOU_T7_DESCRIPTOR_BINDING = 8u;
constexpr uint32_t TLOU_T8_DESCRIPTOR_BINDING = 9u;
constexpr uint32_t TLOU_B0_DESCRIPTOR_BINDING = 12u;
constexpr float TLOU_NATIVE_ENCODER_REFERENCE_NITS = 300.f;

constexpr uint64_t C176_OFFSET = 176u;
constexpr uint64_t C192_OFFSET = 192u;
constexpr uint64_t C208_OFFSET = 208u;
constexpr uint64_t C432_OFFSET = 432u;
constexpr uint64_t C684_OFFSET = 684u;
constexpr uint64_t C688_OFFSET = 688u;
constexpr uint64_t C692_OFFSET = 692u;
constexpr uint64_t C700_OFFSET = 700u;
constexpr uint64_t TONE_MAP_CONSTANT_BYTES = C700_OFFSET + sizeof(float);
constexpr uint64_t UI_MAGIC_OFFSET = 16u;
constexpr uint64_t UI_SCALE_OFFSET = 20u;
constexpr uint64_t UI_CONSTANT_BYTES = UI_SCALE_OFFSET + sizeof(float);
constexpr uint32_t UI_MAGIC = 0x52445855u;

ShaderInjectData shader_injection = {};
std::shared_mutex tone_map_state_mutex;
std::atomic_uint32_t active_custom_device_count = 0u;
std::atomic_bool custom_tone_mapper_enabled = false;
std::atomic_bool vanilla_cleanup_pending = false;
std::atomic_bool logged_lut_dispatch = false;
std::atomic_bool logged_ui_scale = false;
std::atomic_uint32_t logged_gate_failures = 0u;
std::atomic_bool detected_peak = false;
std::atomic<float> cached_ui_nits = -1.f;
std::atomic<float> cached_ui_gamma_scale = 1.f;

std::atomic_bool logged_target_pipeline = false;
uint32_t gui_replacement_hash = 0u;
std::atomic_bool runtime_hooks_registered = false;
std::atomic_bool runtime_hooks_requested = true;
bool wcg_probe_only = false;

void LogGateFailureOnce(uint32_t bit, const char* message);

void CacheUiGammaScale(float ui_nits) {
  if (cached_ui_nits.load(std::memory_order_relaxed) == ui_nits) return;
  const float linear_scale = std::max(
      ui_nits / TLOU_NATIVE_ENCODER_REFERENCE_NITS,
      0.f);
  cached_ui_gamma_scale.store(
      std::pow(linear_scale, 1.f / 2.4f),
      std::memory_order_release);
  cached_ui_nits.store(ui_nits, std::memory_order_relaxed);
}

void OnUiNitsChanged(float, float current) {
  CacheUiGammaScale(current);
}

bool OnCreatePipelineTracked(
    reshade::api::device* device,
    reshade::api::pipeline_layout,
    uint32_t subobject_count,
    const reshade::api::pipeline_subobject* subobjects) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return false;
  }
  bool replaced = false;
  for (uint32_t i = 0u; i < subobject_count; ++i) {
    if (subobjects[i].type
        != reshade::api::pipeline_subobject_type::vertex_shader) {
      continue;
    }
    auto* desc = static_cast<reshade::api::shader_desc*>(subobjects[i].data);
    if (desc == nullptr || desc->code == nullptr || desc->code_size == 0u) {
      continue;
    }
    const uint32_t hash = renodx::utils::hash::ComputeCRC32(
        static_cast<const uint8_t*>(desc->code),
        desc->code_size);
    if (hash != TLOU_GUI_SHADER_HASH) continue;
    desc->code = __0xECBF2D51.data();
    desc->code_size = __0xECBF2D51.size();
    desc->entry_point = "main";
    replaced = true;
  }
  return replaced;
}

void OnInitPipelineTracked(
    reshade::api::device* device,
    reshade::api::pipeline_layout layout,
    uint32_t subobject_count,
    const reshade::api::pipeline_subobject* subobjects,
    reshade::api::pipeline pipeline) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12
      || pipeline.handle == 0u) {
    return;
  }
  for (uint32_t i = 0u; i < subobject_count; ++i) {
    const auto type = subobjects[i].type;
    if (type != reshade::api::pipeline_subobject_type::compute_shader
        && type != reshade::api::pipeline_subobject_type::vertex_shader) {
      continue;
    }
    const auto* desc =
        static_cast<const reshade::api::shader_desc*>(subobjects[i].data);
    if (desc->code == nullptr || desc->code_size == 0u) continue;
    const uint32_t hash = renodx::utils::hash::ComputeCRC32(
        static_cast<const uint8_t*>(desc->code),
        desc->code_size);
    if (type == reshade::api::pipeline_subobject_type::vertex_shader) {
      if (hash == TLOU_GUI_SHADER_HASH || hash == gui_replacement_hash) {
        tlou::descriptor_tracker::RegisterVertexPipeline(
            device,
            pipeline,
            TLOU_GUI_SHADER_HASH);
      }
      continue;
    }
    if (hash != TLOU_TONE_MAP_SHADER_HASH) continue;
    const bool route_ready =
        tlou::descriptor_tracker::RegisterTargetLayout(device, layout);
    if (!route_ready) {
      tlou::descriptor_tracker::RegisterTargetBindings(
          device,
          TLOU_T7_DESCRIPTOR_BINDING,
          TLOU_T8_DESCRIPTOR_BINDING,
          TLOU_B0_DESCRIPTOR_BINDING);
    }
    tlou::descriptor_tracker::RegisterTargetPipeline(device, pipeline);
    if (!route_ready) {
      LogGateFailureOnce(
          1u << 11u,
          "TLOU Part I: target layout route deferred; using 1.1.5 binding fallback");
    }
    if (!logged_target_pipeline.exchange(true)) {
      reshade::log::message(
          reshade::log::level::info,
          "TLOU Part I: tone-map pipeline tracked");
    }
  }
}

bool ClaimGateFailureLog(uint32_t bit) {
  const uint32_t previous = logged_gate_failures.fetch_or(bit);
  return (previous & bit) == 0u;
}

void LogGateFailureOnce(uint32_t bit, const char* message) {
  if (!ClaimGateFailureLog(bit)) return;
  reshade::log::message(reshade::log::level::warning, message);
}

float EvaluateNativeCurve(float x, const NativeToneMapConstants& constants) {
  if (constants.curve_enabled < 0.5f) return x;
  const float denominator = x * x + constants.curve_a * x + constants.curve_b;
  return (constants.curve_d * x + constants.curve_e) / denominator
         + constants.curve_c;
}

float EvaluateNativeCurveDerivative(
    float x,
    const NativeToneMapConstants& constants) {
  if (constants.curve_enabled < 0.5f) return 1.f;
  const float denominator = x * x + constants.curve_a * x + constants.curve_b;
  const float numerator = constants.curve_d * x + constants.curve_e;
  return (constants.curve_d * denominator
          - numerator * (2.f * x + constants.curve_a))
         / (denominator * denominator);
}

bool ValidateNativeCurve(const NativeToneMapConstants& constants) {
  if (constants.curve_enabled < 0.5f) return true;
  const float lut_input_max = std::pow(2.f, 4.f / 3.f)
                              * std::pow(constants.lut_compression, 1.f / 3.f);
  const std::array<float, 4> samples = {0.f, 0.18f, 1.f, lut_input_max};
  for (const float x : samples) {
    const float denominator = x * x + constants.curve_a * x + constants.curve_b;
    const float value = EvaluateNativeCurve(x, constants);
    const float derivative = EvaluateNativeCurveDerivative(x, constants);
    if (!std::isfinite(denominator)
        || denominator <= 1e-6f
        || !std::isfinite(value)
        || !std::isfinite(derivative)
        || derivative <= 0.f) {
      return false;
    }
  }
  return EvaluateNativeCurve(lut_input_max, constants) > 1e-4f;
}

struct PreviousComputeState {
  reshade::api::pipeline_stage pipeline_stages =
      static_cast<reshade::api::pipeline_stage>(0u);
  reshade::api::pipeline pipeline = {0u};
  reshade::api::pipeline_layout layout = {0u};
  std::vector<reshade::api::descriptor_table> descriptor_tables = {};
  reshade::api::pipeline_layout graphics_layout = {0u};
  std::vector<reshade::api::descriptor_table> graphics_descriptor_tables = {};
};

struct ToneMapDispatchBindings {
  tlou::descriptor_tracker::ViewBinding compute_t7 = {};
  tlou::descriptor_tracker::ViewBinding compute_t8 = {};
  tlou::descriptor_tracker::BufferBinding compute_b0 = {};
  reshade::api::descriptor_table compute_t7_table = {0u};
  bool compute_t7_overridden = false;
};

class ScopedIgnoreDescriptorUpdates {
 public:
  ScopedIgnoreDescriptorUpdates()
      : previous_(tlou::descriptor_tracker::ignore_updates) {
    tlou::descriptor_tracker::ignore_updates = true;
  }

  ~ScopedIgnoreDescriptorUpdates() {
    tlou::descriptor_tracker::ignore_updates = previous_;
  }

  ScopedIgnoreDescriptorUpdates(const ScopedIgnoreDescriptorUpdates&) = delete;
  ScopedIgnoreDescriptorUpdates& operator=(
      const ScopedIgnoreDescriptorUpdates&) = delete;

 private:
  bool previous_ = false;
};

class ScopedBufferMapping {
 public:
  ScopedBufferMapping(
      reshade::api::device* device,
      reshade::api::resource buffer,
      uint64_t offset,
      uint64_t size,
      reshade::api::map_access access)
      : device_(device), buffer_(buffer) {
    if (device_ == nullptr || buffer_.handle == 0u) return;
    if (!device_->map_buffer_region(
            buffer_,
            offset,
            size,
            access,
            &mapped_)) {
      mapped_ = nullptr;
    }
  }

  ~ScopedBufferMapping() {
    if (mapped_ != nullptr) device_->unmap_buffer_region(buffer_);
  }

  ScopedBufferMapping(const ScopedBufferMapping&) = delete;
  ScopedBufferMapping& operator=(const ScopedBufferMapping&) = delete;

  [[nodiscard]] void* get() const { return mapped_; }
  [[nodiscard]] explicit operator bool() const { return mapped_ != nullptr; }

 private:
  reshade::api::device* device_ = nullptr;
  reshade::api::resource buffer_ = {0u};
  void* mapped_ = nullptr;
};

struct NativeViewKey {
  reshade::api::resource resource = {0u};
  uint64_t view_signature = 0u;

  bool operator==(const NativeViewKey&) const = default;
};

struct NativeViewKeyHash {
  size_t operator()(const NativeViewKey& key) const noexcept {
    size_t hash = std::hash<uint64_t>{}(key.resource.handle);
    hash ^= std::hash<uint64_t>{}(key.view_signature)
            + 0x9e3779b9u + (hash << 6u) + (hash >> 2u);
    return hash;
  }
};

struct NativeViewBackup {
  reshade::api::resource_view view = {0u};
  size_t references = 0u;
};

constexpr size_t MAX_WCG_PROBE_VIEW_SIGNATURES = 8u;

struct WcgProbeCandidate {
  uint32_t ordinal = 0u;
  reshade::api::resource_desc desc = {};
  reshade::api::resource_usage initial_state =
      reshade::api::resource_usage::undefined;
  bool has_initial_data = false;
  uint32_t roles = 0u;
  std::array<uint64_t, MAX_WCG_PROBE_VIEW_SIGNATURES> view_signatures = {};
  size_t view_signature_count = 0u;
};

struct WcgProbePending {
  reshade::api::device* device = nullptr;
  WcgProbeCandidate candidate = {};
};

thread_local std::vector<WcgProbePending> pending_wcg_probe_candidates;

constexpr uint32_t WCG_PROBE_ROLE_FINAL_UI_RTV = 1u << 0u;
constexpr uint32_t WCG_PROBE_ROLE_RENDER_TARGET = 1u << 1u;

struct __declspec(uuid("d9260245-7538-43d4-87ac-f6f3438f258c")) DeviceData {
  static constexpr size_t MAX_NATIVE_PATCHED_RANGES = 32u;
  static constexpr size_t MAX_GUI_PATCHED_RANGES = 128u;
  static constexpr uint32_t MAX_WCG_PROBE_CANDIDATES = 512u;
  std::mutex lut_mutex;
  std::mutex gui_mutex;
  reshade::api::device* device = nullptr;
  std::shared_mutex mapped_buffers_mutex;
  std::unordered_map<uint64_t, std::byte*> mapped_buffers;
  reshade::api::pipeline_layout lut_layout = {0u};
  reshade::api::sampler lut_sampler = {0u};
  std::array<reshade::api::pipeline, 8> lut_pipelines = {};
  reshade::api::resource lut_resource = {0u};
  reshade::api::resource_view lut_srv = {0u};
  reshade::api::resource_view lut_uav = {0u};
  std::atomic_uint64_t published_lut_srv = 0u;
  reshade::api::resource_usage lut_state = reshade::api::resource_usage::unordered_access;
  std::optional<LutDirtyKey> lut_key = std::nullopt;
  std::unordered_map<NativeViewKey, NativeViewBackup, NativeViewKeyHash>
      native_view_backups;
  NativePatchMap native_patches;
  std::unordered_map<NativePatchKey, uint64_t, NativePatchKeyHash>
      gui_patched_buffers;
  std::deque<std::pair<NativePatchKey, uint64_t>> recent_gui_patches;
  uint64_t next_gui_patch_sequence = 0u;
  uint64_t patch_sequence = 0u;
  std::atomic_uint32_t hdr_swapchain_count = 0u;
  std::mutex wcg_probe_mutex;
  std::atomic_uint32_t wcg_probe_candidate_count = 0u;
  std::atomic_bool wcg_probe_limit_logged = false;
  std::unordered_map<uint64_t, WcgProbeCandidate> wcg_probe_candidates;
  tlou::descriptor_tracker::WideHandleFilter tracked_resource_filter;
  std::atomic_uint64_t perf_next_log_tick = 0u;
  std::atomic_uint64_t perf_next_dirty_log_tick = 0u;
  std::atomic_uint64_t perf_target_dispatches = 0u;
  std::atomic_uint64_t perf_resolve_failures = 0u;
  std::atomic_uint64_t perf_b0_maps = 0u;
  std::atomic_uint64_t perf_b0_map_failures = 0u;
  std::atomic_uint64_t perf_b0_persistent_maps = 0u;
  std::atomic_uint64_t perf_b0_new_maps = 0u;
  std::atomic_uint64_t perf_b0_fallback_maps = 0u;
  std::atomic_uint64_t perf_lut_rebuilds = 0u;
  std::array<
      std::atomic_uint64_t,
      tlou::runtime_state::LUT_DIRTY_FIELD_NAMES.size()>
      perf_lut_dirty_fields = {};
  std::atomic_uint64_t perf_t7_generation_rebuilds = 0u;
  std::atomic_uint64_t perf_t8_generation_rebuilds = 0u;
  std::atomic_uint64_t perf_state_restores = 0u;
  std::atomic_uint64_t perf_bind_patches = 0u;
  std::atomic_uint64_t perf_bind_restores = 0u;
  std::atomic_uint64_t perf_bind_dispatches = 0u;
  std::atomic_uint64_t perf_table_clones = 0u;
  std::atomic_uint64_t perf_table_clone_failures = 0u;
  bool custom_active = false;
};

struct __declspec(uuid("03729d82-c5ad-4c63-9604-8d104666a635")) SwapchainData {
  std::atomic_bool hdr10 = false;
};

bool IsWcgProbeCandidate(const reshade::api::resource_desc& desc) {
  const bool composite =
      desc.type == reshade::api::resource_type::texture_2d
      && desc.texture.format == reshade::api::format::r11g11b10_float
      && desc.texture.width >= 1280u && desc.texture.height >= 720u
      && desc.texture.depth_or_layers == 1u;
  const bool native_lut =
      desc.type == reshade::api::resource_type::texture_3d
      && desc.texture.format == reshade::api::format::r8g8b8a8_unorm
      && desc.texture.width == TLOU_LUT_SIZE
      && desc.texture.height == TLOU_LUT_SIZE
      && desc.texture.depth_or_layers == TLOU_LUT_SIZE;
  return (composite || native_lut) && desc.texture.levels == 1u
         && desc.texture.samples == 1u;
}

void LogWcgProbeCandidate(
    reshade::api::device* device,
    reshade::api::resource resource,
    const WcgProbeCandidate& candidate) {
  std::ostringstream message;
  message << "TLOU WCG probe candidate: device=0x" << std::hex
          << reinterpret_cast<uintptr_t>(device->get_native()) << std::dec
          << " ordinal=" << candidate.ordinal
          << " resource=0x" << std::hex << resource.handle << std::dec
          << " format="
          << (candidate.desc.texture.format
                      == reshade::api::format::r11g11b10_float
                  ? "r11g11b10_float"
                  : "r8g8b8a8_unorm")
          << " type=" << static_cast<uint32_t>(candidate.desc.type)
          << " size=" << candidate.desc.texture.width << 'x'
          << candidate.desc.texture.height << 'x'
          << candidate.desc.texture.depth_or_layers
          << " levels=" << candidate.desc.texture.levels
          << " samples=" << candidate.desc.texture.samples
          << " usage=0x" << std::hex
          << static_cast<uint32_t>(candidate.desc.usage)
          << " flags=0x" << static_cast<uint32_t>(candidate.desc.flags)
          << " initial_state=0x"
          << static_cast<uint32_t>(candidate.initial_state) << std::dec
          << " initial_data=" << (candidate.has_initial_data ? 1 : 0);
  reshade::log::message(reshade::log::level::info, message.str().c_str());
}

bool OnCreateResourceProbe(
    reshade::api::device* device,
    reshade::api::resource_desc& desc,
    reshade::api::subresource_data* initial_data,
    reshade::api::resource_usage initial_state) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12
      || !IsWcgProbeCandidate(desc)) {
    return false;
  }
  auto* data = device->get_private_data<DeviceData>();
  if (data == nullptr) return false;
  const uint32_t ordinal = data->wcg_probe_candidate_count.fetch_add(
                               1u,
                               std::memory_order_relaxed)
                           + 1u;
  if (ordinal > DeviceData::MAX_WCG_PROBE_CANDIDATES) {
    if (!data->wcg_probe_limit_logged.exchange(
            true,
            std::memory_order_relaxed)) {
      reshade::log::message(
          reshade::log::level::warning,
          "TLOU WCG probe candidate limit reached; later candidates ignored");
    }
    return false;
  }
  pending_wcg_probe_candidates.push_back(WcgProbePending{
      .device = device,
      .candidate = {
          .ordinal = ordinal,
          .desc = desc,
          .initial_state = initial_state,
          .has_initial_data = initial_data != nullptr
                              && initial_data->data != nullptr,
      },
  });
  return false;
}

void OnInitResourceProbe(
    reshade::api::device* device,
    const reshade::api::resource_desc& desc,
    const reshade::api::subresource_data*,
    reshade::api::resource_usage,
    reshade::api::resource resource) {
  if (resource.handle == 0u || !IsWcgProbeCandidate(desc)) return;
  const auto pending = std::find_if(
      pending_wcg_probe_candidates.rbegin(),
      pending_wcg_probe_candidates.rend(),
      [&](const WcgProbePending& entry) {
        const auto& pending_desc = entry.candidate.desc;
        return entry.device == device
               && pending_desc.type == desc.type
               && pending_desc.texture.width == desc.texture.width
               && pending_desc.texture.height == desc.texture.height
               && pending_desc.texture.depth_or_layers
                      == desc.texture.depth_or_layers
               && pending_desc.texture.levels == desc.texture.levels
               && pending_desc.texture.format == desc.texture.format
               && pending_desc.texture.samples == desc.texture.samples
               && pending_desc.usage == desc.usage
               && pending_desc.flags == desc.flags;
      });
  if (pending == pending_wcg_probe_candidates.rend()) return;
  WcgProbeCandidate candidate = pending->candidate;
  pending_wcg_probe_candidates.erase(std::next(pending).base());
  candidate.desc = desc;
  if (auto* data = device->get_private_data<DeviceData>(); data != nullptr) {
    {
      const std::lock_guard lock(data->wcg_probe_mutex);
      data->wcg_probe_candidates.insert_or_assign(
          resource.handle,
          candidate);
    }
    tlou::descriptor_tracker::AddHandleToFilter(
        data->tracked_resource_filter,
        resource.handle);
    LogWcgProbeCandidate(device, resource, candidate);
  }
}

bool OnCreateWcgProbeResourceView(
    reshade::api::device* device,
    reshade::api::resource resource,
    reshade::api::resource_usage usage,
    reshade::api::resource_view_desc& desc) {
  if (device == nullptr || resource.handle == 0u) return false;
  auto* data = device->get_private_data<DeviceData>();
  if (data == nullptr
      || !tlou::descriptor_tracker::HandleFilterMayContain(
          data->tracked_resource_filter,
          resource.handle)) {
    return false;
  }
  uint32_t ordinal = 0u;
  uint64_t signature = 1469598103934665603ull;
  const auto mix = [&signature](uint64_t value) {
    signature = (signature ^ value) * 1099511628211ull;
  };
  mix(static_cast<uint32_t>(usage));
  mix(static_cast<uint32_t>(desc.type));
  mix(static_cast<uint32_t>(desc.format));
  mix(desc.texture.first_level);
  mix(desc.texture.level_count);
  mix(desc.texture.first_layer);
  mix(desc.texture.layer_count);
  {
    const std::lock_guard lock(data->wcg_probe_mutex);
    const auto candidate = data->wcg_probe_candidates.find(resource.handle);
    if (candidate == data->wcg_probe_candidates.end()) return false;
    auto& tracked = candidate->second;
    const auto signatures_end =
        tracked.view_signatures.begin() + tracked.view_signature_count;
    if (std::find(
            tracked.view_signatures.begin(),
            signatures_end,
            signature)
        != signatures_end) {
      return false;
    }
    if (tracked.view_signature_count >= tracked.view_signatures.size()) {
      return false;
    }
    tracked.view_signatures[tracked.view_signature_count++] = signature;
    ordinal = candidate->second.ordinal;
  }
  std::ostringstream message;
  message << "TLOU WCG probe view: device=0x" << std::hex
          << reinterpret_cast<uintptr_t>(device->get_native()) << std::dec
          << " ordinal=" << ordinal
          << " resource=0x" << std::hex << resource.handle
          << " usage=0x" << static_cast<uint32_t>(usage) << std::dec
          << " type=" << static_cast<uint32_t>(desc.type)
          << " format=" << static_cast<uint32_t>(desc.format)
          << " level=" << desc.texture.first_level << '+'
          << desc.texture.level_count
          << " layer=" << desc.texture.first_layer << '+'
          << desc.texture.layer_count;
  reshade::log::message(reshade::log::level::info, message.str().c_str());
  return false;
}

void MarkWcgProbeRole(
    reshade::api::device* device,
    reshade::api::resource resource,
    uint32_t role,
    const char* role_name) {
  if (device == nullptr || resource.handle == 0u) return;
  auto* data = device->get_private_data<DeviceData>();
  if (data == nullptr
      || !tlou::descriptor_tracker::HandleFilterMayContain(
          data->tracked_resource_filter,
          resource.handle)) {
    return;
  }
  uint32_t ordinal = 0u;
  {
    const std::lock_guard lock(data->wcg_probe_mutex);
    const auto candidate = data->wcg_probe_candidates.find(resource.handle);
    if (candidate == data->wcg_probe_candidates.end()
        || (candidate->second.roles & role) != 0u) {
      return;
    }
    candidate->second.roles |= role;
    ordinal = candidate->second.ordinal;
  }
  std::ostringstream message;
  message << "TLOU WCG probe role: device=0x" << std::hex
          << reinterpret_cast<uintptr_t>(device->get_native()) << std::dec
          << " role=" << role_name
          << " ordinal=" << ordinal
          << " resource=0x" << std::hex << resource.handle;
  reshade::log::message(reshade::log::level::info, message.str().c_str());
}

void OnInitWcgProbeDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return;
  }
  if (device->get_private_data<DeviceData>() == nullptr) {
    device->create_private_data<DeviceData>();
  }
  if (auto* data = device->get_private_data<DeviceData>(); data != nullptr) {
    data->device = device;
    std::ostringstream message;
    message << "TLOU WCG probe device: device=0x" << std::hex
            << reinterpret_cast<uintptr_t>(device->get_native());
    reshade::log::message(reshade::log::level::info, message.str().c_str());
  }
}

void OnDestroyWcgProbeDevice(reshade::api::device* device) {
  if (device != nullptr
      && device->get_api() == reshade::api::device_api::d3d12
      && device->get_private_data<DeviceData>() != nullptr) {
    std::erase_if(
        pending_wcg_probe_candidates,
        [device](const WcgProbePending& pending) {
          return pending.device == device;
        });
    device->destroy_private_data<DeviceData>();
  }
}

void OnDestroyWcgProbeResource(
    reshade::api::device* device,
    reshade::api::resource resource) {
  if (device == nullptr || resource.handle == 0u) return;
  if (auto* data = device->get_private_data<DeviceData>(); data != nullptr) {
    const std::lock_guard lock(data->wcg_probe_mutex);
    data->wcg_probe_candidates.erase(resource.handle);
  }
}

void MarkWcgProbeRenderTarget(
    reshade::api::command_list* cmd_list,
    reshade::api::resource_view view) {
  if (cmd_list == nullptr || view.handle == 0u) return;
  auto* device = cmd_list->get_device();
  if (device == nullptr) return;
  MarkWcgProbeRole(
      device,
      device->get_resource_from_view(view),
      WCG_PROBE_ROLE_RENDER_TARGET,
      "render_target");
}

void OnBindWcgProbeRenderTargets(
    reshade::api::command_list* cmd_list,
    uint32_t count,
    const reshade::api::resource_view* render_targets,
    reshade::api::resource_view) {
  if (render_targets == nullptr) return;
  for (uint32_t i = 0u; i < count; ++i) {
    MarkWcgProbeRenderTarget(cmd_list, render_targets[i]);
  }
}

void OnBeginWcgProbeRenderPass(
    reshade::api::command_list* cmd_list,
    uint32_t count,
    const reshade::api::render_pass_render_target_desc* render_targets,
    const reshade::api::render_pass_depth_stencil_desc*) {
  if (render_targets == nullptr) return;
  for (uint32_t i = 0u; i < count; ++i) {
    MarkWcgProbeRenderTarget(cmd_list, render_targets[i].view);
  }
}

void MaybeLogPerformanceWindow(DeviceData* data) {
  const uint64_t now = GetTickCount64();
  uint64_t next = data->perf_next_log_tick.load(std::memory_order_relaxed);
  if (next == 0u) {
    data->perf_next_log_tick.compare_exchange_strong(
        next,
        now + 10000u,
        std::memory_order_relaxed);
    return;
  }
  if (now < next
      || !data->perf_next_log_tick.compare_exchange_strong(
          next,
          now + 10000u,
          std::memory_order_relaxed)) {
    return;
  }
  const uint64_t targets =
      data->perf_target_dispatches.exchange(0u, std::memory_order_relaxed);
  if (targets == 0u) return;
  std::string message = "TLOU performance window (10s): target=";
  message += std::to_string(targets);
  message += " resolve_fail=" + std::to_string(data->perf_resolve_failures.exchange(0u, std::memory_order_relaxed));
  message += " b0_map=" + std::to_string(data->perf_b0_maps.exchange(0u, std::memory_order_relaxed));
  message += " b0_map_fail=" + std::to_string(data->perf_b0_map_failures.exchange(0u, std::memory_order_relaxed));
  message += " b0_persist=" + std::to_string(data->perf_b0_persistent_maps.exchange(0u, std::memory_order_relaxed));
  message += " b0_new=" + std::to_string(data->perf_b0_new_maps.exchange(0u, std::memory_order_relaxed));
  message += " b0_fallback=" + std::to_string(data->perf_b0_fallback_maps.exchange(0u, std::memory_order_relaxed));
  message += " lut_rebuild=" + std::to_string(data->perf_lut_rebuilds.exchange(0u, std::memory_order_relaxed));
  message += " t7_gen=" + std::to_string(data->perf_t7_generation_rebuilds.exchange(0u, std::memory_order_relaxed));
  message += " t8_gen=" + std::to_string(data->perf_t8_generation_rebuilds.exchange(0u, std::memory_order_relaxed));
  message += " state_restore=" + std::to_string(data->perf_state_restores.exchange(0u, std::memory_order_relaxed));
  message += " bind_patch=" + std::to_string(data->perf_bind_patches.exchange(0u, std::memory_order_relaxed));
  message += " bind_restore=" + std::to_string(data->perf_bind_restores.exchange(0u, std::memory_order_relaxed));
  message += " bind_dispatch=" + std::to_string(data->perf_bind_dispatches.exchange(0u, std::memory_order_relaxed));
  message += " table_clone=" + std::to_string(data->perf_table_clones.exchange(0u, std::memory_order_relaxed));
  message += " table_clone_fail=" + std::to_string(data->perf_table_clone_failures.exchange(0u, std::memory_order_relaxed));
  message += " dirty=";
  bool has_dirty_field = false;
  for (size_t i = 0u;
       i < tlou::runtime_state::LUT_DIRTY_FIELD_NAMES.size();
       ++i) {
    const uint64_t changes =
        data->perf_lut_dirty_fields[i].exchange(
            0u,
            std::memory_order_relaxed);
    if (changes == 0u) continue;
    if (has_dirty_field) message += ',';
    message += tlou::runtime_state::LUT_DIRTY_FIELD_NAMES[i];
    message += ':' + std::to_string(changes);
    has_dirty_field = true;
  }
  if (!has_dirty_field) message += "none";
  if (const auto* tracker_data =
          tlou::descriptor_tracker::GetTrackedDeviceData(data->device);
      tracker_data != nullptr) {
    message += " mirror_frozen=";
    message += tracker_data->mirror_learning.load(std::memory_order_relaxed)
                   ? '0'
                   : '1';
  }
  message += " graphics_capture=";
  message += tlou::descriptor_tracker::capture_graphics_tables.load(
                 std::memory_order_relaxed)
                 ? '1'
                 : '0';
  message += " runtime_hooks=";
  message += runtime_hooks_registered.load(std::memory_order_relaxed)
                 ? '1'
                 : '0';
  reshade::log::message(reshade::log::level::info, message.c_str());
}

void MaybeLogLutDirtySample(
    DeviceData* data,
    const LutDirtyKey& previous,
    const LutDirtyKey& current,
    uint64_t dirty_fields) {
  const uint64_t now = GetTickCount64();
  uint64_t next = data->perf_next_dirty_log_tick.load(std::memory_order_relaxed);
  if ((next != 0u && now < next)
      || !data->perf_next_dirty_log_tick.compare_exchange_strong(
          next,
          now + 10000u,
          std::memory_order_relaxed)) {
    return;
  }
  std::string message = "TLOU LUT dirty sample: mask=";
  message += std::to_string(dirty_fields);
  const auto append_float = [&](const char* name, float before, float after) {
    if (before == after) return;
    message += ' ';
    message += name;
    message += '=';
    message += std::to_string(std::bit_cast<uint32_t>(before));
    message += '>';
    message += std::to_string(std::bit_cast<uint32_t>(after));
  };
  append_float("scale", previous.lut_scale, current.lut_scale);
  append_float("offset", previous.lut_offset, current.lut_offset);
  append_float(
      "compression",
      previous.lut_compression,
      current.lut_compression);
  append_float("post", previous.post_lut_amount, current.post_lut_amount);
  append_float(
      "curve_on",
      previous.native_curve_enabled,
      current.native_curve_enabled);
  append_float("curve_a", previous.native_curve_a, current.native_curve_a);
  append_float("curve_b", previous.native_curve_b, current.native_curve_b);
  append_float("curve_c", previous.native_curve_c, current.native_curve_c);
  append_float("curve_d", previous.native_curve_d, current.native_curve_d);
  append_float("curve_e", previous.native_curve_e, current.native_curve_e);
  reshade::log::message(reshade::log::level::info, message.c_str());
}

class ScopedPerformanceWindow {
 public:
  explicit ScopedPerformanceWindow(DeviceData* data) : data_(data) {}
  ~ScopedPerformanceWindow() { MaybeLogPerformanceWindow(data_); }

  ScopedPerformanceWindow(const ScopedPerformanceWindow&) = delete;
  ScopedPerformanceWindow& operator=(const ScopedPerformanceWindow&) = delete;

 private:
  DeviceData* data_;
};

void MarkCustomActive(DeviceData* data) {
  static_cast<void>(tlou::runtime_state::ActivateCustom(
      data->custom_active,
      active_custom_device_count));
}

bool MarkCustomInactive(DeviceData* data) {
  return tlou::runtime_state::DeactivateCustom(
      data->custom_active,
      active_custom_device_count);
}

void RememberGuiPatchLocked(DeviceData* data, const NativePatchKey& key) {
  tlou::descriptor_tracker::AddHandleToFilter(
      data->tracked_resource_filter,
      key.buffer.handle);
  ++data->next_gui_patch_sequence;
  if (data->next_gui_patch_sequence == 0u) ++data->next_gui_patch_sequence;
  data->gui_patched_buffers.insert_or_assign(
      key,
      data->next_gui_patch_sequence);
  data->recent_gui_patches.emplace_back(
      key,
      data->next_gui_patch_sequence);
  while (data->recent_gui_patches.size()
         > DeviceData::MAX_GUI_PATCHED_RANGES) {
    const auto [old_key, old_sequence] = data->recent_gui_patches.front();
    data->recent_gui_patches.pop_front();
    const auto current = data->gui_patched_buffers.find(old_key);
    if (current != data->gui_patched_buffers.end()
        && current->second == old_sequence) {
      data->gui_patched_buffers.erase(current);
    }
  }
}

ShaderInjectData SnapshotShaderInjection() {
  const std::shared_lock lock(renodx::utils::mutex::global_mutex);
  return shader_injection;
}

int ToneMapType(const ShaderInjectData& injection) {
  return std::clamp(
      static_cast<int>(std::lround(injection.tone_map_type)),
      0,
      7);
}

int ToneMapType() {
  return ToneMapType(SnapshotShaderInjection());
}

bool IsCustomToneMapperEnabled() {
  return ToneMapType() != 0;
}

bool IsPsychoVEnabled() {
  const int tone_map_type = ToneMapType();
  return tone_map_type >= 1 && tone_map_type <= 5;
}

bool IsNativeHDREnabled(reshade::api::device* device) {
  if (device == nullptr) return false;
  auto* data = device->get_private_data<DeviceData>();
  return data != nullptr
         && data->hdr_swapchain_count.load(std::memory_order_acquire) != 0u;
}

bool IsFinalHDRGuiPass(
    reshade::api::command_list* cmd_list,
    tlou::descriptor_tracker::CommandListData* bindings) {
  if (cmd_list == nullptr || !IsNativeHDREnabled(cmd_list->get_device())) {
    return false;
  }

  if (bindings == nullptr || bindings->current_render_target.handle == 0u) {
    if (bindings != nullptr) {
      bindings->gui_render_target = {0u};
      bindings->gui_render_target_is_hdr = false;
    }
    return false;
  }
  if (bindings->gui_render_target == bindings->current_render_target) {
    return bindings->gui_render_target_is_hdr;
  }

  auto* device = cmd_list->get_device();
  const auto resource =
      device->get_resource_from_view(bindings->current_render_target);
  if (resource.handle == 0u) return false;

  const auto desc = device->get_resource_desc(resource);
  const bool is_hdr = desc.type == reshade::api::resource_type::texture_2d
                      && desc.texture.format
                             == reshade::api::format::r11g11b10_float;
  if (is_hdr) {
    MarkWcgProbeRole(
        device,
        resource,
        WCG_PROBE_ROLE_FINAL_UI_RTV,
        "final_ui_rtv");
  }
  bindings->gui_render_target = bindings->current_render_target;
  bindings->gui_render_target_is_hdr = is_hdr;
  return is_hdr;
}

std::span<const uint8_t> GetLutShader(int tone_map_type) {
  switch (tone_map_type) {
    case 1:
      return __lut_psychov17;
    case 2:
      return __lut_psychov22;
    case 3:
      return __lut_psychov24;
    case 4:
      return __lut_psychov25;
    case 5:
      return __lut_psychov30;
    case 6:
      return __lut_renodrt;
    case 7:
      return __lut_neutwo;
    default:
      return {};
  }
}

PreviousComputeState CaptureComputeState(reshade::api::command_list* cmd_list) {
  PreviousComputeState result = {};
  const auto* current_state = tlou::descriptor_tracker::Get(cmd_list);
  if (current_state == nullptr) return result;
  result.pipeline_stages = current_state->compute_pipeline_stages;
  result.pipeline = current_state->compute_pipeline;
  result.layout = current_state->compute_layout;
  result.descriptor_tables = current_state->compute_tables;
  result.graphics_layout = current_state->graphics_layout;
  result.graphics_descriptor_tables = current_state->graphics_tables;
  return result;
}

void RestoreDescriptorTables(
    reshade::api::command_list* cmd_list,
    reshade::api::shader_stage stages,
    reshade::api::pipeline_layout layout,
    std::span<const reshade::api::descriptor_table> descriptor_tables) {
  if (layout.handle == 0u || descriptor_tables.empty()) return;
  const bool all_tables_bound = std::ranges::all_of(
      descriptor_tables,
      [](const reshade::api::descriptor_table table) {
        return table.handle != 0u;
      });
  if (all_tables_bound) {
    cmd_list->bind_descriptor_tables(
        stages,
        layout,
        0u,
        static_cast<uint32_t>(descriptor_tables.size()),
        descriptor_tables.data());
    return;
  }

  // The first pass restores both application heaps. Since changing either
  // D3D12 heap can invalidate root tables set earlier in that pass, bind every
  // non-null table again after the heap pair is stable.
  for (uint32_t pass = 0u; pass < 2u; ++pass) {
    for (uint32_t i = 0u; i < descriptor_tables.size(); ++i) {
      if (descriptor_tables[i].handle == 0u) continue;
      cmd_list->bind_descriptor_tables(
          stages,
          layout,
          i,
          1u,
          &descriptor_tables[i]);
    }
  }
}

void RestoreComputeState(
    reshade::api::command_list* cmd_list,
    const PreviousComputeState& state) {
  if (state.pipeline.handle != 0u) {
    cmd_list->bind_pipeline(state.pipeline_stages, state.pipeline);
  }
  RestoreDescriptorTables(
      cmd_list,
      reshade::api::shader_stage::all_graphics,
      state.graphics_layout,
      state.graphics_descriptor_tables);
  RestoreDescriptorTables(
      cmd_list,
      reshade::api::shader_stage::all_compute,
      state.layout,
      state.descriptor_tables);
}

bool IsRestorableComputeState(const PreviousComputeState& state) {
  if (state.pipeline.handle == 0u || state.layout.handle == 0u) return false;
  bool table_only = true;
  const bool found = renodx::utils::pipeline_layout::GetPipelineLayoutData(
      state.layout,
      [&table_only](
          const renodx::utils::pipeline_layout::PipelineLayoutData* data) {
        for (const auto& param : data->params) {
          if (param.type
                  != reshade::api::pipeline_layout_param_type::descriptor_table
              && param.type
                     != reshade::api::pipeline_layout_param_type::descriptor_table_with_static_samplers) {
            table_only = false;
            return;
          }
        }
      });
  return found && table_only;
}

class ScopedComputeStateRestore {
 public:
  explicit ScopedComputeStateRestore(reshade::api::command_list* cmd_list)
      : cmd_list_(cmd_list), state_(CaptureComputeState(cmd_list)) {}

  ~ScopedComputeStateRestore() {
    if (armed_) RestoreComputeState(cmd_list_, state_);
  }

  ScopedComputeStateRestore(const ScopedComputeStateRestore&) = delete;
  ScopedComputeStateRestore& operator=(
      const ScopedComputeStateRestore&) = delete;

  [[nodiscard]] bool ArmIfRestorable() {
    armed_ = IsRestorableComputeState(state_);
    return armed_;
  }

 private:
  reshade::api::command_list* cmd_list_ = nullptr;
  PreviousComputeState state_ = {};
  bool armed_ = false;
};

struct LocalDescriptorTableClone {
  bool active = false;
  uint32_t layout_param = 0u;
  reshade::api::descriptor_type copy_type =
      reshade::api::descriptor_type::texture_shader_resource_view;
  std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> descriptors = {};
};

bool DispatchWithLocalLutTable(
    reshade::api::command_list* cmd_list,
    const tlou::descriptor_tracker::ViewBinding& t7_binding,
    reshade::api::resource_view lut_view,
    uint32_t group_count_x,
    uint32_t group_count_y,
    uint32_t group_count_z) {
  auto* device = cmd_list->get_device();
  const auto* state = tlou::descriptor_tracker::Get(cmd_list);
  if (device == nullptr
      || state == nullptr
      || state->compute_layout.handle == 0u
      || state->compute_layout != t7_binding.layout
      || !t7_binding.valid
      || t7_binding.array_offset != 0u
      || lut_view.handle == 0u) {
    return false;
  }

  auto* native_device = reinterpret_cast<ID3D12Device*>(device->get_native());
  if (native_device == nullptr) return false;

  static thread_local std::vector<LocalDescriptorTableClone> table_clones;
  bool layout_valid = true;
  bool replaced_t7 = false;
  size_t clone_count = 0u;
  const bool found_layout =
      renodx::utils::pipeline_layout::GetPipelineLayoutData(
          state->compute_layout,
          [&](const renodx::utils::pipeline_layout::PipelineLayoutData*
                  layout_data) {
            table_clones.resize(layout_data->params.size());
            for (auto& clone : table_clones) {
              clone.active = false;
              clone.descriptors.clear();
            }

            for (uint32_t param_index = 0u;
                 param_index < layout_data->params.size();
                 ++param_index) {
              const auto& param = layout_data->params[param_index];
              if (param.type
                      != reshade::api::pipeline_layout_param_type::descriptor_table
                  && param.type
                         != reshade::api::pipeline_layout_param_type::descriptor_table_with_static_samplers) {
                bool compute_visible = true;
                if (param.type
                    == reshade::api::pipeline_layout_param_type::push_constants) {
                  compute_visible = renodx::utils::bitwise::HasFlag(
                      param.push_constants.visibility,
                      reshade::api::shader_stage::compute);
                } else if (
                    param.type
                    == reshade::api::pipeline_layout_param_type::push_descriptors) {
                  compute_visible = renodx::utils::bitwise::HasFlag(
                      param.push_descriptors.visibility,
                      reshade::api::shader_stage::compute);
                }
                if (compute_visible) {
                  layout_valid = false;
                  return;
                }
                continue;
              }
              if (param_index >= layout_data->ranges.size()) {
                layout_valid = false;
                return;
              }

              const auto& ranges = layout_data->ranges[param_index];
              bool has_compute_range = false;
              bool has_non_sampler_compute_range = false;
              uint64_t sampler_descriptor_count = 0u;
              for (const auto& range : ranges) {
                if (range.count == 0u
                    || !renodx::utils::bitwise::HasFlag(
                        range.visibility,
                        reshade::api::shader_stage::compute)) {
                  continue;
                }
                has_compute_range = true;
                if (range.type == reshade::api::descriptor_type::sampler) {
                  if (range.count != UINT32_MAX) {
                    sampler_descriptor_count += range.count;
                  }
                } else {
                  has_non_sampler_compute_range = true;
                }
              }
              if (!has_compute_range) continue;

              const size_t static_sampler_count =
                  param_index < layout_data->static_samplers.size()
                      ? layout_data->static_samplers[param_index].size()
                      : 0u;
              if (param_index >= state->compute_tables.size()
                  || state->compute_tables[param_index].handle == 0u) {
                const bool static_sampler_only =
                    param.type
                        == reshade::api::pipeline_layout_param_type::descriptor_table_with_static_samplers
                    && !has_non_sampler_compute_range
                    && static_sampler_count != 0u
                    && static_sampler_count >= sampler_descriptor_count;
                if (static_sampler_only) continue;
                layout_valid = false;
                return;
              }

              reshade::api::descriptor_heap heap = {0u};
              uint32_t base_offset = 0u;
              device->get_descriptor_heap_offset(
                  state->compute_tables[param_index],
                  0u,
                  0u,
                  &heap,
                  &base_offset);
              if (heap.handle == 0u) {
                layout_valid = false;
                return;
              }
              auto* native_heap =
                  reinterpret_cast<ID3D12DescriptorHeap*>(heap.handle);
              const D3D12_DESCRIPTOR_HEAP_DESC heap_desc = native_heap->GetDesc();
              if (heap_desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV
                  && heap_desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER) {
                layout_valid = false;
                return;
              }
              if (heap_desc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER
                  && static_sampler_count != 0u) {
                // The stored layout intentionally flattens static sampler
                // metadata, so a mixed static/dynamic sampler table cannot be
                // cloned without guessing which offsets are real descriptors.
                layout_valid = false;
                return;
              }

              uint64_t descriptor_count = 0u;
              for (const auto& range : ranges) {
                if (range.count == 0u
                    || !renodx::utils::bitwise::HasFlag(
                        range.visibility,
                        reshade::api::shader_stage::compute)) {
                  continue;
                }
                const bool sampler_range =
                    range.type == reshade::api::descriptor_type::sampler;
                if (sampler_range
                    && heap_desc.Type
                           == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV
                    && param.type
                           == reshade::api::pipeline_layout_param_type::descriptor_table_with_static_samplers
                    && static_sampler_count != 0u) {
                  continue;
                }
                if (range.type
                        == reshade::api::descriptor_type::sampler_with_resource_view
                    || range.type
                           == reshade::api::descriptor_type::shader_storage_buffer
                    || sampler_range
                           != (heap_desc.Type
                               == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)
                    || range.count == UINT32_MAX) {
                  layout_valid = false;
                  return;
                }
                const uint64_t range_end =
                    static_cast<uint64_t>(range.binding) + range.count;
                if (range_end > std::numeric_limits<uint32_t>::max()) {
                  layout_valid = false;
                  return;
                }
                descriptor_count = std::max(descriptor_count, range_end);
              }
              if (descriptor_count == 0u
                  || static_cast<uint64_t>(base_offset) + descriptor_count
                         > heap_desc.NumDescriptors) {
                layout_valid = false;
                return;
              }

              auto& clone = table_clones[param_index];
              clone.layout_param = param_index;
              clone.copy_type =
                  heap_desc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER
                      ? reshade::api::descriptor_type::sampler
                      : reshade::api::descriptor_type::texture_shader_resource_view;
              clone.descriptors.resize(
                  static_cast<size_t>(descriptor_count));
              const SIZE_T descriptor_size =
                  native_device->GetDescriptorHandleIncrementSize(
                      heap_desc.Type);
              const D3D12_CPU_DESCRIPTOR_HANDLE heap_start =
                  native_heap->GetCPUDescriptorHandleForHeapStart();
              for (uint32_t descriptor_index = 0u;
                   descriptor_index < descriptor_count;
                   ++descriptor_index) {
                clone.descriptors[descriptor_index] = {
                    heap_start.ptr
                    + (static_cast<SIZE_T>(base_offset) + descriptor_index)
                          * descriptor_size};
              }

              if (param_index == t7_binding.layout_param) {
                if (heap_desc.Type
                        != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV
                    || t7_binding.binding >= descriptor_count) {
                  layout_valid = false;
                  return;
                }
                clone.descriptors[t7_binding.binding] = {
                    static_cast<SIZE_T>(lut_view.handle)};
                replaced_t7 = true;
              }
              clone.active = true;
              ++clone_count;
            }
          });
  if (!found_layout || !layout_valid || !replaced_t7 || clone_count == 0u) {
    return false;
  }

  const ScopedIgnoreDescriptorUpdates ignore_descriptor_updates;
  for (const auto& clone : table_clones) {
    if (!clone.active) continue;
    cmd_list->push_descriptors(
        reshade::api::shader_stage::all_compute,
        state->compute_layout,
        clone.layout_param,
        reshade::api::descriptor_table_update{
            {},
            0u,
            0u,
            static_cast<uint32_t>(clone.descriptors.size()),
            clone.copy_type,
            clone.descriptors.data()});
  }
  cmd_list->dispatch(group_count_x, group_count_y, group_count_z);
  RestoreDescriptorTables(
      cmd_list,
      reshade::api::shader_stage::all_graphics,
      state->graphics_layout,
      state->graphics_tables);
  RestoreDescriptorTables(
      cmd_list,
      reshade::api::shader_stage::all_compute,
      state->compute_layout,
      state->compute_tables);
  return true;
}

bool CopyDescriptorView(
    reshade::api::device* device,
    reshade::api::descriptor_heap heap,
    uint32_t offset,
    reshade::api::resource_view view) {
  if (device == nullptr
      || heap.handle == 0u
      || view.handle == 0u) {
    return false;
  }
  auto* native_device = reinterpret_cast<ID3D12Device*>(device->get_native());
  auto* native_heap = reinterpret_cast<ID3D12DescriptorHeap*>(heap.handle);
  const D3D12_DESCRIPTOR_HEAP_DESC heap_desc =
      native_heap != nullptr ? native_heap->GetDesc() : D3D12_DESCRIPTOR_HEAP_DESC{};
  if (native_device == nullptr
      || native_heap == nullptr
      || heap_desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV
      || offset >= heap_desc.NumDescriptors) {
    return false;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE destination =
      native_heap->GetCPUDescriptorHandleForHeapStart();
  destination.ptr +=
      static_cast<SIZE_T>(offset)
      * native_device->GetDescriptorHandleIncrementSize(
          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  native_device->CopyDescriptorsSimple(
      1u,
      destination,
      {static_cast<SIZE_T>(view.handle)},
      D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  return true;
}

bool UpdateDescriptorView(
    reshade::api::device* device,
    reshade::api::descriptor_table table,
    uint32_t binding,
    reshade::api::descriptor_type type,
    reshade::api::resource_view view) {
  if (device == nullptr
      || table.handle == 0u
      || type != reshade::api::descriptor_type::shader_resource_view) {
    return false;
  }
  reshade::api::descriptor_heap heap = {0u};
  uint32_t offset = 0u;
  device->get_descriptor_heap_offset(
      table,
      binding,
      0u,
      &heap,
      &offset);
  return CopyDescriptorView(device, heap, offset, view);
}

int32_t OnTargetTableBinding(
    reshade::api::command_list* cmd_list,
    reshade::api::descriptor_heap heap,
    uint32_t offset,
    reshade::api::resource native_resource,
    const reshade::api::resource_view_desc& native_view_desc) {
  auto* device = cmd_list->get_device();
  auto* data =
      device != nullptr ? device->get_private_data<DeviceData>() : nullptr;
  if (data == nullptr) return -1;
  if (custom_tone_mapper_enabled.load(std::memory_order_acquire)) {
    const reshade::api::resource_view lut_view = {
        data->published_lut_srv.load(std::memory_order_acquire)};
    if (!CopyDescriptorView(device, heap, offset, lut_view)) return -1;
    data->perf_bind_patches.fetch_add(1u, std::memory_order_relaxed);
    return 1;
  }
  if (!vanilla_cleanup_pending.load(std::memory_order_acquire)) return 0;
  if (native_resource.handle == 0u) return -1;
  reshade::api::resource_view native_view = {0u};
  const ScopedIgnoreDescriptorUpdates ignore_descriptor_updates;
  if (!device->create_resource_view(
          native_resource,
          reshade::api::resource_usage::shader_resource,
          native_view_desc,
          &native_view)) {
    return -1;
  }
  const bool restored = CopyDescriptorView(device, heap, offset, native_view);
  device->destroy_resource_view(native_view);
  if (!restored) return -1;
  data->perf_bind_restores.fetch_add(1u, std::memory_order_relaxed);
  return 0;
}

bool AcquireDescriptorBackup(
    reshade::api::device* device,
    DeviceData* data,
    const tlou::descriptor_tracker::ViewBinding& binding,
    reshade::api::resource_view& backup_view) {
  backup_view = {0u};
  if (device == nullptr
      || !binding.valid
      || binding.type
             != reshade::api::descriptor_type::shader_resource_view
      || binding.view.handle == 0u
      || binding.resource.handle == 0u) {
    return false;
  }
  const NativeViewKey key = {
      .resource = binding.resource,
      .view_signature = binding.view_signature,
  };
  const auto existing = data->native_view_backups.find(key);
  if (existing != data->native_view_backups.end()) {
    ++existing->second.references;
    backup_view = existing->second.view;
    return true;
  }
  const ScopedIgnoreDescriptorUpdates ignore_descriptor_updates;
  if (!device->create_resource_view(
          binding.resource,
          reshade::api::resource_usage::shader_resource,
          binding.view_desc,
          &backup_view)) {
    return false;
  }
  data->native_view_backups.emplace(
      key,
      NativeViewBackup{.view = backup_view, .references = 1u});
  return true;
}

void ReleaseDescriptorBackup(
    reshade::api::device* device,
    DeviceData* data,
    reshade::api::resource resource,
    uint64_t view_signature) {
  if (device == nullptr || data == nullptr || resource.handle == 0u) return;
  const auto backup = data->native_view_backups.find({
      .resource = resource,
      .view_signature = view_signature,
  });
  if (backup == data->native_view_backups.end()) return;
  if (backup->second.references > 1u) {
    --backup->second.references;
    return;
  }
  const ScopedIgnoreDescriptorUpdates ignore_descriptor_updates;
  device->destroy_resource_view(backup->second.view);
  data->native_view_backups.erase(backup);
}

class ScopedDescriptorBackup {
 public:
  ScopedDescriptorBackup(
      reshade::api::device* device,
      DeviceData* data,
      const tlou::descriptor_tracker::ViewBinding& binding)
      : device_(device),
        data_(data),
        resource_(binding.resource),
        view_signature_(binding.view_signature) {
    static_cast<void>(AcquireDescriptorBackup(device_, data_, binding, view_));
  }

  ~ScopedDescriptorBackup() {
    if (view_.handle != 0u) {
      ReleaseDescriptorBackup(
          device_,
          data_,
          resource_,
          view_signature_);
    }
  }

  ScopedDescriptorBackup(const ScopedDescriptorBackup&) = delete;
  ScopedDescriptorBackup& operator=(const ScopedDescriptorBackup&) = delete;

  [[nodiscard]] reshade::api::resource_view view() const { return view_; }
  [[nodiscard]] explicit operator bool() const { return view_.handle != 0u; }

 private:
  reshade::api::device* device_ = nullptr;
  DeviceData* data_ = nullptr;
  reshade::api::resource resource_ = {0u};
  uint64_t view_signature_ = 0u;
  reshade::api::resource_view view_ = {0u};
};

bool ReadAndPatchNativeToneMapConstants(
    reshade::api::device* device,
    DeviceData* data,
    const tlou::descriptor_tracker::BufferBinding& binding,
    uint64_t patch_sequence,
    NativeToneMapConstants& constants) {
  tlou::profiler::ScopedTimer profiler_timer(tlou::profiler::SLOT_MAP_CONSTANTS);
  const auto& range = binding.range;
  if (range.buffer.handle == 0u
      || (range.size != UINT64_MAX && range.size < TONE_MAP_CONSTANT_BYTES)) {
    return false;
  }

  std::unique_lock mapped_lock(data->mapped_buffers_mutex);
  auto persistent_mapping = data->mapped_buffers.find(range.buffer.handle);
  if (persistent_mapping == data->mapped_buffers.end()) {
    void* mapped = nullptr;
    const D3D12_RANGE read_range = {
        static_cast<SIZE_T>(range.offset),
        static_cast<SIZE_T>(range.offset + TONE_MAP_CONSTANT_BYTES)};
    if (SUCCEEDED(reinterpret_cast<ID3D12Resource*>(range.buffer.handle)
                      ->Map(0u, &read_range, &mapped))
        && mapped != nullptr) {
      persistent_mapping = data->mapped_buffers.emplace(
                                                   range.buffer.handle,
                                                   static_cast<std::byte*>(mapped))
                               .first;
      data->perf_b0_new_maps.fetch_add(1u, std::memory_order_relaxed);
    }
  }
  std::optional<ScopedBufferMapping> fallback_mapping;
  std::byte* bytes = nullptr;
  if (persistent_mapping != data->mapped_buffers.end()) {
    bytes = persistent_mapping->second + range.offset;
    data->perf_b0_persistent_maps.fetch_add(1u, std::memory_order_relaxed);
  } else {
    mapped_lock.unlock();
    fallback_mapping.emplace(
        device,
        range.buffer,
        range.offset,
        TONE_MAP_CONSTANT_BYTES,
        reshade::api::map_access::read_write);
    if (!fallback_mapping.value()) return false;
    bytes = static_cast<std::byte*>(fallback_mapping->get());
    data->perf_b0_fallback_maps.fetch_add(1u, std::memory_order_relaxed);
  }

  std::array<std::byte, C208_OFFSET - C176_OFFSET + sizeof(float)>
      curve_block = {};
  std::array<std::byte, sizeof(float) * 3u> lut_block = {};
  std::array<std::byte, C700_OFFSET - C684_OFFSET + sizeof(float)>
      output_block = {};
  std::memcpy(curve_block.data(), bytes + C176_OFFSET, curve_block.size());
  std::memcpy(lut_block.data(), bytes + C432_OFFSET, lut_block.size());
  std::memcpy(output_block.data(), bytes + C684_OFFSET, output_block.size());
  std::memcpy(&constants.curve_a, curve_block.data(), sizeof(float));
  std::memcpy(
      &constants.curve_b,
      curve_block.data() + sizeof(float),
      sizeof(float));
  std::memcpy(
      &constants.curve_c,
      curve_block.data() + C192_OFFSET - C176_OFFSET,
      sizeof(float));
  std::memcpy(
      &constants.curve_d,
      curve_block.data() + C192_OFFSET - C176_OFFSET + sizeof(float),
      sizeof(float));
  std::memcpy(
      &constants.curve_e,
      curve_block.data() + C192_OFFSET - C176_OFFSET + sizeof(float) * 2u,
      sizeof(float));
  float curve_flag = 0.f;
  std::memcpy(
      &curve_flag,
      curve_block.data() + C208_OFFSET - C176_OFFSET,
      sizeof(float));
  constants.curve_enabled = curve_flag == 0.f ? 0.f : 1.f;
  std::memcpy(&constants.lut_enabled, lut_block.data(), sizeof(float));
  std::memcpy(
      &constants.lut_scale,
      lut_block.data() + sizeof(float),
      sizeof(float));
  std::memcpy(
      &constants.lut_offset,
      lut_block.data() + sizeof(float) * 2u,
      sizeof(float));
  std::memcpy(
      &constants.post_lut_amount,
      output_block.data(),
      sizeof(float));
  std::memcpy(
      &constants.lut_compression,
      output_block.data() + C688_OFFSET - C684_OFFSET,
      sizeof(float));
  std::memcpy(
      &constants.output_mode,
      output_block.data() + C692_OFFSET - C684_OFFSET,
      sizeof(int));
  std::memcpy(
      &constants.untonemapped_amount,
      output_block.data() + C700_OFFSET - C684_OFFSET,
      sizeof(float));
  const float current_post_lut_amount = constants.post_lut_amount;
  const float current_untonemapped_amount = constants.untonemapped_amount;

  const bool was_still_patched = RestoreSavedNativeValues(
      binding,
      data->native_patches,
      constants);

  const bool valid = std::isfinite(curve_flag)
                     && std::isfinite(constants.lut_enabled)
                     && std::isfinite(constants.lut_scale)
                     && std::isfinite(constants.lut_offset)
                     && std::isfinite(constants.post_lut_amount)
                     && std::isfinite(constants.lut_compression)
                     && std::isfinite(constants.curve_enabled)
                     && std::isfinite(constants.curve_a)
                     && std::isfinite(constants.curve_b)
                     && std::isfinite(constants.curve_c)
                     && std::isfinite(constants.curve_d)
                     && std::isfinite(constants.curve_e)
                     && std::isfinite(constants.untonemapped_amount)
                     && constants.lut_scale > 0.f
                     && constants.lut_compression > 0.f
                     && ValidateNativeCurve(constants);
  if (!valid) return false;

  auto& patches = data->native_patches;
  const NativePatchKey key = MakeNativePatchKey(binding);
  auto existing = patches.find(key);
  if (existing == patches.end()
      && patches.size() >= DeviceData::MAX_NATIVE_PATCHED_RANGES) {
    const auto oldest = std::min_element(
        patches.begin(),
        patches.end(),
        [](const auto& left, const auto& right) {
          return left.second.last_used_sequence
                 < right.second.last_used_sequence;
        });
    if (oldest != patches.end()) patches.erase(oldest);
    existing = patches.end();
  }
  NativePatchState next_patch = {};
  if (existing != patches.end()
      && existing->second.write_revision == binding.write_revision
      && was_still_patched) {
    next_patch = existing->second;
  } else {
    next_patch = {
        .descriptor_key = binding.key,
        .write_revision = binding.write_revision,
        .last_used_sequence = patch_sequence,
        .post_lut_amount = constants.post_lut_amount,
        .untonemapped_amount = constants.untonemapped_amount,
    };
  }
  next_patch.last_used_sequence = patch_sequence;
  constexpr float zero = 0.f;
  if (current_post_lut_amount != 0.f) {
    std::memcpy(bytes + C684_OFFSET, &zero, sizeof(float));
  }
  if (current_untonemapped_amount != 0.f) {
    std::memcpy(bytes + C700_OFFSET, &zero, sizeof(float));
  }
  patches.insert_or_assign(key, next_patch);
  return true;
}

bool RestoreNativeToneMapConstants(
    reshade::api::device* device,
    const NativePatchKey& key,
    const NativePatchState& patch) {
  constexpr uint64_t patch_bytes = C700_OFFSET - C684_OFFSET + sizeof(float);
  const ScopedBufferMapping mapping(
      device,
      key.buffer,
      key.offset + C684_OFFSET,
      patch_bytes,
      reshade::api::map_access::read_write);
  if (!mapping) return false;

  auto* bytes = static_cast<std::byte*>(mapping.get());
  float current_post_lut = 0.f;
  float current_untonemapped = 0.f;
  std::memcpy(&current_post_lut, bytes, sizeof(float));
  std::memcpy(
      &current_untonemapped,
      bytes + C700_OFFSET - C684_OFFSET,
      sizeof(float));
  if (current_post_lut != 0.f || current_untonemapped != 0.f) return true;
  std::memcpy(bytes, &patch.post_lut_amount, sizeof(float));
  std::memcpy(
      bytes + C700_OFFSET - C684_OFFSET,
      &patch.untonemapped_amount,
      sizeof(float));
  return true;
}

bool EnsureLutLayout(reshade::api::device* device, DeviceData* data) {
  if (data->lut_layout.handle != 0u && data->lut_sampler.handle != 0u) return true;

  if (data->lut_sampler.handle == 0u
      && !device->create_sampler({}, &data->lut_sampler)) {
    return false;
  }

  const std::array<reshade::api::pipeline_layout_param, 4> params = {
      reshade::api::descriptor_range{
          .binding = 0u,
          .dx_register_index = 0u,
          .dx_register_space = 0u,
          .count = 1u,
          .visibility = reshade::api::shader_stage::compute,
          .array_size = 1u,
          .type = reshade::api::descriptor_type::sampler},
      reshade::api::descriptor_range{
          .binding = 0u,
          .dx_register_index = 0u,
          .dx_register_space = 0u,
          .count = 2u,
          .visibility = reshade::api::shader_stage::compute,
          .array_size = 1u,
          .type = reshade::api::descriptor_type::texture_shader_resource_view},
      reshade::api::descriptor_range{
          .binding = 0u,
          .dx_register_index = 0u,
          .dx_register_space = 0u,
          .count = 1u,
          .visibility = reshade::api::shader_stage::compute,
          .array_size = 1u,
          .type = reshade::api::descriptor_type::texture_unordered_access_view},
      reshade::api::constant_range{
          .binding = 0u,
          .dx_register_index = 13u,
          .dx_register_space = 50u,
          .count = sizeof(ShaderInjectData) / sizeof(uint32_t),
          .visibility = reshade::api::shader_stage::compute},
  };
  return device->create_pipeline_layout(
      static_cast<uint32_t>(params.size()),
      params.data(),
      &data->lut_layout);
}

bool EnsureLutPipeline(
    reshade::api::device* device,
    DeviceData* data,
    int tone_map_type) {
  if (tone_map_type < 1 || tone_map_type > 7 || !EnsureLutLayout(device, data)) {
    return false;
  }
  if (data->lut_pipelines[tone_map_type].handle != 0u) return true;

  const auto code = GetLutShader(tone_map_type);
  if (code.empty()) return false;
  reshade::api::shader_desc shader_desc = {
      .code = code.data(),
      .code_size = code.size(),
  };
  reshade::api::pipeline_subobject subobject = {
      .type = reshade::api::pipeline_subobject_type::compute_shader,
      .count = 1u,
      .data = &shader_desc,
  };
  return device->create_pipeline(
      data->lut_layout,
      1u,
      &subobject,
      &data->lut_pipelines[tone_map_type]);
}

bool EnsureLutResource(reshade::api::device* device, DeviceData* data) {
  if (data->lut_resource.handle != 0u
      && data->lut_srv.handle != 0u
      && data->lut_uav.handle != 0u) {
    return true;
  }
  data->published_lut_srv.store(0u, std::memory_order_release);

  const auto usage = reshade::api::resource_usage::shader_resource
                     | reshade::api::resource_usage::unordered_access;
  const auto desc = reshade::api::resource_desc(
      reshade::api::resource_type::texture_3d,
      TLOU_LUT_SIZE,
      TLOU_LUT_SIZE,
      TLOU_LUT_SIZE,
      1u,
      reshade::api::format::r16g16b16a16_float,
      1u,
      reshade::api::memory_heap::gpu_only,
      usage);
  if (!device->create_resource(
          desc,
          nullptr,
          reshade::api::resource_usage::unordered_access,
          &data->lut_resource)) {
    return false;
  }

  auto view_desc = reshade::api::resource_view_desc{};
  view_desc.type = reshade::api::resource_view_type::texture_3d;
  view_desc.format = reshade::api::format::r16g16b16a16_float;
  view_desc.texture.first_level = 0u;
  view_desc.texture.level_count = 1u;
  view_desc.texture.first_layer = 0u;
  view_desc.texture.layer_count = UINT32_MAX;
  if (!device->create_resource_view(
          data->lut_resource,
          reshade::api::resource_usage::shader_resource,
          view_desc,
          &data->lut_srv)
      || !device->create_resource_view(
          data->lut_resource,
          reshade::api::resource_usage::unordered_access,
          view_desc,
          &data->lut_uav)) {
    if (data->lut_srv.handle != 0u) device->destroy_resource_view(data->lut_srv);
    if (data->lut_uav.handle != 0u) device->destroy_resource_view(data->lut_uav);
    device->destroy_resource(data->lut_resource);
    data->lut_resource = {0u};
    data->lut_srv = {0u};
    data->lut_uav = {0u};
    return false;
  }

  data->lut_state = reshade::api::resource_usage::unordered_access;
  data->published_lut_srv.store(
      data->lut_srv.handle,
      std::memory_order_release);
  return true;
}

bool DispatchCustomLut(
    reshade::api::command_list* cmd_list,
    DeviceData* data,
    const ToneMapDispatchBindings& bindings,
    ShaderInjectData& lut_constants,
    int tone_map_type) {
  tlou::profiler::ScopedTimer profiler_timer(tlou::profiler::SLOT_LUT_DISPATCH);
  auto* device = cmd_list->get_device();
  if (!EnsureLutPipeline(device, data, tone_map_type)
      || !EnsureLutResource(device, data)) {
    return false;
  }
  const ScopedDescriptorBackup t7_backup(
      device,
      data,
      bindings.compute_t7);
  if (!t7_backup) return false;
  std::optional<ScopedDescriptorBackup> t8_backup;
  if (lut_constants.post_lut_amount > 0.f) {
    if (!bindings.compute_t8.valid) return false;
    t8_backup.emplace(device, data, bindings.compute_t8);
    if (!t8_backup.value()) return false;
  }

  ScopedComputeStateRestore state_restore(cmd_list);
  if (!state_restore.ArmIfRestorable()) {
    LogGateFailureOnce(
        1u << 8u,
        "TLOU Part I: compute layout contains state that cannot be restored");
    return false;
  }
  data->perf_state_restores.fetch_add(1u, std::memory_order_relaxed);
  if (data->lut_state != reshade::api::resource_usage::unordered_access) {
    const auto before = data->lut_state;
    const auto after = reshade::api::resource_usage::unordered_access;
    cmd_list->barrier(1u, &data->lut_resource, &before, &after);
    data->lut_state = after;
  }

  cmd_list->bind_pipeline(
      reshade::api::pipeline_stage::all_compute,
      data->lut_pipelines[tone_map_type]);
  const ScopedIgnoreDescriptorUpdates ignore_descriptor_updates;
  cmd_list->push_descriptors(
      reshade::api::shader_stage::all_compute,
      data->lut_layout,
      0u,
      reshade::api::descriptor_table_update{
          {},
          0u,
          0u,
          1u,
          reshade::api::descriptor_type::sampler,
          &data->lut_sampler});
  const std::array<reshade::api::resource_view, 2> source_views = {
      t7_backup.view(),
      t8_backup.has_value() ? t8_backup->view() : t7_backup.view(),
  };
  cmd_list->push_descriptors(
      reshade::api::shader_stage::all_compute,
      data->lut_layout,
      1u,
      reshade::api::descriptor_table_update{
          {},
          0u,
          0u,
          static_cast<uint32_t>(source_views.size()),
          reshade::api::descriptor_type::texture_shader_resource_view,
          source_views.data()});
  cmd_list->push_descriptors(
      reshade::api::shader_stage::all_compute,
      data->lut_layout,
      2u,
      reshade::api::descriptor_table_update{
          {},
          0u,
          0u,
          1u,
          reshade::api::descriptor_type::texture_unordered_access_view,
          &data->lut_uav});
  cmd_list->push_constants(
      reshade::api::shader_stage::all_compute,
      data->lut_layout,
      3u,
      0u,
      sizeof(lut_constants) / sizeof(uint32_t),
      &lut_constants);
  cmd_list->dispatch(
      TLOU_LUT_SIZE / TLOU_LUT_GROUP_SIZE,
      TLOU_LUT_SIZE / TLOU_LUT_GROUP_SIZE,
      TLOU_LUT_SIZE / TLOU_LUT_GROUP_SIZE);

  const auto before = reshade::api::resource_usage::unordered_access;
  const auto after = reshade::api::resource_usage::shader_resource;
  cmd_list->barrier(1u, &data->lut_resource, &before, &after);
  data->lut_state = after;
  return true;
}

bool ResolveDispatchBindings(
    reshade::api::command_list* cmd_list,
    ToneMapDispatchBindings& snapshot) {
  auto* command_data = tlou::descriptor_tracker::Get(cmd_list);
  if (command_data == nullptr) {
    LogGateFailureOnce(
        1u << 1u,
        "TLOU Part I: LUT gate has no command-list bindings");
    return false;
  }

  tlou::descriptor_tracker::ResolvedLayoutRoute route = {};
  if (!tlou::descriptor_tracker::ResolveToneMapBindings(
          cmd_list,
          command_data,
          &route)) {
    if (ClaimGateFailureLog(1u << 2u)) {
      std::string message = "TLOU Part I: sparse descriptor resolve failed layout=";
      message += std::to_string(command_data->compute_layout.handle);
      message += " signature=" + std::to_string(route.signature);
      message += " tables=" + std::to_string(command_data->compute_tables.size());
      reshade::log::message(reshade::log::level::warning, message.c_str());
    }
    return false;
  }

  if (command_data->compute_layout.handle == 0u
      || command_data->compute_t7.layout.handle
             != command_data->compute_layout.handle
      || command_data->compute_b0.layout.handle
             != command_data->compute_layout.handle
      || command_data->compute_t7.layout_param
             >= command_data->compute_tables.size()) {
    LogGateFailureOnce(
        1u << 3u,
        "TLOU Part I: resolved descriptor layout mismatch");
    return false;
  }
  snapshot = {
      .compute_t7 = command_data->compute_t7,
      .compute_t8 = command_data->compute_t8,
      .compute_b0 = command_data->compute_b0,
      .compute_t7_table =
          command_data->compute_tables[command_data->compute_t7.layout_param],
      .compute_t7_overridden =
          tlou::descriptor_tracker::HasCurrentT7Override(command_data),
  };
  return snapshot.compute_t7_table.handle != 0u;
}

bool RestoreCurrentPatchedStateLocked(
    reshade::api::command_list* cmd_list,
    DeviceData* data,
    const ToneMapDispatchBindings& bindings) {
  auto* device = cmd_list->get_device();
  if (bindings.compute_t7_overridden) {
    const ScopedDescriptorBackup native_t7(device, data, bindings.compute_t7);
    if (!native_t7
        || !UpdateDescriptorView(
            device,
            bindings.compute_t7_table,
            bindings.compute_t7.binding,
            bindings.compute_t7.type,
            native_t7.view())) {
      return false;
    }
    if (auto* command_data = tlou::descriptor_tracker::Get(cmd_list);
        command_data != nullptr) {
      command_data->compute_t7_overridden = false;
      command_data->compute_t7_override_key = {};
      command_data->compute_t7_override_write_revision = 0u;
    }
  }

  const NativePatchKey native_key = MakeNativePatchKey(bindings.compute_b0);
  const auto native_patch = data->native_patches.find(native_key);
  if (native_patch != data->native_patches.end()) {
    if (!RestoreNativeToneMapConstants(
            device,
            native_key,
            native_patch->second)) {
      return false;
    }
    data->native_patches.erase(native_patch);
  }

  data->native_patches.clear();
  data->lut_key.reset();
  MarkCustomInactive(data);
  return true;
}

bool RestoreVanillaState(
    reshade::api::command_list* cmd_list,
    DeviceData* data,
    const ToneMapDispatchBindings& bindings) {
  const std::unique_lock lut_lock(data->lut_mutex);
  const std::lock_guard state_lock(tone_map_state_mutex);
  if (custom_tone_mapper_enabled.load(std::memory_order_acquire)
      || !vanilla_cleanup_pending.load(std::memory_order_acquire)) {
    return false;
  }
  return RestoreCurrentPatchedStateLocked(
      cmd_list,
      data,
      bindings);
}

void FinishVanillaCleanup() {
  const std::lock_guard lock(tone_map_state_mutex);
  if (active_custom_device_count.load(std::memory_order_acquire) != 0u) return;
  bool expected = true;
  if (!custom_tone_mapper_enabled.load(std::memory_order_acquire)
      && vanilla_cleanup_pending.compare_exchange_strong(
          expected,
          false,
          std::memory_order_acq_rel)) {
    tlou::descriptor_tracker::SetEnabled(false);
    runtime_hooks_requested.store(false, std::memory_order_release);
  }
}

bool OnToneMapDispatch(reshade::api::command_list* cmd_list) {
  tlou::profiler::ScopedTimer profiler_timer(tlou::profiler::SLOT_TONEMAP_GATE);
  auto* device = cmd_list->get_device();
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return false;
  }
  auto* data = device->get_private_data<DeviceData>();
  if (data == nullptr) return false;
  const ScopedPerformanceWindow perf_window(data);
  data->perf_target_dispatches.fetch_add(1u, std::memory_order_relaxed);
  const ShaderInjectData injection = SnapshotShaderInjection();
  CacheUiGammaScale(injection.graphics_white_nits);
  const int tone_map_type = ToneMapType(injection);

  ToneMapDispatchBindings bindings = {};
  if (!ResolveDispatchBindings(cmd_list, bindings)) {
    data->perf_resolve_failures.fetch_add(1u, std::memory_order_relaxed);
    tlou::descriptor_tracker::NotifyStaleMirror(device);
    return false;
  }

  if (tone_map_type == 0) {
    if (!vanilla_cleanup_pending.load(std::memory_order_acquire)) return false;
    if (!RestoreVanillaState(cmd_list, data, bindings)) return false;
    FinishVanillaCleanup();
    return false;
  }

  if (bindings.compute_t7.generation == 0u) {
    LogGateFailureOnce(
        1u << 4u,
        "TLOU Part I: resolved t7 is not a 32x32x32 LUT");
    tlou::descriptor_tracker::NotifyStaleMirror(device);
    bool restored = false;
    {
      const std::unique_lock lut_lock(data->lut_mutex);
      const std::shared_lock state_lock(tone_map_state_mutex);
      restored = RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
    }
    if (restored) FinishVanillaCleanup();
    return false;
  }

  std::unique_lock lut_lock(data->lut_mutex);
  std::shared_lock state_lock(tone_map_state_mutex);
  if (!custom_tone_mapper_enabled.load(std::memory_order_acquire)) {
    const bool restored = RestoreCurrentPatchedStateLocked(
        cmd_list,
        data,
        bindings);
    state_lock.unlock();
    lut_lock.unlock();
    if (restored
        && vanilla_cleanup_pending.load(std::memory_order_acquire)) {
      FinishVanillaCleanup();
    }
    return false;
  }
  ++data->patch_sequence;
  if (data->patch_sequence == 0u) ++data->patch_sequence;
  NativeToneMapConstants native = {};
  tlou::descriptor_tracker::AddHandleToFilter(
      data->tracked_resource_filter,
      bindings.compute_b0.range.buffer.handle);
  data->perf_b0_maps.fetch_add(1u, std::memory_order_relaxed);
  if (!ReadAndPatchNativeToneMapConstants(
          device,
          data,
          bindings.compute_b0,
          data->patch_sequence,
          native)) {
    data->perf_b0_map_failures.fetch_add(1u, std::memory_order_relaxed);
    LogGateFailureOnce(1u << 5u, "TLOU Part I: native b0 could not be mapped");
    tlou::descriptor_tracker::NotifyStaleMirror(device);
    RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
    return false;
  }

  if (native.output_mode != 3 || native.lut_enabled <= 0.5f) {
    if (ClaimGateFailureLog(1u << 6u)) {
      const std::string message =
          "TLOU Part I: native HDR/LUT gate failed (mode="
          + std::to_string(native.output_mode)
          + ", lut=" + std::to_string(native.lut_enabled) + ")";
      reshade::log::message(reshade::log::level::warning, message.c_str());
    }
    RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
    return false;
  }
  if (native.post_lut_amount > 0.f
      && (!bindings.compute_t8.valid
          || bindings.compute_t8.generation == 0u)) {
    LogGateFailureOnce(
        1u << 7u,
        "TLOU Part I: active post-LUT t8 was not resolved");
    tlou::descriptor_tracker::NotifyStaleMirror(device);
    RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
    return false;
  }

  ShaderInjectData lut_constants = injection;
  lut_constants.tone_map_type = static_cast<float>(tone_map_type);
  lut_constants.lut_scale = native.lut_scale;
  lut_constants.lut_offset = native.lut_offset;
  lut_constants.lut_compression = native.lut_compression;
  lut_constants.post_lut_amount = native.post_lut_amount;
  lut_constants.native_curve_enabled = native.curve_enabled;
  lut_constants.native_curve_a = native.curve_a;
  lut_constants.native_curve_b = native.curve_b;
  lut_constants.native_curve_c = native.curve_c;
  lut_constants.native_curve_d = native.curve_d;
  lut_constants.native_curve_e = native.curve_e;

  const LutDirtyKey current_key = tlou::runtime_state::NormalizeLutDirtyKey({
      .tone_map_type = tone_map_type,
      .peak_white_nits = injection.peak_white_nits,
      .diffuse_white_nits = injection.diffuse_white_nits,
      .cone_response = injection.cone_response,
      .exposure_match = injection.exposure_match,
      .vanilla_slope_amount = injection.vanilla_slope_amount,
      .lut_scale = native.lut_scale,
      .lut_offset = native.lut_offset,
      .lut_compression = native.lut_compression,
      .post_lut_amount = native.post_lut_amount,
      .native_curve_enabled = native.curve_enabled,
      .native_curve_a = native.curve_a,
      .native_curve_b = native.curve_b,
      .native_curve_c = native.curve_c,
      .native_curve_d = native.curve_d,
      .native_curve_e = native.curve_e,
      .t7_view_signature = bindings.compute_t7.view_signature,
      .t7_resource = bindings.compute_t7.resource.handle,
      .t7_generation = bindings.compute_t7.generation,
      .t8_view_signature = bindings.compute_t8.view_signature,
      .t8_resource = bindings.compute_t8.resource.handle,
      .t8_generation = bindings.compute_t8.generation,
  });
  const bool rebuild_lut =
      tlou::runtime_state::NeedsLutRebuild(data->lut_key, current_key);
  if (rebuild_lut) {
    if (!tlou::descriptor_tracker::capture_graphics_tables.load(
            std::memory_order_acquire)) {
      tlou::descriptor_tracker::RequestGraphicsTableCapture();
      RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
      return false;
    }
    data->perf_lut_rebuilds.fetch_add(1u, std::memory_order_relaxed);
    if (data->lut_key.has_value()) {
      const uint64_t dirty_fields = tlou::runtime_state::LutDirtyFieldMask(
          data->lut_key.value(),
          current_key);
      MaybeLogLutDirtySample(
          data,
          data->lut_key.value(),
          current_key,
          dirty_fields);
      for (size_t i = 0u;
           i < tlou::runtime_state::LUT_DIRTY_FIELD_NAMES.size();
           ++i) {
        if ((dirty_fields & (1ull << i)) != 0u) {
          data->perf_lut_dirty_fields[i].fetch_add(
              1u,
              std::memory_order_relaxed);
        }
      }
      if (data->lut_key->t7_generation != current_key.t7_generation) {
        data->perf_t7_generation_rebuilds.fetch_add(
            1u,
            std::memory_order_relaxed);
      }
      if (data->lut_key->t8_generation != current_key.t8_generation) {
        data->perf_t8_generation_rebuilds.fetch_add(
            1u,
            std::memory_order_relaxed);
      }
    }
    tlou::descriptor_tracker::AddHandleToFilter(
        data->tracked_resource_filter,
        current_key.t7_resource);
    tlou::descriptor_tracker::AddHandleToFilter(
        data->tracked_resource_filter,
        current_key.t8_resource);
    if (!DispatchCustomLut(
            cmd_list,
            data,
            bindings,
            lut_constants,
            tone_map_type)) {
      RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
      return false;
    }
    data->lut_key = current_key;
    tlou::descriptor_tracker::ReleaseGraphicsTableCapture();
  }

  if (bindings.compute_t7_overridden) {
    data->perf_bind_dispatches.fetch_add(1u, std::memory_order_relaxed);
    tlou::descriptor_tracker::ReleaseGraphicsTableCapture();
  } else {
    tlou::descriptor_tracker::RequestGraphicsTableCapture();
    RestoreCurrentPatchedStateLocked(cmd_list, data, bindings);
    return false;
  }

  MarkCustomActive(data);
  if (!logged_lut_dispatch.exchange(true)) {
    const std::string message =
        "TLOU Part I: active cached 32x32x32 tone-map LUT mode "
        + std::to_string(tone_map_type);
    reshade::log::message(reshade::log::level::info, message.c_str());
  }
  return false;
}

bool PatchGuiConstants(
    reshade::api::command_list* cmd_list,
    tlou::descriptor_tracker::CommandListData* bindings) {
  if (bindings == nullptr
      || !bindings->vertex_b0.valid
      || bindings->graphics_layout.handle == 0u
      || bindings->vertex_b0.layout.handle != bindings->graphics_layout.handle) {
    return false;
  }

  const auto& range = bindings->vertex_b0.range;
  if (range.buffer.handle == 0u
      || (range.size != UINT64_MAX && range.size < UI_CONSTANT_BYTES)) {
    return false;
  }

  auto* device = cmd_list->get_device();
  auto* data = device->get_private_data<DeviceData>();
  if (data == nullptr) return false;
  const bool scale_ui =
      custom_tone_mapper_enabled.load(std::memory_order_acquire)
      && IsFinalHDRGuiPass(cmd_list, bindings);
  const NativePatchKey key = {
      .buffer = range.buffer,
      .offset = range.offset,
  };
  if (!scale_ui) {
    const std::lock_guard lock(data->gui_mutex);
    if (!data->gui_patched_buffers.contains(key)) return false;
  }
  const ScopedBufferMapping mapping(
      device,
      range.buffer,
      range.offset + UI_MAGIC_OFFSET,
      UI_CONSTANT_BYTES - UI_MAGIC_OFFSET,
      reshade::api::map_access::write_only);
  if (!mapping) return false;

  float gamma_scale = 1.f;
  if (scale_ui) {
    gamma_scale = cached_ui_gamma_scale.load(std::memory_order_acquire);
  }
  auto* bytes = static_cast<std::byte*>(mapping.get());
  std::memcpy(bytes, &UI_MAGIC, sizeof(UI_MAGIC));
  std::memcpy(
      bytes + UI_SCALE_OFFSET - UI_MAGIC_OFFSET,
      &gamma_scale,
      sizeof(gamma_scale));
  {
    const std::lock_guard lock(data->gui_mutex);
    if (scale_ui) {
      RememberGuiPatchLocked(data, key);
    } else {
      data->gui_patched_buffers.erase(key);
    }
  }
  if (scale_ui && !logged_ui_scale.exchange(true)) {
    reshade::log::message(
        reshade::log::level::info,
        "TLOU Part I: active HDR UI brightness scale");
  }
  return true;
}

bool OnDispatch(
    reshade::api::command_list* cmd_list,
    uint32_t,
    uint32_t,
    uint32_t) {
  if (cmd_list == nullptr) return false;
  auto* device = cmd_list->get_device();
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return false;
  }
  if (!custom_tone_mapper_enabled.load(std::memory_order_acquire)
      && !vanilla_cleanup_pending.load(std::memory_order_acquire)) {
    return false;
  }
  tlou::profiler::NoteRawHit(tlou::profiler::SLOT_DISPATCH);
  tlou::profiler::ScopedTimer profiler_timer(tlou::profiler::SLOT_DISPATCH);
  tlou::profiler::MaybeDump();
  auto* bindings = tlou::descriptor_tracker::Get(cmd_list);
  if (bindings == nullptr) return false;
  if (!bindings->target_compute_pipeline) return false;
  tlou::profiler::RecordComputeHash(TLOU_TONE_MAP_SHADER_HASH, true);
  return OnToneMapDispatch(cmd_list);
}

void OnBindRenderTargetsTracked(
    reshade::api::command_list* cmd_list,
    uint32_t count,
    const reshade::api::resource_view* render_targets,
    reshade::api::resource_view) {
  if (!tlou::descriptor_tracker::tracker_enabled.load(
          std::memory_order_acquire)) {
    return;
  }
  auto* data = tlou::descriptor_tracker::Get(cmd_list);
  if (data == nullptr) return;
  data->current_render_target =
      count != 0u && render_targets != nullptr
          ? render_targets[0]
          : reshade::api::resource_view{0u};
}

void OnBeginRenderPassTracked(
    reshade::api::command_list* cmd_list,
    uint32_t count,
    const reshade::api::render_pass_render_target_desc* render_targets,
    const reshade::api::render_pass_depth_stencil_desc*) {
  if (!tlou::descriptor_tracker::tracker_enabled.load(
          std::memory_order_acquire)) {
    return;
  }
  auto* data = tlou::descriptor_tracker::Get(cmd_list);
  if (data == nullptr || data->render_pass_depth++ != 0u) return;
  data->current_render_target =
      count != 0u && render_targets != nullptr
          ? render_targets[0].view
          : reshade::api::resource_view{0u};
}

void OnEndRenderPassTracked(reshade::api::command_list* cmd_list) {
  if (!tlou::descriptor_tracker::tracker_enabled.load(
          std::memory_order_acquire)) {
    return;
  }
  auto* data = tlou::descriptor_tracker::Get(cmd_list);
  if (data == nullptr || data->render_pass_depth == 0u) return;
  if (--data->render_pass_depth == 0u) {
    data->current_render_target = {0u};
  }
}

void GuiBindingHook(reshade::api::command_list* cmd_list) {
  tlou::profiler::NoteRawHit(tlou::profiler::SLOT_GUI_BINDING);
  tlou::profiler::ScopedTimer profiler_timer(tlou::profiler::SLOT_GUI_BINDING);
  auto* bindings = tlou::descriptor_tracker::Get(cmd_list);
  PatchGuiConstants(cmd_list, bindings);
}

void OnToneMapTypeChanged(float previous, float current) {
  const std::lock_guard lock(tone_map_state_mutex);
  const bool was_custom = std::lround(previous) != 0;
  const bool is_custom = std::lround(current) != 0;
  if (is_custom && previous != current) {
    tlou::descriptor_tracker::RequestGraphicsTableCapture();
  }
  custom_tone_mapper_enabled.store(is_custom, std::memory_order_release);
#ifndef NDEBUG
  tlou::profiler::diag_tone_map_type.store(
      static_cast<uint32_t>(std::clamp(
          static_cast<int>(std::lround(current)),
          0,
          7)),
      std::memory_order_relaxed);
  tlou::profiler::diag_tracker_enabled.store(
      is_custom || (was_custom && !is_custom),
      std::memory_order_relaxed);
#endif
  if (is_custom) {
    vanilla_cleanup_pending.store(false, std::memory_order_release);
    tlou::descriptor_tracker::SetEnabled(true);
    runtime_hooks_requested.store(true, std::memory_order_release);
  } else if (was_custom) {
    if (active_custom_device_count.load(std::memory_order_acquire) == 0u) {
      vanilla_cleanup_pending.store(false, std::memory_order_release);
      tlou::descriptor_tracker::SetEnabled(false);
      runtime_hooks_requested.store(false, std::memory_order_release);
    } else {
      // Keep the mirror alive until every active D3D12 device restores its
      // game descriptors and native blend constants.
      vanilla_cleanup_pending.store(true, std::memory_order_release);
      tlou::descriptor_tracker::SetEnabled(true);
      runtime_hooks_requested.store(true, std::memory_order_release);
    }
  } else {
    vanilla_cleanup_pending.store(false, std::memory_order_release);
    tlou::descriptor_tracker::SetEnabled(false);
    runtime_hooks_requested.store(false, std::memory_order_release);
  }
}

auto* tone_map_peak_nits_setting = new renodx::utils::settings::Setting{
    .key = "ToneMapPeakNits",
    .binding = &shader_injection.peak_white_nits,
    .default_value = 1000.f,
    .can_reset = false,
    .label = "Peak Brightness",
    .section = "Tone Mapping",
    .tooltip = "Sets the display peak brightness in nits.",
    .min = 48.f,
    .max = 4000.f,
    .is_enabled = &IsCustomToneMapperEnabled,
};

renodx::utils::settings::Settings settings = {
    new renodx::utils::settings::Setting{
        .key = "ToneMapType",
        .binding = &shader_injection.tone_map_type,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = TLOU_TONE_MAP_TYPE_PSYCHOV17,
        .label = "Tone Mapper",
        .section = "Tone Mapping",
        .tooltip = "Vanilla preserves the original game shader output.",
        .labels = {
            "Vanilla",
            "PsychoV-17",
            "PsychoV-22",
            "PsychoV-24",
            "PsychoV-25",
            "PsychoV-30",
            "RenoDRT",
            "NeuTwo",
        },
        .on_change_value = &OnToneMapTypeChanged,
    },
    tone_map_peak_nits_setting,
    new renodx::utils::settings::Setting{
        .key = "ToneMapGameNits",
        .binding = &shader_injection.diffuse_white_nits,
        .default_value = 203.f,
        .label = "Game Brightness",
        .section = "Tone Mapping",
        .tooltip = "Sets scene/reference white in nits.",
        .min = 48.f,
        .max = 500.f,
        .is_enabled = &IsCustomToneMapperEnabled,
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapUINits",
        .binding = &shader_injection.graphics_white_nits,
        .default_value = 203.f,
        .label = "UI Brightness",
        .section = "Tone Mapping",
        .tooltip = "Sets UI, HUD, and subtitle white in nits.",
        .min = 48.f,
        .max = 500.f,
        .is_enabled = &IsCustomToneMapperEnabled,
        .on_change_value = &OnUiNitsChanged,
    },
    new renodx::utils::settings::Setting{
        .key = "ColorGradeConeResponse",
        .binding = &shader_injection.cone_response,
        .default_value = 50.f,
        .label = "PsychoV Response",
        .section = "Tone Mapping",
        .tooltip = "Scales the PsychoV cone response.",
        .min = 0.f,
        .max = 100.f,
        .is_enabled = &IsPsychoVEnabled,
        .parse = [](float value) { return value * 0.02f; },
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapPsychoVExposureMatch",
        .binding = &shader_injection.exposure_match,
        .value_type = renodx::utils::settings::SettingValueType::INTEGER,
        .default_value = 1.f,
        .label = "Exposure Match",
        .section = "Tone Mapping",
        .tooltip = "Matches the native neutral 18% anchor.",
        .labels = {"Off", "On"},
        .is_enabled = &IsPsychoVEnabled,
    },
    new renodx::utils::settings::Setting{
        .key = "ToneMapPsychoVVanillaHDRSlope",
        .binding = &shader_injection.vanilla_slope_amount,
        .default_value = 100.f,
        .label = "Vanilla HDR Slope",
        .section = "Tone Mapping",
        .tooltip = "Blends identity response toward the native local log slope.",
        .min = 0.f,
        .max = 100.f,
        .is_enabled = &IsPsychoVEnabled,
        .parse = [](float value) { return value * 0.01f; },
    },
};

void OnPresetOff() {
  const float previous_tone_map_type = SnapshotShaderInjection().tone_map_type;
  renodx::utils::settings::UpdateSettings({
      {"ToneMapType", TLOU_TONE_MAP_TYPE_VANILLA},
      {"ToneMapPeakNits", tone_map_peak_nits_setting->default_value},
      {"ToneMapGameNits", 203.f},
      {"ToneMapUINits", 203.f},
      {"ColorGradeConeResponse", 50.f},
      {"ToneMapPsychoVExposureMatch", 1.f},
      {"ToneMapPsychoVVanillaHDRSlope", 100.f},
  });
  CacheUiGammaScale(203.f);
  OnToneMapTypeChanged(previous_tone_map_type, TLOU_TONE_MAP_TYPE_VANILLA);
}

void OnInitDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return;
  }
  if (device->get_private_data<DeviceData>() == nullptr) {
    device->create_private_data<DeviceData>();
  }
  if (auto* data = device->get_private_data<DeviceData>(); data != nullptr) {
    data->device = device;
  }
  tlou::descriptor_tracker::OnInitDevice(device);
}

void OnDestroyDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return;
  }
  auto* data = device->get_private_data<DeviceData>();
  bool became_inactive = false;
  if (data != nullptr) {
    data->published_lut_srv.store(0u, std::memory_order_release);
    {
      const std::unique_lock lock(data->mapped_buffers_mutex);
      for (const auto& [resource_handle, mapping] : data->mapped_buffers) {
        (void)mapping;
        reinterpret_cast<ID3D12Resource*>(resource_handle)->Unmap(0u, nullptr);
      }
      data->mapped_buffers.clear();
    }
    {
      const std::unique_lock lock(data->lut_mutex);
      {
        const ScopedIgnoreDescriptorUpdates ignore_descriptor_updates;
        for (const auto& [key, backup] : data->native_view_backups) {
          (void)key;
          if (backup.view.handle != 0u) {
            device->destroy_resource_view(backup.view);
          }
        }
      }
      data->native_view_backups.clear();
      data->native_patches.clear();
      became_inactive = MarkCustomInactive(data);
    }
    for (const auto pipeline : data->lut_pipelines) {
      if (pipeline.handle != 0u) device->destroy_pipeline(pipeline);
    }
    if (data->lut_layout.handle != 0u) device->destroy_pipeline_layout(data->lut_layout);
    if (data->lut_sampler.handle != 0u) device->destroy_sampler(data->lut_sampler);
    if (data->lut_srv.handle != 0u) device->destroy_resource_view(data->lut_srv);
    if (data->lut_uav.handle != 0u) device->destroy_resource_view(data->lut_uav);
    if (data->lut_resource.handle != 0u) device->destroy_resource(data->lut_resource);
    device->destroy_private_data<DeviceData>();
  }
  tlou::descriptor_tracker::OnDestroyDevice(device);
  if (became_inactive) FinishVanillaCleanup();
}

void OnDestroyTrackedResource(
    reshade::api::device* device,
    reshade::api::resource resource) {
  bool became_inactive = false;
  if (device != nullptr
      && device->get_api() == reshade::api::device_api::d3d12) {
    if (auto* data = device->get_private_data<DeviceData>(); data != nullptr) {
      {
        const std::lock_guard lock(data->wcg_probe_mutex);
        data->wcg_probe_candidates.erase(resource.handle);
      }
      {
        const std::unique_lock lock(data->mapped_buffers_mutex);
        if (data->mapped_buffers.erase(resource.handle) != 0u) {
          reinterpret_cast<ID3D12Resource*>(resource.handle)->Unmap(0u, nullptr);
        }
      }
      if (tlou::descriptor_tracker::HandleFilterMayContain(
              data->tracked_resource_filter,
              resource.handle)) {
        const std::unique_lock lock(data->lut_mutex);
        std::erase_if(data->native_patches, [&](const auto& entry) {
          return entry.first.buffer == resource;
        });
        if (data->lut_key.has_value()
            && (data->lut_key->t7_resource == resource.handle
                || data->lut_key->t8_resource == resource.handle)) {
          data->lut_key.reset();
        }
        became_inactive = tlou::runtime_state::DeactivateCustomIfUnpatched(
            data->custom_active,
            0u,
            data->native_patches.size(),
            active_custom_device_count);
        {
          const std::lock_guard gui_lock(data->gui_mutex);
          std::erase_if(data->gui_patched_buffers, [&](const auto& entry) {
            return entry.first.buffer == resource;
          });
        }
      }
    }
  }
  tlou::descriptor_tracker::OnDestroyResource(device, resource);
  if (became_inactive) FinishVanillaCleanup();
}

void UpdateSwapchainHdrState(reshade::api::swapchain* swapchain) {
  if (swapchain == nullptr) return;
  auto* device = swapchain->get_device();
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return;
  }
  auto* device_data = device->get_private_data<DeviceData>();
  if (device_data == nullptr) return;
  auto* data = swapchain->get_private_data<SwapchainData>();
  if (data == nullptr) data = swapchain->create_private_data<SwapchainData>();
  if (data == nullptr) return;

  const bool hdr10 = swapchain->get_color_space()
                     == reshade::api::color_space::hdr10_st2084;
  const bool previous = data->hdr10.exchange(hdr10, std::memory_order_relaxed);
  if (previous == hdr10) return;
  if (hdr10) {
    device_data->hdr_swapchain_count.fetch_add(1u, std::memory_order_acq_rel);
  } else {
    tlou::runtime_state::DecrementCounter(device_data->hdr_swapchain_count);
  }
}

void OnInitSwapchain(reshade::api::swapchain* swapchain, bool) {
  if (swapchain == nullptr) return;
  auto* device = swapchain->get_device();
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) return;
  UpdateSwapchainHdrState(swapchain);
  if (swapchain->get_color_space()
      != reshade::api::color_space::hdr10_st2084) {
    return;
  }
  if (detected_peak.exchange(true, std::memory_order_relaxed)) return;

  const auto peak = renodx::utils::swapchain::GetPeakNits(swapchain);
  const float detected_default = peak.has_value()
                                     ? std::clamp(std::round(peak.value()), 48.f, 4000.f)
                                     : 1000.f;
  const std::unique_lock settings_lock(renodx::utils::mutex::global_mutex);
  tone_map_peak_nits_setting->default_value = detected_default;
  tone_map_peak_nits_setting->can_reset = true;

  const std::string preset_section = renodx::utils::settings::global_name
                                     + "-preset"
                                     + std::to_string(renodx::utils::settings::preset_index);
  float saved_peak = 0.f;
  if (!reshade::get_config_value(
          nullptr,
          preset_section.c_str(),
          tone_map_peak_nits_setting->key.c_str(),
          saved_peak)) {
    tone_map_peak_nits_setting->Set(detected_default)->Write();
  }
}

void OnDestroySwapchain(reshade::api::swapchain* swapchain, bool) {
  if (swapchain == nullptr) return;
  auto* device = swapchain->get_device();
  auto* data = swapchain->get_private_data<SwapchainData>();
  if (data == nullptr) return;
  if (data->hdr10.exchange(false, std::memory_order_relaxed)) {
    if (device != nullptr) {
      if (auto* device_data = device->get_private_data<DeviceData>();
          device_data != nullptr) {
        tlou::runtime_state::DecrementCounter(device_data->hdr_swapchain_count);
      }
    }
  }
  swapchain->destroy_private_data<SwapchainData>();
}

void RegisterRuntimeHooks() {
  if (runtime_hooks_registered.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  reshade::register_event<reshade::addon_event::reset_command_list>(
      tlou::descriptor_tracker::OnResetCommandList);
  reshade::register_event<reshade::addon_event::bind_pipeline>(
      tlou::descriptor_tracker::OnBindPipeline);
  reshade::register_event<reshade::addon_event::bind_descriptor_tables>(
      tlou::descriptor_tracker::OnBindDescriptorTables);
  reshade::register_event<
      reshade::addon_event::bind_render_targets_and_depth_stencil>(
      OnBindRenderTargetsTracked);
  reshade::register_event<reshade::addon_event::begin_render_pass>(
      OnBeginRenderPassTracked);
  reshade::register_event<reshade::addon_event::end_render_pass>(
      OnEndRenderPassTracked);
  reshade::register_event<reshade::addon_event::push_descriptors>(
      tlou::descriptor_tracker::OnPushDescriptors);
  reshade::register_event<reshade::addon_event::update_descriptor_tables>(
      tlou::descriptor_tracker::OnUpdateDescriptorTables);
  reshade::register_event<reshade::addon_event::copy_descriptor_tables>(
      tlou::descriptor_tracker::OnCopyDescriptorTables);
  reshade::register_event<reshade::addon_event::update_texture_region>(
      tlou::descriptor_tracker::OnUpdateTextureRegion);
  reshade::register_event<reshade::addon_event::copy_resource>(
      tlou::descriptor_tracker::OnCopyResource);
  reshade::register_event<reshade::addon_event::copy_buffer_to_texture>(
      tlou::descriptor_tracker::OnCopyBufferToTexture);
  reshade::register_event<reshade::addon_event::copy_texture_region>(
      tlou::descriptor_tracker::OnCopyTextureRegion);
  reshade::register_event<reshade::addon_event::dispatch>(OnDispatch);
}

void UnregisterRuntimeHooks() {
  if (!runtime_hooks_registered.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  reshade::unregister_event<reshade::addon_event::dispatch>(OnDispatch);
  reshade::unregister_event<reshade::addon_event::copy_texture_region>(
      tlou::descriptor_tracker::OnCopyTextureRegion);
  reshade::unregister_event<reshade::addon_event::copy_buffer_to_texture>(
      tlou::descriptor_tracker::OnCopyBufferToTexture);
  reshade::unregister_event<reshade::addon_event::copy_resource>(
      tlou::descriptor_tracker::OnCopyResource);
  reshade::unregister_event<reshade::addon_event::update_texture_region>(
      tlou::descriptor_tracker::OnUpdateTextureRegion);
  reshade::unregister_event<reshade::addon_event::copy_descriptor_tables>(
      tlou::descriptor_tracker::OnCopyDescriptorTables);
  reshade::unregister_event<reshade::addon_event::update_descriptor_tables>(
      tlou::descriptor_tracker::OnUpdateDescriptorTables);
  reshade::unregister_event<reshade::addon_event::push_descriptors>(
      tlou::descriptor_tracker::OnPushDescriptors);
  reshade::unregister_event<reshade::addon_event::end_render_pass>(
      OnEndRenderPassTracked);
  reshade::unregister_event<reshade::addon_event::begin_render_pass>(
      OnBeginRenderPassTracked);
  reshade::unregister_event<
      reshade::addon_event::bind_render_targets_and_depth_stencil>(
      OnBindRenderTargetsTracked);
  reshade::unregister_event<reshade::addon_event::bind_descriptor_tables>(
      tlou::descriptor_tracker::OnBindDescriptorTables);
  reshade::unregister_event<reshade::addon_event::bind_pipeline>(
      tlou::descriptor_tracker::OnBindPipeline);
  reshade::unregister_event<reshade::addon_event::reset_command_list>(
      tlou::descriptor_tracker::OnResetCommandList);
}

void ApplyRuntimeHookState() {
  if (runtime_hooks_requested.load(std::memory_order_acquire)) {
    RegisterRuntimeHooks();
  } else {
    UnregisterRuntimeHooks();
  }
}

void OnPresent(
    reshade::api::command_queue*,
    reshade::api::swapchain* swapchain,
    const reshade::api::rect*,
    const reshade::api::rect*,
    uint32_t,
    const reshade::api::rect*) {
  ApplyRuntimeHookState();
  UpdateSwapchainHdrState(swapchain);
}

}  // namespace

extern "C" __declspec(dllexport) constexpr const char* NAME = "RenoDX";
extern "C" __declspec(dllexport) constexpr const char* DESCRIPTION =
    "RenoDX HDR tone mappers for The Last of Us Part I";

BOOL APIENTRY DllMain(HMODULE h_module, DWORD reason, LPVOID) {
  switch (reason) {
    case DLL_PROCESS_ATTACH:
      wcg_probe_only = GetModuleHandleW(L"renodx-devkit.addon64") != nullptr;
      if (!reshade::register_addon(h_module)) return FALSE;
      if (wcg_probe_only) {
        reshade::register_event<reshade::addon_event::init_device>(
            OnInitWcgProbeDevice);
        reshade::register_event<reshade::addon_event::destroy_device>(
            OnDestroyWcgProbeDevice);
        reshade::register_event<reshade::addon_event::create_resource>(
            OnCreateResourceProbe);
        reshade::register_event<reshade::addon_event::init_resource>(
            OnInitResourceProbe);
        reshade::register_event<reshade::addon_event::create_resource_view>(
            OnCreateWcgProbeResourceView);
        reshade::register_event<reshade::addon_event::destroy_resource>(
            OnDestroyWcgProbeResource);
        reshade::register_event<
            reshade::addon_event::bind_render_targets_and_depth_stencil>(
            OnBindWcgProbeRenderTargets);
        reshade::register_event<reshade::addon_event::begin_render_pass>(
            OnBeginWcgProbeRenderPass);
        reshade::log::message(
            reshade::log::level::info,
            "TLOU WCG probe-only mode: DevKit detected; pipeline and descriptor hooks disabled");
        return TRUE;
      }
      gui_replacement_hash = renodx::utils::hash::ComputeCRC32(
          __0xECBF2D51.data(),
          __0xECBF2D51.size());
#ifndef NDEBUG
      if (char flag[8] = {};
          GetEnvironmentVariableA(
              "RENODX_TLOU_PROFILER",
              flag,
              sizeof(flag))
          && flag[0] == '1') {
        tlou::profiler::Start();
        reshade::log::message(
            reshade::log::level::info,
            "TLOU profiler: enabled (RENODX_TLOU_PROFILER=1)");
      }
#endif
      tlou::descriptor_tracker::on_gui_binding = &GuiBindingHook;
      tlou::descriptor_tracker::on_target_table_binding =
          &OnTargetTableBinding;
      reshade::register_event<reshade::addon_event::init_device>(OnInitDevice);
      reshade::register_event<reshade::addon_event::destroy_device>(OnDestroyDevice);
      reshade::register_event<reshade::addon_event::create_resource>(
          OnCreateResourceProbe);
      reshade::register_event<reshade::addon_event::init_resource>(
          OnInitResourceProbe);
      reshade::register_event<reshade::addon_event::init_swapchain>(OnInitSwapchain);
      reshade::register_event<reshade::addon_event::destroy_swapchain>(OnDestroySwapchain);
      reshade::register_event<reshade::addon_event::present>(OnPresent);
      reshade::register_event<reshade::addon_event::init_command_list>(
          tlou::descriptor_tracker::OnInitCommandList);
      reshade::register_event<reshade::addon_event::destroy_command_list>(
          tlou::descriptor_tracker::OnDestroyCommandList);
      reshade::register_event<reshade::addon_event::init_resource_view>(
          tlou::descriptor_tracker::OnInitResourceView);
      reshade::register_event<reshade::addon_event::destroy_resource_view>(
          tlou::descriptor_tracker::OnDestroyResourceView);
      reshade::register_event<reshade::addon_event::destroy_resource>(
          OnDestroyTrackedResource);
      reshade::register_event<reshade::addon_event::destroy_pipeline_layout>(
          tlou::descriptor_tracker::OnDestroyPipelineLayout);
      reshade::register_event<reshade::addon_event::create_pipeline>(
          OnCreatePipelineTracked);
      reshade::register_event<reshade::addon_event::init_pipeline>(OnInitPipelineTracked);
      reshade::register_event<reshade::addon_event::destroy_pipeline>(
          tlou::descriptor_tracker::OnDestroyPipeline);
      RegisterRuntimeHooks();
      break;

    case DLL_PROCESS_DETACH:
      if (wcg_probe_only) {
        reshade::unregister_event<reshade::addon_event::begin_render_pass>(
            OnBeginWcgProbeRenderPass);
        reshade::unregister_event<
            reshade::addon_event::bind_render_targets_and_depth_stencil>(
            OnBindWcgProbeRenderTargets);
        reshade::unregister_event<reshade::addon_event::destroy_resource>(
            OnDestroyWcgProbeResource);
        reshade::unregister_event<reshade::addon_event::create_resource_view>(
            OnCreateWcgProbeResourceView);
        reshade::unregister_event<reshade::addon_event::init_resource>(
            OnInitResourceProbe);
        reshade::unregister_event<reshade::addon_event::create_resource>(
            OnCreateResourceProbe);
        reshade::unregister_event<reshade::addon_event::destroy_device>(
            OnDestroyWcgProbeDevice);
        reshade::unregister_event<reshade::addon_event::init_device>(
            OnInitWcgProbeDevice);
        reshade::unregister_addon(h_module);
        return TRUE;
      }
      tlou::profiler::Stop();
      tlou::descriptor_tracker::on_gui_binding = nullptr;
      tlou::descriptor_tracker::on_target_table_binding = nullptr;
      UnregisterRuntimeHooks();
      reshade::unregister_event<reshade::addon_event::destroy_pipeline>(
          tlou::descriptor_tracker::OnDestroyPipeline);
      reshade::unregister_event<reshade::addon_event::init_pipeline>(OnInitPipelineTracked);
      reshade::unregister_event<reshade::addon_event::create_pipeline>(
          OnCreatePipelineTracked);
      reshade::unregister_event<reshade::addon_event::destroy_pipeline_layout>(
          tlou::descriptor_tracker::OnDestroyPipelineLayout);
      reshade::unregister_event<reshade::addon_event::destroy_resource_view>(
          tlou::descriptor_tracker::OnDestroyResourceView);
      reshade::unregister_event<reshade::addon_event::destroy_resource>(
          OnDestroyTrackedResource);
      reshade::unregister_event<reshade::addon_event::init_resource_view>(
          tlou::descriptor_tracker::OnInitResourceView);
      reshade::unregister_event<reshade::addon_event::destroy_command_list>(
          tlou::descriptor_tracker::OnDestroyCommandList);
      reshade::unregister_event<reshade::addon_event::init_command_list>(
          tlou::descriptor_tracker::OnInitCommandList);
      reshade::unregister_event<reshade::addon_event::present>(OnPresent);
      reshade::unregister_event<reshade::addon_event::destroy_swapchain>(OnDestroySwapchain);
      reshade::unregister_event<reshade::addon_event::init_swapchain>(OnInitSwapchain);
      reshade::unregister_event<reshade::addon_event::init_resource>(
          OnInitResourceProbe);
      reshade::unregister_event<reshade::addon_event::create_resource>(
          OnCreateResourceProbe);
      reshade::unregister_event<reshade::addon_event::destroy_device>(OnDestroyDevice);
      reshade::unregister_event<reshade::addon_event::init_device>(OnInitDevice);
      tlou::descriptor_tracker::on_gui_binding = nullptr;
      tlou::descriptor_tracker::on_target_table_binding = nullptr;
      reshade::unregister_addon(h_module);
      break;
  }

  renodx::utils::settings::Use(reason, &settings, &OnPresetOff);
  renodx::utils::pipeline_layout::Use(reason);
  if (reason == DLL_PROCESS_ATTACH) {
    const ShaderInjectData injection = SnapshotShaderInjection();
    CacheUiGammaScale(injection.graphics_white_nits);
    const bool custom_enabled = ToneMapType(injection) != 0;
    const std::lock_guard lock(tone_map_state_mutex);
    custom_tone_mapper_enabled.store(custom_enabled, std::memory_order_release);
    vanilla_cleanup_pending.store(false, std::memory_order_release);
    tlou::descriptor_tracker::SetEnabled(custom_enabled);
    runtime_hooks_requested.store(custom_enabled, std::memory_order_release);
    ApplyRuntimeHookState();
  }
  return TRUE;
}
