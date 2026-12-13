#include "../../../src/games/dyinglight2/color_volume.hlsli"
#include "../../../src/games/dyinglight2/wide_gamut_common.hlsli"

RWStructuredBuffer<uint> failure_mask : register(u0);

bool EqualBits(float3 a, float3 b) {
  return all(asuint(a) == asuint(b));
}

bool IsFinite(float3 value) {
  return !any(isnan(value)) && !any(isinf(value));
}

float3 HueSweepSource(uint degrees, float chroma) {
  const float angle = (float)degrees * 0.0174532925199433f;
  const float3 phase = float3(
      0.f,
      -2.0943951023931955f,
      2.0943951023931955f);
  const float3 boundary = 0.5f + 0.5f * cos(angle.xxx + phase);
  const float luminance = renodx::color::y::from::BT709(boundary);
  float3 color = lerp(luminance.xxx, boundary, chroma);
  color *= 10.f / max(renodx::color::y::from::BT709(color), 1e-6f);
  return color;
}

float2 HueDirection(float3 signed_bt709) {
  const float3 weighted_lms = max(
      mul(
          renodx::color::macleod_boynton::BT709_TO_LMS_WEIGHTED_MAT,
          signed_bt709),
      0.f);
  const float3 mb =
      renodx::color::macleod_boynton::from::WeightedLMS(weighted_lms);
  const float2 direction = mb.xy
      - renodx::color::gamut::CIE1702WhiteChromaticity();
  return direction * rsqrt(max(dot(direction, direction), 1e-20f));
}

float3 ApplyColorVolume(
    float3 color,
    float output_preset,
    float tone_map_type,
    float peak_nits,
    float mode,
    float strength) {
  return DyingLight2ExpandColorVolume(
      color,
      output_preset,
      tone_map_type,
      peak_nits,
      203.f,
      mode,
      strength);
}

