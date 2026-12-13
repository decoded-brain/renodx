#include <array>
#include <atomic>
#include <barrier>
#include <cstdint>
#include <iostream>
#include <optional>
#include <thread>
#include <vector>

#include "src/games/thelastofuspart1/descriptor_tracker.hpp"
#include "src/games/thelastofuspart1/runtime_state.hpp"

namespace tracker = tlou::descriptor_tracker;
namespace runtime_state = tlou::runtime_state;

namespace {

bool TestCandidateViewConcurrency() {
  tracker::DeviceData data = {};
  constexpr reshade::api::resource_view view = {0x700u};
  constexpr reshade::api::resource resource = {0x701u};
  constexpr uint32_t iterations = 100000u;
  constexpr uint32_t reader_count = 3u;

  tracker::TrackCandidateView(&data, view, resource);
  const std::array views = {view};
  const reshade::api::descriptor_table_update update = {
      .table = {0x702u},
      .binding = 0u,
      .array_offset = 0u,
      .count = static_cast<uint32_t>(views.size()),
      .type = reshade::api::descriptor_type::shader_resource_view,
      .descriptors = views.data(),
  };
  bool relevant = false;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(&data, update, &relevant)
      || !relevant) {
    std::cerr << "candidate descriptor was rejected by the production prescan\n";
    return false;
  }
  std::barrier start(reader_count + 1u);
  std::atomic_uint64_t reads = 0u;
  std::vector<std::thread> readers;
  readers.reserve(reader_count);
  for (uint32_t index = 0u; index < reader_count; ++index) {
    readers.emplace_back([&] {
      start.arrive_and_wait();
      for (uint32_t iteration = 0u; iteration < iterations; ++iteration) {
        static_cast<void>(tracker::ContainsCandidateView(&data, view.handle));
        static_cast<void>(
            tracker::DescriptorUpdateNeedsKeyLookup(&data, update));
        reads.fetch_add(1u, std::memory_order_relaxed);
      }
    });
  }

  start.arrive_and_wait();
  for (uint32_t iteration = 0u; iteration < iterations; ++iteration) {
    tracker::UntrackCandidateView(&data, view.handle);
    tracker::TrackCandidateView(&data, view, resource);
  }
  for (auto& reader : readers) reader.join();

  if (reads.load(std::memory_order_relaxed) != iterations * reader_count) {
    std::cerr << "candidate reader loop did not complete\n";
    return false;
  }
  if (!tracker::ContainsCandidateView(&data, view.handle)) {
    std::cerr << "candidate view was lost after the concurrent cycle\n";
    return false;
  }
  tracker::UntrackCandidateView(&data, view.handle);
  if (tracker::ContainsCandidateView(&data, view.handle)) {
    std::cerr << "candidate view remained after removal\n";
    return false;
  }

  tracker::DeviceData view_data = {};
  for (uint32_t index = 0u;
       index < tracker::DeviceData::MAX_RECENT_VIEW_WRITES + 8u;
       ++index) {
    tracker::StoreSparseDescriptor(
        &view_data,
        {.heap = 0xD70u, .index = index},
        {
            .type = reshade::api::descriptor_type::shader_resource_view,
            .view = {0xD80u + index},
            .resource = {0xD90u},
        });
  }
  if (view_data.recent_view_writes.size()
          != tracker::DeviceData::MAX_RECENT_VIEW_WRITES
      || tracker::FindSparseDescriptor(
             &view_data,
             {.heap = 0xD70u, .index = 0u})
             .has_value()
      || !tracker::FindSparseDescriptor(
              &view_data,
              {.heap = 0xD70u,
               .index = tracker::DeviceData::MAX_RECENT_VIEW_WRITES + 7u})
              .has_value()) {
    std::cerr << "bounded view journal retained stale transient slots\n";
    return false;
  }

  tracker::DeviceData table_data = {};
  constexpr uint64_t stable_source_table = 0xDA0u;
  {
    const std::unique_lock lock(table_data.mutex);
    tracker::RememberDescriptorTableLocked(
        &table_data,
        stable_source_table);
    for (uint32_t index = 0u;
         index < tracker::DeviceData::MAX_RECENT_DESCRIPTOR_TABLES;
         ++index) {
      tracker::RememberDescriptorTableLocked(
          &table_data,
          stable_source_table);
      tracker::RememberDescriptorTableLocked(
          &table_data,
          0xDB0u + index);
    }
  }
  if (!table_data.tracked_descriptor_tables.contains(stable_source_table)
      || table_data.recent_descriptor_tables.size()
             != tracker::DeviceData::MAX_RECENT_DESCRIPTOR_TABLES
      || !table_data.tracked_descriptor_tables.contains(
          0xDB0u + tracker::DeviceData::MAX_RECENT_DESCRIPTOR_TABLES - 1u)
      || !tracker::CountingHandleFilterMayContain(
          table_data.tracked_table_filter,
          stable_source_table)
      || !tracker::CountingHandleFilterMayContain(
          table_data.tracked_table_filter,
          0xDB0u + tracker::DeviceData::MAX_RECENT_DESCRIPTOR_TABLES - 1u)) {
    std::cerr << "stable staging table was evicted by rotating destinations\n";
    return false;
  }
  return true;
}

bool TestDeviceDataObjectIsolation() {
  tracker::DeviceData first = {};
  tracker::DeviceData second = {};
  constexpr reshade::api::resource_view view = {0x800u};
  constexpr reshade::api::resource resource = {0x801u};

  tracker::TrackCandidateView(&first, view, resource);
  if (!tracker::ContainsCandidateView(&first, view.handle)
      || tracker::ContainsCandidateView(&second, view.handle)) {
    std::cerr << "candidate state leaked between devices\n";
    return false;
  }
  tracker::UntrackCandidateView(&first, view.handle);
  return true;
}

