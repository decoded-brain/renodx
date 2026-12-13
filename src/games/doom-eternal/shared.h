#ifndef SRC_GAMES_DOOM_ETERNAL_SHARED_H_
#define SRC_GAMES_DOOM_ETERNAL_SHARED_H_

#define DOOM_ETERNAL_TONEMAP_VANILLA    0.f
#define DOOM_ETERNAL_TONEMAP_PSYCHOV_17 1.f
#define DOOM_ETERNAL_TONEMAP_PSYCHOV_22 2.f
#define DOOM_ETERNAL_TONEMAP_PSYCHOV_24 3.f
#define DOOM_ETERNAL_TONEMAP_PSYCHOV_25 4.f
#define DOOM_ETERNAL_TONEMAP_PSYCHOV_30 5.f
#define DOOM_ETERNAL_TONEMAP_RENO_DRT   6.f
#define DOOM_ETERNAL_TONEMAP_SDR_EXTENDED 7.f

#ifdef __cplusplus
#include <cstddef>
#include <type_traits>

struct alignas(16) ShaderInjectData {
#else
struct ShaderInjectData {
#endif
  float peak_white_nits;
  float diffuse_white_nits;
  float graphics_white_nits;
  float tone_map_type;

  float tone_map_exposure;
  float tone_map_highlights;
  float tone_map_shadows;
  float tone_map_contrast;

  float tone_map_saturation;
  float tone_map_highlight_saturation;
  float psychov_cone_response;
  float psychov_exposure_match;

  float psychov_vanilla_slope;
  float native_hdr_active;
  float scene_path_active;
  float scene_bt2020;
};

#ifdef __cplusplus
static_assert(std::is_standard_layout_v<ShaderInjectData>);
static_assert(std::is_trivially_copyable_v<ShaderInjectData>);
static_assert(sizeof(ShaderInjectData) == 64u);
static_assert(alignof(ShaderInjectData) == 16u);
static_assert(offsetof(ShaderInjectData, peak_white_nits) == 0u);
static_assert(offsetof(ShaderInjectData, diffuse_white_nits) == 4u);
static_assert(offsetof(ShaderInjectData, graphics_white_nits) == 8u);
static_assert(offsetof(ShaderInjectData, tone_map_type) == 12u);
static_assert(offsetof(ShaderInjectData, tone_map_exposure) == 16u);
static_assert(offsetof(ShaderInjectData, tone_map_highlights) == 20u);
static_assert(offsetof(ShaderInjectData, tone_map_shadows) == 24u);
static_assert(offsetof(ShaderInjectData, tone_map_contrast) == 28u);
static_assert(offsetof(ShaderInjectData, tone_map_saturation) == 32u);
static_assert(
    offsetof(ShaderInjectData, tone_map_highlight_saturation) == 36u);
static_assert(offsetof(ShaderInjectData, psychov_cone_response) == 40u);
static_assert(offsetof(ShaderInjectData, psychov_exposure_match) == 44u);
static_assert(offsetof(ShaderInjectData, psychov_vanilla_slope) == 48u);
static_assert(offsetof(ShaderInjectData, native_hdr_active) == 52u);
static_assert(offsetof(ShaderInjectData, scene_path_active) == 56u);
static_assert(offsetof(ShaderInjectData, scene_bt2020) == 60u);
#else
#ifdef __SLANG__
// The captured DOOM Eternal layouts already expose four native DWORD push
// constants. RenoDX extends that range and writes this payload at byte 16.
layout(push_constant) uniform PushData {
  float4 native_push_constants;
  ShaderInjectData shader_injection;
};
#else
#error DOOM Eternal Vulkan replacements must be compiled from Slang.
#endif

#define RENODX_PEAK_WHITE_NITS               shader_injection.peak_white_nits
#define RENODX_DIFFUSE_WHITE_NITS            shader_injection.diffuse_white_nits
#define RENODX_GRAPHICS_WHITE_NITS           shader_injection.graphics_white_nits
#define RENODX_TONE_MAP_TYPE                 shader_injection.tone_map_type
#define RENODX_TONE_MAP_EXPOSURE             shader_injection.tone_map_exposure
#define RENODX_TONE_MAP_HIGHLIGHTS           shader_injection.tone_map_highlights
#define RENODX_TONE_MAP_SHADOWS              shader_injection.tone_map_shadows
#define RENODX_TONE_MAP_CONTRAST             shader_injection.tone_map_contrast
#define RENODX_TONE_MAP_SATURATION           shader_injection.tone_map_saturation
#define RENODX_TONE_MAP_HIGHLIGHT_SATURATION shader_injection.tone_map_highlight_saturation
#define RENODX_PSYCHOV_CONE_RESPONSE         shader_injection.psychov_cone_response
#define RENODX_PSYCHOV_EXPOSURE_MATCH        shader_injection.psychov_exposure_match
#define RENODX_PSYCHOV_VANILLA_SLOPE         shader_injection.psychov_vanilla_slope
#define RENODX_NATIVE_HDR_ACTIVE             shader_injection.native_hdr_active
#define RENODX_SCENE_PATH_ACTIVE             shader_injection.scene_path_active
#define RENODX_SCENE_BT2020                  shader_injection.scene_bt2020
#define RENODX_RENO_DRT_TONE_MAP_METHOD      renodx::tonemap::renodrt::config::tone_map_method::REINHARD

#include "../../shaders/renodx.hlsl"
#endif

#endif  // SRC_GAMES_DOOM_ETERNAL_SHARED_H_
