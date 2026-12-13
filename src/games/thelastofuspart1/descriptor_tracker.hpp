#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <include/reshade.hpp>

#include "../../utils/bitwise.hpp"
#include "../../utils/data.hpp"
#include "../../utils/pipeline_layout.hpp"
#include "./profiler.hpp"

namespace tlou::descriptor_tracker {

constexpr uint32_t LUT_SIZE = 32u;
constexpr uint64_t TONE_MAP_CBV_SIZE = 1024u;
constexpr uint32_t GUI_SHADER_HASH = 0xECBF2D51u;

using RegisterSlot = std::pair<uint32_t, uint32_t>;
inline thread_local bool ignore_updates = false;
inline void (*on_gui_binding)(reshade::api::command_list*) = nullptr;
inline int32_t (*on_target_table_binding)(
    reshade::api::command_list*,
    reshade::api::descriptor_heap,
    uint32_t,
    reshade::api::resource,
    const reshade::api::resource_view_desc&) = nullptr;
inline std::atomic_bool capture_graphics_tables = true;
inline std::atomic_uint64_t graphics_capture_epoch = 1u;

inline void RequestGraphicsTableCapture() noexcept {
  bool expected = false;
  if (!capture_graphics_tables.compare_exchange_strong(
          expected,
          true,
          std::memory_order_acq_rel)) {
    return;
  }
  graphics_capture_epoch.fetch_add(1u, std::memory_order_acq_rel);
}

inline void ReleaseGraphicsTableCapture() noexcept {
  capture_graphics_tables.store(false, std::memory_order_release);
}

inline uint64_t MixHandle(uint64_t handle) noexcept {
  handle ^= handle >> 33u;
  handle *= 0xff51afd7ed558ccdull;
  handle ^= handle >> 33u;
  handle *= 0xc4ceb9fe1a85ec53ull;
  return handle ^ (handle >> 33u);
}

inline uint64_t MakeHandleFilterMask(uint64_t handle) noexcept {
  if (handle == 0u) return 0u;
  const uint64_t hash = MixHandle(handle);
  return (1ull << (hash & 63u))
         | (1ull << ((hash >> 6u) & 63u));
}

inline bool HandleFilterMayContain(
    const std::atomic_uint64_t& filter,
    uint64_t handle) noexcept {
  const uint64_t mask = MakeHandleFilterMask(handle);
  return mask != 0u
         && (filter.load(std::memory_order_acquire) & mask) == mask;
}

inline void AddHandleToFilter(
    std::atomic_uint64_t& filter,
    uint64_t handle) noexcept {
  filter.fetch_or(MakeHandleFilterMask(handle), std::memory_order_release);
}

inline uint64_t MakeBindingFilterMask(uint32_t binding) noexcept {
  return MakeHandleFilterMask(static_cast<uint64_t>(binding) + 1u);
}

struct WideHandleFilter {
  static constexpr size_t BIT_COUNT = 4096u;
  static constexpr size_t WORD_COUNT = BIT_COUNT / 64u;
  std::array<std::atomic_uint64_t, WORD_COUNT> words = {};
};

inline std::pair<size_t, size_t> WideHandleFilterBits(
    uint64_t handle) noexcept {
  const uint64_t hash = MixHandle(handle);
  return {
      static_cast<size_t>(hash & (WideHandleFilter::BIT_COUNT - 1u)),
      static_cast<size_t>(
          (hash >> 12u) & (WideHandleFilter::BIT_COUNT - 1u)),
  };
}

inline bool HandleFilterMayContain(
    const WideHandleFilter& filter,
    uint64_t handle) noexcept {
  if (handle == 0u) return false;
  const auto [first, second] = WideHandleFilterBits(handle);
  const uint64_t first_mask = 1ull << (first & 63u);
  if ((filter.words[first >> 6u].load(std::memory_order_acquire)
       & first_mask)
      == 0u) {
    return false;
  }
  if (first == second) return true;
  const uint64_t second_mask = 1ull << (second & 63u);
  return (filter.words[second >> 6u].load(std::memory_order_acquire)
          & second_mask)
         != 0u;
}

inline void AddHandleToFilter(
    WideHandleFilter& filter,
    uint64_t handle) noexcept {
  if (handle == 0u) return;
  const auto [first, second] = WideHandleFilterBits(handle);
  filter.words[first >> 6u].fetch_or(
      1ull << (first & 63u),
      std::memory_order_release);
  if (first != second) {
    filter.words[second >> 6u].fetch_or(
        1ull << (second & 63u),
        std::memory_order_release);
  }
}

inline void ClearHandleFilter(WideHandleFilter& filter) noexcept {
  for (auto& word : filter.words) {
    word.store(0u, std::memory_order_release);
  }
}

struct CountingHandleFilter {
  static constexpr size_t SLOT_COUNT = 4096u;
  std::array<std::atomic_uint16_t, SLOT_COUNT> counts = {};
};

inline std::pair<size_t, size_t> CountingHandleFilterSlots(
    uint64_t handle) noexcept {
  const uint64_t hash = MixHandle(handle);
  return {
      static_cast<size_t>(hash & (CountingHandleFilter::SLOT_COUNT - 1u)),
      static_cast<size_t>(
          (hash >> 12u) & (CountingHandleFilter::SLOT_COUNT - 1u)),
  };
}

inline bool CountingHandleFilterMayContain(
    const CountingHandleFilter& filter,
    uint64_t handle) noexcept {
  if (handle == 0u) return false;
  const auto [first, second] = CountingHandleFilterSlots(handle);
  return filter.counts[first].load(std::memory_order_acquire) != 0u
         && (first == second
             || filter.counts[second].load(std::memory_order_acquire) != 0u);
}

inline void AddHandleToCountingFilter(
    CountingHandleFilter& filter,
    uint64_t handle) noexcept {
  if (handle == 0u) return;
  const auto [first, second] = CountingHandleFilterSlots(handle);
  filter.counts[first].fetch_add(1u, std::memory_order_release);
  if (first != second) {
    filter.counts[second].fetch_add(1u, std::memory_order_release);
  }
}

inline void RemoveHandleFromCountingFilter(
    CountingHandleFilter& filter,
    uint64_t handle) noexcept {
  if (handle == 0u) return;
  const auto [first, second] = CountingHandleFilterSlots(handle);
  filter.counts[first].fetch_sub(1u, std::memory_order_release);
  if (first != second) {
    filter.counts[second].fetch_sub(1u, std::memory_order_release);
  }
}

inline void ClearCountingHandleFilter(CountingHandleFilter& filter) noexcept {
  for (auto& count : filter.counts) {
    count.store(0u, std::memory_order_release);
  }
}

struct DescriptorKey {
  uint64_t heap = 0u;
  uint32_t index = 0u;