bool TestCandidateResourceLifetime() {
  tracker::DeviceData data = {};
  constexpr reshade::api::resource resource = {0xB00u};
  constexpr reshade::api::resource_view first_view = {0xB01u};
  constexpr reshade::api::resource_view second_view = {0xB02u};
  constexpr tracker::DescriptorKey key = {.heap = 3u, .index = 7u};

  tracker::TrackCandidateView(&data, first_view, resource);
  tracker::TrackCandidateView(&data, second_view, resource);
  if (!tracker::HandleFilterMayContain(
          data.candidate_view_filter,
          first_view.handle)
      || !tracker::HandleFilterMayContain(
          data.candidate_resource_filter,
          resource.handle)) {
    std::cerr << "candidate fast filter lost a tracked handle\n";
    return false;
  }
  tracker::StoreSparseDescriptor(&data, key, {
                                                 .type = reshade::api::descriptor_type::shader_resource_view,
                                                 .view = first_view,
                                                 .resource = resource,
                                             });

  tracker::UntrackCandidateView(&data, first_view.handle);
  if (tracker::ContainsCandidateView(&data, first_view.handle)
      || !tracker::ContainsCandidateView(&data, second_view.handle)
      || tracker::FindSparseDescriptor(&data, key).has_value()
      || tracker::GetGeneration(&data, resource) == 0u
      || !data.has_lut_candidates.load(std::memory_order_relaxed)) {
    std::cerr << "removing one view corrupted a shared candidate resource\n";
    return false;
  }

  tracker::UntrackCandidateView(&data, second_view.handle);
  if (tracker::GetGeneration(&data, resource) != 0u
      || data.has_lut_candidates.load(std::memory_order_relaxed)
      || data.candidate_view_filter.load(std::memory_order_relaxed) != 0u
      || data.candidate_resource_filter.load(std::memory_order_relaxed) != 0u) {
    std::cerr << "last candidate view did not retire its resource state\n";
    return false;
  }

  constexpr reshade::api::resource retired_resource = {0xC00u};
  constexpr reshade::api::resource_view retired_view = {0xC01u};
  constexpr tracker::DescriptorKey retired_srv = {.heap = 4u, .index = 1u};
  constexpr tracker::DescriptorKey retired_cbv = {.heap = 4u, .index = 2u};
  tracker::TrackCandidateView(&data, retired_view, retired_resource);
  tracker::StoreSparseDescriptor(&data, retired_srv, {
                                                         .type = reshade::api::descriptor_type::shader_resource_view,
                                                         .view = retired_view,
                                                         .resource = retired_resource,
                                                     });
  tracker::StoreSparseDescriptor(&data, retired_cbv, {
                                                         .type = reshade::api::descriptor_type::constant_buffer,
                                                         .buffer = {
                                                             .buffer = retired_resource,
                                                             .offset = 0u,
                                                             .size = 1024u,
                                                         },
                                                     });
  tracker::RetireResource(&data, retired_resource);
  if (tracker::ContainsCandidateView(&data, retired_view.handle)
      || tracker::FindSparseDescriptor(&data, retired_srv).has_value()
      || tracker::FindSparseDescriptor(&data, retired_cbv).has_value()
      || tracker::GetGeneration(&data, retired_resource) != 0u) {
    std::cerr << "resource retirement left stale SRV or CBV state\n";
    return false;
  }
  return true;
}

bool TestDescriptorRevisionsAndCopies() {
  tracker::DeviceData data = {};
  constexpr tracker::DescriptorKey first = {.heap = 1u, .index = 10u};
  constexpr tracker::DescriptorKey second = {.heap = 1u, .index = 11u};
  constexpr tracker::DescriptorKey third = {.heap = 1u, .index = 12u};
  constexpr tracker::SparseDescriptor first_descriptor = {
      .type = reshade::api::descriptor_type::shader_resource_view,
      .view = {0x900u},
      .resource = {0x901u},
  };
  constexpr tracker::SparseDescriptor second_descriptor = {
      .type = reshade::api::descriptor_type::constant_buffer,
      .buffer = {.buffer = {0xA00u}, .offset = 64u, .size = 1024u},
  };

  const uint64_t first_revision =
      tracker::StoreSparseDescriptor(&data, first, first_descriptor);
  const uint64_t repeated_revision =
      tracker::StoreSparseDescriptor(&data, first, first_descriptor);
  const uint64_t second_revision =
      tracker::StoreSparseDescriptor(&data, second, second_descriptor);
  if (first_revision == 0u
      || repeated_revision <= first_revision
      || second_revision <= repeated_revision) {
    std::cerr << "descriptor write revisions are not monotonic\n";
    return false;
  }

  tracker::CopySparseDescriptorRange(&data, first, first, 2u);
  const auto self_first = tracker::FindSparseDescriptor(&data, first);
  const auto self_second = tracker::FindSparseDescriptor(&data, second);
  if (!self_first.has_value()
      || !self_second.has_value()
      || self_first->view.handle != first_descriptor.view.handle
      || self_second->buffer.buffer.handle
             != second_descriptor.buffer.buffer.handle
      || self_first->write_revision <= repeated_revision
      || self_second->write_revision <= second_revision) {
    std::cerr << "self-copy lost descriptors or failed to revise them\n";
    return false;
  }

  tracker::CopySparseDescriptorRange(&data, first, second, 2u);
  const auto overlap_second = tracker::FindSparseDescriptor(&data, second);
  const auto overlap_third = tracker::FindSparseDescriptor(&data, third);
  if (!overlap_second.has_value()
      || !overlap_third.has_value()
      || overlap_second->view.handle != first_descriptor.view.handle
      || overlap_third->buffer.buffer.handle
             != second_descriptor.buffer.buffer.handle) {
    std::cerr << "overlapping copy did not use a source snapshot\n";
    return false;
  }

  constexpr tracker::DescriptorKey missing = {.heap = 2u, .index = 100u};
  tracker::CopySparseDescriptorRange(&data, missing, second, 2u);
  if (tracker::FindSparseDescriptor(&data, second).has_value()
      || tracker::FindSparseDescriptor(&data, third).has_value()) {
    std::cerr << "copy from untracked descriptors did not invalidate destinations\n";
    return false;
  }
  return true;
}

