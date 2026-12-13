#ifndef SRC_GAMES_DYINGLIGHT2_TONEMAPPER_REFERENCE_HLSLI_
#define SRC_GAMES_DYINGLIGHT2_TONEMAPPER_REFERENCE_HLSLI_

// Steam build 24811796, shader 0x3E36DA5B. Runtime b0 tuples were captured
// losslessly through an R8 byte-pack probe. They are not constant: the menu
// capture used 401194C9 3E2E8AAD 3FD898F2 3F4CDBDD 3E0FA098, while gameplay
// used 401147AE 3E2E147B 3FD851EC 3F4CCCCD 3E0F5C29. Production therefore
// derives the PsychoV anchor and local cone slope from the active b0 tuple and
// transports them through the proven-unused alpha sideband of the float
// pre-tone carrier. The captured constants below are test oracles only.
// Original DXBC SHA-256:
// 45669D2E2080FDB9B9F9ED6F2CF1036226A2FD07C6410E6C9499F96A99C83840
// Menu capture PNG SHA-256:
// 16A4C75D89CDE5B4DFDD79325A29368B47EB837C429F90B2302B038F1EC51083
// Gameplay capture PNG SHA-256:
// 29687C0E2119D27277328BED1CE7886B572B01E4BF1EA2FA5F3C67A4A9E218ED
// Second-cold-start post-Color-Grading capture PNG SHA-256 (same gameplay
// tuple): 95E0BB43AD135255DC4BE52CCA103AA7CCA3A15BD7AFA1BBFB84E9CDD6957D44
// A second Color-Grading selection also retained the gameplay tuple; PNG
// SHA-256: E5230D760D5818CA2B57B049DD896E70CB8A0ED5C0212CA18C2BD7FC478EC730
// Frame Generation Off retained the same tuple; PNG SHA-256:
// 548F7AD5D78D53B82ADAF2353EA91AB537CD833F2D59A5C810757B25859CA0D3
static const float DYINGLIGHT2_FILMIC_INPUT_SCALE = 0.600000024f;
static const float DYINGLIGHT2_FILMIC_REFERENCE_GRAY = 0.18f;
static const float DYINGLIGHT2_FILMIC_REFERENCE_MARKER = -3.f;

static const float4 DYINGLIGHT2_FILMIC_MENU_ABCD = float4(
    2.2747061252593994f,
    0.17045088112354279f,
    1.6921675205230713f,
    0.8002298474311829f);
static const float DYINGLIGHT2_FILMIC_MENU_E = 0.14026105403900146f;
static const float4 DYINGLIGHT2_FILMIC_GAMEPLAY_ABCD = float4(
    2.2699999809265137f,
    0.17000000178813934f,
    1.690000057220459f,
    0.800000011920929f);
static const float DYINGLIGHT2_FILMIC_GAMEPLAY_E = 0.14000000059604645f;

float DyingLight2EvalFilmicNeutral(
    float x,
    float4 coefficients_abcd,
    float coefficient_e) {
  const float y = max(x, 0.f) * DYINGLIGHT2_FILMIC_INPUT_SCALE;
  const float numerator =
      (coefficients_abcd.x * y + coefficients_abcd.y) * y;
  const float denominator =
      y * (coefficients_abcd.z * y + coefficients_abcd.w)
      + coefficient_e;
  return numerator / max(denominator, 0.000001f);
}

float DyingLight2FilmicNeutralDerivative(
    float x,
    float4 coefficients_abcd,
    float coefficient_e) {
  const float y = max(x, 0.f) * DYINGLIGHT2_FILMIC_INPUT_SCALE;
  const float numerator =
      coefficients_abcd.x * y * y + coefficients_abcd.y * y;
  const float denominator =
      coefficients_abcd.z * y * y + coefficients_abcd.w * y
      + coefficient_e;
  const float numerator_derivative =
      2.f * coefficients_abcd.x * y + coefficients_abcd.y;
  const float denominator_derivative =
      2.f * coefficients_abcd.z * y + coefficients_abcd.w;
  return DYINGLIGHT2_FILMIC_INPUT_SCALE
      * (numerator_derivative * denominator
         - numerator * denominator_derivative)
      / max(denominator * denominator, 0.000001f);
}