  bool operator==(const DescriptorKey&) const = default;
};

struct DescriptorKeyHash {
  size_t operator()(const DescriptorKey& key) const noexcept {
    return std::hash<uint64_t>{}(key.heap)
           ^ (std::hash<uint32_t>{}(key.index) << 1u);
  }
};

inline uint64_t MakeViewSignature(
    const reshade::api::resource_view_desc& desc) {
  uint64_t signature = 1469598103934665603ull;
  const auto append = [&](uint64_t value) {
    signature = (signature ^ value) * 1099511628211ull;
  };
  append(static_cast<uint64_t>(desc.type));
  append(static_cast<uint64_t>(desc.format));
  append(desc.texture.first_level);
  append(desc.texture.level_count);
  append(desc.texture.first_layer);
  append(desc.texture.layer_count);
  return signature;
}

struct SparseDescriptor {
  reshade::api::descriptor_type type = reshade::api::descriptor_type::sampler;
  reshade::api::resource_view view = {0u};
  reshade::api::resource resource = {0u};
  uint64_t view_signature = 0u;
  reshade::api::resource_view_desc view_desc = {};
  reshade::api::buffer_range buffer = {};
  uint64_t write_revision = 0u;
};

struct CandidateView {
  reshade::api::resource_view view = {0u};
  reshade::api::resource resource = {0u};
  uint64_t view_signature = 0u;
  reshade::api::resource_view_desc view_desc = {};
};

struct RouteSlot {
  bool valid = false;
  uint32_t layout_param = 0u;
  uint32_t binding = 0u;
  reshade::api::descriptor_type type =
      reshade::api::descriptor_type::shader_resource_view;
};

struct ResolvedLayoutRoute {
  RouteSlot t7 = {};
  RouteSlot t8 = {};
  RouteSlot b0 = {};
  uint64_t signature = 1469598103934665603ull;
  bool table_only = false;
};

struct ViewBinding {
  bool valid = false;
  reshade::api::shader_stage stages =
      static_cast<reshade::api::shader_stage>(0u);
  reshade::api::pipeline_layout layout = {0u};
  uint32_t layout_param = 0u;
  uint32_t binding = 0u;
  uint32_t array_offset = 0u;
  reshade::api::descriptor_type type =
      reshade::api::descriptor_type::shader_resource_view;
  reshade::api::resource_view view = {0u};
  reshade::api::resource resource = {0u};
  uint64_t view_signature = 0u;
  reshade::api::resource_view_desc view_desc = {};
  uint64_t generation = 0u;
  DescriptorKey key = {};
  uint64_t write_revision = 0u;
  reshade::api::sampler sampler = {0u};
};

struct BufferBinding {
  bool valid = false;
  reshade::api::shader_stage stages =
      static_cast<reshade::api::shader_stage>(0u);
  reshade::api::pipeline_layout layout = {0u};
  uint32_t layout_param = 0u;
  uint32_t binding = 0u;
  uint32_t array_offset = 0u;
  reshade::api::buffer_range range = {};
  DescriptorKey key = {};
  uint64_t write_revision = 0u;
};

struct DeviceData;

struct __declspec(uuid("75c21043-7b05-4366-bf63-e45cb83b2474")) CommandListData {
  reshade::api::device* device = nullptr;
  DeviceData* device_data = nullptr;
  ViewBinding compute_t7 = {};
  ViewBinding compute_t8 = {};
  BufferBinding compute_b0 = {};
  BufferBinding vertex_b0 = {};
  uint64_t state_sequence = 0u;
  uint64_t vertex_b0_sequence = 0u;
  bool gui_vertex_pipeline = false;
  uint32_t render_pass_depth = 0u;
  reshade::api::resource_view current_render_target = {0u};
  reshade::api::resource_view gui_render_target = {0u};
  bool gui_render_target_is_hdr = false;
  reshade::api::pipeline graphics_pipeline = {0u};
  reshade::api::pipeline_stage compute_pipeline_stages =
      static_cast<reshade::api::pipeline_stage>(0u);
  reshade::api::pipeline compute_pipeline = {0u};
  bool target_compute_pipeline = false;
  bool compute_t7_overridden = false;
  DescriptorKey compute_t7_override_key = {};
  uint64_t compute_t7_override_write_revision = 0u;
  reshade::api::pipeline_layout compute_layout = {0u};
  std::vector<reshade::api::descriptor_table> compute_tables = {};
  reshade::api::pipeline_layout graphics_layout = {0u};
  std::vector<reshade::api::descriptor_table> graphics_tables = {};
  uint64_t graphics_capture_epoch = 0u;
};

inline bool HasCurrentT7Override(const CommandListData* data) noexcept {
  return data != nullptr
         && data->compute_t7.valid
         && data->compute_t7_overridden
         && data->compute_t7_override_key == data->compute_t7.key
         && data->compute_t7_override_write_revision
                == data->compute_t7.write_revision;
}

struct __declspec(uuid("2b82a3dd-f21f-4538-bcdb-b06dc63723e7")) DeviceData {
  mutable std::shared_mutex mutex;
  mutable std::shared_mutex candidate_mutex;
  mutable std::shared_mutex pipeline_mutex;
  std::unordered_map<uint64_t, CandidateView> candidate_views;
  std::unordered_map<uint64_t, uint64_t> resource_generations;
  std::unordered_map<DescriptorKey, SparseDescriptor, DescriptorKeyHash>
      sparse_descriptors;
  std::deque<std::pair<DescriptorKey, uint64_t>> recent_cbv_writes;
  std::deque<std::pair<DescriptorKey, uint64_t>> recent_view_writes;
  std::deque<std::pair<uint64_t, uint64_t>> recent_descriptor_tables;
  std::unordered_map<uint64_t, uint64_t> tracked_descriptor_tables;
  std::unordered_set<uint32_t> target_cbv_bindings;
  std::unordered_set<uint32_t> target_view_bindings;
  std::unordered_set<uint64_t> target_layouts;
  std::unordered_map<uint64_t, ResolvedLayoutRoute> routes;
  std::unordered_map<uint64_t, uint32_t> gui_pipelines;
  std::unordered_map<uint64_t, uint32_t> target_pipelines;
  uint64_t next_write_revision = 0u;
  uint64_t next_table_sequence = 0u;
  std::atomic_bool has_lut_candidates = false;
  std::atomic_bool mirror_learning = true;
  std::atomic_uint32_t resolve_successes = 0u;
  std::atomic_uint32_t consecutive_resolve_failures = 0u;
  std::atomic_uint64_t last_thaw_tick = 0u;
  std::atomic_uint64_t next_mirror_audit_tick = 0u;
  std::atomic_uint64_t mirror_audit_deadline_tick = 0u;
  std::atomic_bool mirror_audit_active = false;
  std::atomic_uint64_t enable_epoch = 0u;
  std::atomic_bool pinned_saturated = false;
  std::atomic_bool logged_pinned_saturation = false;
  std::atomic_uint64_t candidate_view_filter = 0u;
  std::atomic_uint64_t candidate_resource_filter = 0u;
  WideHandleFilter sparse_resource_filter;
  std::atomic_uint64_t target_cbv_binding_filter = 0u;
  std::atomic_uint64_t target_view_binding_filter = 0u;
  std::atomic_uint64_t gui_pipeline_filter = 0u;
  std::atomic_uint64_t target_pipeline_filter = 0u;
  std::atomic_uint64_t target_layout_filter = 0u;
  std::atomic_uint64_t pinned_table_filter = 0u;
  CountingHandleFilter tracked_table_filter;
  // TLOU allocates transient descriptor tables continuously. Pin only long
  // enough to detect that behavior, then switch to bounded route learning.
  static constexpr size_t MAX_PINNED_KEYS = 96u;
  static constexpr size_t MAX_PINNED_TABLES = 32u;
  static constexpr size_t MAX_RECENT_CBV_WRITES = 512u;
  static constexpr size_t MAX_RECENT_VIEW_WRITES = 256u;
  static constexpr size_t MAX_RECENT_DESCRIPTOR_TABLES = 1024u;
  std::vector<DescriptorKey> pinned_keys;
  std::unordered_set<DescriptorKey, DescriptorKeyHash> pinned_key_set;
  std::unordered_set<uint64_t> pinned_tables;
};

inline std::atomic_bool tracker_enabled = true;
inline std::atomic_uint64_t tracker_enable_epoch = 1u;

inline DeviceData* GetTrackedDeviceData(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12) {
    return nullptr;
  }
  return device->get_private_data<DeviceData>();
}

inline uint64_t CurrentTickMilliseconds() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

inline void FreezeMirror(DeviceData* data) {
  if (data == nullptr) return;
  data->mirror_learning.store(false, std::memory_order_relaxed);
  data->mirror_audit_active.store(false, std::memory_order_relaxed);
  data->mirror_audit_deadline_tick.store(0u, std::memory_order_relaxed);
  data->next_mirror_audit_tick.store(
      CurrentTickMilliseconds() + 10000u,
      std::memory_order_relaxed);
}

inline void ThawMirror(DeviceData* data) {
  if (data == nullptr) return;
  data->last_thaw_tick.store(
      CurrentTickMilliseconds(),
      std::memory_order_relaxed);
  data->next_mirror_audit_tick.store(0u, std::memory_order_relaxed);
  data->mirror_audit_active.store(false, std::memory_order_relaxed);
  data->mirror_audit_deadline_tick.store(0u, std::memory_order_relaxed);
  data->mirror_learning.store(true, std::memory_order_relaxed);
}

inline bool BeginMirrorUpdateWindow(DeviceData* data) {
  if (data == nullptr) return false;
  const uint64_t now = CurrentTickMilliseconds();
  if (data->mirror_learning.load(std::memory_order_relaxed)) {
    if (!data->mirror_audit_active.load(std::memory_order_relaxed)
        || now < data->mirror_audit_deadline_tick.load(
               std::memory_order_relaxed)) {
      return true;
    }
    FreezeMirror(data);
    return false;
  }
  uint64_t next = data->next_mirror_audit_tick.load(std::memory_order_relaxed);
  if (next == 0u || now < next) return false;
  if (!data->next_mirror_audit_tick.compare_exchange_strong(
          next,
          now + 10000u,
          std::memory_order_relaxed)) {
    return data->mirror_learning.load(std::memory_order_relaxed);
  }
  data->resolve_successes.store(64u, std::memory_order_relaxed);
  data->mirror_audit_deadline_tick.store(
      now + 16u,
      std::memory_order_relaxed);
  data->mirror_audit_active.store(true, std::memory_order_relaxed);
  data->mirror_learning.store(true, std::memory_order_release);
  return true;
}

// Keep update/copy events registered while frozen, but skip them outside a
// short periodic audit window. Unknown table keys still fail closed and thaw
// the mirror, while a stable transient ring pays no per-frame journal cost.
inline void SetEnabled(bool enabled) {
  if (!enabled) {
    tracker_enabled.store(false, std::memory_order_release);
    return;
  }
  if (tracker_enabled.load(std::memory_order_acquire)) return;

  // Publish the new epoch before enabling callbacks. A worker that observes
  // 'true' must also observe the epoch change and clear its stale sparse state.
  tracker_enable_epoch.fetch_add(1u, std::memory_order_acq_rel);
  tracker_enabled.store(true, std::memory_order_release);
}

inline void EnsureCurrentEnableEpoch(DeviceData* data) {
  if (data == nullptr) return;
  const uint64_t epoch = tracker_enable_epoch.load(std::memory_order_acquire);
  if (data->enable_epoch.load(std::memory_order_acquire) == epoch) return;

  const std::unique_lock lock(data->mutex);
  if (data->enable_epoch.load(std::memory_order_relaxed) == epoch) return;
  data->sparse_descriptors.clear();
  data->recent_cbv_writes.clear();
  data->recent_view_writes.clear();
  data->recent_descriptor_tables.clear();
  data->tracked_descriptor_tables.clear();
  data->pinned_keys.clear();
  data->pinned_key_set.clear();
  data->pinned_tables.clear();
  data->pinned_table_filter.store(0u, std::memory_order_release);
  ClearCountingHandleFilter(data->tracked_table_filter);
  data->next_write_revision = 0u;
  data->next_table_sequence = 0u;
  ClearHandleFilter(data->sparse_resource_filter);
  data->resolve_successes.store(0u, std::memory_order_relaxed);
  data->consecutive_resolve_failures.store(0u, std::memory_order_relaxed);
  data->last_thaw_tick.store(CurrentTickMilliseconds(), std::memory_order_relaxed);
  data->next_mirror_audit_tick.store(0u, std::memory_order_relaxed);
  data->mirror_audit_active.store(false, std::memory_order_relaxed);
  data->mirror_audit_deadline_tick.store(0u, std::memory_order_relaxed);
  data->mirror_learning.store(true, std::memory_order_relaxed);
  data->enable_epoch.store(epoch, std::memory_order_release);
}

inline void EnableBoundedRouteLearningLocked(DeviceData* data) {
  data->pinned_saturated.store(true, std::memory_order_relaxed);
  data->mirror_learning.store(true, std::memory_order_relaxed);
  data->pinned_keys.clear();
  data->pinned_key_set.clear();
  data->pinned_tables.clear();
  data->pinned_table_filter.store(0u, std::memory_order_release);
}

inline bool PinKeyLocked(
    DeviceData* data,
    const DescriptorKey& key,
    uint64_t table_handle = 0u) {
  if (data == nullptr || key.heap == 0u) return false;
  if (data->pinned_saturated.load(std::memory_order_relaxed)) return false;
  const auto mark_saturated = [&] {
    EnableBoundedRouteLearningLocked(data);
    if (!data->logged_pinned_saturation.exchange(
            true,
            std::memory_order_relaxed)) {
      reshade::log::message(
          reshade::log::level::info,
          "TLOU Part I: transient descriptor tables detected; using bounded route learning");
    }
  };
  if (data->pinned_key_set.contains(key)) {
    if (table_handle != 0u && !data->pinned_tables.contains(table_handle)) {
      if (data->pinned_tables.size() >= DeviceData::MAX_PINNED_TABLES) {
        mark_saturated();
      } else {
        AddHandleToFilter(data->pinned_table_filter, table_handle);
        data->pinned_tables.insert(table_handle);
      }
    }
    return true;
  }
  if (data->pinned_keys.size() >= DeviceData::MAX_PINNED_KEYS) {
    mark_saturated();
    return false;
  }
  data->pinned_keys.push_back(key);
  data->pinned_key_set.insert(key);
  if (table_handle != 0u && !data->pinned_tables.contains(table_handle)) {
    if (data->pinned_tables.size() >= DeviceData::MAX_PINNED_TABLES) {
      mark_saturated();
    } else {
      AddHandleToFilter(data->pinned_table_filter, table_handle);
      data->pinned_tables.insert(table_handle);
    }
  }
  return true;
}