bool TestFrozenRangeFastPaths() {
  tracker::DeviceData data = {};
  data.last_thaw_tick.store(0u, std::memory_order_relaxed);
  tracker::ThawMirror(&data);
  if (data.last_thaw_tick.load(std::memory_order_relaxed) == 0u) {
    std::cerr << "mirror thaw did not record a timestamp\n";
    return false;
  }
  constexpr tracker::DescriptorKey low = {.heap = 0x30u, .index = 10u};
  constexpr tracker::DescriptorKey middle = {.heap = 0x30u, .index = 100u};
  constexpr tracker::DescriptorKey high = {
      .heap = 0x30u,
      .index = UINT32_MAX};
  for (const auto key : {low, middle, high}) {
    tracker::StoreSparseDescriptor(&data, key, {
                                                   .type = reshade::api::descriptor_type::constant_buffer,
                                                   .buffer = {
                                                       .buffer = {0x31u},
                                                       .offset = 0u,
                                                       .size = 1024u,
                                                   },
                                               });
    const std::unique_lock lock(data.mutex);
    tracker::PinKeyLocked(&data, key, 0xBEEFu);
  }
  data.mirror_learning.store(false, std::memory_order_relaxed);

  const reshade::api::resource_view unrelated_view = {0x32u};
  const reshade::api::descriptor_table_update frozen_update = {
      .table = {0xBEEFu},
      .binding = 0u,
      .array_offset = 0u,
      .count = 1u,
      .type = reshade::api::descriptor_type::shader_resource_view,
      .descriptors = &unrelated_view,
  };
  bool relevant = true;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(
          &data,
          frozen_update,
          &relevant)
      || relevant) {
    std::cerr << "frozen pinned table did not reach its exact range gate\n";
    return false;
  }

  const std::shared_lock lock(data.mutex);
  const auto sparse = [&](tracker::DescriptorKey first, uint32_t count) {
    return tracker::AnySparseKeyInRangeLocked(&data, first, count);
  };
  const auto pinned = [&](tracker::DescriptorKey first, uint32_t count) {
    return tracker::AnyPinnedKeyInRangeLocked(&data, first, count);
  };
  const auto valid_boundaries = [&](const auto& lookup) {
    return lookup(low, 1u)
           && !lookup({.heap = low.heap, .index = low.index + 1u}, 1u)
           && !lookup({.heap = 0x40u, .index = low.index}, 1u)
           && lookup({.heap = high.heap, .index = UINT32_MAX - 1u}, 2u)
           && lookup({.heap = low.heap, .index = 0u}, 101u)
           && !lookup({.heap = low.heap, .index = 101u}, 100u)
           && !lookup({.heap = 0x40u, .index = 0u}, UINT32_MAX);
  };
  if (!valid_boundaries(sparse) || !valid_boundaries(pinned)) {
    std::cerr << "pinned/sparse range lookup boundary was incorrect\n";
    return false;
  }
  data.pinned_saturated.store(true, std::memory_order_relaxed);
  data.mirror_learning.store(true, std::memory_order_relaxed);
  tracker::FreezeMirror(&data);
  if (data.mirror_learning.load(std::memory_order_relaxed)
      || data.next_mirror_audit_tick.load(std::memory_order_relaxed) == 0u) {
    std::cerr << "saturated mirror did not enter audited steady state\n";
    return false;
  }
  return true;
}

bool TestDescriptorTypeGate() {
  struct Expectation {
    reshade::api::descriptor_type type;
    bool tracked;
    bool view;
  };
  constexpr std::array expectations = {
      Expectation{reshade::api::descriptor_type::sampler, false, false},
      Expectation{
          reshade::api::descriptor_type::sampler_with_resource_view,
          true,
          true},
      Expectation{
          reshade::api::descriptor_type::shader_resource_view,
          true,
          true},
      Expectation{
          reshade::api::descriptor_type::unordered_access_view,
          false,
          false},
      Expectation{
          reshade::api::descriptor_type::buffer_shader_resource_view,
          false,
          false},
      Expectation{
          reshade::api::descriptor_type::buffer_unordered_access_view,
          false,
          false},
      Expectation{
          reshade::api::descriptor_type::constant_buffer,
          true,
          false},
      Expectation{
          reshade::api::descriptor_type::shader_storage_buffer,
          false,
          false},
      Expectation{
          reshade::api::descriptor_type::acceleration_structure,
          false,
          false},
  };

  tracker::DeviceData data = {};
  const uint8_t invalid_descriptor_storage = 0u;
  for (const auto& expectation : expectations) {
    if (tracker::IsTrackedDescriptorType(expectation.type)
            != expectation.tracked
        || tracker::IsViewDescriptorType(expectation.type)
               != expectation.view) {
      std::cerr << "descriptor type gate accepted the wrong ABI\n";
      return false;
    }
    if (!expectation.tracked) {
      const reshade::api::descriptor_table_update update = {
          .table = {0xD00u},
          .binding = 0u,
          .array_offset = 0u,
          .count = 1u,
          .type = expectation.type,
          .descriptors = &invalid_descriptor_storage,
      };
      if (tracker::DescriptorUpdateNeedsKeyLookup(&data, update)) {
        std::cerr << "unsupported descriptor reached the typed prescan\n";
        return false;
      }
    }
  }
  const reshade::api::buffer_range tone_map_range = {
      .buffer = {0xD01u},
      .offset = 0u,
      .size = tracker::TONE_MAP_CBV_SIZE,
  };
  const reshade::api::descriptor_table_update cbv_update = {
      .table = {0xD00u},
      .binding = 0u,
      .array_offset = 0u,
      .count = 1u,
      .type = reshade::api::descriptor_type::constant_buffer,
      .descriptors = &tone_map_range,
  };
  bool relevant = false;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(&data, cbv_update, &relevant)
      || !relevant) {
    std::cerr << "tone-map CBV was rejected by the production prescan\n";
    return false;
  }
  return true;
}

