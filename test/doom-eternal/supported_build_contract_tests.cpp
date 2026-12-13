#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "src/games/doom-eternal/supported_build.hpp"

namespace supported_build =
    renodx::games::doom_eternal::supported_build;
namespace shader_abi = supported_build::shader_abi_scaffold;

namespace {

constexpr bool IsUpperHexSha256(std::string_view value) {
  return value.size() == 64u
         && std::ranges::all_of(value, [](char character) {
              return (character >= '0' && character <= '9')
                     || (character >= 'A' && character <= 'F');
            });
}

constexpr bool CandidateContractsMatchCapture() {
  constexpr std::array<std::size_t, 4u> kExpectedByteSizes = {
      8040u, 34420u, 87200u, 50784u};
  constexpr std::array<bool, 4u> kExpectedRuntimeVerification = {
      false, true, true, true};
  for (std::size_t i = 0u; i < supported_build::kCandidateShaders.size(); ++i) {
    if (supported_build::kCandidateShaders[i].original_byte_size
            != kExpectedByteSizes[i]
        || supported_build::kCandidateShaders[i].runtime_verified
               != kExpectedRuntimeVerification[i]) {
      return false;
    }
  }
  return true;
}

static_assert(
    supported_build::kTargetExecutableName == L"DOOMEternalx64vk.exe");
static_assert(
    IsUpperHexSha256(supported_build::kInspectedExecutableSha256));
static_assert(supported_build::kInspectedExecutableSize == 77207984ull);
static_assert(supported_build::kSteamAppId == 782330u);

static_assert(supported_build::kCandidateShaders.size() == 4u);
static_assert(supported_build::kCandidateShaders[0].crc32 == 0xE67752B1u);
static_assert(supported_build::kCandidateShaders[1].crc32 == 0x7EAD74D2u);
static_assert(supported_build::kCandidateShaders[2].crc32 == 0x0EBF1051u);
static_assert(supported_build::kCandidateShaders[3].crc32 == 0x36EAB036u);
static_assert(CandidateContractsMatchCapture());

static_assert(shader_abi::kSlotSize == 4u);
static_assert(shader_abi::kSlotCount == 16u);
static_assert(shader_abi::kByteSize == 64u);
static_assert(shader_abi::kAlignment == 16u);
static_assert(shader_abi::kRuntimeVerified);
static_assert(shader_abi::OffsetOf(shader_abi::Slot::kPeakNits) == 0u);
static_assert(shader_abi::OffsetOf(shader_abi::Slot::kToneMapType) == 12u);
static_assert(shader_abi::OffsetOf(shader_abi::Slot::kPsychoCone) == 40u);
static_assert(
    shader_abi::OffsetOf(shader_abi::Slot::kSceneBt2020) == 60u);

}  // namespace

int main() { return 0; }
