#ifndef SRC_SPACE_MARINE_2_COMMON_H_
#define SRC_SPACE_MARINE_2_COMMON_H_
#include "./shared.h"
#include "../../shaders/tonemap/psychov/test30.hlsl"

static const float DEFAULT_BRIGHTNESS = 0.f; // 50%
static const float DEFAULT_CONTRAST = 1.f;   // 50%
static const float DEFAULT_GAMMA = 1.f;

float3 LutToneMap(float3 untonemapped, float3 lutOutput) {
  float3 final = renodx::color::srgb::DecodeSafe(lutOutput);

  if (RENODX_TONE_MAP_TYPE >= 4.f) {
    float3 graded = renodx::draw::ComputeUntonemappedGraded(untonemapped, final);
    float peak = RENODX_PEAK_WHITE_NITS / RENODX_DIFFUSE_WHITE_NITS;
    // The output anchor must stay below peak even when peak is below reference white.
    float anchor_out = min(0.18f, peak * 0.5f);
    // shortcut: neutral anchors until the game's native curve is measured.
    float3 mapped;
    if (RENODX_TONE_MAP_TYPE == 4.f) {
      mapped = renodx::tonemap::psychov::psychotm_test17(
          graded, peak,
          RENODX_TONE_MAP_EXPOSURE,
          RENODX_TONE_MAP_HIGHLIGHTS,
          RENODX_TONE_MAP_SHADOWS,
          RENODX_TONE_MAP_CONTRAST,
          RENODX_TONE_MAP_SATURATION,
          1.f, 100.f, 1.f, 1.f, 0,
          SPACEMARINE2_CONE_RESPONSE,
          0.18f.xxx, anchor_out.xxx);
    } else if (RENODX_TONE_MAP_TYPE == 5.f) {
      mapped = renodx::tonemap::psychov::psychotm_test22(
          graded, peak,
          RENODX_TONE_MAP_EXPOSURE,
          RENODX_TONE_MAP_HIGHLIGHTS,
          RENODX_TONE_MAP_SHADOWS,
          RENODX_TONE_MAP_CONTRAST,
          RENODX_TONE_MAP_SATURATION,
          1.f, 100.f, 1.f, 1.f, 0,
          SPACEMARINE2_CONE_RESPONSE,
          0.18f.xxx, anchor_out.xxx);
    } else {
      mapped = renodx::tonemap::psychov::psychotm_test30(
          graded, peak,
          RENODX_TONE_MAP_EXPOSURE,
          RENODX_TONE_MAP_HIGHLIGHTS,
          RENODX_TONE_MAP_SHADOWS,
          max(RENODX_TONE_MAP_CONTRAST, 1e-6f),  // PsychoV-30 divides purity by contrast.
          RENODX_TONE_MAP_SATURATION,
          1.f, 100.f, 1.f, 1.f, 0,
          SPACEMARINE2_CONE_RESPONSE,
          0.18f.xxx, anchor_out.xxx);
    }
    // Match RenoDRT's display bounds without clipping valid signed BT.709 colors.
    float3 bounded = clamp(renodx::color::bt2020::from::BT709(mapped), 0.f, peak);
    return renodx::color::bt709::from::BT2020(bounded);
  }

  if (RENODX_TONE_MAP_TYPE) {
    final = renodx::draw::ToneMapPass(untonemapped.rgb, final);
  }

  return final;
}

#endif // SRC_SPACE_MARINE_2_COMMON_H_