bool TestTargetBindingFilterAndBoundedCbvHistory() {
  tracker::DeviceData data = {};
  reshade::api::resource_view_desc first_view_desc = {
      reshade::api::resource_view_type::texture_3d,
      reshade::api::format::r8g8b8a8_unorm,
      0u,
      1u,
      0u,
      1u};
  auto second_view_desc = first_view_desc;
  if (tracker::MakeViewSignature(first_view_desc)
      != tracker::MakeViewSignature(second_view_desc)) {
    std::cerr << "equivalent LUT views produced different semantic signatures\n";
    return false;
  }
  second_view_desc.texture.first_level = 1u;
  if (tracker::MakeViewSignature(first_view_desc)
      == tracker::MakeViewSignature(second_view_desc)) {
    std::cerr << "different LUT views produced the same semantic signature\n";
    return false;
  }
  tracker::RegisterTargetBindingsState(&data, 8u, 9u, 12u);
  if (!data.target_cbv_bindings.contains(12u)
      || !data.target_view_bindings.contains(8u)
      || !data.target_view_bindings.contains(9u)
      || !data.pinned_saturated.load(std::memory_order_relaxed)
      || !data.mirror_learning.load(std::memory_order_relaxed)) {
    std::cerr << "target bindings were not published before bounded learning\n";
    return false;
  }
  const reshade::api::buffer_range range = {
      .buffer = {0xD20u},
      .offset = 0u,
      .size = 1024u,
  };
  const reshade::api::descriptor_table_update staging_cbv = {
      .table = {0xD21u},
      .binding = 0u,
      .array_offset = 0u,
      .count = 1u,
      .type = reshade::api::descriptor_type::constant_buffer,
      .descriptors = &range,
  };
  bool relevant = false;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(&data, staging_cbv, &relevant)
      || !relevant) {
    std::cerr << "native staging CBV was rejected before descriptor copy\n";
    return false;
  }
  for (const uint64_t invalid_size : {
           832ull,
           1280ull,
           UINT64_MAX}) {
    auto invalid_range = range;
    invalid_range.size = invalid_size;
    auto invalid_update = staging_cbv;
    invalid_update.descriptors = &invalid_range;
    relevant = true;
    if (tracker::DescriptorUpdateNeedsKeyLookup(
            &data,
            invalid_update,
            &relevant)
        || relevant) {
      std::cerr << "non-1024 staging CBV passed the exact-size gate\n";
      return false;
    }
  }
  auto unrelated_cbv = staging_cbv;
  unrelated_cbv.binding = 1u;
  relevant = true;
  if (tracker::DescriptorUpdateNeedsKeyLookup(
          &data,
          unrelated_cbv,
          &relevant)
      || relevant) {
    std::cerr << "non-target logical CBV reached descriptor heap lookup\n";
    return false;
  }

  const std::array ranges = {range, range, range, range};
  const reshade::api::descriptor_table_update target_cbv = {
      .table = {0xD21u},
      .binding = 10u,
      .array_offset = 0u,
      .count = static_cast<uint32_t>(ranges.size()),
      .type = reshade::api::descriptor_type::constant_buffer,
      .descriptors = ranges.data(),
  };
  relevant = false;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(&data, target_cbv, &relevant)
      || !relevant) {
    std::cerr << "target b12 CBV was rejected by route filtering\n";
    return false;
  }

  constexpr reshade::api::resource_view candidate_view = {0xD30u};
  tracker::TrackCandidateView(&data, candidate_view, {0xD31u});
  const reshade::api::descriptor_table_update staging_view = {
      .table = {0xD21u},
      .binding = 0u,
      .array_offset = 0u,
      .count = 1u,
      .type = reshade::api::descriptor_type::shader_resource_view,
      .descriptors = &candidate_view,
  };
  relevant = false;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(&data, staging_view, &relevant)
      || !relevant) {
    std::cerr << "native staging SRV was rejected before descriptor copy\n";
    return false;
  }
  auto unrelated_view = staging_view;
  unrelated_view.binding = 7u;
  if (tracker::DescriptorUpdateNeedsKeyLookup(&data, unrelated_view)) {
    std::cerr << "candidate view outside t7/t8 reached heap lookup\n";
    return false;
  }
  auto target_view = staging_view;
  target_view.binding = 8u;
  relevant = false;
  if (!tracker::DescriptorUpdateNeedsKeyLookup(&data, target_view, &relevant)
      || !relevant) {
    std::cerr << "target t7 candidate was rejected by route filtering\n";
    return false;
  }

  constexpr tracker::DescriptorKey static_srv = {
      .heap = 0xD40u,
      .index = 8u};
  tracker::StoreSparseDescriptor(&data, static_srv, {
                                                        .type = reshade::api::descriptor_type::shader_resource_view,
                                                        .view = candidate_view,
                                                        .resource = {0xD31u},
                                                    });
  for (uint32_t index = 0u;
       index < tracker::DeviceData::MAX_RECENT_CBV_WRITES + 32u;
       ++index) {
    tracker::StoreSparseDescriptor(
        &data,
        {.heap = 0xD50u, .index = index},
        {
            .type = reshade::api::descriptor_type::constant_buffer,
            .buffer = {
                .buffer = {0xD60u + index},
                .offset = 0u,
                .size = 1024u,
            },
        });
  }
  if (data.recent_cbv_writes.size()
          != tracker::DeviceData::MAX_RECENT_CBV_WRITES
      || tracker::FindSparseDescriptor(
             &data,
             {.heap = 0xD50u, .index = 0u})
             .has_value()
      || !tracker::FindSparseDescriptor(
              &data,
              {.heap = 0xD50u,
               .index = tracker::DeviceData::MAX_RECENT_CBV_WRITES + 31u})
              .has_value()
      || !tracker::FindSparseDescriptor(&data, static_srv).has_value()) {
    std::cerr << "bounded CBV journal evicted current or static SRV state\n";
    return false;
  }
  return true;
}