inline bool PinKey(DeviceData* data, const DescriptorKey& key) {
  if (data == nullptr) return false;
  const std::unique_lock lock(data->mutex);
  return PinKeyLocked(data, key);
}

inline bool ContainsCandidateView(const DeviceData* data, uint64_t view_handle) {
  if (data == nullptr || view_handle == 0u) return false;
  if (!HandleFilterMayContain(data->candidate_view_filter, view_handle)) {
    return false;
  }
  const std::shared_lock lock(data->candidate_mutex);
  return data->candidate_views.contains(view_handle);
}

inline std::optional<CandidateView> FindCandidateView(
    const DeviceData* data,
    uint64_t view_handle) {
  if (data == nullptr || view_handle == 0u) return std::nullopt;
  if (!HandleFilterMayContain(data->candidate_view_filter, view_handle)) {
    return std::nullopt;
  }
  const std::shared_lock lock(data->candidate_mutex);
  const auto candidate = data->candidate_views.find(view_handle);
  if (candidate == data->candidate_views.end()) return std::nullopt;
  return candidate->second;
}

inline void TrackCandidateView(
    DeviceData* data,
    reshade::api::resource_view view,
    reshade::api::resource resource,
    uint64_t view_signature = 0u,
    reshade::api::resource_view_desc view_desc = {}) {
  if (data == nullptr || view.handle == 0u || resource.handle == 0u) return;
  const std::unique_lock lock(data->candidate_mutex);
  AddHandleToFilter(data->candidate_view_filter, view.handle);
  AddHandleToFilter(data->candidate_resource_filter, resource.handle);
  data->candidate_views.insert_or_assign(
      view.handle,
      CandidateView{
          .view = view,
          .resource = resource,
          .view_signature = view_signature,
          .view_desc = view_desc});
  data->resource_generations.try_emplace(resource.handle, 1u);
  data->has_lut_candidates.store(true, std::memory_order_relaxed);
}

inline void RebuildCandidateFiltersLocked(DeviceData* data) {
  uint64_t view_filter = 0u;
  uint64_t resource_filter = 0u;
  for (const auto& [view_handle, candidate] : data->candidate_views) {
    view_filter |= MakeHandleFilterMask(view_handle);
    resource_filter |= MakeHandleFilterMask(candidate.resource.handle);
  }
  data->candidate_view_filter.store(view_filter, std::memory_order_release);
  data->candidate_resource_filter.store(
      resource_filter,
      std::memory_order_release);
}

inline void UntrackCandidateView(DeviceData* data, uint64_t view_handle) {
  if (data == nullptr || view_handle == 0u) return;
  if (!HandleFilterMayContain(data->candidate_view_filter, view_handle)) return;
  {
    const std::unique_lock lock(data->candidate_mutex);
    const auto candidate = data->candidate_views.find(view_handle);
    if (candidate == data->candidate_views.end()) return;
    const uint64_t resource_handle = candidate->second.resource.handle;
    data->candidate_views.erase(candidate);
    const bool resource_still_used = std::ranges::any_of(
        data->candidate_views,
        [&](const auto& pair) {
          return pair.second.resource.handle == resource_handle;
        });
    if (!resource_still_used) data->resource_generations.erase(resource_handle);
    RebuildCandidateFiltersLocked(data);
    data->has_lut_candidates.store(
        !data->candidate_views.empty(),
        std::memory_order_relaxed);
  }
  const std::unique_lock lock(data->mutex);
  std::erase_if(data->sparse_descriptors, [&](const auto& pair) {
    return pair.second.view.handle == view_handle;
  });
}

inline uint64_t NextWriteRevisionLocked(DeviceData* data) {
  ++data->next_write_revision;
  if (data->next_write_revision == 0u) ++data->next_write_revision;
  return data->next_write_revision;
}

inline void RememberDescriptorTableLocked(DeviceData* data, uint64_t table_handle) {
  if (table_handle == 0u) return;
  ++data->next_table_sequence;
  if (data->next_table_sequence == 0u) ++data->next_table_sequence;
  const auto [table, inserted] = data->tracked_descriptor_tables.try_emplace(
      table_handle,
      data->next_table_sequence);
  if (inserted) {
    AddHandleToCountingFilter(data->tracked_table_filter, table_handle);
  } else {
    table->second = data->next_table_sequence;
  }
  data->recent_descriptor_tables.emplace_back(
      table_handle,
      data->next_table_sequence);
  while (data->recent_descriptor_tables.size()
         > DeviceData::MAX_RECENT_DESCRIPTOR_TABLES) {
    const auto [old_table, old_sequence] =
        data->recent_descriptor_tables.front();
    data->recent_descriptor_tables.pop_front();
    const auto current = data->tracked_descriptor_tables.find(old_table);
    if (current != data->tracked_descriptor_tables.end()
        && current->second == old_sequence) {
      RemoveHandleFromCountingFilter(data->tracked_table_filter, old_table);
      data->tracked_descriptor_tables.erase(current);
    }
  }
}

inline uint64_t StoreSparseDescriptorLocked(
    DeviceData* data,
    const DescriptorKey& key,
    SparseDescriptor descriptor) {
  descriptor.write_revision = NextWriteRevisionLocked(data);
  AddHandleToFilter(
      data->sparse_resource_filter,
      descriptor.resource.handle != 0u
          ? descriptor.resource.handle
          : descriptor.buffer.buffer.handle);
  data->sparse_descriptors.insert_or_assign(key, descriptor);
  if (descriptor.type == reshade::api::descriptor_type::constant_buffer) {
    data->recent_cbv_writes.emplace_back(key, descriptor.write_revision);
    while (data->recent_cbv_writes.size()
           > DeviceData::MAX_RECENT_CBV_WRITES) {
      const auto [old_key, old_revision] = data->recent_cbv_writes.front();
      data->recent_cbv_writes.pop_front();
      const auto old_descriptor = data->sparse_descriptors.find(old_key);
      if (old_descriptor != data->sparse_descriptors.end()
          && old_descriptor->second.type
                 == reshade::api::descriptor_type::constant_buffer
          && old_descriptor->second.write_revision == old_revision) {
        data->sparse_descriptors.erase(old_descriptor);
      }
    }
  } else if (
      descriptor.type == reshade::api::descriptor_type::shader_resource_view
      || descriptor.type
             == reshade::api::descriptor_type::sampler_with_resource_view) {
    data->recent_view_writes.emplace_back(key, descriptor.write_revision);
    while (data->recent_view_writes.size()
           > DeviceData::MAX_RECENT_VIEW_WRITES) {
      const auto [old_key, old_revision] = data->recent_view_writes.front();
      data->recent_view_writes.pop_front();
      const auto old_descriptor = data->sparse_descriptors.find(old_key);
      if (old_descriptor != data->sparse_descriptors.end()
          && old_descriptor->second.type
                 != reshade::api::descriptor_type::constant_buffer
          && old_descriptor->second.write_revision == old_revision) {
        data->sparse_descriptors.erase(old_descriptor);
      }
    }
  }
  return descriptor.write_revision;
}

inline uint64_t StoreSparseDescriptor(
    DeviceData* data,
    const DescriptorKey& key,
    SparseDescriptor descriptor,
    uint64_t table_handle = 0u) {
  if (data == nullptr || key.heap == 0u) return 0u;
  const std::unique_lock lock(data->mutex);
  RememberDescriptorTableLocked(data, table_handle);
  return StoreSparseDescriptorLocked(data, key, descriptor);
}

inline std::optional<SparseDescriptor> FindSparseDescriptor(
    const DeviceData* data,
    const DescriptorKey& key) {
  if (data == nullptr || key.heap == 0u) return std::nullopt;
  const std::shared_lock lock(data->mutex);
  const auto entry = data->sparse_descriptors.find(key);
  if (entry == data->sparse_descriptors.end()) return std::nullopt;
  return entry->second;
}

inline void CopySparseDescriptorRangeLocked(
    DeviceData* data,
    const DescriptorKey& source,
    const DescriptorKey& destination,
    uint32_t count) {
  if (count == 0u || source.heap == 0u || destination.heap == 0u) return;
  const uint64_t source_begin = source.index;
  const uint64_t source_end = source_begin + count;
  const uint64_t destination_begin = destination.index;
  std::vector<std::pair<uint32_t, SparseDescriptor>> source_snapshot;
  source_snapshot.reserve(std::min<size_t>(count, data->sparse_descriptors.size()));

  if (count <= data->sparse_descriptors.size()) {
    for (uint32_t offset = 0u; offset < count; ++offset) {
      const uint64_t index = source_begin + offset;
      if (index > std::numeric_limits<uint32_t>::max()) break;
      const auto descriptor = data->sparse_descriptors.find({.heap = source.heap,
                                                             .index = static_cast<uint32_t>(index)});
      if (descriptor != data->sparse_descriptors.end()) {
        source_snapshot.emplace_back(offset, descriptor->second);
      }
    }
  } else {
    for (const auto& [key, descriptor] : data->sparse_descriptors) {
      const uint64_t index = key.index;
      if (key.heap == source.heap
          && index >= source_begin
          && index < source_end) {
        source_snapshot.emplace_back(
            static_cast<uint32_t>(index - source_begin),
            descriptor);
      }
    }
  }

  if (count <= data->sparse_descriptors.size()) {
    for (uint32_t offset = 0u; offset < count; ++offset) {
      const uint64_t index = destination_begin + offset;
      if (index > std::numeric_limits<uint32_t>::max()) break;
      data->sparse_descriptors.erase({.heap = destination.heap,
                                      .index = static_cast<uint32_t>(index)});
    }
  } else {
    std::erase_if(data->sparse_descriptors, [&](const auto& entry) {
      return entry.first.heap == destination.heap
             && entry.first.index >= destination.index
             && static_cast<uint64_t>(entry.first.index) - destination.index
                    < count;
    });
  }
  for (auto& [offset, descriptor] : source_snapshot) {
    const uint64_t destination_index = destination_begin + offset;
    if (destination_index > std::numeric_limits<uint32_t>::max()) continue;
    StoreSparseDescriptorLocked(
        data,
        DescriptorKey{
            .heap = destination.heap,
            .index = static_cast<uint32_t>(destination_index)},
        descriptor);
  }
}

inline void CopySparseDescriptorRange(
    DeviceData* data,
    const DescriptorKey& source,
    const DescriptorKey& destination,
    uint32_t count) {
  if (data == nullptr) return;
  const std::unique_lock lock(data->mutex);
  CopySparseDescriptorRangeLocked(data, source, destination, count);
}

inline CommandListData* Get(reshade::api::command_list* cmd_list) {
  if (cmd_list == nullptr
      || cmd_list->get_device() == nullptr
      || cmd_list->get_device()->get_api()
             != reshade::api::device_api::d3d12) {
    return nullptr;
  }
  auto* data = cmd_list->get_private_data<CommandListData>();
  return data != nullptr ? data : cmd_list->create_private_data<CommandListData>();
}

