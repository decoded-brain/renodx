#ifndef SRC_GAMES_DYINGLIGHT2_SHARED_H_
#define SRC_GAMES_DYINGLIGHT2_SHARED_H_

#define DYINGLIGHT2_OUTPUT_SDR   0.f
#define DYINGLIGHT2_OUTPUT_HDR10 1.f

#define DYINGLIGHT2_TONEMAP_VANILLA     0.f
#define DYINGLIGHT2_TONEMAP_PSYCHOV_17  1.f
#define DYINGLIGHT2_TONEMAP_PSYCHOV_22  2.f
#define DYINGLIGHT2_TONEMAP_PSYCHOV_24  3.f
#define DYINGLIGHT2_TONEMAP_PSYCHOV_25  4.f
#define DYINGLIGHT2_TONEMAP_PSYCHOV_30  5.f
#define DYINGLIGHT2_TONEMAP_RENO_DRT    6.f

#define DYINGLIGHT2_COLOR_VOLUME_OFF         0.f
#define DYINGLIGHT2_COLOR_VOLUME_HIGHLIGHTS  1.f
#define DYINGLIGHT2_COLOR_VOLUME_FULL_SCENE  2.f
#define DYINGLIGHT2_COLOR_VOLUME_BT2020_OFFSET 2.f

#define DYINGLIGHT2_COLOR_VOLUME_TARGET_DISPLAY_P3 0.f
#define DYINGLIGHT2_COLOR_VOLUME_TARGET_BT2020     1.f

#define DYINGLIGHT2_WIDE_PIPELINE_COMPATIBILITY  0.f
#define DYINGLIGHT2_WIDE_PIPELINE_SCENE_DIAGNOSTIC 1.f
#define DYINGLIGHT2_WIDE_PIPELINE_FULL_SCENE_UI  2.f

// Native R8 sRGB inputs expose alpha 1. The upgraded float carrier keeps this
// otherwise-unused sideband through the final composite so the output shader
// can recover the input domain without tracing every D3D12 descriptor update.
#define DYINGLIGHT2_FINAL_CARRIER_MARKER      0.31415927f

#ifdef __cplusplus
#include <cstddef>

struct alignas(16) ShaderInjectData {
#else
struct ShaderInjectData {
#endif
  float peak_white_nits;
  float diffuse_white_nits;
  float graphics_white_nits;
  float swap_chain_output_preset;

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
  float lut_strength;
  float lut_scaling;

