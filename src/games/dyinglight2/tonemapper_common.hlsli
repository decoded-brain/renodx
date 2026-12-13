#ifndef SRC_GAMES_DYINGLIGHT2_TONEMAPPER_COMMON_HLSLI_
#define SRC_GAMES_DYINGLIGHT2_TONEMAPPER_COMMON_HLSLI_

#include "./shared.h"
#include "./tonemapper_reference.hlsli"
#include "./color_volume.hlsli"

#ifndef DYINGLIGHT2_COMPILED_TONE_MAP_TYPE
#error DYINGLIGHT2_COMPILED_TONE_MAP_TYPE must select one shipping mapper.
#endif

#ifndef DYINGLIGHT2_USE_PRE_TONE_CLONE
#define DYINGLIGHT2_USE_PRE_TONE_CLONE 0
#endif

#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 1
#include "../../shaders/tonemap/psychov/test17.hlsl"
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 2
#include "../../shaders/tonemap/psychov/test22.hlsl"
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 3
#include "./psychov_test24.hlsli"
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 4
#include "../../shaders/tonemap/neutwo.hlsl"
#include "./psychov_test25.hlsli"
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 5
#include "./psychov_test30.hlsli"
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 6
#include "../../shaders/tonemap/reno_drt.hlsl"
#endif

// P24, P25, and the P25 NRG shim are pinned to RenoDX commit 4f0a278d.
// Their normalized SHA-256 values are, respectively:
// FE71577D87665B76DB7E0DBCEC9B920530036A86B35715B2AEF24F52615CCFF1
// 3DFFEDCA8D6953A275574B1CC58D19C89C8F96CC38DF9BF7D48AADA1FE5D6A10
// F6CB5AC90CF0BE7E2D79C05EAD73694FF7364B502FCBE359484B40405D9A1C7B
// The NRG hash is reconstructed with its original DISHONORED2 include guard.
// P30 derives from supplied source raw SHA-256
// 01E075AB1E9FD79469E160FCD05F54277DE8B47C76CC3C4A425E4DAA7F164F58;
// its normalized original SHA-256 is
// 5C20BD6A89A8281678553E302C9DAB23FDA185C325DA167E2292C7A34A2A0BAF.

#if !defined(DYINGLIGHT2_MAPPER_BRIDGE_ONLY)
Texture2D<float4> t3 : register(t3);
Texture2D<float4> t2 : register(t2);
Texture3D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
#if DYINGLIGHT2_USE_PRE_TONE_CLONE
Texture2D<float4> renodx_pre_tone : register(t0, space50);
#endif

SamplerState s2_s : register(s2);
SamplerState s1_s : register(s1);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0) {
  float4 cb0[3];
}

#define cmp -
#endif

static const float DYINGLIGHT2_REFERENCE_GRAY = 0.18f;

float3 DyingLight2ApplyUserGrade(float3 color) {
  color *= max(RENODX_TONE_MAP_EXPOSURE, 0.f);
  float source_luminance = max(
      renodx::color::y::from::BT709(color),
      0.f);
  float target_luminance = source_luminance;

  if (RENODX_TONE_MAP_HIGHLIGHTS != 1.f) {
    target_luminance = renodx::color::grade::Highlights(
        target_luminance,
        RENODX_TONE_MAP_HIGHLIGHTS,
        DYINGLIGHT2_REFERENCE_GRAY);
  }
  if (RENODX_TONE_MAP_SHADOWS != 1.f) {
    target_luminance = renodx::color::grade::Shadows(
        target_luminance,
        RENODX_TONE_MAP_SHADOWS,
        DYINGLIGHT2_REFERENCE_GRAY);
  }
  if (RENODX_TONE_MAP_CONTRAST != 1.f) {
    target_luminance = renodx::color::grade::ContrastSafe(
        target_luminance,
        RENODX_TONE_MAP_CONTRAST,
        DYINGLIGHT2_REFERENCE_GRAY);
  }

  color *= renodx::math::DivideSafe(
      target_luminance,
      source_luminance,
      source_luminance == 0.f ? 0.f : 1.f);
  if (RENODX_TONE_MAP_SATURATION != 1.f) {
    color = renodx::color::grade::Saturation(
        color,
        RENODX_TONE_MAP_SATURATION);
  }
  return color;
}

