#ifndef SRC_GAMES_DYINGLIGHT2_WIDE_GAMUT_COMMON_HLSLI_
#define SRC_GAMES_DYINGLIGHT2_WIDE_GAMUT_COMMON_HLSLI_

#include "../../shaders/renodx.hlsl"

static const float3 DYINGLIGHT2_BT2020_LUMINANCE_WEIGHTS = float3(
    0.262700212f,
    0.677998072f,
    0.059301716f);

float3 DyingLight2SanitizeLinearColor(float3 color) {
  color = renodx::math::ZeroNaN(color);
  return renodx::math::Select(
      isinf(color),
      renodx::math::CopySign(65504.f.xxx, color),
      color);
}

float3 DyingLight2LinearBt2020FromBt709(float3 linear_bt709) {
  return renodx::color::bt2020::from::BT709(
      DyingLight2SanitizeLinearColor(linear_bt709));
}

float3 DyingLight2LinearBt709FromBt2020(float3 linear_bt2020) {
  return renodx::color::bt709::from::BT2020(
      DyingLight2SanitizeLinearColor(linear_bt2020));
}

float DyingLight2Bt2020Luminance(float3 linear_bt2020) {
  return dot(linear_bt2020, DYINGLIGHT2_BT2020_LUMINANCE_WEIGHTS);
}

float3 DyingLight2BoundPhysicalBt2020(
    float3 linear_bt2020,
    float peak_relative) {
  float3 bounded = max(DyingLight2SanitizeLinearColor(linear_bt2020), 0.f);
  const float safe_peak = max(peak_relative, 0.000001f);
  const float maximum = max(bounded.x, max(bounded.y, bounded.z));
  bounded *= min(1.f, safe_peak / max(maximum, safe_peak));
  return bounded;
}

#endif  // SRC_GAMES_DYINGLIGHT2_WIDE_GAMUT_COMMON_HLSLI_