inline bool GetDescriptorKey(
    reshade::api::device* device,
    reshade::api::descriptor_table table,
    uint32_t binding,
    uint32_t array_offset,
    DescriptorKey& key) {
  if (device == nullptr || table.handle == 0u) return false;
  reshade::api::descriptor_heap heap = {0u};
  uint32_t index = 0u;
  device->get_descriptor_heap_offset(
      table,
      binding,
      array_offset,
      &heap,
      &index);
  if (heap.handle == 0u) return false;
  key = {.heap = heap.handle, .index = index};
  return true;
}

inline bool IsCandidateLut(
    reshade::api::device* device,
    reshade::api::resource resource,
    reshade::api::resource_usage usage) {
  if (device == nullptr
      || resource.handle == 0u
      || !renodx::utils::bitwise::HasFlag(
          usage,
          reshade::api::resource_usage::shader_resource)) {
    return false;
  }
  const auto desc = device->get_resource_desc(resource);
  return desc.type == reshade::api::resource_type::texture_3d
         && desc.texture.width == LUT_SIZE
         && desc.texture.height == LUT_SIZE
         && desc.texture.depth_or_layers == LUT_SIZE
         && desc.texture.format == reshade::api::format::r8g8b8a8_unorm;
}

inline uint64_t GetGenerationLocked(
    const DeviceData* data,
    reshade::api::resource resource) {
  if (data == nullptr || resource.handle == 0u) return 0u;
  const auto it = data->resource_generations.find(resource.handle);
  return it == data->resource_generations.end() ? 0u : it->second;
}

inline uint64_t GetGeneration(
    const DeviceData* data,
    reshade::api::resource resource) {
  if (data == nullptr || resource.handle == 0u) return 0u;
  if (!HandleFilterMayContain(
          data->candidate_resource_filter,
          resource.handle)) {
    return 0u;
  }
  const std::shared_lock lock(data->candidate_mutex);
  return GetGenerationLocked(data, resource);
}

inline void MarkResourceWritten(reshade::api::device* device, reshade::api::resource resource) {
  if (device == nullptr || resource.handle == 0u) return;
  if (!tracker_enabled.load(std::memory_order_acquire)) return;
  profiler::ScopedTimer profiler_timer(profiler::SLOT_RESOURCE_COPIES);
  profiler::NoteRawHit(profiler::SLOT_RESOURCE_COPIES);
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr) return;
  if (!data->has_lut_candidates.load(std::memory_order_relaxed)) return;
  if (!HandleFilterMayContain(
          data->candidate_resource_filter,
          resource.handle)) {
    return;
  }
  EnsureCurrentEnableEpoch(data);
  const std::unique_lock lock(data->candidate_mutex);
  const auto it = data->resource_generations.find(resource.handle);
  if (it != data->resource_generations.end()) ++it->second;
}

inline bool ResolveRegister(
    reshade::api::pipeline_layout layout,
    uint32_t layout_param,
    const reshade::api::descriptor_table_update& update,
    uint32_t descriptor_index,
    RegisterSlot& slot) {
  bool resolved = false;
  renodx::utils::pipeline_layout::GetPipelineLayoutData(
      layout,
      [&](const renodx::utils::pipeline_layout::PipelineLayoutData* layout_data) {
        if (layout_param >= layout_data->params.size()) return;
        const auto& param = layout_data->params[layout_param];
        const uint64_t binding64 =
            static_cast<uint64_t>(update.binding) + descriptor_index;
        if (binding64 > std::numeric_limits<uint32_t>::max()) return;
        const uint32_t binding = static_cast<uint32_t>(binding64);
        if (param.type == reshade::api::pipeline_layout_param_type::push_descriptors) {
          slot = {
              param.push_descriptors.dx_register_index + binding,
              param.push_descriptors.dx_register_space};
          resolved = true;
          return;
        }
        if (layout_param >= layout_data->ranges.size()) return;
        for (const auto& range : layout_data->ranges[layout_param]) {
          const bool in_range = binding >= range.binding
                                && (range.count == UINT32_MAX
                                    || binding < range.binding + range.count);
          if (!in_range) continue;
          slot = {
              range.dx_register_index + (binding - range.binding),
              range.dx_register_space};
          resolved = true;
          return;
        }
      });
  return resolved;
}

inline void OnInitDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12
      || device->get_private_data<DeviceData>() != nullptr) {
    return;
  }
  auto* data = device->create_private_data<DeviceData>();
  if (data == nullptr) return;
  data->enable_epoch.store(
      tracker_enable_epoch.load(std::memory_order_acquire),
      std::memory_order_release);
  ThawMirror(data);
}

inline void OnDestroyDevice(reshade::api::device* device) {
  if (device == nullptr
      || device->get_api() != reshade::api::device_api::d3d12
      || device->get_private_data<DeviceData>() == nullptr) {
    return;
  }
  device->destroy_private_data<DeviceData>();
}

inline void OnInitCommandList(reshade::api::command_list* cmd_list) {
  if (cmd_list == nullptr
      || cmd_list->get_device() == nullptr
      || cmd_list->get_device()->get_api()
             != reshade::api::device_api::d3d12) {
    return;
  }
  if (cmd_list->get_private_data<CommandListData>() == nullptr) {
    if (auto* data = cmd_list->create_private_data<CommandListData>();
        data != nullptr) {
      data->device = cmd_list->get_device();
      data->device_data = GetTrackedDeviceData(data->device);
    }
  }
}

inline void OnDestroyCommandList(reshade::api::command_list* cmd_list) {
  if (cmd_list == nullptr
      || cmd_list->get_device() == nullptr
      || cmd_list->get_device()->get_api()
             != reshade::api::device_api::d3d12
      || cmd_list->get_private_data<CommandListData>() == nullptr) {
    return;
  }
  cmd_list->destroy_private_data<CommandListData>();
}

inline void OnResetCommandList(reshade::api::command_list* cmd_list) {
  auto* data = Get(cmd_list);
  if (data == nullptr) return;
  data->compute_t7 = {};
  data->compute_t8 = {};
  data->compute_b0 = {};
  data->vertex_b0 = {};
  data->state_sequence = 0u;
  data->vertex_b0_sequence = 0u;
  data->gui_vertex_pipeline = false;
  data->render_pass_depth = 0u;
  data->current_render_target = {0u};
  data->gui_render_target = {0u};
  data->gui_render_target_is_hdr = false;
  data->graphics_pipeline = {0u};
  data->compute_pipeline_stages = static_cast<reshade::api::pipeline_stage>(0u);
  data->compute_pipeline = {0u};
  data->target_compute_pipeline = false;
  data->compute_t7_overridden = false;
  data->compute_t7_override_key = {};
  data->compute_t7_override_write_revision = 0u;
  data->compute_layout = {0u};
  data->compute_tables.clear();
  data->graphics_layout = {0u};
  data->graphics_tables.clear();
  data->graphics_capture_epoch = 0u;
}

inline bool RegisterTargetPipelineState(
    DeviceData* data,
    reshade::api::pipeline pipeline) {
  if (data == nullptr || pipeline.handle == 0u) return false;
  const std::unique_lock lock(data->pipeline_mutex);
  AddHandleToFilter(data->target_pipeline_filter, pipeline.handle);
  ++data->target_pipelines[pipeline.handle];
  return true;
}

inline bool IsTargetPipelineState(
    const DeviceData* data,
    reshade::api::pipeline pipeline) {
  if (data == nullptr || pipeline.handle == 0u) return false;
  if (!HandleFilterMayContain(data->target_pipeline_filter, pipeline.handle)) {
    return false;
  }
  const std::shared_lock lock(data->pipeline_mutex);
  return data->target_pipelines.contains(pipeline.handle);
}

inline bool IsGuiPipelineState(
    const DeviceData* data,
    reshade::api::pipeline pipeline) {
  if (data == nullptr || pipeline.handle == 0u) return false;
  if (!HandleFilterMayContain(data->gui_pipeline_filter, pipeline.handle)) {
    return false;
  }
  const std::shared_lock lock(data->pipeline_mutex);
  return data->gui_pipelines.contains(pipeline.handle);
}

inline void DestroyPipelineState(
    DeviceData* data,
    reshade::api::pipeline pipeline) {
  if (data == nullptr || pipeline.handle == 0u) return;
  if (!HandleFilterMayContain(data->target_pipeline_filter, pipeline.handle)
      && !HandleFilterMayContain(data->gui_pipeline_filter, pipeline.handle)) {
    return;
  }
  const std::unique_lock lock(data->pipeline_mutex);
  const auto decrement = [&](auto& pipelines) {
    const auto entry = pipelines.find(pipeline.handle);
    if (entry == pipelines.end()) return;
    if (entry->second > 1u) {
      --entry->second;
    } else {
      pipelines.erase(entry);
    }
  };
  decrement(data->target_pipelines);
  decrement(data->gui_pipelines);
  uint64_t target_filter = 0u;
  for (const auto& [handle, references] : data->target_pipelines) {
    (void)references;
    target_filter |= MakeHandleFilterMask(handle);
  }
  uint64_t gui_filter = 0u;
  for (const auto& [handle, references] : data->gui_pipelines) {
    (void)references;
    gui_filter |= MakeHandleFilterMask(handle);
  }
  data->target_pipeline_filter.store(target_filter, std::memory_order_release);
  data->gui_pipeline_filter.store(gui_filter, std::memory_order_release);
}

inline bool RegisterTargetPipeline(
    reshade::api::device* device,
    reshade::api::pipeline pipeline) {
  return RegisterTargetPipelineState(GetTrackedDeviceData(device), pipeline);
}

inline bool RegisterGuiPipelineState(
    DeviceData* data,
    reshade::api::pipeline pipeline,
    uint32_t vertex_shader_hash) {
  if (data == nullptr
      || pipeline.handle == 0u
      || vertex_shader_hash != GUI_SHADER_HASH) {
    return false;
  }
  const std::unique_lock lock(data->pipeline_mutex);
  AddHandleToFilter(data->gui_pipeline_filter, pipeline.handle);
  ++data->gui_pipelines[pipeline.handle];
  return true;
}

inline void RegisterVertexPipeline(
    reshade::api::device* device,
    reshade::api::pipeline pipeline,
    uint32_t vertex_shader_hash) {
  static_cast<void>(RegisterGuiPipelineState(
      GetTrackedDeviceData(device),
      pipeline,
      vertex_shader_hash));
}

inline bool IsTargetLayoutState(
    const DeviceData* data,
    reshade::api::pipeline_layout layout) {
  if (data == nullptr || layout.handle == 0u) return false;
  if (!HandleFilterMayContain(data->target_layout_filter, layout.handle)) {
    return false;
  }
  const std::shared_lock lock(data->mutex);
  return data->target_layouts.contains(layout.handle);
}