[numthreads(64, 1, 1)]
void main(uint3 dispatch_thread_id : SV_DispatchThreadID) {
  const uint sample_index = dispatch_thread_id.x;
  if (sample_index >= 360u) return;

  uint failures = 0u;
  if (sample_index == 0u) {
  const float3 identity_color = float3(2.f, 0.5f, 0.125f);

  if (!EqualBits(
          ApplyColorVolume(identity_color, 1.f, 6.f, 1000.f, 0.f, 1.f),
          identity_color)) {
    failures |= 1u << 0u;
  }
  if (!EqualBits(
          ApplyColorVolume(identity_color, 0.f, 6.f, 1000.f, 2.f, 1.f),
          identity_color)) {
    failures |= 1u << 1u;
  }
  if (!EqualBits(
          ApplyColorVolume(identity_color, 1.f, 0.f, 1000.f, 2.f, 1.f),
          identity_color)) {
    failures |= 1u << 2u;
  }
  if (!EqualBits(
          ApplyColorVolume(identity_color, 1.f, 6.f, 0.f, 2.f, 1.f),
          identity_color)) {
    failures |= 1u << 3u;
  }
  if (!EqualBits(
          ApplyColorVolume(identity_color, 1.f, 6.f, 1000.f, 2.f, 0.f),
          identity_color)) {
    failures |= 1u << 16u;
  }

  const float3 round_trip_samples[8] = {
    float3(0.f, 0.f, 0.f),
    float3(0.18f, 0.18f, 0.18f),
    float3(1.f, 0.f, 0.f),
    float3(0.f, 1.f, 0.f),
    float3(0.f, 0.f, 1.f),
    float3(4.f, -1.f, 0.25f),
    float3(-2.f, 3.f, 0.5f),
    float3(64.f, 1.f, -0.125f),
  };
  [unroll]
  for (uint index = 0u; index < 8u; ++index) {
    const float3 source = round_trip_samples[index];
    const float3 bt2020 = DyingLight2LinearBt2020FromBt709(source);
    const float3 round_trip = DyingLight2LinearBt709FromBt2020(bt2020);
    if (!IsFinite(bt2020) || !IsFinite(round_trip)
        || max(abs(round_trip.x - source.x),
               max(abs(round_trip.y - source.y),
                   abs(round_trip.z - source.z))) > 2e-5f) {
      failures |= 1u << 24u;
    }
    const float source_y = renodx::color::y::from::BT709(source);
    const float converted_y = DyingLight2Bt2020Luminance(bt2020);
    if (abs(converted_y - source_y)
        > max(abs(source_y), 1e-5f) * 0.001f) {
      failures |= 1u << 25u;
    }
  }

  const float3 d65_bt2020 = DyingLight2LinearBt2020FromBt709(0.18f.xxx);
  if (max(abs(d65_bt2020.x - d65_bt2020.y),
          abs(d65_bt2020.y - d65_bt2020.z)) > 2e-5f) {
    failures |= 1u << 26u;
  }

  const float3 bounded_bt2020 = DyingLight2BoundPhysicalBt2020(
      float3(-1.f, 12.f, asfloat(0x7f800000u)),
      10.f);
  if (!IsFinite(bounded_bt2020)
      || min(bounded_bt2020.x,
             min(bounded_bt2020.y, bounded_bt2020.z)) < 0.f
      || max(bounded_bt2020.x,
             max(bounded_bt2020.y, bounded_bt2020.z)) > 10.00001f) {
    failures |= 1u << 27u;
  }

  const float3 game_white_threshold_red = float3(
      2.03f / 0.2126390059f,
      0.f,
      0.f);
  if (!EqualBits(
          ApplyColorVolume(
              game_white_threshold_red,
              1.f,
              6.f,
              1000.f,
              1.f,
              1.f),
          game_white_threshold_red)) {
    failures |= 1u << 4u;
  }

  const float3 sdr_red = float3(1.f, 0.f, 0.f);
  if (EqualBits(
          ApplyColorVolume(sdr_red, 1.f, 6.f, 1000.f, 2.f, 1.f),
          sdr_red)) {
    failures |= 1u << 5u;
  }

  // A high-range mapper primary is outside both target triangles and therefore
  // gives an unambiguous containment oracle for the selected envelope.
  const float3 volume_red = float3(10.f, 0.f, 0.f);
  const float3 mapped_p3_red = ApplyColorVolume(
      volume_red, 1.f, 6.f, 1000.f, 2.f, 1.f);
  const float3 mapped_bt2020_red = ApplyColorVolume(
      volume_red, 1.f, 6.f, 1000.f, 4.f, 1.f);
  const float3 mapped_bt2020_target =
      renodx::color::bt2020::from::BT709(mapped_bt2020_red);
  if (EqualBits(mapped_p3_red, mapped_bt2020_red)) {
    failures |= 1u << 28u;
  }
  if (!IsFinite(mapped_bt2020_red)
      || min(mapped_bt2020_target.x,
             min(mapped_bt2020_target.y, mapped_bt2020_target.z)) < -2e-4f) {
    failures |= 1u << 30u;
  }
  if (abs(renodx::color::y::from::BT709(mapped_bt2020_red)
          - renodx::color::y::from::BT709(volume_red)) > 5e-4f
      || dot(HueDirection(volume_red), HueDirection(mapped_bt2020_red))
             < 0.99999f) {
    failures |= 1u << 29u;
  }

  const float3 near_black_red = float3(0.001f, 0.f, 0.f);
  if (!EqualBits(
          ApplyColorVolume(
              near_black_red,
              1.f,
              6.f,
              1000.f,
              2.f,
              1.f),
          near_black_red)) {
    failures |= 1u << 6u;
  }

  const float3 one_nit_red = float3(
      0.01f / 0.2126390059f,
      0.f,
      0.f);
  if (EqualBits(
          ApplyColorVolume(
              one_nit_red,
              1.f,
              6.f,
              1000.f,
              2.f,
              1.f),
          one_nit_red)) {
    failures |= 1u << 14u;
  }

  const float3 highlight_full_threshold_red = float3(
      5.f / 0.2126390059f,
      0.f,
      0.f);
  if (!EqualBits(
          ApplyColorVolume(
              highlight_full_threshold_red,
              1.f,
              6.f,
              1000.f,
              1.f,
              1.f),
          ApplyColorVolume(
              highlight_full_threshold_red,
              1.f,
              6.f,
              1000.f,
              2.f,
              1.f))) {
    failures |= 1u << 15u;
  }

  const float nan_value = asfloat(0x7fc00000u);
  const float infinity = asfloat(0x7f800000u);
  const float3 extreme_result = ApplyColorVolume(
      float3(nan_value, infinity, -infinity),
      1.f,
      6.f,
      1000.f,
      2.f,
      1.f);
  if (!IsFinite(extreme_result)) {
    failures |= 1u << 7u;
  }

  const float3 bright_colors[6] = {
    float3(10.f, 0.f, 0.f),
    float3(0.f, 10.f, 0.f),
    float3(0.f, 0.f, 10.f),
    float3(10.f, 10.f, 0.f),
    float3(10.f, 0.f, 10.f),
    float3(0.f, 10.f, 10.f),
  };
  bool found_outside_bt709 = false;
  [unroll]
  for (uint i = 0u; i < 6u; ++i) {
    const float3 source = bright_colors[i];
    const float3 mapped = ApplyColorVolume(
        source,
        1.f,
        6.f,
        1000.f,
        1.f,
        1.f);
    const float3 mapped_again = ApplyColorVolume(
        source,
        1.f,
        6.f,
        1000.f,
        1.f,
        1.f);
    const float source_y = renodx::color::y::from::BT709(source);
    const float mapped_y = renodx::color::y::from::BT709(mapped);
    const float3 display_p3 = mul(
        renodx::color::BT709_TO_DISPLAYP3_MAT,
        mapped);

    if (!IsFinite(mapped) || !EqualBits(mapped, mapped_again)) {
      failures |= 1u << 8u;
    }
    if (abs(mapped_y - source_y) > max(source_y, 1e-5f) * 5e-4f) {
      failures |= 1u << 9u;
    }
    if (dot(HueDirection(source), HueDirection(mapped)) < 0.99999f) {
      failures |= 1u << 10u;
    }
    if (min(display_p3.x, min(display_p3.y, display_p3.z)) < -2e-4f) {
      failures |= 1u << 11u;
    }
    found_outside_bt709 = found_outside_bt709
        || min(mapped.x, min(mapped.y, mapped.z)) < -1e-4f;
  }
  if (!found_outside_bt709) {
    failures |= 1u << 12u;
  }

  const float3 neutral = 10.f.xxx;
  const float3 mapped_neutral = ApplyColorVolume(
      neutral,
      1.f,
      6.f,
      1000.f,
      2.f,
      1.f);
  if (max(
          abs(mapped_neutral.x - mapped_neutral.y),
          abs(mapped_neutral.y - mapped_neutral.z)) > 1e-5f) {
    failures |= 1u << 13u;
  }

  const float3 sub_black_green = float3(
      0.f,
      0.099f / 100.f / 0.7151686788f,
      0.f);
  if (!EqualBits(
          ApplyColorVolume(
              sub_black_green,
              1.f,
              6.f,
              1000.f,
              2.f,
              1.f),
          sub_black_green)) {
    failures |= 1u << 22u;
  }
  const float3 sub_game_blue = float3(
      0.f,
      0.f,
      202.9f / 100.f / 0.0721923154f);
  if (!EqualBits(
          ApplyColorVolume(
              sub_game_blue,
              1.f,
              6.f,
              1000.f,
              1.f,
              1.f),
          sub_game_blue)) {
    failures |= 1u << 23u;
  }
  }

  bool full_chroma_escaped_bt709 = false;
    [unroll]
    for (uint chroma_index = 0u; chroma_index < 3u; ++chroma_index) {
      const float chroma = (float)(chroma_index + 1u) / 3.f;
      const float3 source = HueSweepSource(sample_index, chroma);
      const float3 mapped = ApplyColorVolume(
          source,
          1.f,
          6.f,
          1000.f,
          1.f,
          1.f);
      const float3 display_p3 = mul(
          renodx::color::BT709_TO_DISPLAYP3_MAT,
          mapped);
      if (!IsFinite(mapped)) failures |= 1u << 17u;
      if (dot(HueDirection(source), HueDirection(mapped))
          < 0.9999984769f) {
        failures |= 1u << 18u;
      }
      const float source_y = renodx::color::y::from::BT709(source);
      const float mapped_y = renodx::color::y::from::BT709(mapped);
      if (abs(mapped_y - source_y) > max(source_y, 1e-5f) * 0.001f) {
        failures |= 1u << 19u;
      }
      if (min(display_p3.x, min(display_p3.y, display_p3.z)) < -1e-5f) {
        failures |= 1u << 20u;
      }
      if (chroma_index == 2u) {
        full_chroma_escaped_bt709 =
            min(mapped.x, min(mapped.y, mapped.z)) < -1e-5f;
      }
    }
  if (full_chroma_escaped_bt709) failures |= 1u << 31u;

  failure_mask[sample_index] = failures;
}
