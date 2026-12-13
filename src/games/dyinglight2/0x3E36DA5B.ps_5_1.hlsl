#include "./shared.h"
#include "./tonemapper_reference.hlsli"

Texture2D<float4> t1 : register(t1);
Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0) {
  float4 cb0[2];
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
    const uint2 pixel = (uint2)v0.xy;
    const float3 reference = DyingLight2BuildFilmicReference(
        cb0[0],
        cb0[1].x);
    const bool valid_reference = reference.x > 0.01f
        && reference.x < 1.f
        && abs(reference.y - DYINGLIGHT2_FILMIC_REFERENCE_GRAY) <= 0.001f
        && reference.z > 0.01f
        && reference.z < 4.f
        && !any(isnan(reference))
        && !any(isinf(reference));
    if (valid_reference) {
      // Preserve the sampled eye-adaptation exposure. The fixed 0.6 scale,
      // rational filmic curve, and saturate below are the destructive SDR map.
      o0.rgb = exposed;
      if (pixel.y == 0u && pixel.x < 3u) {
        // The source is R11G11B10_FLOAT, so native alpha is always one. The only
        // downstream RGB consumer ignores alpha, the optional grade overlay and
        // lens flare preserve destination alpha, and the tone pass writes one.
        // Carry the frame-current reference through RGBA16F instead of guessing
        // a static curve.
        o0.a = pixel.x == 0u
            ? reference.x
            : pixel.x == 1u
                ? reference.z
                : DYINGLIGHT2_FILMIC_REFERENCE_MARKER;
      }
      return;
    }
  }

  const float3 curve_input = 0.600000024f * exposed;
  const float3 numerator =
      (cb0[0].xxx * curve_input + cb0[0].yyy) * curve_input;
  const float3 denominator =
      curve_input * (cb0[0].zzz * curve_input + cb0[0].www)
      + cb0[1].xxx;
  o0.rgb = saturate(numerator / denominator);
}