bool TestRoutesAndBindingSnapshots() {
  const bool registered =
      renodx::utils::pipeline_layout::shared.RegisterModule();
  if (!registered) {
    // Another test module may already own the shared state in this process.
    if (renodx::utils::pipeline_layout::shared.data == nullptr) {
      std::cerr << "pipeline-layout test state was unavailable\n";
      return false;
    }
  }

  constexpr reshade::api::pipeline_layout table_layout = {0xD10u};
  constexpr std::array ranges = {
      reshade::api::descriptor_range{
          .binding = 0u,
          .dx_register_index = 0u,
          .dx_register_space = 0u,
          .count = 16u,
          .visibility = reshade::api::shader_stage::compute,
          .array_size = 1u,
          .type = reshade::api::descriptor_type::shader_resource_view,
      },
      reshade::api::descriptor_range{
          .binding = 16u,
          .dx_register_index = 0u,
          .dx_register_space = 0u,
          .count = 1u,
          .visibility = reshade::api::shader_stage::compute,
          .array_size = 1u,
          .type = reshade::api::descriptor_type::constant_buffer,
      },
  };
  const std::array table_params = {
      reshade::api::pipeline_layout_param{
          static_cast<uint32_t>(ranges.size()),
          ranges.data()},
  };
  renodx::utils::pipeline_layout::OnInitPipelineLayout(
      nullptr,
      static_cast<uint32_t>(table_params.size()),
      table_params.data(),
      table_layout);
  const tracker::ResolvedLayoutRoute route = tracker::BuildRoute(table_layout);
  if (!route.table_only
      || !route.t7.valid
      || route.t7.layout_param != 0u
      || route.t7.binding != 7u
      || !route.t8.valid
      || route.t8.binding != 8u
      || !route.b0.valid
      || route.b0.binding != 16u) {
    std::cerr << "table-only route classification was incorrect\n";
    return false;
  }

  tracker::DeviceData data = {};
  {
    const std::unique_lock lock(data.mutex);
    tracker::RegisterTargetLayoutLocked(&data, table_layout);
  }
  if (!tracker::IsTargetLayoutState(&data, table_layout)
      || tracker::IsTargetLayoutState(&data, {0xD12u})) {
    std::cerr << "target layout filter admitted an unrelated layout\n";
    return false;
  }
  tracker::CommandListData command = {};
  command.compute_layout = table_layout;
  command.compute_tables = {{0x100u}};
  constexpr tracker::DescriptorKey first_t7 = {.heap = 0x100u, .index = 7u};
  constexpr tracker::DescriptorKey first_t8 = {.heap = 0x100u, .index = 8u};
  constexpr tracker::DescriptorKey first_b0 = {.heap = 0x100u, .index = 16u};
  tracker::TrackCandidateView(&data, {0x700u}, {0x701u});
  tracker::TrackCandidateView(&data, {0x800u}, {0x801u});
  tracker::StoreSparseDescriptor(&data, first_t7, {
                                                      .type = reshade::api::descriptor_type::shader_resource_view,
                                                      .view = {0x700u},
                                                      .resource = {0x701u},
                                                  });
  tracker::StoreSparseDescriptor(&data, first_t8, {
                                                      .type = reshade::api::descriptor_type::shader_resource_view,
                                                      .view = {0x800u},
                                                      .resource = {0x801u},
                                                  });
  tracker::StoreSparseDescriptor(&data, first_b0, {
                                                      .type = reshade::api::descriptor_type::constant_buffer,
                                                      .buffer = {
                                                          .buffer = {0xB00u},
                                                          .offset = 64u,
                                                          .size = 1024u,
                                                      },
                                                  });
  uint32_t descriptor_key_lookups = 0u;
  const auto resolve_key = [&](reshade::api::descriptor_table table,
                               uint32_t binding,
                               uint32_t array_offset,
                               tracker::DescriptorKey& key) {
    ++descriptor_key_lookups;
    key = {
        .heap = table.handle,
        .index = binding + array_offset,
    };
    return table.handle != 0u;
  };
  if (!tracker::ResolveToneMapBindingSnapshot(
          &data,
          &command,
          route,
          resolve_key)
      || descriptor_key_lookups != 1u
      || !command.compute_t7.valid
      || !command.compute_t8.valid
      || !command.compute_b0.valid) {
    std::cerr << "initial descriptor snapshot did not resolve\n";
    return false;
  }
  command.compute_t7_overridden = true;
  command.compute_t7_override_key = first_t7;
  command.compute_t7_override_write_revision =
      command.compute_t7.write_revision;
  if (!tracker::HasCurrentT7Override(&command)) {
    std::cerr << "matching bound t7 override was rejected\n";
    return false;
  }
  ++command.compute_t7_override_write_revision;
  if (tracker::HasCurrentT7Override(&command)) {
    std::cerr << "stale bound t7 override revision was accepted\n";
    return false;
  }
  command.compute_t7_overridden = false;
  {
    const std::shared_lock lock(data.mutex);
    if (!data.pinned_key_set.contains(first_t7)
        || !data.pinned_key_set.contains(first_t8)
        || !data.pinned_key_set.contains(first_b0)
        || !data.pinned_tables.contains(0x100u)) {
      std::cerr << "resolved slots were not pinned for frozen-mode updates\n";
      return false;
    }
  }

  command.compute_tables[0] = {0x200u};
  constexpr tracker::DescriptorKey rotated_b0 = {.heap = 0x200u, .index = 16u};
  tracker::StoreSparseDescriptor(&data, rotated_b0, {
                                                        .type = reshade::api::descriptor_type::constant_buffer,
                                                        .buffer = {
                                                            .buffer = {0xC00u},
                                                            .offset = 128u,
                                                            .size = 1024u,
                                                        },
                                                    });
  descriptor_key_lookups = 0u;
  if (tracker::ResolveToneMapBindingSnapshot(
          &data,
          &command,
          route,
          resolve_key)
      || descriptor_key_lookups != 1u
      || command.compute_t7.valid
      || command.compute_t8.valid
      || !command.compute_b0.valid) {
    std::cerr << "rotated table retained stale t7/t8/b0 state\n";
    return false;
  }
  {
    const std::shared_lock lock(data.mutex);
    if (!data.pinned_key_set.contains({.heap = 0x200u, .index = 7u})
        || !data.pinned_key_set.contains({.heap = 0x200u, .index = 8u})
        || !data.pinned_key_set.contains(rotated_b0)
        || !data.pinned_tables.contains(0x200u)) {
      std::cerr << "rotated table slots were not pinned\n";
      return false;
    }
  }

  constexpr tracker::DescriptorKey rotated_t7 = {.heap = 0x200u, .index = 7u};
  tracker::StoreSparseDescriptor(&data, rotated_t7, {
                                                        .type = reshade::api::descriptor_type::shader_resource_view,
                                                        .view = {0x700u},
                                                        .resource = {0x701u},
                                                    });
  if (!tracker::ResolveToneMapBindingSnapshot(
          &data,
          &command,
          route,
          resolve_key)
      || !command.compute_t7.valid) {
    std::cerr << "rotated table did not learn its new t7 slot\n";
    return false;
  }
  const uint64_t now = tracker::CurrentTickMilliseconds();
  data.last_thaw_tick.store(now > 6000u ? now - 6000u : 1u);
  data.resolve_successes.store(0u, std::memory_order_relaxed);
  data.mirror_learning.store(true, std::memory_order_relaxed);
  for (uint32_t success = 0u; success < 64u; ++success) {
    if (!tracker::ResolveToneMapBindingSnapshot(
            &data,
            &command,
            route,
            resolve_key)) {
      std::cerr << "stable table failed during freeze qualification\n";
      return false;
    }
  }
  if (data.mirror_learning.load(std::memory_order_relaxed)) {
    std::cerr << "mirror did not freeze after qualified resolves and dwell\n";
    return false;
  }
  const uint32_t frozen_successes =
      data.resolve_successes.load(std::memory_order_relaxed);
  for (uint32_t success = 0u; success < 8u; ++success) {
    static_cast<void>(tracker::ResolveToneMapBindingSnapshot(
        &data,
        &command,
        route,
        resolve_key));
  }
  if (data.resolve_successes.load(std::memory_order_relaxed)
      != frozen_successes) {
    std::cerr << "frozen mirror kept issuing success-counter RMW operations\n";
    return false;
  }

  tracker::ResolvedLayoutRoute out_of_range = route;
  out_of_range.t7.layout_param = 3u;
  command.compute_t7.valid = true;
  if (tracker::ResolveToneMapBindingSnapshot(
          &data,
          &command,
          out_of_range,
          resolve_key)
      || command.compute_t7.valid) {
    std::cerr << "out-of-range layout parameter did not fail closed\n";
    return false;
  }

  constexpr reshade::api::pipeline_layout push_layout = {0xD11u};
  constexpr reshade::api::descriptor_range push_range = {
      .binding = 0u,
      .dx_register_index = 0u,
      .dx_register_space = 0u,
      .count = 16u,
      .visibility = reshade::api::shader_stage::compute,
      .array_size = 1u,
      .type = reshade::api::descriptor_type::shader_resource_view,
  };
  const std::array push_params = {
      reshade::api::pipeline_layout_param{push_range},
  };
  renodx::utils::pipeline_layout::OnInitPipelineLayout(
      nullptr,
      static_cast<uint32_t>(push_params.size()),
      push_params.data(),
      push_layout);
  const tracker::ResolvedLayoutRoute push_route = tracker::BuildRoute(push_layout);
  descriptor_key_lookups = 0u;
  command.compute_t7.valid = true;
  command.compute_t8.valid = true;
  command.compute_b0.valid = true;
  if (push_route.table_only
      || tracker::ResolveToneMapBindingSnapshot(
          &data,
          &command,
          push_route,
          resolve_key)
      || descriptor_key_lookups != 0u
      || command.compute_t7.valid
      || command.compute_t8.valid
      || command.compute_b0.valid) {
    std::cerr << "compute-visible push route did not fail closed\n";
    return false;
  }

  renodx::utils::pipeline_layout::OnDestroyPipelineLayout(
      nullptr,
      push_layout);
  renodx::utils::pipeline_layout::OnDestroyPipelineLayout(
      nullptr,
      table_layout);
  if (registered) {
    renodx::utils::pipeline_layout::shared.UnregisterModule();
  }
  return true;
}

