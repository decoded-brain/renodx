#pragma once

#include <cstdint>

#ifndef NDEBUG
#include <array>
#include <atomic>
#include <sstream>
#include <string>

#include <include/reshade.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tlou::profiler {

enum Slot {
  SLOT_BIND_PIPELINE,
  SLOT_BIND_DESCRIPTOR_TABLES,
  SLOT_PUSH_DESCRIPTORS,
  SLOT_UPDATE_DESCRIPTOR_TABLES,
  SLOT_COPY_DESCRIPTOR_TABLES,
  SLOT_INIT_RESOURCE_VIEW,
  SLOT_DESTROY_RESOURCE_VIEW,
  SLOT_DESTROY_PIPELINE_LAYOUT,
  SLOT_RESOURCE_COPIES,
  SLOT_GUI_BINDING,
  SLOT_DISPATCH,
  SLOT_TONEMAP_GATE,
  SLOT_RESOLVE_BINDINGS,
  SLOT_MAP_CONSTANTS,
  SLOT_LUT_DISPATCH,
  SLOT_COUNT,
};

#ifndef NDEBUG

inline constexpr const char* SlotName(uint32_t slot) {
  switch (slot) {
    case SLOT_BIND_PIPELINE:
      return "bind_pipeline";
    case SLOT_BIND_DESCRIPTOR_TABLES:
      return "bind_descriptor_tables";
    case SLOT_PUSH_DESCRIPTORS:
      return "push_descriptors";
    case SLOT_UPDATE_DESCRIPTOR_TABLES:
      return "update_descriptor_tables";
    case SLOT_COPY_DESCRIPTOR_TABLES:
      return "copy_descriptor_tables";
    case SLOT_INIT_RESOURCE_VIEW:
      return "init_resource_view";
    case SLOT_DESTROY_RESOURCE_VIEW:
      return "destroy_resource_view";
    case SLOT_DESTROY_PIPELINE_LAYOUT:
      return "destroy_pipeline_layout";
    case SLOT_RESOURCE_COPIES:
      return "resource_copies";
    case SLOT_GUI_BINDING:
      return "gui_binding";
    case SLOT_DISPATCH:
      return "dispatch";
    case SLOT_TONEMAP_GATE:
      return "tonemap_gate";
    case SLOT_RESOLVE_BINDINGS:
      return "resolve_bindings";
    case SLOT_MAP_CONSTANTS:
      return "map_constants";
    case SLOT_LUT_DISPATCH:
      return "lut_dispatch";
    default:
      return "unknown";
  }
}

struct Stat {
  std::atomic_uint64_t calls = 0u;
  std::atomic_uint64_t nanoseconds = 0u;
};

inline constexpr uint32_t MAX_DIAG_HASHES = 16u;

struct HashDiag {
  std::atomic_uint32_t hash = 0u;
  std::atomic_bool used = false;
  std::atomic_uint64_t count = 0u;
};

inline std::array<Stat, SLOT_COUNT> stats;
inline std::array<HashDiag, MAX_DIAG_HASHES> compute_hash_diag;
inline std::array<std::atomic_uint64_t, SLOT_COUNT> raw_hook_hits = {};
inline std::atomic_uint32_t diag_tone_map_type = 0u;
inline std::atomic_bool diag_tracker_enabled = true;
inline std::atomic_bool running = false;
inline std::atomic_uint64_t next_dump_tick = 0u;

inline void NoteRawHit(uint32_t slot) {
  if (!running.load(std::memory_order_relaxed) || slot >= SLOT_COUNT) return;
  raw_hook_hits[slot].fetch_add(1u, std::memory_order_relaxed);
}

inline void RecordComputeHash(uint32_t hash, bool target) {
  if (!running.load(std::memory_order_relaxed)) return;
  if (target) {
    // Entry 0 is reserved so the expected shader can never be evicted when
    // unrelated compute shaders fill the remaining diagnostic slots.
    auto& entry = compute_hash_diag[0];
    if (!entry.used.load(std::memory_order_relaxed)) {
      entry.hash.store(hash, std::memory_order_relaxed);
      entry.used.store(true, std::memory_order_relaxed);
    }
    entry.count.fetch_add(1u, std::memory_order_relaxed);
    return;
  }
  for (auto& entry : compute_hash_diag) {
    if (&entry == &compute_hash_diag[0]) continue;
    const bool claimed = entry.used.load(std::memory_order_relaxed);
    if (claimed && entry.hash.load(std::memory_order_relaxed) == hash) {
      entry.count.fetch_add(1u, std::memory_order_relaxed);
      return;
    }
    if (claimed) continue;
    uint32_t unused = 0u;
    if (entry.hash.compare_exchange_strong(unused, hash)) {
      entry.used.store(true, std::memory_order_relaxed);
      entry.count.fetch_add(1u, std::memory_order_relaxed);
      return;
    }
    if (entry.used.load(std::memory_order_relaxed)
        && entry.hash.load(std::memory_order_relaxed) == hash) {
      entry.count.fetch_add(1u, std::memory_order_relaxed);
      return;
    }
  }
}