float3 DyingLight2ResolvePsychoVReference(
    float captured_anchor_input,
    float captured_anchor_output,
    float captured_local_slope) {
  const float match_strength = saturate(RENODX_PSYCHOV_EXPOSURE_MATCH);
  const float exposure_match_gain = lerp(
      1.f,
      renodx::math::DivideSafe(
          max(captured_anchor_output, 0.000001f),
          max(captured_anchor_input, 0.000001f),
          1.f),
      match_strength);
  return float3(
      exposure_match_gain,
      lerp(
          DYINGLIGHT2_REFERENCE_GRAY,
          max(captured_anchor_output, 0.000001f),
          match_strength),
      max(captured_local_slope, 0.f));
}

float3 DyingLight2BoundToBt2020(float3 signed_bt709, float peak_relative) {
  float3 bt2020 = renodx::color::bt2020::from::BT709(
      renodx::math::ZeroNaN(signed_bt709));
  bt2020 = max(bt2020, 0.f);
  const float safe_peak = max(peak_relative, 0.000001f);
  const float maximum = max(bt2020.x, max(bt2020.y, bt2020.z));
  bt2020 *= min(1.f, safe_peak / max(maximum, safe_peak));
  return renodx::color::bt709::from::BT2020(bt2020);
}

float3 DyingLight2ApplyHighlightSaturation(
    float3 bt709,
    float peak_relative) {
  if (RENODX_TONE_MAP_HIGHLIGHT_SATURATION == 1.f) return bt709;

  float luminance = max(renodx::color::y::from::BT709(bt709), 0.f);
  float weight = smoothstep(
      1.f,
      max(peak_relative, 1.000001f),
      luminance);
  float3 adjusted = renodx::color::grade::Saturation(
      bt709,
      RENODX_TONE_MAP_HIGHLIGHT_SATURATION);
  return lerp(bt709, adjusted, weight);
}

float3 DyingLight2MatchPsychoVExposure(
    float3 psychov_bt709,
    float3 graded_sdr) {
  const float match_strength = saturate(RENODX_PSYCHOV_EXPOSURE_MATCH);
  if (match_strength == 0.f) return psychov_bt709;

  const float psychov_luminance = max(
      renodx::color::y::from::BT709(psychov_bt709),
      0.f);
  const float vanilla_luminance = max(
      renodx::color::y::from::BT709(graded_sdr),
      0.f);
  const float distance_from_midgray = abs(log2(
      max(vanilla_luminance, 0.000001f)
      / DYINGLIGHT2_REFERENCE_GRAY));
  const float midtone_weight = saturate(1.f - distance_from_midgray * 0.5f);
  const float exposure_gain = clamp(
      renodx::math::DivideSafe(
          vanilla_luminance,
          psychov_luminance,
          1.f),
      0.25f,
      4.f);
  return psychov_bt709 * lerp(
      1.f,
      exposure_gain,
      match_strength * midtone_weight);
}