bool TestPipelineLifecycle() {
  tracker::DeviceData data = {};
  constexpr reshade::api::pipeline pipeline = {0xE00u};
  if (!tracker::RegisterTargetPipelineState(&data, pipeline)
      || !tracker::RegisterTargetPipelineState(&data, pipeline)
      || !tracker::IsTargetPipelineState(&data, pipeline)) {
    std::cerr << "target pipeline was not reference-counted\n";
    return false;
  }
  tracker::DestroyPipelineState(&data, pipeline);
  if (!tracker::IsTargetPipelineState(&data, pipeline)) {
    std::cerr << "first pipeline destruction consumed two references\n";
    return false;
  }
  tracker::DestroyPipelineState(&data, pipeline);
  if (tracker::IsTargetPipelineState(&data, pipeline)) {
    std::cerr << "destroyed pipeline classification remained live\n";
    return false;
  }
  if (!tracker::RegisterTargetPipelineState(&data, pipeline)
      || !tracker::IsTargetPipelineState(&data, pipeline)) {
    std::cerr << "reused pipeline handle inherited stale classification\n";
    return false;
  }
  tracker::DestroyPipelineState(&data, pipeline);

  constexpr reshade::api::pipeline gui_pipeline = {0xE10u};
  constexpr reshade::api::pipeline unrelated_pipeline = {0xE11u};
  if (tracker::RegisterGuiPipelineState(
          &data,
          unrelated_pipeline,
          0x12345678u)
      || tracker::IsGuiPipelineState(&data, unrelated_pipeline)
      || !tracker::RegisterGuiPipelineState(
          &data,
          gui_pipeline,
          tracker::GUI_SHADER_HASH)
      || !tracker::RegisterGuiPipelineState(
          &data,
          gui_pipeline,
          tracker::GUI_SHADER_HASH)
      || !tracker::IsGuiPipelineState(&data, gui_pipeline)) {
    std::cerr << "GUI pipeline filter admitted an unrelated pipeline\n";
    return false;
  }
  tracker::DestroyPipelineState(&data, gui_pipeline);
  if (!tracker::IsGuiPipelineState(&data, gui_pipeline)) {
    std::cerr << "first GUI pipeline destruction consumed two references\n";
    return false;
  }
  tracker::DestroyPipelineState(&data, gui_pipeline);
  if (tracker::IsGuiPipelineState(&data, gui_pipeline)
      || data.gui_pipeline_filter.load(std::memory_order_relaxed) != 0u) {
    std::cerr << "destroyed GUI pipeline remained in the fast filter\n";
    return false;
  }
  return true;
}

