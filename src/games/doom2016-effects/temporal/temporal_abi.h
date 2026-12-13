#pragma once

#include <stdint.h>

#if defined(_WIN32)
#define DOOM2016_EFFECTS_CALL __cdecl
#else
#define DOOM2016_EFFECTS_CALL
#endif

#define DOOM2016_EFFECTS_TEMPORAL_ABI_VERSION    1u
#define DOOM2016_EFFECTS_TEMPORAL_MODE_NATIVE    0u
#define DOOM2016_EFFECTS_HIGH_FREQUENCY_UBO_SIZE 224u
#define DOOM2016_EFFECTS_LOW_FREQUENCY_UBO_SIZE  112u
#define DOOM2016_EFFECTS_TEMPORAL_UBO_COUNT      2u
#define DOOM2016_EFFECTS_TEMPORAL_IMAGE_COUNT    5u

enum Doom2016EffectsTemporalCommandType {
  DOOM2016_EFFECTS_TEMPORAL_DRAW = 1u,
  DOOM2016_EFFECTS_TEMPORAL_DRAW_INDEXED = 2u,
};

enum Doom2016EffectsTemporalObservationFlag {
  DOOM2016_EFFECTS_TEMPORAL_PIXEL_MATCHED = 1u << 0u,
  DOOM2016_EFFECTS_TEMPORAL_VERTEX_MATCHED = 1u << 1u,
};

typedef struct Doom2016EffectsTemporalObservation {
  uint32_t struct_size;
  uint32_t abi_version;
  uint64_t observation_serial;
  uint64_t command_list;
  uint64_t command_buffer;
  uint64_t pipeline;
  uint64_t pipeline_layout;
  uint32_t command_type;
  uint32_t pixel_shader_crc;
  uint32_t vertex_shader_crc;
  uint32_t flags;
  uint32_t element_count;
  uint32_t instance_count;
  uint32_t first_element;
  int32_t base_vertex;
  uint32_t first_instance;
  uint32_t reserved;
  uint64_t descriptor_set;
  uint64_t recording_generation;
  uint32_t begin_flags;
  uint32_t dynamic_offset_count;
  uint32_t dynamic_offsets[2];
  uint32_t reserved2[2];
} Doom2016EffectsTemporalObservation;

enum Doom2016EffectsTemporalVerificationFlag {
  DOOM2016_EFFECTS_VERIFY_SHADER_PAIR = 1u << 0u,
  DOOM2016_EFFECTS_VERIFY_RECORDING = 1u << 1u,
  DOOM2016_EFFECTS_VERIFY_PIPELINE = 1u << 2u,
  DOOM2016_EFFECTS_VERIFY_DESCRIPTOR_SET = 1u << 3u,
  DOOM2016_EFFECTS_CAPTURE_HIGH_UBO = 1u << 4u,
  DOOM2016_EFFECTS_CAPTURE_LOW_UBO = 1u << 5u,
  DOOM2016_EFFECTS_CAPTURE_IMAGES = 1u << 6u,
  DOOM2016_EFFECTS_CAPTURE_OUTPUT_METADATA = 1u << 7u,
};

enum Doom2016EffectsTemporalDetailCode {
  DOOM2016_EFFECTS_DETAIL_NONE = 0u,
  DOOM2016_EFFECTS_DETAIL_RECORDING_INCOMPLETE = 1u,
  DOOM2016_EFFECTS_DETAIL_DESCRIPTORS_INCOMPLETE = 2u,
  DOOM2016_EFFECTS_DETAIL_UBO_PAYLOAD_INCOMPLETE = 3u,
  DOOM2016_EFFECTS_DETAIL_IMAGE_METADATA_INCOMPLETE = 4u,
  DOOM2016_EFFECTS_DETAIL_OUTPUT_METADATA_INCOMPLETE = 5u,
};

typedef struct Doom2016EffectsTemporalBufferDescriptor {
  uint32_t binding;
  uint32_t descriptor_type;
  uint64_t buffer;
  uint64_t resource_size;
  uint64_t descriptor_offset;
  uint64_t descriptor_range;
  uint32_t dynamic_offset;
  uint32_t reserved;
  uint64_t effective_offset;
  uint64_t update_serial;
} Doom2016EffectsTemporalBufferDescriptor;

typedef struct Doom2016EffectsTemporalImageDescriptor {
  uint32_t binding;
  uint32_t descriptor_type;
  uint64_t sampler;
  uint64_t image_view;
  uint64_t resource;
  uint32_t format;
  uint32_t width;
  uint32_t height;
  uint32_t image_layout;
  uint32_t usage;
  uint32_t reserved;
  uint64_t update_serial;
} Doom2016EffectsTemporalImageDescriptor;

typedef struct Doom2016EffectsTemporalOutput {
  uint32_t location;
  uint32_t reserved;
  uint64_t image_view;
  uint64_t resource;
  uint32_t format;
  uint32_t width;
  uint32_t height;
  uint32_t image_layout;
  uint32_t usage;
  uint32_t reserved2;
  uint64_t observation_serial;
} Doom2016EffectsTemporalOutput;

typedef struct Doom2016EffectsTemporalFrameSnapshot {
  uint32_t struct_size;
  uint32_t abi_version;
  Doom2016EffectsTemporalObservation observation;
  uint32_t verification_flags;
  uint32_t detail_code;
  uint64_t descriptor_generation;
  Doom2016EffectsTemporalBufferDescriptor
      ubos[DOOM2016_EFFECTS_TEMPORAL_UBO_COUNT];
  Doom2016EffectsTemporalImageDescriptor
      images[DOOM2016_EFFECTS_TEMPORAL_IMAGE_COUNT];
  Doom2016EffectsTemporalOutput outputs[2];
  uint32_t high_frequency_bytes_written;
  uint32_t low_frequency_bytes_written;
  uint8_t high_frequency_ubo[DOOM2016_EFFECTS_HIGH_FREQUENCY_UBO_SIZE];
  uint8_t low_frequency_ubo[DOOM2016_EFFECTS_LOW_FREQUENCY_UBO_SIZE];
} Doom2016EffectsTemporalFrameSnapshot;

typedef void(DOOM2016_EFFECTS_CALL* Doom2016EffectsTemporalObservationCallback)(
    const Doom2016EffectsTemporalObservation* observation,
    void* user_data);

typedef void(DOOM2016_EFFECTS_CALL* Doom2016EffectsTemporalFrameCallback)(
    const Doom2016EffectsTemporalFrameSnapshot* snapshot,
    void* user_data);