float3 DyingLight2ToneMapScene(
    float3 untonemapped,
    float3 neutral_sdr,
    float3 graded_sdr,
    float3 vanilla_reference,
    bool finalize_output = true) {
  float game_to_reference = RENODX_DIFFUSE_WHITE_NITS / 100.f;

#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 0
  // Preserve the original implicit R8 UNORM clamp after the exact native LUT,
  // white-balance, saturation, and presentation path.
  if (!finalize_output) return graded_sdr;
  return saturate(graded_sdr) * game_to_reference;
#else
  float3 graded_untonemapped = renodx::tonemap::UpgradeToneMap(
      untonemapped,
      neutral_sdr,
      graded_sdr,
      saturate(RENODX_LUT_SCALING),
      0.f);
  float peak_relative = max(
      RENODX_PEAK_WHITE_NITS / max(RENODX_DIFFUSE_WHITE_NITS, 1.f),
      1.f);

#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE >= 1 && DYINGLIGHT2_COMPILED_TONE_MAP_TYPE <= 5
  graded_untonemapped *= vanilla_reference.x;
  float cone_response = max(RENODX_PSYCHOV_CONE_RESPONSE, 0.f)
      * lerp(
          1.f,
          vanilla_reference.z,
          saturate(RENODX_PSYCHOV_VANILLA_SLOPE));
  float3 display_bt709;

#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 1
  display_bt709 = renodx::tonemap::psychov::psychotm_test17(
      graded_untonemapped, peak_relative,
      RENODX_TONE_MAP_EXPOSURE,
      RENODX_TONE_MAP_HIGHLIGHTS,
      RENODX_TONE_MAP_SHADOWS,
      RENODX_TONE_MAP_CONTRAST,
      RENODX_TONE_MAP_SATURATION,
      1.f, 100.f, 1.f, 1.f, 0,
      cone_response,
      vanilla_reference.y.xxx,
      vanilla_reference.y.xxx,
      1.f, 1, 1.f);
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 2
  display_bt709 = renodx::tonemap::psychov::psychotm_test22(
      graded_untonemapped, peak_relative,
      RENODX_TONE_MAP_EXPOSURE,
      RENODX_TONE_MAP_HIGHLIGHTS,
      RENODX_TONE_MAP_SHADOWS,
      RENODX_TONE_MAP_CONTRAST,
      RENODX_TONE_MAP_SATURATION,
      1.f, 100.f, 1.f, 1.f, 0,
      cone_response,
      vanilla_reference.y.xxx,
      vanilla_reference.y.xxx,
      1.f, 1, 1.f, 1.f);
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 3
  display_bt709 = renodx::tonemap::psychov::psychotm_test24(
      graded_untonemapped, peak_relative,
      RENODX_TONE_MAP_EXPOSURE,
      RENODX_TONE_MAP_HIGHLIGHTS,
      RENODX_TONE_MAP_SHADOWS,
      RENODX_TONE_MAP_CONTRAST,
      RENODX_TONE_MAP_SATURATION,
      1.f, 100.f, 1.f, 1.f, 0,
      cone_response,
      vanilla_reference.y.xxx,
      vanilla_reference.y.xxx,
      1.f, 1, 1.f, 1.f,
      RENODX_TONE_MAP_HIGHLIGHT_SATURATION,
      0.f);
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 4
  display_bt709 = renodx::tonemap::psychov::psychotm_test25(
      graded_untonemapped, peak_relative,
      RENODX_TONE_MAP_EXPOSURE,
      RENODX_TONE_MAP_HIGHLIGHTS,
      RENODX_TONE_MAP_SHADOWS,
      RENODX_TONE_MAP_CONTRAST,
      RENODX_TONE_MAP_SATURATION,
      1.f, 100.f, 1.f, 1.f, 0,
      cone_response,
      vanilla_reference.y.xxx,
      vanilla_reference.y.xxx,
      1.f, 1, 1.f, 0.f);
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 5
  display_bt709 = renodx::tonemap::psychov::psychotm_test30(
      graded_untonemapped, peak_relative,
      RENODX_TONE_MAP_EXPOSURE,
      RENODX_TONE_MAP_HIGHLIGHTS,
      RENODX_TONE_MAP_SHADOWS,
      RENODX_TONE_MAP_CONTRAST,
      RENODX_TONE_MAP_SATURATION,
      1.f, 100.f, 1.f, 1.f, 0,
      cone_response,
      vanilla_reference.y.xxx,
      vanilla_reference.y.xxx,
      1.f, 1, 1.f,
      0.f);
#endif

  display_bt709 = DyingLight2MatchPsychoVExposure(
      display_bt709,
      graded_sdr);
  if (!finalize_output) return display_bt709;
#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE != 3
  // P24 consumes this public control inside its pinned mapper implementation.
  // Apply the common post-map control only to mapper variants without that
  // native parameter so every PsychoV mode applies Highlight Saturation once.
  display_bt709 = DyingLight2ApplyHighlightSaturation(
      display_bt709,
      peak_relative);
#endif
  return DyingLight2BoundToBt2020(display_bt709, peak_relative)
      * game_to_reference;
#elif DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 6
  renodx::tonemap::renodrt::Config config =
      renodx::tonemap::renodrt::config::Create();
  config.nits_peak = RENODX_PEAK_WHITE_NITS;
  config.mid_gray_value = DYINGLIGHT2_REFERENCE_GRAY;
  config.mid_gray_nits = DYINGLIGHT2_REFERENCE_GRAY
      * RENODX_DIFFUSE_WHITE_NITS;
  config.exposure = RENODX_TONE_MAP_EXPOSURE;
  config.highlights = RENODX_TONE_MAP_HIGHLIGHTS;
  config.shadows = RENODX_TONE_MAP_SHADOWS;
  config.contrast = RENODX_TONE_MAP_CONTRAST;
  config.saturation = RENODX_TONE_MAP_SATURATION;
  config.dechroma = 0.f;
  config.blowout = -(RENODX_TONE_MAP_HIGHLIGHT_SATURATION - 1.f);
  config.flare = 0.f;
  config.hue_correction_strength = 1.f;
  config.tone_map_method =
      renodx::tonemap::renodrt::config::tone_map_method::DANIELE;
  config.working_color_space =
      renodx::color::convert::COLOR_SPACE_BT709;
  config.clamp_color_space =
      renodx::color::convert::COLOR_SPACE_BT2020;
  config.clamp_peak =
      renodx::color::convert::COLOR_SPACE_BT2020;
  config.scaling_method =
      renodx::tonemap::renodrt::config::scaling_method::LUMINANCE;
  // RenoDRT clamps in physical BT.2020 and then returns its signed BT.709
  // representation. Preserve negative BT.709 components: they encode valid
  // colors outside BT.709 for the Display-P3 expansion and float carrier.
  return renodx::tonemap::renodrt::BT709(graded_untonemapped, config);
#endif
#endif
}