bool TestNativeRevisionAndRuntimeTransitions() {
  tracker::BufferBinding binding = {
      .valid = true,
      .range = {
          .buffer = {0xF00u},
          .offset = 256u,
          .size = 1024u,
      },
      .key = {.heap = 0xF10u, .index = 7u},
      .write_revision = 10u,
  };
  runtime_state::NativePatchMap patches;
  patches.emplace(
      runtime_state::MakeNativePatchKey(binding),
      runtime_state::NativePatchState{
          .descriptor_key = binding.key,
          .write_revision = 10u,
          .post_lut_amount = 0.25f,
          .untonemapped_amount = 0.75f,
      });
  binding.key = {.heap = 0xF20u, .index = 11u};
  binding.write_revision = 11u;
  runtime_state::NativeToneMapConstants constants = {};
  if (!runtime_state::RestoreSavedNativeValues(binding, patches, constants)
      || constants.post_lut_amount != 0.25f
      || constants.untonemapped_amount != 0.75f
      || patches.size() != 1u
      || patches.at(runtime_state::MakeNativePatchKey(binding)).descriptor_key
             != binding.key
      || patches.at(runtime_state::MakeNativePatchKey(binding)).write_revision
             != 11u) {
    std::cerr << "same-CBV revision lost saved native constants\n";
    return false;
  }
  binding.write_revision = 12u;
  constants.post_lut_amount = 0.5f;
  constants.untonemapped_amount = 0.f;
  if (runtime_state::RestoreSavedNativeValues(binding, patches, constants)
      || constants.post_lut_amount != 0.5f
      || patches.at(runtime_state::MakeNativePatchKey(binding)).write_revision
             != 11u) {
    std::cerr << "game-refreshed native constants were overwritten\n";
    return false;
  }

  std::atomic_uint32_t active_devices = 0u;
  bool device_a_active = false;
  bool device_b_active = false;
  if (!runtime_state::ActivateCustom(device_a_active, active_devices)
      || !runtime_state::ActivateCustom(device_b_active, active_devices)
      || runtime_state::ActivateCustom(device_a_active, active_devices)
      || active_devices.load(std::memory_order_relaxed) != 2u
      || runtime_state::DeactivateCustomIfUnpatched(
          device_a_active,
          1u,
          0u,
          active_devices)
      || !device_a_active
      || !device_b_active) {
    std::cerr << "multi-device Vanilla-to-Custom count was incorrect\n";
    return false;
  }
  if (!runtime_state::DeactivateCustomIfUnpatched(
          device_a_active,
          0u,
          0u,
          active_devices)
      || device_a_active
      || !device_b_active
      || active_devices.load(std::memory_order_relaxed) != 1u
      || runtime_state::DeactivateCustomIfUnpatched(
          device_b_active,
          0u,
          1u,
          active_devices)
      || !device_b_active
      || active_devices.load(std::memory_order_relaxed) != 1u
      || !runtime_state::DeactivateCustomIfUnpatched(
          device_b_active,
          0u,
          0u,
          active_devices)
      || device_b_active
      || active_devices.load(std::memory_order_relaxed) != 0u
      || runtime_state::DeactivateCustomIfUnpatched(
          device_b_active,
          0u,
          0u,
          active_devices)) {
    std::cerr << "last device retirement did not finish Custom-to-Vanilla\n";
    return false;
  }

  runtime_state::LutDirtyKey raw_key = {
      .tone_map_type = 1,
      .peak_white_nits = 1000.f,
      .diffuse_white_nits = 203.f,
      .post_lut_amount = 0.f,
      .t7_view_signature = 0x700u,
      .t7_resource = 0x701u,
      .t7_generation = 1u,
      .t8_view_signature = 0x800u,
      .t8_resource = 0x801u,
      .t8_generation = 1u,
  };
  runtime_state::LutDirtyKey key =
      runtime_state::NormalizeLutDirtyKey(raw_key);
  std::optional<runtime_state::LutDirtyKey> cached;
  uint32_t rebuilds = 0u;
  const auto rebuild_if_dirty = [&] {
    if (!runtime_state::NeedsLutRebuild(cached, key)) return;
    ++rebuilds;
    cached = key;
  };
  rebuild_if_dirty();
  rebuild_if_dirty();
  raw_key.t8_view_signature = 0x900u;
  raw_key.t8_resource = 0x901u;
  ++raw_key.t8_generation;
  key = runtime_state::NormalizeLutDirtyKey(raw_key);
  rebuild_if_dirty();
  ++raw_key.t7_generation;
  key = runtime_state::NormalizeLutDirtyKey(raw_key);
  rebuild_if_dirty();
  raw_key.post_lut_amount = 0.5f;
  key = runtime_state::NormalizeLutDirtyKey(raw_key);
  rebuild_if_dirty();
  ++raw_key.t8_generation;
  key = runtime_state::NormalizeLutDirtyKey(raw_key);
  rebuild_if_dirty();
  rebuild_if_dirty();
  if (rebuilds != 4u) {
    std::cerr << "LUT dirty key rebuilt for inactive t8 or repeated revision\n";
    return false;
  }
  const runtime_state::LutDirtyKey mask_baseline = key;
  runtime_state::LutDirtyKey mask_changed = mask_baseline;
  mask_changed.lut_scale += 0.01f;
  mask_changed.native_curve_a += 0.01f;
  const uint64_t expected_mask = (1ull << 6u) | (1ull << 11u);
  if (runtime_state::LUT_DIRTY_FIELD_NAMES.size() != 22u
      || runtime_state::LutDirtyFieldMask(mask_baseline, mask_changed)
             != expected_mask) {
    std::cerr << "LUT dirty field mask did not isolate numeric changes\n";
    return false;
  }
  return true;
}