float DyingLight2SolveFilmicNeutral(
    float output,
    float4 coefficients_abcd,
    float coefficient_e) {
  const float a = coefficients_abcd.x - output * coefficients_abcd.z;
  const float b = coefficients_abcd.y - output * coefficients_abcd.w;
  const float c = -output * coefficient_e;
  const float discriminant = max(b * b - 4.f * a * c, 0.f);
  const float y = (-b + sqrt(discriminant))
                  / max(2.f * a, 0.000001f);
  return y / DYINGLIGHT2_FILMIC_INPUT_SCALE;
}

float3 DyingLight2BuildFilmicReference(
    float4 coefficients_abcd,
    float coefficient_e) {
  const float anchor_input = DyingLight2SolveFilmicNeutral(
      DYINGLIGHT2_FILMIC_REFERENCE_GRAY,
      coefficients_abcd,
      coefficient_e);
  const float anchor_output = DyingLight2EvalFilmicNeutral(
      anchor_input,
      coefficients_abcd,
      coefficient_e);
  const float derivative = DyingLight2FilmicNeutralDerivative(
      anchor_input,
      coefficients_abcd,
      coefficient_e);
  const float local_slope = anchor_input * max(derivative, 0.f)
      / max(anchor_output, 0.000001f);
  return float3(anchor_input, anchor_output, max(local_slope, 0.f));
}

float DyingLight2EvalRationalExposureNeutral(
    float x,
    float4 coefficients_abcd) {
  const float safe_x = max(x, 0.f);
  const float numerator =
      safe_x * (coefficients_abcd.x * safe_x + coefficients_abcd.z);
  const float denominator =
      coefficients_abcd.y * safe_x + coefficients_abcd.w;
  return numerator / max(denominator, 0.000001f);
}

float DyingLight2RationalExposureNeutralDerivative(
    float x,
    float4 coefficients_abcd) {
  const float safe_x = max(x, 0.f);
  const float numerator =
      coefficients_abcd.x * safe_x * safe_x
      + coefficients_abcd.z * safe_x;
  const float denominator =
      coefficients_abcd.y * safe_x + coefficients_abcd.w;
  const float numerator_derivative =
      2.f * coefficients_abcd.x * safe_x + coefficients_abcd.z;
  return (numerator_derivative * denominator
          - numerator * coefficients_abcd.y)
      / max(denominator * denominator, 0.000001f);
}

float DyingLight2SolveRationalExposureNeutral(
    float output,
    float4 coefficients_abcd) {
  const float a = coefficients_abcd.x;
  const float b =
      coefficients_abcd.z - output * coefficients_abcd.y;
  const float c = -output * coefficients_abcd.w;
  const float discriminant = max(b * b - 4.f * a * c, 0.f);
  return (-b + sqrt(discriminant)) / max(2.f * a, 0.000001f);
}

float3 DyingLight2BuildRationalExposureReference(
    float4 coefficients_abcd) {
  const float anchor_input = DyingLight2SolveRationalExposureNeutral(
      DYINGLIGHT2_FILMIC_REFERENCE_GRAY,
      coefficients_abcd);
  const float anchor_output = DyingLight2EvalRationalExposureNeutral(
      anchor_input,
      coefficients_abcd);
  const float derivative = DyingLight2RationalExposureNeutralDerivative(
      anchor_input,
      coefficients_abcd);
  const float local_slope = anchor_input * max(derivative, 0.f)
      / max(anchor_output, 0.000001f);
  return float3(anchor_input, anchor_output, max(local_slope, 0.f));
}

#endif  // SRC_GAMES_DYINGLIGHT2_TONEMAPPER_REFERENCE_HLSLI_