inline void OnDestroyPipeline(
    reshade::api::device* device,
    reshade::api::pipeline pipeline) {
  DestroyPipelineState(GetTrackedDeviceData(device), pipeline);
}

inline void OnBindPipeline(
    reshade::api::command_list* cmd_list,
    reshade::api::pipeline_stage stages,
    reshade::api::pipeline pipeline) {
  if (!tracker_enabled.load(std::memory_order_acquire)) return;
  profiler::ScopedTimer profiler_timer(profiler::SLOT_BIND_PIPELINE);
  profiler::NoteRawHit(profiler::SLOT_BIND_PIPELINE);
  const bool compute_bind = renodx::utils::bitwise::HasFlag(
      stages,
      reshade::api::pipeline_stage::all_compute);
  const bool graphics_bind = renodx::utils::bitwise::HasFlag(
      stages,
      reshade::api::pipeline_stage::all_graphics);
  if (!compute_bind && !graphics_bind) return;
  auto* data = Get(cmd_list);
  if (data == nullptr) return;
  DeviceData* device_data = data->device_data;
  if (graphics_bind) {
    data->state_sequence = data->state_sequence + 1u;
    if (data->graphics_pipeline != pipeline) {
      data->graphics_pipeline = pipeline;
      data->gui_vertex_pipeline = IsGuiPipelineState(device_data, pipeline);
    }
    if (data->gui_vertex_pipeline
        && data->vertex_b0.valid
        && on_gui_binding != nullptr
        && data->state_sequence - data->vertex_b0_sequence <= 1u) {
      on_gui_binding(cmd_list);
    }
  }
  if (compute_bind) {
    data->compute_pipeline_stages = stages;
    data->compute_pipeline = pipeline;
    data->target_compute_pipeline = IsTargetPipelineState(device_data, pipeline);
  }
}

inline void OnBindDescriptorTables(
    reshade::api::command_list* cmd_list,
    reshade::api::shader_stage stages,
    reshade::api::pipeline_layout layout,
    uint32_t first,
    uint32_t count,
    const reshade::api::descriptor_table* tables) {
  if (!tracker_enabled.load(std::memory_order_acquire)) return;
  if (count != 0u && tables == nullptr) return;
  profiler::ScopedTimer profiler_timer(profiler::SLOT_BIND_DESCRIPTOR_TABLES);
  profiler::NoteRawHit(profiler::SLOT_BIND_DESCRIPTOR_TABLES);
  auto* data = Get(cmd_list);
  if (data == nullptr) return;
  const bool compute = renodx::utils::bitwise::HasFlag(
      stages,
      reshade::api::shader_stage::all_compute);
  const bool graphics = renodx::utils::bitwise::HasFlag(
      stages,
      reshade::api::shader_stage::all_graphics);
  const bool capture_graphics =
      graphics
      && capture_graphics_tables.load(std::memory_order_acquire);
  if (graphics && !capture_graphics) {
    data->graphics_layout = layout;
    if (!compute) return;
  }
  const uint64_t required_size = static_cast<uint64_t>(first) + count;
  if (required_size > std::numeric_limits<uint32_t>::max()) return;
  const auto update_tables = [&](
                                 reshade::api::pipeline_layout& tracked_layout,
                                 std::vector<reshade::api::descriptor_table>&
                                     tracked_tables) {
    if (tracked_layout != layout || count == 0u) tracked_tables.clear();
    tracked_layout = layout;
    if (layout.handle == 0u || count == 0u) return;
    if (tracked_tables.size() < required_size) {
      tracked_tables.resize(static_cast<size_t>(required_size));
    }
    for (uint32_t i = 0u; i < count; ++i) {
      tracked_tables[first + i] = tables[i];
    }
  };
  if (capture_graphics) {
    const uint64_t epoch =
        graphics_capture_epoch.load(std::memory_order_acquire);
    if (data->graphics_capture_epoch != epoch) {
      data->graphics_tables.clear();
      data->graphics_capture_epoch = epoch;
    }
    update_tables(data->graphics_layout, data->graphics_tables);
  }
  if (!compute) return;

  if (data->compute_layout != layout || count == 0u) {
    data->compute_tables.clear();
    data->compute_t7 = {};
    data->compute_t8 = {};
    data->compute_b0 = {};
  }
  update_tables(data->compute_layout, data->compute_tables);
  if (count == 0u
      || on_target_table_binding == nullptr
      || layout.handle == 0u) {
    return;
  }

  auto* device = data->device;
  auto* device_data = data->device_data;
  if (device_data == nullptr
      || !HandleFilterMayContain(
          device_data->target_layout_filter,
          layout.handle)) {
    return;
  }
  ResolvedLayoutRoute route = {};
  {
    const std::shared_lock lock(device_data->mutex);
    if (!device_data->target_layouts.contains(layout.handle)) return;
    const auto cached = device_data->routes.find(layout.handle);
    if (cached == device_data->routes.end()) return;
    route = cached->second;
  }
  const uint64_t end = static_cast<uint64_t>(first) + count;
  if (!route.t7.valid
      || route.t7.layout_param < first
      || route.t7.layout_param >= end) {
    return;
  }

  const bool previous_override = data->compute_t7_overridden;
  const DescriptorKey previous_override_key = data->compute_t7_override_key;
  const uint64_t previous_override_write_revision =
      data->compute_t7_override_write_revision;
  data->compute_t7_overridden = false;
  data->compute_t7_override_key = {};
  data->compute_t7_override_write_revision = 0u;
  const auto table = tables[route.t7.layout_param - first];
  DescriptorKey key = {};
  if (table.handle == 0u
      || !GetDescriptorKey(
          device,
          table,
          route.t7.binding,
          0u,
          key)) {
    return;
  }
  const auto descriptor = FindSparseDescriptor(device_data, key);
  if (!descriptor.has_value()
      || (descriptor->type
              != reshade::api::descriptor_type::shader_resource_view
          && descriptor->type
                 != reshade::api::descriptor_type::sampler_with_resource_view)
      || route.t7.type
             != reshade::api::descriptor_type::shader_resource_view
      || descriptor->write_revision == 0u) {
    return;
  }
  const int32_t override_result = on_target_table_binding(
      cmd_list,
      {key.heap},
      key.index,
      descriptor->resource,
      descriptor->view_desc);
  if (override_result <= 0) {
    if (override_result < 0
        && previous_override
        && previous_override_key == key
        && previous_override_write_revision == descriptor->write_revision) {
      data->compute_t7_overridden = true;
      data->compute_t7_override_key = previous_override_key;
      data->compute_t7_override_write_revision =
          previous_override_write_revision;
    }
    return;
  }
  data->compute_t7_overridden = true;
  data->compute_t7_override_key = key;
  data->compute_t7_override_write_revision = descriptor->write_revision;
}

inline void OnPushDescriptors(
    reshade::api::command_list* cmd_list,
    reshade::api::shader_stage stages,
    reshade::api::pipeline_layout layout,
    uint32_t layout_param,
    const reshade::api::descriptor_table_update& update) {
  if (!tracker_enabled.load(std::memory_order_acquire)) return;
  if (ignore_updates) return;
  if (update.count != 0u && update.descriptors == nullptr) return;
  profiler::ScopedTimer profiler_timer(profiler::SLOT_PUSH_DESCRIPTORS);
  profiler::NoteRawHit(profiler::SLOT_PUSH_DESCRIPTORS);
  const bool compute = renodx::utils::bitwise::HasFlag(
      stages,
      reshade::api::shader_stage::compute);
  const bool vertex = renodx::utils::bitwise::HasFlag(
      stages,
      reshade::api::shader_stage::vertex);
  const bool constant_buffer =
      update.type == reshade::api::descriptor_type::constant_buffer;
  const bool resource_view =
      update.type == reshade::api::descriptor_type::shader_resource_view
      || update.type == reshade::api::descriptor_type::sampler_with_resource_view;
  if ((!constant_buffer && !resource_view)
      || (constant_buffer && !compute && !vertex)
      || (resource_view && !compute)) {
    return;
  }
  auto* data = Get(cmd_list);
  if (data == nullptr) return;

  for (uint32_t i = 0u; i < update.count; ++i) {
    RegisterSlot slot = {};
    if (!ResolveRegister(layout, layout_param, update, i, slot)
        || slot.second != 0u) {
      continue;
    }
    if (constant_buffer && slot.first == 0u) {
      const auto range =
          static_cast<const reshade::api::buffer_range*>(update.descriptors)[i];
      const BufferBinding binding = {
          .valid = range.buffer.handle != 0u,
          .stages = stages,
          .layout = layout,
          .layout_param = layout_param,
          .binding = update.binding + i,
          .array_offset = update.array_offset,
          .range = range,
      };
      // The addon's inserted dispatch cannot safely replay D3D12 root
      // descriptors. Keep the vertex/UI path, but fail closed for compute.
      if (compute) data->compute_b0 = {};
      if (vertex) {
        data->vertex_b0_sequence = ++data->state_sequence;
        data->vertex_b0 = binding;
        if (data->gui_vertex_pipeline && on_gui_binding != nullptr) {
          on_gui_binding(cmd_list);
        }
      }
      continue;
    }
    if (!resource_view || (slot.first != 7u && slot.first != 8u)) continue;
    if (slot.first == 7u) {
      data->compute_t7 = {};
    } else {
      data->compute_t8 = {};
    }
  }
}

inline void OnInitResourceView(
    reshade::api::device* device,
    reshade::api::resource resource,
    reshade::api::resource_usage usage,
    const reshade::api::resource_view_desc& desc,
    reshade::api::resource_view view) {
  if (ignore_updates || view.handle == 0u) return;
  profiler::ScopedTimer profiler_timer(profiler::SLOT_INIT_RESOURCE_VIEW);
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr) return;
  const bool was_candidate = ContainsCandidateView(data, view.handle);
  if (!was_candidate) {
    if (!renodx::utils::bitwise::HasFlag(
            usage,
            reshade::api::resource_usage::shader_resource)) {
      return;
    }
    if (desc.type != reshade::api::resource_view_type::unknown
        && desc.type != reshade::api::resource_view_type::texture_3d) {
      return;
    }
    if (desc.format != reshade::api::format::unknown
        && desc.format != reshade::api::format::r8g8b8a8_unorm) {
      return;
    }
  }
  const bool is_candidate = IsCandidateLut(device, resource, usage);
  if (!was_candidate && !is_candidate) return;
  // D3D12 descriptor handles are reusable and have no reliable destroy-view
  // event. Retire a previous candidate meaning before reusing this handle.
  if (was_candidate) UntrackCandidateView(data, view.handle);
  if (!is_candidate) return;
  const uint64_t view_signature = MakeViewSignature(desc);
  TrackCandidateView(data, view, resource, view_signature, desc);

  DescriptorKey key = {};
  if (GetDescriptorKey(device, {view.handle}, 0u, 0u, key)) {
    StoreSparseDescriptor(
        data,
        key,
        {
            .type = reshade::api::descriptor_type::shader_resource_view,
            .view = view,
            .resource = resource,
            .view_signature = view_signature,
            .view_desc = desc,
        },
        view.handle);
  }
}

