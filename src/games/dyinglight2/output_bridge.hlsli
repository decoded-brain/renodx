#ifndef SRC_GAMES_DYINGLIGHT2_OUTPUT_BRIDGE_HLSLI_
#define SRC_GAMES_DYINGLIGHT2_OUTPUT_BRIDGE_HLSLI_

float3 DyingLight2ApplyNativeFinalExponent(
    float3 color,
    float3 exponent) {
  float3 resolved = abs(color);
  [branch] if (any(exponent != 1.f)) {
    resolved = exp2(exponent * log2(resolved));
  }
  return resolved;
}

float3 DyingLight2DecodeCarrierAndApplyFinalExponent(
    float3 encoded_carrier,
    float3 exponent) {
  // Steam build 24811796 was captured in active gameplay with b0[0].x exactly
  // 1.0f (byte pack 00 00 80 3F). Evidence PNG SHA-256:
  // 70F2E3AECDBD1688F053D82A18FE586EF114D93ECAAC7B584D3EADED815158DA.
  // That supported-build contract keeps scene/UI nits independent and leaves
  // the upstream Display-P3 chromaticity unchanged. Keep the native exponent
  // ordering here so any future build must be recaptured instead of guessed.
  const float3 display_linear = renodx::draw::DecodeColor(
      encoded_carrier,
      renodx::draw::ENCODING_SRGB);
  float3 resolved = display_linear;
  [branch] if (any(exponent != 1.f)) {
    resolved = renodx::math::SignPow(display_linear, exponent);
  }
  return resolved;
}

float3 DyingLight2ResolveFinalInput(
    float3 sampled_color,
    float3 exponent,
    bool encoded_float_carrier) {
  float3 resolved = 0.f;
  [branch] if (encoded_float_carrier) {
    resolved = DyingLight2DecodeCarrierAndApplyFinalExponent(
        sampled_color,
        exponent);
  }
  else {
    resolved = DyingLight2ApplyNativeFinalExponent(sampled_color, exponent);
  }
  return resolved;
}

bool DyingLight2UsesEncodedFloatCarrier(
    float final_input_kind,
    float alpha_sample) {
  return final_input_kind >= 0.5f
         || alpha_sample < 0.999f;
}

#endif  // SRC_GAMES_DYINGLIGHT2_OUTPUT_BRIDGE_HLSLI_
