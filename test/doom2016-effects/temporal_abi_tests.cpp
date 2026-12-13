#include <cstddef>
#include <cstdint>
#include <iostream>
#include <type_traits>

#include "supported_build.hpp"
#include "temporal/temporal_abi.h"

namespace {

int failures = 0;

void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

}  // namespace

int main() {
  using Observation = Doom2016EffectsTemporalObservation;
  using BufferDescriptor = Doom2016EffectsTemporalBufferDescriptor;
  using ImageDescriptor = Doom2016EffectsTemporalImageDescriptor;
  using Output = Doom2016EffectsTemporalOutput;
  using FrameSnapshot = Doom2016EffectsTemporalFrameSnapshot;
  static_assert(sizeof(void*) == 8u);
  static_assert(std::is_standard_layout_v<Observation>);
  static_assert(std::is_trivially_copyable_v<Observation>);
  static_assert(sizeof(Observation) == 128u);
  static_assert(offsetof(Observation, struct_size) == 0u);
  static_assert(offsetof(Observation, abi_version) == 4u);
  static_assert(offsetof(Observation, observation_serial) == 8u);
  static_assert(offsetof(Observation, command_buffer) == 24u);
  static_assert(offsetof(Observation, pipeline_layout) == 40u);
  static_assert(offsetof(Observation, command_type) == 48u);
  static_assert(offsetof(Observation, element_count) == 64u);
  static_assert(offsetof(Observation, reserved) == 84u);
  static_assert(offsetof(Observation, descriptor_set) == 88u);
  static_assert(offsetof(Observation, recording_generation) == 96u);
  static_assert(offsetof(Observation, begin_flags) == 104u);
  static_assert(offsetof(Observation, dynamic_offset_count) == 108u);
  static_assert(offsetof(Observation, dynamic_offsets) == 112u);
  static_assert(offsetof(Observation, reserved2) == 120u);
  static_assert(std::is_standard_layout_v<BufferDescriptor>);
  static_assert(std::is_trivially_copyable_v<BufferDescriptor>);
  static_assert(sizeof(BufferDescriptor) == 64u);
  static_assert(offsetof(BufferDescriptor, effective_offset) == 48u);
  static_assert(offsetof(BufferDescriptor, update_serial) == 56u);
  static_assert(std::is_standard_layout_v<ImageDescriptor>);
  static_assert(std::is_trivially_copyable_v<ImageDescriptor>);
  static_assert(sizeof(ImageDescriptor) == 64u);
  static_assert(offsetof(ImageDescriptor, image_layout) == 44u);
  static_assert(offsetof(ImageDescriptor, usage) == 48u);
  static_assert(offsetof(ImageDescriptor, update_serial) == 56u);
  static_assert(std::is_standard_layout_v<Output>);
  static_assert(std::is_trivially_copyable_v<Output>);
  static_assert(sizeof(Output) == 56u);
  static_assert(offsetof(Output, location) == 0u);
  static_assert(offsetof(Output, image_view) == 8u);
  static_assert(offsetof(Output, usage) == 40u);
  static_assert(offsetof(Output, observation_serial) == 48u);
  static_assert(std::is_standard_layout_v<FrameSnapshot>);
  static_assert(std::is_trivially_copyable_v<FrameSnapshot>);
  static_assert(sizeof(FrameSnapshot) == 1056u);
  static_assert(offsetof(FrameSnapshot, observation) == 8u);
  static_assert(offsetof(FrameSnapshot, verification_flags) == 136u);
  static_assert(offsetof(FrameSnapshot, descriptor_generation) == 144u);
  static_assert(offsetof(FrameSnapshot, ubos) == 152u);
  static_assert(offsetof(FrameSnapshot, images) == 280u);
  static_assert(offsetof(FrameSnapshot, outputs) == 600u);
  static_assert(offsetof(FrameSnapshot, high_frequency_bytes_written) == 712u);
  static_assert(offsetof(FrameSnapshot, high_frequency_ubo) == 720u);
  static_assert(offsetof(FrameSnapshot, low_frequency_ubo) == 944u);

  Expect(DOOM2016_EFFECTS_TEMPORAL_ABI_VERSION == 1u,
         "temporal ABI version must be one");
  Expect(DOOM2016_EFFECTS_TEMPORAL_MODE_NATIVE == 0u,
         "Native mode must remain zero");
  Expect(
      renodx::games::doom2016::effects::supported_build::
              kTemporalPixelShaderCrc
          == 0x09C364F3u,
      "temporal pixel CRC must match capture");
  Expect(sizeof(Observation) <= UINT32_MAX,
         "struct_size must represent the complete ABI object");
  if (failures != 0) return 1;
  std::cout << "DOOM 2016 Effects temporal ABI: PASS\n";
  return 0;
}