  float color_volume_mode;
  float color_volume_strength;
  float wide_pipeline_mode;
  float wide_scene_valid;
};

#ifdef __cplusplus
static_assert(sizeof(ShaderInjectData) == 80u);
static_assert(alignof(ShaderInjectData) == 16u);
static_assert(offsetof(ShaderInjectData, peak_white_nits) == 0u);
static_assert(offsetof(ShaderInjectData, diffuse_white_nits) == 4u);
static_assert(offsetof(ShaderInjectData, graphics_white_nits) == 8u);
static_assert(offsetof(ShaderInjectData, swap_chain_output_preset) == 12u);
static_assert(offsetof(ShaderInjectData, tone_map_type) == 16u);
static_assert(offsetof(ShaderInjectData, tone_map_exposure) == 20u);
static_assert(offsetof(ShaderInjectData, tone_map_highlights) == 24u);
static_assert(offsetof(ShaderInjectData, tone_map_shadows) == 28u);
static_assert(offsetof(ShaderInjectData, tone_map_contrast) == 32u);
static_assert(offsetof(ShaderInjectData, tone_map_saturation) == 36u);
static_assert(offsetof(ShaderInjectData, tone_map_highlight_saturation) == 40u);
static_assert(offsetof(ShaderInjectData, psychov_cone_response) == 44u);
static_assert(offsetof(ShaderInjectData, psychov_exposure_match) == 48u);
static_assert(offsetof(ShaderInjectData, psychov_vanilla_slope) == 52u);
static_assert(offsetof(ShaderInjectData, lut_strength) == 56u);
static_assert(offsetof(ShaderInjectData, lut_scaling) == 60u);
static_assert(offsetof(ShaderInjectData, color_volume_mode) == 64u);
static_assert(offsetof(ShaderInjectData, color_volume_strength) == 68u);
static_assert(offsetof(ShaderInjectData, wide_pipeline_mode) == 72u);
static_assert(offsetof(ShaderInjectData, wide_scene_valid) == 76u);
#else
#if !defined(DYINGLIGHT2_MAPPER_BRIDGE_ONLY)
cbuffer shader_injection : register(b13, space50) {
  ShaderInjectData shader_injection : packoffset(c0);
}
#endif

#if !defined(DYINGLIGHT2_MAPPER_BRIDGE_ONLY)
#define RENODX_TONE_MAP_TYPE                   shader_injection.tone_map_type
#define RENODX_PEAK_WHITE_NITS                 shader_injection.peak_white_nits
#define RENODX_DIFFUSE_WHITE_NITS              shader_injection.diffuse_white_nits
#define RENODX_GRAPHICS_WHITE_NITS             shader_injection.graphics_white_nits
#define RENODX_SWAP_CHAIN_OUTPUT_PRESET        shader_injection.swap_chain_output_preset
#define RENODX_TONE_MAP_EXPOSURE               shader_injection.tone_map_exposure
#define RENODX_TONE_MAP_HIGHLIGHTS             shader_injection.tone_map_highlights
#define RENODX_TONE_MAP_SHADOWS                shader_injection.tone_map_shadows
#define RENODX_TONE_MAP_CONTRAST               shader_injection.tone_map_contrast
#define RENODX_TONE_MAP_SATURATION             shader_injection.tone_map_saturation
#define RENODX_TONE_MAP_HIGHLIGHT_SATURATION   shader_injection.tone_map_highlight_saturation
#define RENODX_PSYCHOV_CONE_RESPONSE           shader_injection.psychov_cone_response
#define RENODX_PSYCHOV_EXPOSURE_MATCH          shader_injection.psychov_exposure_match
#define RENODX_PSYCHOV_VANILLA_SLOPE           shader_injection.psychov_vanilla_slope
#define RENODX_LUT_STRENGTH                    shader_injection.lut_strength
#define RENODX_LUT_SCALING                     shader_injection.lut_scaling
#define RENODX_COLOR_VOLUME_MODE               shader_injection.color_volume_mode
#define RENODX_COLOR_VOLUME_STRENGTH           shader_injection.color_volume_strength
#define RENODX_WIDE_PIPELINE_MODE              shader_injection.wide_pipeline_mode
#define RENODX_WIDE_SCENE_VALID                shader_injection.wide_scene_valid
#define RENODX_FINAL_INPUT_KIND                shader_injection.wide_scene_valid
#endif

// The native final blit samples the composite through an sRGB SRV. Float clones
// cannot expose an sRGB view, so the scene shader stores the same sRGB-shaped
// carrier that native UI draws produce and the proxy performs the lost decode.
#define RENODX_GAMMA_CORRECTION                   GAMMA_CORRECTION_NONE
#define RENODX_INTERMEDIATE_SCALING                (100.f / RENODX_GRAPHICS_WHITE_NITS)
#define RENODX_INTERMEDIATE_ENCODING               ENCODING_SRGB
#define RENODX_INTERMEDIATE_COLOR_SPACE            color::convert::COLOR_SPACE_BT709
#define RENODX_SWAP_CHAIN_DECODING                 ENCODING_SRGB
#define RENODX_SWAP_CHAIN_DECODING_COLOR_SPACE     color::convert::COLOR_SPACE_BT709
#define RENODX_SWAP_CHAIN_GAMMA_CORRECTION         GAMMA_CORRECTION_NONE
#define RENODX_SWAP_CHAIN_SCALING_NITS             RENODX_GRAPHICS_WHITE_NITS

#include "../../shaders/renodx.hlsl"
#endif

#endif  // SRC_GAMES_DYINGLIGHT2_SHARED_H_
