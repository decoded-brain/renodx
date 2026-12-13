#ifndef DYINGLIGHT2_MATH_VARIANT
#error DYINGLIGHT2_MATH_VARIANT must select a mapper from 0 through 6.
#endif

cbuffer PsychoVControls : register(b0) {
  float4 psychov_controls;
}

#define DYINGLIGHT2_COMPILED_TONE_MAP_TYPE      DYINGLIGHT2_MATH_VARIANT
#define DYINGLIGHT2_MAPPER_BRIDGE_ONLY          1
#define RENODX_TONE_MAP_TYPE                    ((float)DYINGLIGHT2_MATH_VARIANT)
#define RENODX_PEAK_WHITE_NITS                  1000.f
#define RENODX_DIFFUSE_WHITE_NITS               203.f
#define RENODX_GRAPHICS_WHITE_NITS              203.f
#define RENODX_SWAP_CHAIN_OUTPUT_PRESET         DYINGLIGHT2_OUTPUT_HDR10
#define RENODX_TONE_MAP_EXPOSURE                1.f
#define RENODX_TONE_MAP_HIGHLIGHTS              1.f
#define RENODX_TONE_MAP_SHADOWS                 1.f
#define RENODX_TONE_MAP_CONTRAST                1.f
#define RENODX_TONE_MAP_SATURATION              1.f
#define RENODX_TONE_MAP_HIGHLIGHT_SATURATION    1.f
#define RENODX_PSYCHOV_CONE_RESPONSE            psychov_controls.x
#define RENODX_PSYCHOV_EXPOSURE_MATCH           psychov_controls.y
#define RENODX_PSYCHOV_VANILLA_SLOPE            psychov_controls.z
#define RENODX_LUT_STRENGTH                     1.f
#define RENODX_LUT_SCALING                      0.f

#include "../../../src/games/dyinglight2/tonemapper_common.hlsli"

StructuredBuffer<float4> input_samples : register(t0);
RWStructuredBuffer<float4> output_samples : register(u0);

float3 SanitizeInput(float3 color) {
  color = renodx::math::ZeroNaN(color);
  color.x = isinf(color.x)
      ? (color.x < 0.f ? -65504.f : 65504.f)
      : color.x;
  color.y = isinf(color.y)
      ? (color.y < 0.f ? -65504.f : 65504.f)
      : color.y;
  color.z = isinf(color.z)
      ? (color.z < 0.f ? -65504.f : 65504.f)
      : color.z;
  return color;
}

float3 EvaluateMapper(float3 input_color) {
  input_color = SanitizeInput(input_color);
  const float3 captured_reference = DyingLight2BuildFilmicReference(
      DYINGLIGHT2_FILMIC_GAMEPLAY_ABCD,
      DYINGLIGHT2_FILMIC_GAMEPLAY_E);
  const float3 vanilla_reference = DyingLight2ResolvePsychoVReference(
      captured_reference.x,
      captured_reference.y,
      captured_reference.z);
  const float3 neutral_sdr = saturate(input_color);
  const float3 mapped = DyingLight2ToneMapScene(
      input_color,
      neutral_sdr,
      neutral_sdr,
      vanilla_reference,
      psychov_controls.w < 0.5f);
  if (psychov_controls.w >= 0.5f) return mapped;
  return renodx::color::bt2020::from::BT709(
      renodx::math::ZeroNaN(mapped));
}

[numthreads(64, 1, 1)]
void main(uint3 dispatch_thread_id : SV_DispatchThreadID) {
  const uint index = dispatch_thread_id.x;
  output_samples[index] = float4(
      EvaluateMapper(input_samples[index].xyz),
      1.f);
}
