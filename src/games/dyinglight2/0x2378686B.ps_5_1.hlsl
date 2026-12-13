#include "./shared.h"
#include "./tonemapper_reference.hlsli"

Texture2D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0) {
  float4 cb0[1];
}

void main(
    float4 v0 : SV_POSITION0,
    linear noperspective float2 v1 : TEXCOORD0,
    out float4 o0 : SV_TARGET0) {
  const float exposure = t1.SampleLevel(s0_s, float2(0.f, 0.f), 0.f).x;
  const float4 source = t0.SampleLevel(s0_s, v1.xy, 0.f);
  const float3 exposed = source.rgb * exposure;
  o0.a = source.a;

  const bool custom_hdr =
      RENODX_TONE_MAP_TYPE != DYINGLIGHT2_TONEMAP_VANILLA;
  [branch] if (custom_hdr) {
    const float3 reference = DyingLight2BuildRationalExposureReference(cb0[0]);
    const bool valid_reference = reference.x > 0.01f
        && reference.x < 16.f
        && abs(reference.y - DYINGLIGHT2_FILMIC_REFERENCE_GRAY) <= 0.001f
        && reference.z > 0.01f
        && reference.z < 4.f
        && !any(isnan(reference))
        && !any(isinf(reference));
    if (valid_reference) {
      // Preserve the game's sampled eye-adaptation exposure. The rational
      // luminance scale below is this writer's destructive SDR mapping.
      o0.rgb = exposed;
      const uint2 pixel = (uint2)v0.xy;
      if (pixel.y == 0u && pixel.x < 3u) {
        o0.a = pixel.x == 0u
            ? reference.x
            : pixel.x == 1u
                ? reference.z
                : DYINGLIGHT2_FILMIC_REFERENCE_MARKER;
      }
      return;
    }
  }

  const float luminance = dot(
      float3(0.212500006f, 0.715399981f, 0.0720999986f),
      exposed);
  const float2 numerator_denominator =
      luminance * cb0[0].xy + cb0[0].zw;
  o0.rgb = exposed
      * (numerator_denominator.x / numerator_denominator.y);
}