inline void OnDestroyResourceView(
    reshade::api::device* device,
    reshade::api::resource_view view) {
  if (ignore_updates) return;
  profiler::ScopedTimer profiler_timer(profiler::SLOT_DESTROY_RESOURCE_VIEW);
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr || view.handle == 0u) return;
  UntrackCandidateView(data, view.handle);
}

inline void RetireResource(
    DeviceData* data,
    reshade::api::resource resource) {
  if (data == nullptr || resource.handle == 0u) return;
  const bool candidate_may_match = HandleFilterMayContain(
      data->candidate_resource_filter,
      resource.handle);
  const bool sparse_may_match = HandleFilterMayContain(
      data->sparse_resource_filter,
      resource.handle);
  if (!candidate_may_match && !sparse_may_match) return;
  if (candidate_may_match) {
    const std::unique_lock lock(data->candidate_mutex);
    std::erase_if(data->candidate_views, [&](const auto& entry) {
      return entry.second.resource == resource;
    });
    data->resource_generations.erase(resource.handle);
    RebuildCandidateFiltersLocked(data);
    data->has_lut_candidates.store(
        !data->candidate_views.empty(),
        std::memory_order_relaxed);
  }
  if (!sparse_may_match) return;
  const std::unique_lock lock(data->mutex);
  std::erase_if(data->sparse_descriptors, [&](const auto& entry) {
    return entry.second.resource == resource
           || entry.second.buffer.buffer == resource;
  });
}

inline void OnDestroyResource(
    reshade::api::device* device,
    reshade::api::resource resource) {
  RetireResource(GetTrackedDeviceData(device), resource);
}

inline bool IsViewDescriptorType(reshade::api::descriptor_type type) {
  return type == reshade::api::descriptor_type::shader_resource_view
         || type
                == reshade::api::descriptor_type::sampler_with_resource_view;
}

inline bool IsTrackedDescriptorType(reshade::api::descriptor_type type) {
  return type == reshade::api::descriptor_type::constant_buffer
         || IsViewDescriptorType(type);
}

inline bool IsToneMapBufferRange(const reshade::api::buffer_range& range) {
  return range.buffer.handle != 0u
         && range.size == TONE_MAP_CBV_SIZE;
}

inline bool IsNativeStagingUpdate(
    const reshade::api::descriptor_table_update& update) {
  return update.binding == 0u
         && update.array_offset == 0u
         && update.count == 1u;
}

inline bool IsTargetBindingLocked(
    const std::unordered_set<uint32_t>& target_bindings,
    uint32_t first_binding,
    uint32_t descriptor_index) {
  if (target_bindings.empty()) return true;
  const uint64_t binding =
      static_cast<uint64_t>(first_binding) + descriptor_index;
  return binding <= std::numeric_limits<uint32_t>::max()
         && target_bindings.contains(static_cast<uint32_t>(binding));
}

inline bool TargetBindingFilterMayContain(
    uint64_t filter,
    uint32_t first_binding,
    uint32_t descriptor_index) {
  if (filter == 0u) return true;
  const uint64_t binding =
      static_cast<uint64_t>(first_binding) + descriptor_index;
  if (binding > std::numeric_limits<uint32_t>::max()) return false;
  const uint64_t mask = MakeBindingFilterMask(static_cast<uint32_t>(binding));
  return (filter & mask) == mask;
}

inline reshade::api::resource_view ExtractDescriptorView(
    const reshade::api::descriptor_table_update& update,
    uint32_t index) {
  if (update.type
      == reshade::api::descriptor_type::sampler_with_resource_view) {
    return static_cast<const reshade::api::sampler_with_resource_view*>(
               update.descriptors)[index]
        .view;
  }
  return static_cast<const reshade::api::resource_view*>(
      update.descriptors)[index];
}

inline bool RangeContainsKey(
    const DescriptorKey& first,
    uint32_t count,
    const DescriptorKey& key) {
  if (first.heap != key.heap || key.index < first.index) return false;
  return static_cast<uint64_t>(key.index) - first.index < count;
}

inline bool AnyPinnedKeyInRangeLocked(
    const DeviceData* data,
    const DescriptorKey& first,
    uint32_t count) {
  if (count <= data->pinned_keys.size()) {
    for (uint32_t offset = 0u; offset < count; ++offset) {
      const uint64_t index = static_cast<uint64_t>(first.index) + offset;
      if (index > std::numeric_limits<uint32_t>::max()) break;
      if (data->pinned_key_set.contains({.heap = first.heap,
                                         .index = static_cast<uint32_t>(index)})) {
        return true;
      }
    }
    return false;
  }
  return std::ranges::any_of(data->pinned_keys, [&](const DescriptorKey& key) {
    return RangeContainsKey(first, count, key);
  });
}

inline bool AnySparseKeyInRangeLocked(
    const DeviceData* data,
    const DescriptorKey& first,
    uint32_t count) {
  if (count <= data->sparse_descriptors.size()) {
    for (uint32_t offset = 0u; offset < count; ++offset) {
      const uint64_t index = static_cast<uint64_t>(first.index) + offset;
      if (index > std::numeric_limits<uint32_t>::max()) break;
      if (data->sparse_descriptors.contains({.heap = first.heap,
                                             .index = static_cast<uint32_t>(index)})) {
        return true;
      }
    }
    return false;
  }
  return std::ranges::any_of(
      data->sparse_descriptors,
      [&](const auto& pair) {
        return RangeContainsKey(first, count, pair.first);
      });
}

inline bool DescriptorUpdateNeedsKeyLookup(
    const DeviceData* data,
    const reshade::api::descriptor_table_update& update,
    bool* contains_relevant_descriptor = nullptr) {
  if (contains_relevant_descriptor != nullptr) {
    *contains_relevant_descriptor = false;
  }
  if (data == nullptr
      || !IsTrackedDescriptorType(update.type)
      || update.count == 0u
      || update.descriptors == nullptr) {
    return false;
  }

  const bool cbv =
      update.type == reshade::api::descriptor_type::constant_buffer;
  const bool native_staging = IsNativeStagingUpdate(update);
  bool relevant = false;
  const uint64_t target_binding_filter =
      (cbv ? data->target_cbv_binding_filter
           : data->target_view_binding_filter)
          .load(std::memory_order_acquire);
  if (cbv) {
    bool target_binding_covered = false;
    const auto* ranges = static_cast<const reshade::api::buffer_range*>(
        update.descriptors);
    for (uint32_t index = 0u; index < update.count; ++index) {
      if (!native_staging
          && !TargetBindingFilterMayContain(
              target_binding_filter,
              update.binding,
              index)) {
        continue;
      }
      target_binding_covered = true;
      if (IsToneMapBufferRange(ranges[index])) {
        relevant = true;
        break;
      }
    }
    if (!native_staging
        && target_binding_filter != 0u
        && !target_binding_covered) {
      return false;
    }
  }

  if (!cbv) {
    bool target_binding_covered = false;
    for (uint32_t index = 0u; index < update.count; ++index) {
      if (!native_staging
          && !TargetBindingFilterMayContain(
              target_binding_filter,
              update.binding,
              index)) {
        continue;
      }
      target_binding_covered = true;
      const auto view = ExtractDescriptorView(update, index);
      if (ContainsCandidateView(data, view.handle)) {
        relevant = true;
        break;
      }
    }
    if (!native_staging
        && target_binding_filter != 0u
        && !target_binding_covered) {
      return false;
    }
  }
  if (relevant) {
    if (contains_relevant_descriptor != nullptr) {
      *contains_relevant_descriptor = true;
    }
    return true;
  }

  const bool learning = data->mirror_learning.load(std::memory_order_relaxed);
  if (learning) {
    if (!CountingHandleFilterMayContain(
            data->tracked_table_filter,
            update.table.handle)) {
      return false;
    }
  } else if (!HandleFilterMayContain(
                 data->pinned_table_filter,
                 update.table.handle)) {
    return false;
  }
  const std::shared_lock lock(data->mutex);
  if (!learning) return data->pinned_tables.contains(update.table.handle);
  return data->tracked_descriptor_tables.contains(update.table.handle);
}

inline bool OnUpdateDescriptorTables(
    reshade::api::device* device,
    uint32_t count,
    const reshade::api::descriptor_table_update* updates) {
  if (ignore_updates || count == 0u || updates == nullptr) return false;
  if (!tracker_enabled.load(std::memory_order_acquire)) return false;
  profiler::NoteRawHit(profiler::SLOT_UPDATE_DESCRIPTOR_TABLES);
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr) return false;
  EnsureCurrentEnableEpoch(data);
  if (!data->has_lut_candidates.load(std::memory_order_relaxed)) return false;
  if (!BeginMirrorUpdateWindow(data)) return false;

  for (uint32_t i = 0u; i < count; ++i) {
    const auto& update = updates[i];
    bool relevant = false;
    if (!DescriptorUpdateNeedsKeyLookup(data, update, &relevant)) continue;

    const bool cbv =
        update.type == reshade::api::descriptor_type::constant_buffer;
    const bool native_staging = IsNativeStagingUpdate(update);
    const bool learning =
        data->mirror_learning.load(std::memory_order_relaxed);

    DescriptorKey first = {};
    if (!GetDescriptorKey(
            device,
            update.table,
            update.binding,
            update.array_offset,
            first)) {
      continue;
    }

    if (learning && !relevant) {
      const std::shared_lock lock(data->mutex);
      if (!AnySparseKeyInRangeLocked(data, first, update.count)) continue;
    } else if (!learning) {
      const std::shared_lock lock(data->mutex);
      if (!AnyPinnedKeyInRangeLocked(data, first, update.count)) continue;
    }

    const std::unique_lock lock(data->mutex);
    RememberDescriptorTableLocked(data, update.table.handle);
    const bool learning_now =
        data->mirror_learning.load(std::memory_order_relaxed);
    for (uint32_t k = 0u; k < update.count; ++k) {
      const uint64_t index = static_cast<uint64_t>(first.index) + k;
      if (index > std::numeric_limits<uint32_t>::max()) break;
      const DescriptorKey key = {
          .heap = first.heap,
          .index = static_cast<uint32_t>(index)};
      if (!learning_now && !data->pinned_key_set.contains(key)) continue;
      if (!native_staging
          && cbv
          && !IsTargetBindingLocked(
              data->target_cbv_bindings,
              update.binding,
              k)) {
        continue;
      }
      if (!native_staging
          && !cbv
          && !IsTargetBindingLocked(
              data->target_view_bindings,
              update.binding,
              k)) {
        continue;
      }

      data->sparse_descriptors.erase(key);
      if (cbv) {
        const auto range = static_cast<const reshade::api::buffer_range*>(
            update.descriptors)[k];
        if (IsToneMapBufferRange(range)) {
          StoreSparseDescriptorLocked(data, key, {
                                                     .type = update.type,
                                                     .buffer = range,
                                                 });
        }
        continue;
      }

      const auto view = ExtractDescriptorView(update, k);
      const auto candidate = FindCandidateView(data, view.handle);
      if (!candidate.has_value()) continue;
      StoreSparseDescriptorLocked(data, key, {
                                                 .type = update.type,
                                                 .view = view,
                                                 .resource = candidate->resource,
                                                 .view_signature = candidate->view_signature,
                                                 .view_desc = candidate->view_desc,
                                             });
    }
  }
  return false;
}

