#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

#include "dlss/dlss_policy.hpp"
#include "dlss/temporal_mode_state.hpp"
#include "temporal/temporal_contract.hpp"

namespace dlss = renodx::games::doom2016::effects::dlss;

namespace {

int failures = 0;

void Expect(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++failures;
}

dlss::FrameEligibility EligibleFrame() {
  return {
      .mode = dlss::Mode::kDlaa,
      .shader_crc =
          renodx::games::doom2016::effects::supported_build::
              kTemporalPixelShaderCrc,
      .render_width = 3440u,
      .render_height = 1440u,
      .output_width = 3440u,
      .output_height = 1440u,
      .verification_bits = dlss::kRequiredVerificationBits,
      .ngx_available = true,
      .feature_available = true,
  };
}

void TestPersistedModeParsing() {
  Expect(dlss::ParsePersistedMode(0.f) == dlss::Mode::kNative,
         "zero must select Native");
  Expect(dlss::ParsePersistedMode(1.f) == dlss::Mode::kDlaa,
         "one must select DLAA");
  for (float invalid : {
           -1.f,
           0.5f,
           2.f,
           std::numeric_limits<float>::quiet_NaN(),
           std::numeric_limits<float>::infinity(),
       }) {
    Expect(dlss::ParsePersistedMode(invalid) == dlss::Mode::kNative,
           "invalid or legacy mode must normalize to Native");
  }
}

void TestPresetPolicy() {
  Expect(dlss::ParsePersistedPreset(0.f) == dlss::Preset::kK,
         "zero must select preset K");
  Expect(dlss::ParsePersistedPreset(1.f) == dlss::Preset::kL,
         "one must select preset L");
  Expect(dlss::ParsePersistedPreset(2.f) == dlss::Preset::kM,
         "two must select preset M");
  for (float invalid : {
           -1.f,
           0.5f,
           3.f,
           std::numeric_limits<float>::quiet_NaN(),
           std::numeric_limits<float>::infinity(),
       }) {
    Expect(dlss::ParsePersistedPreset(invalid) == dlss::Preset::kK,
           "invalid preset must normalize to K");
  }
  Expect(dlss::NgxPresetValue(dlss::Preset::kK) == 11u
             && dlss::NgxPresetValue(dlss::Preset::kL) == 12u
             && dlss::NgxPresetValue(dlss::Preset::kM) == 13u,
         "K/L/M must preserve the official NGX enum values");

  const dlss::RuntimeVersion runtime_310_3 = {
      .major = 310u,
      .minor = 3u,
      .valid = true,
  };
  const dlss::RuntimeVersion runtime_310_5 = {
      .major = 310u,
      .minor = 5u,
      .valid = true,
  };
  Expect(dlss::SupportsPreset(dlss::Preset::kK, runtime_310_3),
         "preset K must remain available on the pinned 310.3 runtime");
  Expect(!dlss::SupportsPreset(dlss::Preset::kL, runtime_310_3)
             && !dlss::SupportsPreset(dlss::Preset::kM, runtime_310_3),
         "L/M must fail closed before runtime 310.5");
  Expect(dlss::SupportsPreset(dlss::Preset::kL, runtime_310_5)
             && dlss::SupportsPreset(dlss::Preset::kM, runtime_310_5),
         "runtime 310.5 must enable the modern L/M models");
}

void TestEligibility() {
  auto inputs = EligibleFrame();
  Expect(dlss::CheckEligibility(inputs) == dlss::Eligibility::kEligible,
         "fully verified native-resolution frame must be eligible");

  inputs.output_width = 2560u;
  Expect(dlss::CheckEligibility(inputs)
             == dlss::Eligibility::kNonNativeExtent,
         "render/output mismatch must fail closed");
  inputs = EligibleFrame();
  inputs.verification_bits &= ~dlss::kVerifiedJitter;
  Expect(dlss::CheckEligibility(inputs)
             == dlss::Eligibility::kVerificationIncomplete,
         "missing jitter proof must fail closed");
  inputs = EligibleFrame();
  inputs.shader_crc = 0u;
  Expect(dlss::CheckEligibility(inputs)
             == dlss::Eligibility::kWrongTemporalShader,
         "wrong temporal CRC must fail closed");
}

void TestModeGeneration() {
  dlss::TemporalModeState state;
  const auto initial_generation = state.GetGeneration();
  const auto preset_generation = state.ConfigurePreset(dlss::Preset::kM);
  Expect(state.GetPreset() == dlss::Preset::kM,
         "startup preset state must preserve M");
  Expect(preset_generation > initial_generation,
         "live preset change must advance mode generation");
  Expect(state.ConfigurePreset(dlss::Preset::kM) == preset_generation,
         "selecting the active preset must preserve generation");
  const auto native_generation = state.GetGeneration();
  const auto dlaa_generation = state.Configure(dlss::Mode::kDlaa);
  Expect(dlaa_generation > native_generation,
         "Native to DLAA must advance generation");
  Expect(state.Authorize(0x100u, 1u, dlaa_generation, true),
         "successful current DLAA output should authorize");
  Expect(state.IsAuthorized(0x100u, 1u),
         "current recording should be authorized");

  const auto returned_native = state.Configure(dlss::Mode::kNative);
  Expect(returned_native > dlaa_generation,
         "DLAA to Native must advance generation");
  Expect(!state.IsAuthorized(0x100u, 1u),
         "Native mode must reject prior output");

  const auto second_dlaa = state.Configure(dlss::Mode::kDlaa);
  Expect(second_dlaa > returned_native,
         "Native to DLAA must advance generation again");
  Expect(!state.IsAuthorized(0x100u, 1u),
         "stale authorization must not survive mode cycle");
  Expect(!state.Authorize(0x100u, 2u, dlaa_generation, true),
         "completion from an earlier mode generation must be rejected");
  Expect(state.Authorize(0x100u, 2u, second_dlaa, true),
         "new recording may authorize after mode cycle");
  Expect(!state.IsAuthorized(0x100u, 1u),
         "old recording generation must remain rejected");
  Expect(state.IsAuthorized(0x100u, 2u),
         "new recording generation must be accepted");
}

void TestSharpeningPolicy() {
  Expect(dlss::ParseSharpening(-1.f) == 0.f,
         "negative sharpening must clamp to zero");
  Expect(dlss::ParseSharpening(50.f) == 0.5f,
         "UI sharpening must normalize to zero-to-one");
  Expect(dlss::ParseSharpening(200.f) == 1.f,
         "sharpening must clamp to one");
  Expect(dlss::ParseSharpening(
             std::numeric_limits<float>::quiet_NaN())
             == 0.f,
         "NaN sharpening must normalize to zero");
}

void TestCapturedJitterDecode() {
  namespace temporal = renodx::games::doom2016::effects::temporal;
  struct CapturedKernel {
    std::array<float, 9u> weights;
    float ngx_jitter_x;
    float ngx_jitter_y;
  };
  const std::array<CapturedKernel, 8u> captured = {{
      {{{0.0367084518f, 0.0447252244f, 0.00921000727f,
         0.194352522f, 0.236797258f, 0.0487622917f,
         0.173914269f, 0.211895525f, 0.0436344221f}},
       7.f / 18.f, -7.f / 16.f},
      {{{0.0371071473f, 0.121388339f, 0.0671146363f,
         0.090260379f, 0.295268089f, 0.163251355f,
         0.0371071473f, 0.121388339f, 0.0671146363f}},
       -1.f / 6.f, 0.f},
      {{{0.0411675647f, 0.0744585991f, 0.022761222f,
         0.156176031f, 0.28247118f, 0.0863484815f,
         0.100137018f, 0.181114972f, 0.0553649589f}},
       1.f / 6.f, -1.f / 4.f},
      {{{0.0342025496f, 0.166092888f, 0.13632153f,
         0.0533431023f, 0.259042323f, 0.212610245f,
         0.0140610933f, 0.0682828277f, 0.0560434535f}},
       -7.f / 18.f, 1.f / 4.f},
      {{{0.0213970505f, 0.057449542f, 0.0260699559f,
         0.101373166f, 0.272179723f, 0.123512089f,
         0.0811732635f, 0.217944518f, 0.0989007503f}},
       -1.f / 18.f, -3.f / 8.f},
      {{{0.0975299701f, 0.144780859f, 0.0363249518f,
         0.189962417f, 0.281994611f, 0.070751369f,
         0.0625343099f, 0.092830658f, 0.0232908539f}},
       5.f / 18.f, 1.f / 8.f},
      {{{0.0232908539f, 0.092830658f, 0.0625343099f,
         0.070751369f, 0.281994611f, 0.189962417f,
         0.0363249518f, 0.144780859f, 0.0975299701f}},
       -5.f / 18.f, -1.f / 8.f},
      {{{0.0989007726f, 0.217944518f, 0.0811732635f,
         0.123512074f, 0.272179723f, 0.101373166f,
         0.0260699559f, 0.057449542f, 0.0213970505f}},
       1.f / 18.f, 3.f / 8.f},
  }};
  temporal::HighFrequencyConstants constants = {};
  for (const auto& phase : captured) {
    constants.filter_weights_3 = {
        phase.weights[0u], phase.weights[1u],
        phase.weights[2u], phase.weights[3u]};
    constants.filter_weights_4 = {
        phase.weights[4u], phase.weights[5u],
        phase.weights[6u], phase.weights[7u]};
    constants.filter_weights_5.x = phase.weights[8u];
    const auto jitter = temporal::DecodeNgxJitterOffset(constants);
    Expect(jitter.valid, "captured separable Gaussian kernel must decode");
    Expect(std::abs(jitter.x - phase.ngx_jitter_x) < 1e-5f,
           "NGX X jitter must negate the reconstruction center");
    Expect(std::abs(jitter.y - phase.ngx_jitter_y) < 1e-5f,
           "NGX Y jitter must negate the reconstruction center");
  }
  constants.filter_weights_5.x = -1.f;
  Expect(!temporal::DecodeNgxJitterOffset(constants).valid,
         "non-positive or non-Gaussian weights must fail closed");
}

void TestHistoryContinuityReset() {
  namespace temporal = renodx::games::doom2016::effects::temporal;
  Expect(temporal::RequiresNgxHistoryReset(false, 0x100u, 0x100u),
         "an uncommitted history chain must reset");
  Expect(!temporal::RequiresNgxHistoryReset(true, 0x100u, 0x100u),
         "history sourced from the prior committed RT0 is continuous");
  Expect(temporal::RequiresNgxHistoryReset(true, 0x100u, 0x200u),
         "a broken native history ping-pong must reset");
  Expect(temporal::RequiresNgxHistoryReset(true, 0u, 0x100u)
             && temporal::RequiresNgxHistoryReset(true, 0x100u, 0u),
         "missing history identities must reset");
}

void TestMotionVectorScale() {
  namespace temporal = renodx::games::doom2016::effects::temporal;
  const auto scale = temporal::GetNgxMotionVectorScale(3440u, 1440u);
  Expect(scale.x == -3440.f && scale.y == -1440.f,
         "current-minus-previous UV must be negated into DLSS pixel motion");
}

}  // namespace

int main() {
  TestPersistedModeParsing();
  TestPresetPolicy();
  TestEligibility();
  TestModeGeneration();
  TestSharpeningPolicy();
  TestCapturedJitterDecode();
  TestHistoryContinuityReset();
  TestMotionVectorScale();
  if (failures != 0) return 1;
  std::cout << "DOOM 2016 Effects DLSS policy: PASS\n";
  return 0;
}
