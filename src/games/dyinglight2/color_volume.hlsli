#ifndef SRC_GAMES_DYINGLIGHT2_COLOR_VOLUME_HLSLI_
#define SRC_GAMES_DYINGLIGHT2_COLOR_VOLUME_HLSLI_

#include "./shared.h"
#include "../../shaders/renodx.hlsl"

static const float DYINGLIGHT2_COLOR_VOLUME_REFERENCE_NITS = 100.f;
static const float DYINGLIGHT2_COLOR_VOLUME_BLACK_GUARD_NITS = 0.1f;
static const float DYINGLIGHT2_COLOR_VOLUME_FULL_SCENE_NITS = 1.f;

static const float3x3 DYINGLIGHT2_DISPLAYP3_TO_LMS_WEIGHTED_MAT =
    mul(
        renodx::color::macleod_boynton::XYZ_TO_LMS_WEIGHTED_MAT,
        renodx::color::DISPLAYP3_TO_XYZ_MAT);

float3 DyingLight2ExpandColorVolume(
    float3 signed_bt709,
    float output_preset,
    float tone_map_type,
    float peak_nits,
    float diffuse_nits,
    float color_volume_mode,
    float color_volume_strength) {
  const bool target_bt2020 =
      color_volume_mode > DYINGLIGHT2_COLOR_VOLUME_FULL_SCENE;
  const float expansion_mode = target_bt2020
      ? color_volume_mode - DYINGLIGHT2_COLOR_VOLUME_BT2020_OFFSET
      : color_volume_mode;

  // Off, SDR, Vanilla, and an unbound/invalid injection must remain exact
  // pass-through paths. In particular, do not sanitize before these exits.
  if (expansion_mode < 0.5f
      || !(color_volume_strength > 0.f)
      || output_preset < 0.5f
      || tone_map_type < 0.5f
      || peak_nits < 48.f
      || peak_nits > 4000.f
      || !(diffuse_nits > 0.f)
      || !(peak_nits > diffuse_nits)) {
    return signed_bt709;
  }

  float3 finite_bt709 = renodx::math::ZeroNaN(signed_bt709);
  finite_bt709 = renodx::math::Select(
      isinf(finite_bt709),
      renodx::math::CopySign(65504.f.xxx, finite_bt709),
      finite_bt709);
  const float signal_relative = max(
      renodx::color::y::from::BT709(finite_bt709),
      0.f);
  const float signal_nits = signal_relative
      * DYINGLIGHT2_COLOR_VOLUME_REFERENCE_NITS;
  const bool finite_signal = !isnan(signal_nits) && !isinf(signal_nits);
  const float channel_max = max(
      finite_bt709.x,
      max(finite_bt709.y, finite_bt709.z));
  const float channel_min = min(
      finite_bt709.x,
      min(finite_bt709.y, finite_bt709.z));
  const float maximum_magnitude = max(
      abs(finite_bt709.x),
      max(abs(finite_bt709.y), abs(finite_bt709.z)));
  if (finite_signal
      && channel_max - channel_min
             <= max(maximum_magnitude * 1e-6f, 1e-7f)) {
    return signed_bt709;
  }

  float luminance_weight = 0.f;
  if (expansion_mode >= 1.5f) {
    if (finite_signal
        && signal_relative
               <= DYINGLIGHT2_COLOR_VOLUME_BLACK_GUARD_NITS
                      / DYINGLIGHT2_COLOR_VOLUME_REFERENCE_NITS) {
      return signed_bt709;
    }
    const float normalized = saturate(
        (signal_nits - DYINGLIGHT2_COLOR_VOLUME_BLACK_GUARD_NITS)
        / (DYINGLIGHT2_COLOR_VOLUME_FULL_SCENE_NITS
           - DYINGLIGHT2_COLOR_VOLUME_BLACK_GUARD_NITS));
    luminance_weight = normalized * normalized * (3.f - 2.f * normalized);
  } else {
    if (finite_signal
        && signal_relative
               <= diffuse_nits
                      / DYINGLIGHT2_COLOR_VOLUME_REFERENCE_NITS) {
      return signed_bt709;
    }
    const float full_expansion_nits = min(
        peak_nits,
        max(diffuse_nits * 2.f, peak_nits * 0.5f));
    const float normalized = saturate(
        (signal_nits - diffuse_nits)
        / max(full_expansion_nits - diffuse_nits, 1.f));
    luminance_weight = normalized * normalized * (3.f - 2.f * normalized);
  }

  // The float carrier stores wide-gamut colors as signed linear BT.709. First
  // remove only observer-invalid BT.2020-negative components, retaining the
  // signed BT.709 representation needed by the native sRGB-shaped carrier.
  float3 bounded_bt2020 = max(
      renodx::color::bt2020::from::BT709(finite_bt709),
      0.f);
  float3 bounded_bt709 = renodx::color::bt709::from::BT2020(bounded_bt2020);
  const float source_y = max(
      renodx::color::y::from::BT709(bounded_bt709),
      0.f);
  if (!(source_y > renodx::color::gamut::EPSILON)) {
    return 0.f;
  }

  const float3 source_weighted_lms = max(
      mul(
          renodx::color::macleod_boynton::BT709_TO_LMS_WEIGHTED_MAT,
          bounded_bt709),
      0.f);
  const float3 source_mb =
      renodx::color::macleod_boynton::from::WeightedLMS(
          source_weighted_lms);
  const float2 white_mb =
      renodx::color::gamut::CIE1702WhiteChromaticity();
  const float2 direction = source_mb.xy - white_mb;
  if (dot(direction, direction)
      <= renodx::color::gamut::MB_NEAR_WHITE_EPSILON) {
    return bounded_bt709;
  }

  float2 bt709_r;
  float2 bt709_g;
  float2 bt709_b;
  renodx::color::gamut::MakeRGBTriangleInMBWeighted(
      renodx::color::macleod_boynton::BT709_TO_LMS_WEIGHTED_MAT,
      bt709_r,
      bt709_g,
      bt709_b);
  float2 target_r;
  float2 target_g;
  float2 target_b;
  if (target_bt2020) {
    renodx::color::gamut::MakeRGBTriangleInMBWeighted(
        renodx::color::macleod_boynton::BT2020_TO_LMS_WEIGHTED_MAT,
        target_r,
        target_g,
        target_b);
  } else {
    renodx::color::gamut::MakeRGBTriangleInMBWeighted(
        DYINGLIGHT2_DISPLAYP3_TO_LMS_WEIGHTED_MAT,
        target_r,
        target_g,
        target_b);
  }

  bool has_bt709_boundary;
  const float bt709_boundary_scale =
      renodx::color::gamut::RayMaxT_RGBTriangleInMB(
          white_mb,
          direction,
          bt709_r,
          bt709_g,
          bt709_b,
          has_bt709_boundary);
  bool has_target_boundary;
  const float target_boundary_scale =
      renodx::color::gamut::RayMaxT_RGBTriangleInMB(
          white_mb,
          direction,
          target_r,
          target_g,
          target_b,
          has_target_boundary);
  if (!has_bt709_boundary
      || !has_target_boundary
      || !(bt709_boundary_scale > 0.f)
      || !(target_boundary_scale > 0.f)) {
    return bounded_bt709;
  }

  const float source_purity = saturate(
      rcp(max(bt709_boundary_scale, 1.f)));
  const float expansion_weight = saturate(color_volume_strength)
      * luminance_weight
      * source_purity
      * source_purity;
  if (!(expansion_weight > 0.f)) {
    return signed_bt709;
  }

  float radial_scale = 1.f;
  if (bt709_boundary_scale >= 1.f) {
    const float full_expansion_scale = max(
        target_boundary_scale / bt709_boundary_scale,
        1.f);
    radial_scale = lerp(1.f, full_expansion_scale, expansion_weight);
  }
  // Do not double-expand a mapper result that is already outside BT.709, but
  // always keep an enabled result inside the selected target envelope.
  radial_scale = min(radial_scale, target_boundary_scale);

  const float2 mapped_mb = white_mb + direction * radial_scale;
  float3 mapped_bt709 = mul(
      renodx::color::macleod_boynton::LMS_WEIGHTED_TO_BT709_MAT,
      renodx::color::macleod_boynton::WeightedLMSFromMacleodBoynton(
          mapped_mb,
          source_mb.z));
  float mapped_y = renodx::color::y::from::BT709(mapped_bt709);
  if (!(mapped_y > renodx::color::gamut::EPSILON)) {
    return bounded_bt709;
  }
  mapped_bt709 *= source_y / mapped_y;

  // Remove only numerical lower-plane error at the selected target boundary,
  // then restore CIE Y. Uniform rescaling does not change chromaticity/gamut.
  if (target_bt2020) {
    mapped_bt709 = renodx::color::bt709::from::BT2020(max(
        renodx::color::bt2020::from::BT709(mapped_bt709),
        0.f));
  } else {
    mapped_bt709 = mul(
        renodx::color::DISPLAYP3_TO_BT709_MAT,
        max(
            mul(renodx::color::BT709_TO_DISPLAYP3_MAT, mapped_bt709),
            0.f));
  }
  mapped_y = renodx::color::y::from::BT709(mapped_bt709);
  mapped_bt709 *= renodx::math::DivideSafe(
      source_y,
      mapped_y,
      1.f);

  mapped_bt709 = renodx::math::ZeroNaN(mapped_bt709);
  return renodx::math::Select(
      isinf(mapped_bt709),
      renodx::math::CopySign(65504.f.xxx, mapped_bt709),
      mapped_bt709);
}

#endif  // SRC_GAMES_DYINGLIGHT2_COLOR_VOLUME_HLSLI_