bool TestIrrelevantUpdateSkipsHeapLookup() {
  tracker::DeviceData data = {};
  const reshade::api::resource_view unrelated_view = {0xAA00u};
  const reshade::api::descriptor_table_update update = {
      .table = {0xAA10u},
      .binding = 0u,
      .array_offset = 0u,
      .count = 1u,
      .type = reshade::api::descriptor_type::shader_resource_view,
      .descriptors = &unrelated_view,
  };
  uint32_t heap_lookups = 0u;
  if (tracker::DescriptorUpdateNeedsKeyLookup(&data, update)) {
    ++heap_lookups;
  }
  if (heap_lookups != 0u) {
    std::cerr << "irrelevant descriptor update reached heap lookup\n";
    return false;
  }
  return true;
}

bool TestGraphicsCaptureLifecycle() {
  tracker::capture_graphics_tables.store(true, std::memory_order_relaxed);
  const uint64_t initial_epoch =
      tracker::graphics_capture_epoch.load(std::memory_order_relaxed);
  tracker::ReleaseGraphicsTableCapture();
  if (tracker::capture_graphics_tables.load(std::memory_order_relaxed)) {
    std::cerr << "graphics capture did not enter steady state\n";
    return false;
  }
  tracker::RequestGraphicsTableCapture();
  const uint64_t requested_epoch =
      tracker::graphics_capture_epoch.load(std::memory_order_relaxed);
  if (!tracker::capture_graphics_tables.load(std::memory_order_relaxed)
      || requested_epoch != initial_epoch + 1u) {
    std::cerr << "graphics capture request did not publish a new epoch\n";
    return false;
  }
  tracker::RequestGraphicsTableCapture();
  if (tracker::graphics_capture_epoch.load(std::memory_order_relaxed)
      != requested_epoch) {
    std::cerr << "repeated graphics capture request advanced the epoch\n";
    return false;
  }
  return true;
}

bool TestFrozenMirrorAuditLifecycle() {
  tracker::DeviceData data = {};
  data.pinned_saturated.store(true, std::memory_order_relaxed);
  tracker::FreezeMirror(&data);
  if (data.mirror_learning.load(std::memory_order_relaxed)
      || data.next_mirror_audit_tick.load(std::memory_order_relaxed) == 0u
      || tracker::BeginMirrorUpdateWindow(&data)) {
    std::cerr << "frozen mirror did not skip its steady-state update window\n";
    return false;
  }
  data.next_mirror_audit_tick.store(
      tracker::CurrentTickMilliseconds(),
      std::memory_order_relaxed);
  if (!tracker::BeginMirrorUpdateWindow(&data)
      || !data.mirror_learning.load(std::memory_order_relaxed)
      || !data.mirror_audit_active.load(std::memory_order_relaxed)
      || data.resolve_successes.load(std::memory_order_relaxed) != 64u) {
    std::cerr << "frozen mirror audit did not reopen learning\n";
    return false;
  }
  data.mirror_audit_deadline_tick.store(
      tracker::CurrentTickMilliseconds(),
      std::memory_order_relaxed);
  if (tracker::BeginMirrorUpdateWindow(&data)
      || data.mirror_learning.load(std::memory_order_relaxed)
      || data.mirror_audit_active.load(std::memory_order_relaxed)) {
    std::cerr << "expired mirror audit did not return to steady state\n";
    return false;
  }
  return true;
}

}  // namespace

int main() {
  if (!TestCandidateViewConcurrency()
      || !TestDeviceDataObjectIsolation()
      || !TestCandidateResourceLifetime()
      || !TestDescriptorRevisionsAndCopies()
      || !TestFrozenRangeFastPaths()
      || !TestDescriptorTypeGate()
      || !TestTargetBindingFilterAndBoundedCbvHistory()
      || !TestRoutesAndBindingSnapshots()
      || !TestPipelineLifecycle()
      || !TestNativeRevisionAndRuntimeTransitions()
      || !TestIrrelevantUpdateSkipsHeapLookup()
      || !TestGraphicsCaptureLifecycle()
      || !TestFrozenMirrorAuditLifecycle()) {
    return 1;
  }
  std::cout << "thelastofuspart1 descriptor tracker tests passed\n";
  return 0;
}