inline bool OnCopyDescriptorTables(
    reshade::api::device* device,
    uint32_t count,
    const reshade::api::descriptor_table_copy* copies) {
  if (ignore_updates || count == 0u || copies == nullptr) return false;
  if (!tracker_enabled.load(std::memory_order_acquire)) return false;
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr) return false;
  EnsureCurrentEnableEpoch(data);
  if (!data->has_lut_candidates.load(std::memory_order_relaxed)) return false;
  if (!BeginMirrorUpdateWindow(data)) return false;
  for (uint32_t i = 0u; i < count; ++i) {
    const auto& copy = copies[i];
    if (copy.count == 0u) continue;
    const bool learning =
        data->mirror_learning.load(std::memory_order_relaxed);
    if (learning) {
      if (!CountingHandleFilterMayContain(
              data->tracked_table_filter,
              copy.source_table.handle)
          && !CountingHandleFilterMayContain(
              data->tracked_table_filter,
              copy.dest_table.handle)) {
        continue;
      }
    } else if (
        !HandleFilterMayContain(
            data->pinned_table_filter,
            copy.source_table.handle)
        && !HandleFilterMayContain(
            data->pinned_table_filter,
            copy.dest_table.handle)) {
      continue;
    }
    {
      const std::shared_lock lock(data->mutex);
      if (data->sparse_descriptors.empty()) continue;
      if (learning
          && !data->tracked_descriptor_tables.contains(
              copy.source_table.handle)
          && !data->tracked_descriptor_tables.contains(
              copy.dest_table.handle)) {
        continue;
      }
      if (!learning
          && !data->pinned_tables.contains(copy.source_table.handle)
          && !data->pinned_tables.contains(copy.dest_table.handle)) {
        continue;
      }
    }

    DescriptorKey source = {};
    DescriptorKey destination = {};
    if (!GetDescriptorKey(
            device,
            copy.source_table,
            copy.source_binding,
            copy.source_array_offset,
            source)
        || !GetDescriptorKey(
            device,
            copy.dest_table,
            copy.dest_binding,
            copy.dest_array_offset,
            destination)) {
      continue;
    }

    bool relevant = false;
    {
      const std::shared_lock lock(data->mutex);
      if (learning) {
        relevant = AnySparseKeyInRangeLocked(data, source, copy.count)
                   || AnySparseKeyInRangeLocked(
                       data,
                       destination,
                       copy.count);
      } else {
        relevant = AnyPinnedKeyInRangeLocked(data, source, copy.count)
                   || AnyPinnedKeyInRangeLocked(
                       data,
                       destination,
                       copy.count);
      }
    }
    if (!relevant) continue;
    {
      const std::unique_lock lock(data->mutex);
      CopySparseDescriptorRangeLocked(
          data,
          source,
          destination,
          copy.count);
      RememberDescriptorTableLocked(data, copy.source_table.handle);
      RememberDescriptorTableLocked(data, copy.dest_table.handle);
    }
  }
  return false;
}

inline uint64_t HashRouteValue(uint64_t hash, uint64_t value) {
  return (hash ^ value) * 1099511628211ull;
}

inline ResolvedLayoutRoute BuildRoute(reshade::api::pipeline_layout layout) {
  ResolvedLayoutRoute route = {};
  renodx::utils::pipeline_layout::GetPipelineLayoutData(
      layout,
      [&](const renodx::utils::pipeline_layout::PipelineLayoutData* layout_data) {
        route.table_only = true;
        for (uint32_t param_index = 0u;
             param_index < layout_data->params.size();
             ++param_index) {
          const auto& param = layout_data->params[param_index];
          uint32_t range_count = 0u;
          const reshade::api::descriptor_range* ranges = nullptr;
          const bool descriptor_table =
              param.type
                  == reshade::api::pipeline_layout_param_type::descriptor_table
              || param.type
                     == reshade::api::pipeline_layout_param_type::descriptor_table_with_static_samplers;
          if (!descriptor_table) {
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
            if (compute_visible) route.table_only = false;
            continue;
          }
          if (param_index < layout_data->ranges.size()
              && !layout_data->ranges[param_index].empty()) {
            range_count = static_cast<uint32_t>(
                layout_data->ranges[param_index].size());
            ranges = layout_data->ranges[param_index].data();
          } else if (
              param.type
              == reshade::api::pipeline_layout_param_type::descriptor_table) {
            range_count = param.descriptor_table.count;
            ranges = param.descriptor_table.ranges;
          } else if (
              param.type
              == reshade::api::pipeline_layout_param_type::descriptor_table_with_static_samplers) {
            range_count = param.descriptor_table_with_static_samplers.count;
            ranges = param.descriptor_table_with_static_samplers.ranges;
          }
          if (range_count != 0u && ranges == nullptr) {
            route.table_only = false;
            continue;
          }

          for (uint32_t i = 0u; i < range_count; ++i) {
            const auto& range = ranges[i];
            route.signature = HashRouteValue(
                route.signature,
                (static_cast<uint64_t>(param_index) << 48u)
                    ^ (static_cast<uint64_t>(range.type) << 40u)
                    ^ (static_cast<uint64_t>(range.dx_register_space) << 32u)
                    ^ (static_cast<uint64_t>(range.dx_register_index) << 16u)
                    ^ range.binding);
            if (range.dx_register_space != 0u
                || !renodx::utils::bitwise::HasFlag(
                    range.visibility,
                    reshade::api::shader_stage::compute)) {
              continue;
            }
            const auto covers = [&](uint32_t shader_register) {
              if (shader_register < range.dx_register_index) return false;
              const uint32_t offset =
                  shader_register - range.dx_register_index;
              return range.count == UINT32_MAX || offset < range.count;
            };
            const auto make_slot = [&](uint32_t shader_register) {
              const uint64_t binding =
                  static_cast<uint64_t>(range.binding)
                  + shader_register
                  - range.dx_register_index;
              if (binding > std::numeric_limits<uint32_t>::max()) {
                return RouteSlot{};
              }
              return RouteSlot{
                  .valid = true,
                  .layout_param = param_index,
                  .binding = static_cast<uint32_t>(binding),
                  .type = range.type,
              };
            };
            if (IsViewDescriptorType(range.type)) {
              if (covers(7u)) route.t7 = make_slot(7u);
              if (covers(8u)) route.t8 = make_slot(8u);
            } else if (
                range.type == reshade::api::descriptor_type::constant_buffer
                && covers(0u)) {
              route.b0 = make_slot(0u);
            }
          }
        }
      });
  return route;
}

inline void RegisterTargetBindingsLocked(
    DeviceData* data,
    uint32_t t7_binding,
    uint32_t t8_binding,
    uint32_t b0_binding) {
  data->target_view_bindings.insert(t7_binding);
  data->target_view_bindings.insert(t8_binding);
  data->target_cbv_bindings.insert(b0_binding);
  data->target_view_binding_filter.fetch_or(
      MakeBindingFilterMask(t7_binding) | MakeBindingFilterMask(t8_binding),
      std::memory_order_release);
  data->target_cbv_binding_filter.fetch_or(
      MakeBindingFilterMask(b0_binding),
      std::memory_order_release);
  EnableBoundedRouteLearningLocked(data);
}

inline void RegisterTargetLayoutLocked(
    DeviceData* data,
    reshade::api::pipeline_layout layout) {
  AddHandleToFilter(data->target_layout_filter, layout.handle);
  data->target_layouts.insert(layout.handle);
}

inline void RegisterTargetBindingsState(
    DeviceData* data,
    uint32_t t7_binding,
    uint32_t t8_binding,
    uint32_t b0_binding) {
  if (data == nullptr) return;
  const std::unique_lock lock(data->mutex);
  RegisterTargetBindingsLocked(
      data,
      t7_binding,
      t8_binding,
      b0_binding);
}

inline void RegisterTargetBindings(
    reshade::api::device* device,
    uint32_t t7_binding,
    uint32_t t8_binding,
    uint32_t b0_binding) {
  RegisterTargetBindingsState(
      GetTrackedDeviceData(device),
      t7_binding,
      t8_binding,
      b0_binding);
}

inline bool RegisterTargetLayout(
    reshade::api::device* device,
    reshade::api::pipeline_layout layout) {
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr || layout.handle == 0u) return false;
  const ResolvedLayoutRoute route = BuildRoute(layout);
  const std::unique_lock lock(data->mutex);
  RegisterTargetLayoutLocked(data, layout);
  if (!route.table_only || !route.t7.valid || !route.b0.valid) return false;
  data->routes.insert_or_assign(layout.handle, route);
  RegisterTargetBindingsLocked(
      data,
      route.t7.binding,
      route.t8.valid ? route.t8.binding : route.t7.binding,
      route.b0.binding);
  return true;
}