inline void ResetComputeHashDiag() {
  for (auto& entry : compute_hash_diag) {
    entry.hash.store(0u, std::memory_order_relaxed);
    entry.used.store(false, std::memory_order_relaxed);
    entry.count.store(0u, std::memory_order_relaxed);
  }
}

inline void Start() {
  next_dump_tick.store(
      GetTickCount64() + 15000ull,
      std::memory_order_relaxed);
  running.store(true, std::memory_order_relaxed);
}

inline void Stop() {
  running.store(false, std::memory_order_relaxed);
}

inline void MaybeDump() {
  if (!running.load(std::memory_order_relaxed)) return;
  const uint64_t now = GetTickCount64();
  uint64_t scheduled = next_dump_tick.load(std::memory_order_relaxed);
  if (now < scheduled) return;
  if (!next_dump_tick.compare_exchange_strong(scheduled, now + 15000ull)) {
    return;
  }
  for (uint32_t slot = 0u; slot < SLOT_COUNT; ++slot) {
    const uint64_t calls = stats[slot].calls.exchange(0u, std::memory_order_relaxed);
    if (calls == 0u) continue;
    const uint64_t ns = stats[slot].nanoseconds.exchange(0u, std::memory_order_relaxed);
    std::string message = "TLOU profiler: ";
    message += SlotName(slot);
    message += " calls=" + std::to_string(calls);
    message += " total_ms=" + std::to_string(ns / 1000000ull);
    message += " avg_us=" + std::to_string(ns / 1000ull / calls);
    reshade::log::message(reshade::log::level::info, message.c_str());
  }
  bool any_hashes = false;
  std::string hashes_message = "TLOU dispatch compute hashes:";
  for (auto& entry : compute_hash_diag) {
    if (!entry.used.load(std::memory_order_relaxed)) continue;
    const uint64_t count =
        entry.count.exchange(0u, std::memory_order_relaxed);
    if (count == 0u) continue;
    any_hashes = true;
    std::stringstream hex;
    hex << " 0x" << std::hex << std::uppercase << entry.hash.load()
        << std::dec << "=" << count;
    hashes_message += hex.str();
  }
  if (any_hashes) {
    reshade::log::message(reshade::log::level::info, hashes_message.c_str());
  }
  {
    std::stringstream state;
    state << "TLOU state: tone_map_type="
          << diag_tone_map_type.load(std::memory_order_relaxed)
          << " tracker_enabled="
          << (diag_tracker_enabled.load(std::memory_order_relaxed) ? 1 : 0)
          << " raw_hits:";
    bool any_raw = false;
    for (uint32_t slot = 0u; slot < SLOT_COUNT; ++slot) {
      const uint64_t hits =
          raw_hook_hits[slot].exchange(0u, std::memory_order_relaxed);
      if (hits == 0u) continue;
      any_raw = true;
      state << " " << SlotName(slot) << "=" << hits;
    }
    if (!any_raw) state << " none";
    reshade::log::message(reshade::log::level::info, state.str().c_str());
  }
}

class ScopedTimer {
 public:
  explicit ScopedTimer(uint32_t slot)
      : slot_(slot),
        active_(slot < SLOT_COUNT
                && running.load(std::memory_order_relaxed)) {
    if (!active_) return;
    QueryPerformanceCounter(&start_);
  }

  ~ScopedTimer() {
    if (!active_) return;
    LARGE_INTEGER end = {};
    QueryPerformanceCounter(&end);
    static const LARGE_INTEGER frequency = [] {
      LARGE_INTEGER value = {};
      QueryPerformanceFrequency(&value);
      return value;
    }();
    const int64_t elapsed = end.QuadPart - start_.QuadPart;
    stats[slot_].calls.fetch_add(1u, std::memory_order_relaxed);
    stats[slot_].nanoseconds.fetch_add(
        static_cast<uint64_t>(
            elapsed * 1000000000ll / frequency.QuadPart),
        std::memory_order_relaxed);
  }

 private:
  uint32_t slot_;
  bool active_;
  LARGE_INTEGER start_ = {};
};

#else

inline void NoteRawHit(uint32_t) noexcept {}
inline void RecordComputeHash(uint32_t, bool) noexcept {}
inline void ResetComputeHashDiag() noexcept {}
inline void Start() noexcept {}
inline void Stop() noexcept {}
inline void MaybeDump() noexcept {}

class ScopedTimer {
 public:
  explicit ScopedTimer(uint32_t) noexcept {}
};

#endif

}  // namespace tlou::profiler
