#define RENODX_PEAK_WHITE_NITS             1000.f
#define RENODX_DIFFUSE_WHITE_NITS          203.f
#define RENODX_GRAPHICS_WHITE_NITS         203.f
#define RENODX_GAMMA_CORRECTION            0.f
#define RENODX_INTERMEDIATE_SCALING         (100.f / 203.f)
#define RENODX_INTERMEDIATE_ENCODING        1.f
#define RENODX_INTERMEDIATE_COLOR_SPACE     0.f
#define RENODX_SWAP_CHAIN_DECODING          1.f
#define RENODX_SWAP_CHAIN_DECODING_COLOR_SPACE 0.f
#define RENODX_SWAP_CHAIN_GAMMA_CORRECTION  0.f
#define RENODX_SWAP_CHAIN_SCALING_NITS      203.f
#define RENODX_SWAP_CHAIN_OUTPUT_PRESET     1.f

#include "../../../src/shaders/renodx.hlsl"
#include "../../../src/games/dyinglight2/output_bridge.hlsli"

RWStructuredBuffer<float4> encoded_samples : register(u0);

[numthreads(8, 1, 1)]
void main(uint3 dispatch_thread_id : SV_DispatchThreadID) {
  const uint index = dispatch_thread_id.x;
  const float sample_nits[3] = {100.f, 203.f, 1000.f};
  float3 carrier;
  if (index < 3u) {
    carrier = renodx::draw::EncodeColor(
        (sample_nits[index] / RENODX_GRAPHICS_WHITE_NITS).xxx,
        renodx::draw::ENCODING_SRGB);
  } else if (index < 5u) {
    const float3 signed_bt709 = mul(
        renodx::color::DISPLAYP3_TO_BT709_MAT,
        float3(1.f, 0.f, 0.f));
    carrier = renodx::draw::EncodeColor(
        signed_bt709 * (100.f / RENODX_GRAPHICS_WHITE_NITS),
        renodx::draw::ENCODING_SRGB);
    if (index == 4u) carrier = abs(carrier);
  } else if (index == 5u) {
    carrier = renodx::draw::EncodeColor(
        0.5f.xxx,
        renodx::draw::ENCODING_SRGB);
  } else if (index == 6u) {
    // Native R8 sRGB sampling has already decoded this value in hardware.
    carrier = 0.5f.xxx;
  } else {
    // The float carrier stores the same value in its sRGB-shaped domain.
    carrier = renodx::draw::EncodeColor(
        0.5f.xxx,
        renodx::draw::ENCODING_SRGB);
  }
  const float exponent = index == 5u ? 2.f : index >= 3u ? 1.25f : 1.f;
  const float carrier_alpha_sample = index >= 6u
                                         ? 1.f
                                         : 0.31415927f;
  const float final_input_kind = index == 7u ? 1.f : 0.f;
  const float3 display_linear = DyingLight2ResolveFinalInput(
      carrier,
      exponent.xxx,
      DyingLight2UsesEncodedFloatCarrier(
          final_input_kind,
          carrier_alpha_sample));
  renodx::draw::Config output_config = renodx::draw::BuildConfig();
  output_config.swap_chain_decoding = renodx::draw::ENCODING_NONE;
  encoded_samples[index] = float4(
      renodx::draw::SwapChainPass(
          display_linear,
          dispatch_thread_id.xy,
          output_config),
      1.f);
}