template <typename ResolveDescriptorKey>
inline bool ResolveToneMapBindingSnapshot(
    DeviceData* device_data,
    CommandListData* command_data,
    const ResolvedLayoutRoute& route,
    ResolveDescriptorKey&& resolve_descriptor_key) {
  if (device_data == nullptr || command_data == nullptr) {
    if (command_data != nullptr) {
      command_data->compute_t7 = {};
      command_data->compute_t8 = {};
      command_data->compute_b0 = {};
    }
    return false;
  }

  struct SlotResolution {
    bool key_valid = false;
    DescriptorKey key = {};
    reshade::api::descriptor_table table = {0u};
  };
  const auto resolve_slot = [&](const RouteSlot& slot) -> SlotResolution {
    if (!route.table_only
        || !slot.valid
        || slot.layout_param >= command_data->compute_tables.size()) {
      return {};
    }
    const auto table = command_data->compute_tables[slot.layout_param];
    if (table.handle == 0u) return {};
    DescriptorKey key = {};
    if (!resolve_descriptor_key(table, slot.binding, 0u, key)) return {};
    return {.key_valid = true, .key = key, .table = table};
  };

  const SlotResolution t7_slot = resolve_slot(route.t7);
  const auto resolve_relative_to_t7 = [&](const RouteSlot& slot) {
    if (!t7_slot.key_valid
        || !slot.valid
        || slot.layout_param != route.t7.layout_param) {
      return resolve_slot(slot);
    }
    const int64_t index = static_cast<int64_t>(t7_slot.key.index)
                          + static_cast<int64_t>(slot.binding)
                          - static_cast<int64_t>(route.t7.binding);
    if (index < 0 || index > std::numeric_limits<uint32_t>::max()) {
      return SlotResolution{};
    }
    return SlotResolution{
        .key_valid = true,
        .key = {
            .heap = t7_slot.key.heap,
            .index = static_cast<uint32_t>(index)},
        .table = t7_slot.table,
    };
  };
  const SlotResolution t8_slot = resolve_relative_to_t7(route.t8);
  const SlotResolution b0_slot = resolve_relative_to_t7(route.b0);
  ViewBinding new_t7 = {};
  ViewBinding new_t8 = {};
  BufferBinding new_b0 = {};
  bool needs_pin = false;
  {
    const std::shared_lock lock(device_data->mutex);
    const auto resolve_view = [&](const RouteSlot& route_slot,
                                  const SlotResolution& slot,
                                  ViewBinding& binding) {
      if (!slot.key_valid) return;
      const auto entry = device_data->sparse_descriptors.find(slot.key);
      if (entry == device_data->sparse_descriptors.end()
          || !IsViewDescriptorType(entry->second.type)
          || entry->second.view.handle == 0u) {
        return;
      }
      binding = {
          .valid = true,
          .stages = reshade::api::shader_stage::all_compute,
          .layout = command_data->compute_layout,
          .layout_param = route_slot.layout_param,
          .binding = route_slot.binding,
          .type = entry->second.type,
          .view = entry->second.view,
          .resource = entry->second.resource,
          .view_signature = entry->second.view_signature,
          .view_desc = entry->second.view_desc,
          .generation = GetGeneration(
              device_data,
              entry->second.resource),
          .key = slot.key,
          .write_revision = entry->second.write_revision,
      };
    };
    resolve_view(route.t7, t7_slot, new_t7);
    resolve_view(route.t8, t8_slot, new_t8);
    if (b0_slot.key_valid) {
      const auto entry = device_data->sparse_descriptors.find(b0_slot.key);
      if (entry != device_data->sparse_descriptors.end()
          && entry->second.type
                 == reshade::api::descriptor_type::constant_buffer
          && entry->second.buffer.buffer.handle != 0u) {
        new_b0 = {
            .valid = true,
            .stages = reshade::api::shader_stage::all_compute,
            .layout = command_data->compute_layout,
            .layout_param = route.b0.layout_param,
            .binding = route.b0.binding,
            .range = entry->second.buffer,
            .key = b0_slot.key,
            .write_revision = entry->second.write_revision,
        };
      }
    }
    const auto is_unpinned = [&](const SlotResolution& slot) {
      return slot.key_valid
             && (!device_data->pinned_key_set.contains(slot.key)
                 || !device_data->pinned_tables.contains(slot.table.handle));
    };
    needs_pin =
        !device_data->pinned_saturated.load(std::memory_order_relaxed)
        && (is_unpinned(t7_slot)
            || is_unpinned(t8_slot)
            || is_unpinned(b0_slot));
  }
  // Publish a complete snapshot. Missing/rotated slots therefore clear stale
  // bindings instead of partially retaining the previous dispatch state.
  command_data->compute_t7 = new_t7;
  command_data->compute_t8 = new_t8;
  command_data->compute_b0 = new_b0;

  // Pin keys for slots the route covers but the mirror cannot serve yet.
  // Frozen-mode updates admit only pinned keys, so pinning an empty slot lets
  // the next game-side update populate it without a full mirror thaw. This
  // breaks the learn<->resolve deadlock when the game rotates descriptor
  // table instances with fresh heap offsets.
  if (needs_pin) {
    const std::unique_lock lock(device_data->mutex);
    if (t7_slot.key_valid) {
      PinKeyLocked(device_data, t7_slot.key, t7_slot.table.handle);
    }
    if (t8_slot.key_valid) {
      PinKeyLocked(device_data, t8_slot.key, t8_slot.table.handle);
    }
    if (b0_slot.key_valid) {
      PinKeyLocked(device_data, b0_slot.key, b0_slot.table.handle);
    }
  }
  const bool resolved = route.table_only && new_t7.valid && new_b0.valid;
  if (resolved) {
    if (device_data->consecutive_resolve_failures.load(
            std::memory_order_relaxed)
        != 0u) {
      device_data->consecutive_resolve_failures.store(
          0u,
          std::memory_order_relaxed);
    }
    if (device_data->mirror_learning.load(std::memory_order_relaxed)) {
      uint32_t successes =
          device_data->resolve_successes.load(std::memory_order_relaxed);
      if (successes < 64u) {
        successes = device_data->resolve_successes.fetch_add(
                        1u,
                        std::memory_order_relaxed)
                    + 1u;
      }
      const uint64_t thaw_tick =
          device_data->last_thaw_tick.load(std::memory_order_relaxed);
      const uint64_t now = CurrentTickMilliseconds();
      if (successes >= 64u
          && thaw_tick != 0u
          && now >= thaw_tick
          && now - thaw_tick > 5000ull) {
        FreezeMirror(device_data);
      }
    }
  } else {
    device_data->resolve_successes.store(0u, std::memory_order_relaxed);
    // Transient resolve gaps (menu states, streaming) must not flip the mirror
    // back into full-learning mode; require repeated failures first.
    uint32_t failures = device_data->consecutive_resolve_failures.load(
        std::memory_order_relaxed);
    bool should_thaw = false;
    if (failures < 4u) {
      failures = device_data->consecutive_resolve_failures.fetch_add(
                     1u,
                     std::memory_order_relaxed)
                 + 1u;
      should_thaw = failures == 4u;
    }
    if (should_thaw) ThawMirror(device_data);
  }
  return resolved;
}

inline bool ResolveToneMapBindings(
    reshade::api::command_list* cmd_list,
    CommandListData* command_data,
    ResolvedLayoutRoute* route_out = nullptr) {
  profiler::ScopedTimer profiler_timer(profiler::SLOT_RESOLVE_BINDINGS);
  if (cmd_list == nullptr
      || command_data == nullptr
      || command_data->compute_layout.handle == 0u) {
    if (command_data != nullptr) {
      command_data->compute_t7 = {};
      command_data->compute_t8 = {};
      command_data->compute_b0 = {};
    }
    return false;
  }
  auto* device = command_data->device;
  auto* device_data = command_data->device_data;
  if (device_data == nullptr) {
    command_data->compute_t7 = {};
    command_data->compute_t8 = {};
    command_data->compute_b0 = {};
    return false;
  }
  EnsureCurrentEnableEpoch(device_data);

  ResolvedLayoutRoute route = {};
  bool route_cached = false;
  {
    const std::shared_lock lock(device_data->mutex);
    const auto cached = device_data->routes.find(
        command_data->compute_layout.handle);
    if (cached != device_data->routes.end()) {
      route = cached->second;
      route_cached = true;
    }
  }
  if (!route_cached) {
    route = BuildRoute(command_data->compute_layout);
    const std::unique_lock lock(device_data->mutex);
    RegisterTargetLayoutLocked(device_data, command_data->compute_layout);
    device_data->routes.insert_or_assign(
        command_data->compute_layout.handle,
        route);
    if (route.table_only && route.t7.valid && route.b0.valid) {
      RegisterTargetBindingsLocked(
          device_data,
          route.t7.binding,
          route.t8.valid ? route.t8.binding : route.t7.binding,
          route.b0.binding);
    }
  }
  if (route_out != nullptr) *route_out = route;
  return ResolveToneMapBindingSnapshot(
      device_data,
      command_data,
      route,
      [&](reshade::api::descriptor_table table,
          uint32_t binding,
          uint32_t array_offset,
          DescriptorKey& key) {
        return GetDescriptorKey(
            device,
            table,
            binding,
            array_offset,
            key);
      });
}

inline void NotifyStaleMirror(reshade::api::device* device) {
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr) return;
  data->resolve_successes.store(0u, std::memory_order_relaxed);
  data->consecutive_resolve_failures.store(0u, std::memory_order_relaxed);
  ThawMirror(data);
}

inline void OnDestroyPipelineLayout(
    reshade::api::device* device,
    reshade::api::pipeline_layout layout) {
  profiler::ScopedTimer profiler_timer(profiler::SLOT_DESTROY_PIPELINE_LAYOUT);
  auto* data = GetTrackedDeviceData(device);
  if (data == nullptr || layout.handle == 0u) return;
  if (!HandleFilterMayContain(data->target_layout_filter, layout.handle)) {
    return;
  }
  const std::unique_lock lock(data->mutex);
  if (!data->target_layouts.contains(layout.handle)) return;
  data->routes.erase(layout.handle);
  data->target_layouts.erase(layout.handle);
  uint64_t layout_filter = 0u;
  for (const uint64_t handle : data->target_layouts) {
    layout_filter |= MakeHandleFilterMask(handle);
  }
  data->target_layout_filter.store(layout_filter, std::memory_order_release);
}

inline bool OnUpdateTextureRegion(
    reshade::api::device* device,
    const reshade::api::subresource_data&,
    reshade::api::resource dest,
    uint32_t,
    const reshade::api::subresource_box*) {
  MarkResourceWritten(device, dest);
  return false;
}

inline bool OnCopyResource(
    reshade::api::command_list* cmd_list,
    reshade::api::resource,
    reshade::api::resource dest) {
  if (cmd_list != nullptr) MarkResourceWritten(cmd_list->get_device(), dest);
  return false;
}

inline bool OnCopyBufferToTexture(
    reshade::api::command_list* cmd_list,
    reshade::api::resource,
    uint64_t,
    uint32_t,
    uint32_t,
    reshade::api::resource dest,
    uint32_t,
    const reshade::api::subresource_box*) {
  if (cmd_list != nullptr) MarkResourceWritten(cmd_list->get_device(), dest);
  return false;
}

inline bool OnCopyTextureRegion(
    reshade::api::command_list* cmd_list,
    reshade::api::resource,
    uint32_t,
    const reshade::api::subresource_box*,
    reshade::api::resource dest,
    uint32_t,
    const reshade::api::subresource_box*,
    reshade::api::filter_mode) {
  if (cmd_list != nullptr) MarkResourceWritten(cmd_list->get_device(), dest);
  return false;
}

}  // namespace tlou::descriptor_tracker
