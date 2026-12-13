#include "./shared.h"
#include "./output_bridge.hlsli"

Texture2D<float4> t0 : register(t0);
SamplerState s0_s : register(s0);

cbuffer cb0 : register(b0) {
  float4 cb0[1];
}

void main(
    float4 v0 : SV_POSITION0,
    linear noperspective float2 v1 : TEXCOORD0,
    out float4 o0 : SV_TARGET0) {
  float4 color = t0.SampleLevel(s0_s, v1.xy, 0);
  // Full-screen menus can overwrite every carrier alpha marker. The injected
  // cbuffer flag follows the verified graded-carrier lifecycle without adding
  // a descriptor root parameter; local alpha remains a transition fail-safe.
  const bool encoded_float_carrier = DyingLight2UsesEncodedFloatCarrier(
      RENODX_FINAL_INPUT_KIND,
      color.a);
  // RGBA16F carriers are still sRGB-shaped and need the lost hardware decode;
  // native R8 loading/video arrived through an sRGB SRV and is already linear.
  color.rgb = DyingLight2ResolveFinalInput(
      color.rgb,
      cb0[0].xxx,
      encoded_float_carrier);
  renodx::draw::Config output_config = renodx::draw::BuildConfig();
  output_config.swap_chain_decoding = renodx::draw::ENCODING_NONE;
  o0 = float4(
      renodx::draw::SwapChainPass(color.rgb, v0.xy, output_config),
      1.f);
}