#if !defined(DYINGLIGHT2_MAPPER_BRIDGE_ONLY)
void main(
    float4 v0 : SV_POSITION0,
    float4 v1 : TEXCOORD0,
    float4 v2 : TEXCOORD1,
    float4 v3 : TEXCOORD2,
    out float4 o0 : SV_TARGET0) {
  float4 r0, r1, r2, r3;
  uint4 bitmask, uiDest;
  float4 fDest;

#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE >= 1 && DYINGLIGHT2_COMPILED_TONE_MAP_TYPE <= 6
#if DYINGLIGHT2_USE_PRE_TONE_CLONE
  const float captured_anchor_input = renodx_pre_tone.Load(
      int3(0, 0, 0)).a;
  const float captured_local_slope = renodx_pre_tone.Load(
      int3(1, 0, 0)).a;
  const float captured_reference_marker = renodx_pre_tone.Load(
      int3(2, 0, 0)).a;
#else
  const float captured_anchor_input = t0.Load(int3(0, 0, 0)).a;
  const float captured_local_slope = t0.Load(int3(1, 0, 0)).a;
  const float captured_reference_marker = t0.Load(int3(2, 0, 0)).a;
#endif
  const bool has_current_reference_marker =
      abs(captured_reference_marker - DYINGLIGHT2_FILMIC_REFERENCE_MARKER)
              <= 0.001f;
#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE <= 5
  const float reference_gray_encoded =
      DYINGLIGHT2_REFERENCE_GRAY <= 0.00313080009f
          ? 12.9200001f * DYINGLIGHT2_REFERENCE_GRAY
          : 1.05499995f
                  * pow(DYINGLIGHT2_REFERENCE_GRAY, 0.416666657f)
              - 0.0549999997f;
  const float3 reference_lut_encoded = t1.SampleLevel(
      s1_s,
      (reference_gray_encoded * 0.96875f + 0.015625f).xxx,
      0.f).xyz;
  const float3 reference_lut_linear = renodx::math::Select(
      reference_lut_encoded <= 0.0404499993f,
      reference_lut_encoded * 0.0773993805f,
      pow(
          abs(reference_lut_encoded * 0.947867274f
              + 0.0521326996f),
          2.4000001f));
  const float captured_anchor_output = max(
      dot(reference_lut_linear, float3(0.212599993f, 0.715200007f, 0.0722000003f)),
      0.000001f);
  const bool has_valid_psychov_reference = has_current_reference_marker
      && captured_anchor_input > 0.01f
      && captured_anchor_input < 1.f
      && captured_local_slope > 0.01f
      && captured_local_slope < 4.f
      && !isnan(captured_anchor_input)
      && !isinf(captured_anchor_input)
      && !isnan(captured_local_slope)
      && !isinf(captured_local_slope);
  const float3 vanilla_reference = DyingLight2ResolvePsychoVReference(
      captured_anchor_input,
      captured_anchor_output,
      captured_local_slope);
#else
  const bool has_valid_psychov_reference = has_current_reference_marker;
  const float3 vanilla_reference = 0.f;
#endif
#else
  const bool has_valid_psychov_reference = true;
  const float3 vanilla_reference = 0.f;
#endif
  const bool has_valid_injection = has_valid_psychov_reference;

  r0.xyzw = t2.Sample(s2_s, v2.xy).xyzw;
  r0.xyzw = r0.xyzw * float4(2,2,2,2) + float4(-1,-1,-1,-1);
  r1.xyzw = t3.Sample(s2_s, v2.zw).xyzw;
  r0.xyzw = r1.xyzw * float4(2,2,2,2) + r0.xyzw;
  r0.xyzw = cb0[1].zzzz + r0.xyzw;
  r0.xyzw = frac(r0.xyzw);
  r0.xyzw = r0.xyzw * float4(2,2,2,2) + float4(-1,-1,-1,-1);
  r0.xyzw = saturate(abs(r0.xyzw) * float4(5,5,5,5) + float4(-1,-1,-1,-1));
  r0.xyzw = float4(1,1,1,1) + -r0.xyzw;
  r0.xyzw = r0.xyzw * cb0[1].wwww + cb0[1].xxxx;
  r0.xyz = r0.xyz + -r0.www;
  r0.xyz = cb0[1].yyy * r0.xyz + r0.www;
  r1.xy = -abs(v3.zw) * abs(v3.zw) + float2(1,1);
  r0.w = saturate(-r1.x * r1.y + 1);
  r0.w = r0.w * 1.5 + -0.5;
  r0.w = max(0, r0.w);
  r1.xyzw = -v3.xyxy + v1.xyzw;
  r1.xyzw = r0.wwww * r1.xyzw + v3.xyxy;
#if DYINGLIGHT2_USE_PRE_TONE_CLONE
  r2.x = renodx_pre_tone.SampleLevel(s0_s, r1.xy, 0).x;
  r2.z = renodx_pre_tone.SampleLevel(s0_s, r1.zw, 0).z;
  const uint2 pixel_position = (uint2)v0.xy;
  r2.y = renodx_pre_tone.Load(int3(pixel_position, 0)).y;
#else
  r2.x = t0.SampleLevel(s0_s, r1.xy, 0).x;
  r2.z = t0.SampleLevel(s0_s, r1.zw, 0).z;
  const uint2 pixel_position = (uint2)v0.xy;
  r2.y = t0.Load(int3(pixel_position, 0)).y;
#endif
  r0.w = saturate(dot(float3(0.212500006,0.715399981,0.0720999986), r2.xyz));
  r0.w = sqrt(r0.w);
  r0.w = sqrt(r0.w);
  r0.xyz = r0.xyz * r0.www;
  r1.xyz = r0.xyz * r0.xyz;
  r0.xyz = cmp(r0.xyz >= float3(0,0,0));
  r0.xyz = r0.xyz ? r1.xyz : -r1.xyz;
  const float3 untonemapped = r0.xyz + r2.xyz;
  const float3 native_clipped = saturate(untonemapped);
#if DYINGLIGHT2_COMPILED_TONE_MAP_TYPE == 0
  const float3 neutral_sdr = native_clipped;
#else
  // The native hard clip remains the byte-faithful fallback, but it is not a
  // safe HDR grade reference: saturated highlights have already lost hue and
  // channel ratios. Custom mappers compress the same raw signal into a neutral
  // SDR proxy before the game's unchanged LUT and post-grade path.
  const float3 neutral_sdr = has_valid_injection
      ? renodx::tonemap::renodrt::NeutralSDR(untonemapped)
      : native_clipped;
#endif
  r0.xyz = neutral_sdr;
  r1.xyz = log2(r0.xyz);
  r1.xyz = float3(0.416666657,0.416666657,0.416666657) * r1.xyz;
  r1.xyz = exp2(r1.xyz);
  r1.xyz = r1.xyz * float3(1.05499995,1.05499995,1.05499995) + float3(-0.0549999997,-0.0549999997,-0.0549999997);
  r2.xyz = float3(12.9200001,12.9200001,12.9200001) * r0.xyz;
  r0.xyz = cmp(float3(0.00313080009,0.00313080009,0.00313080009) >= r0.xyz);
  r0.xyz = r0.xyz ? r2.xyz : r1.xyz;
  r0.xyz = r0.xyz * float3(0.96875,0.96875,0.96875) + float3(0.015625,0.015625,0.015625);
  r0.xyz = t1.SampleLevel(s1_s, r0.xyz, 0).xyz;
  r1.xyz = r0.xyz * float3(0.947867274,0.947867274,0.947867274) + float3(0.0521326996,0.0521326996,0.0521326996);
  r1.xyz = log2(abs(r1.xyz));
  r1.xyz = float3(2.4000001,2.4000001,2.4000001) * r1.xyz;
  r1.xyz = exp2(r1.xyz);
  r2.xyz = float3(0.0773993805,0.0773993805,0.0773993805) * r0.xyz;
  r0.xyz = cmp(float3(0.0404499993,0.0404499993,0.0404499993) >= r0.xyz);
  r0.xyz = r0.xyz ? r2.xyz : r1.xyz;
  if (has_valid_injection) {
    r0.xyz = lerp(
        neutral_sdr,
        r0.xyz,
        saturate(RENODX_LUT_STRENGTH));
  }
  r0.w = dot(r0.xyz, float3(0.212599993,0.715200007,0.0722000003));
  r1.x = -1000 + cb0[2].y;
  r1.x = saturate(-0.00100000005 * r1.x);
  r1.y = r1.x * -2 + 3;
  r1.x = r1.x * r1.x;
  r1.x = r1.y * r1.x;
  r1.y = cmp(6500 >= cb0[2].y);
  r2.xyz = r1.yyy ? float3(0,1669.58032,2575.28271) : float3(-2666.34741,-2173.10132,2575.28271);
  r2.xyz = cb0[2].yyy + r2.xyz;
  r3.xyz = r1.yyy ? float3(0,-2902.19556,-8257.7998) : float3(1745.04248,1216.61682,-8257.7998);
  r1.yzw = r1.yyy ? float3(1,1.33026743,1.89937544) : float3(0.509953916,0.703812003,1.89937544);
  r2.xyz = r3.xyz / r2.xyz;
  r1.yzw = saturate(r2.xyz + r1.yzw);
  r2.xyz = float3(1,1,1) + -r1.yzw;
  r1.xyz = r1.xxx * r2.xyz + r1.yzw;
  r1.xyz = r1.xyz * r0.xyz;
  r1.w = dot(r1.xyz, float3(0.212599993,0.715200007,0.0722000003));
  r1.w = max(9.99999975e-005, r1.w);
  r0.w = r0.w / r1.w;
  r1.xyz = r1.xyz * r0.www;
  r0.w = cmp(cb0[2].y != 6500.000000);
  r0.xyz = r0.www ? r1.xyz : r0.xyz;
  r1.xyz = saturate(r0.xyz);
  r2.xyz = r1.xyz * float3(-2,-2,-2) + float3(3,3,3);
  r1.xyz = r1.xyz * r1.xyz;
  r1.xyz = r2.xyz * r1.xyz + -r0.xyz;
  r0.xyz = cb0[0].www * r1.xyz + r0.xyz;
  r0.w = saturate(dot(float3(0.212500006,0.715399981,0.0720999986), r0.xyz));
  r0.xyz = r0.xyz + -r0.www;
  r0.xyz = cb0[2].xxx * r0.xyz + r0.www;
  const bool outside_view = any(cb0[0].yx < abs(v3.wz));
  r1.xyz = outside_view ? float3(0,0,0) : r0.xyz;
  r0.w = cmp(0 < cb0[0].z);
  o0.xyz = r0.www ? r1.xyz : r0.xyz;
  o0.w = 1;

  [branch] if (!has_valid_injection) return;

  o0.xyz = DyingLight2ToneMapScene(
      untonemapped,
      neutral_sdr,
      o0.xyz,
      vanilla_reference);
  o0.xyz = DyingLight2ExpandColorVolume(
      o0.xyz,
      RENODX_SWAP_CHAIN_OUTPUT_PRESET,
      DYINGLIGHT2_COMPILED_TONE_MAP_TYPE,
      RENODX_PEAK_WHITE_NITS,
      RENODX_DIFFUSE_WHITE_NITS,
      RENODX_COLOR_VOLUME_MODE,
      RENODX_COLOR_VOLUME_STRENGTH);
  o0.xyz = renodx::draw::RenderIntermediatePass(o0.xyz);
  o0.w = DYINGLIGHT2_FINAL_CARRIER_MARKER;
}
#endif

#endif  // SRC_GAMES_DYINGLIGHT2_TONEMAPPER_COMMON_HLSLI_
