/*
 * SPDX-License-Identifier: MIT
 *
 * Plain C ABI for publishing a renderer-owned motion-vector image to a
 * late-frame consumer. This is not a Streamline or NGX ABI.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define RENODX_MV_CALL __cdecl
#else
#define RENODX_MV_CALL
#endif

#define RENODX_MV_PROVIDER_ABI_VERSION    1u
#define RENODX_MV_PROVIDER_GET_API_EXPORT "RenoDXGetExternalMotionVectorProviderApi"

typedef uint32_t RenodxMotionVectorResult;
#define RENODX_MV_RESULT_SUCCESS           0u
#define RENODX_MV_RESULT_INACTIVE          1u
#define RENODX_MV_RESULT_NO_FRAME          2u
#define RENODX_MV_RESULT_STALE_FRAME       3u
#define RENODX_MV_RESULT_ABI_MISMATCH      4u
#define RENODX_MV_RESULT_DEVICE_MISMATCH   5u
#define RENODX_MV_RESULT_CONTRACT_MISMATCH 6u
#define RENODX_MV_RESULT_AMBIGUOUS_FRAME   7u

typedef uint32_t RenodxMotionVectorGraphicsApi;
#define RENODX_MV_GRAPHICS_API_VULKAN 1u

typedef uint64_t RenodxMotionVectorFlags;
#define RENODX_MV_FLAG_MAIN_VIEW                 (UINT64_C(1) << 0u)
#define RENODX_MV_FLAG_FULL_RESOLUTION           (UINT64_C(1) << 1u)
#define RENODX_MV_FLAG_INCLUDES_CAMERA_MOTION    (UINT64_C(1) << 2u)
#define RENODX_MV_FLAG_CURRENT_MINUS_PREVIOUS_UV (UINT64_C(1) << 3u)
#define RENODX_MV_MANDATORY_FLAGS                            \
  (RENODX_MV_FLAG_MAIN_VIEW | RENODX_MV_FLAG_FULL_RESOLUTION \
   | RENODX_MV_FLAG_INCLUDES_CAMERA_MOTION                   \
   | RENODX_MV_FLAG_CURRENT_MINUS_PREVIOUS_UV)

#define RENODX_MV_PROVIDER_ID_DETROIT_B4 UINT64_C(0x4442485F42345F31)

typedef struct RenodxMotionVectorFrameV1 {
  uint32_t struct_size;
  uint32_t abi_version;
  uint64_t provider_generation;
  uint64_t frame_serial;
  uint64_t native_device;
  uint64_t resource;
  uint64_t resource_view;
  uint64_t command_buffer;
  uint64_t recording_generation;
  uint64_t submission_serial;
  uint64_t present_serial;
  RenodxMotionVectorFlags flags;
  RenodxMotionVectorGraphicsApi graphics_api;
  uint32_t format;
  uint32_t layout;
  uint32_t width;
  uint32_t height;
  uint32_t mip_level;
  uint32_t array_layer;
  uint32_t reserved0;
  float scale_x;
  float scale_y;
  uint64_t reserved[2];
} RenodxMotionVectorFrameV1;

typedef void(RENODX_MV_CALL* RenodxMotionVectorSetConsumerActiveFn)(
    uint32_t active);
typedef RenodxMotionVectorResult(
    RENODX_MV_CALL* RenodxMotionVectorAcquireForPresentFn)(
    uint64_t expected_native_device,
    uint64_t last_frame_serial,
    RenodxMotionVectorFrameV1* out_frame);

typedef struct RenodxMotionVectorProviderApiV1 {
  uint32_t struct_size;
  uint32_t abi_version;
  uint64_t provider_id;
  RenodxMotionVectorSetConsumerActiveFn set_consumer_active;
  RenodxMotionVectorAcquireForPresentFn acquire_for_present;
  uint64_t reserved[4];
} RenodxMotionVectorProviderApiV1;

typedef RenodxMotionVectorResult(
    RENODX_MV_CALL* RenodxGetExternalMotionVectorProviderApiFn)(
    uint32_t requested_abi,
    RenodxMotionVectorProviderApiV1* out_api);

#if defined(__cplusplus)
static_assert(sizeof(RenodxMotionVectorFrameV1) == 144u);
static_assert(sizeof(RenodxMotionVectorProviderApiV1) == 64u);
static_assert(offsetof(RenodxMotionVectorFrameV1, provider_generation) == 8u);
static_assert(offsetof(RenodxMotionVectorFrameV1, native_device) == 24u);
static_assert(offsetof(RenodxMotionVectorFrameV1, flags) == 80u);
static_assert(offsetof(RenodxMotionVectorFrameV1, scale_x) == 120u);
static_assert(offsetof(RenodxMotionVectorProviderApiV1, provider_id) == 8u);
static_assert(
    offsetof(RenodxMotionVectorProviderApiV1, acquire_for_present) == 24u);
#endif
