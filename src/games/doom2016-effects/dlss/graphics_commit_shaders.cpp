/*
 * SPDX-License-Identifier: MIT
 */

#include "graphics_commit_shaders.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

#include "embed/doom2016_dlaa_commit_color.h"
#include "embed/doom2016_dlaa_commit_fullscreen.h"
#include "embed/doom2016_dlaa_prepare_graphics.h"

namespace renodx::games::doom2016::effects::dlss::graphics_commit_shaders {
namespace {

template <std::size_t Size>
consteval auto ToSpirvWords(const std::uint8_t (&bytes)[Size]) {
  static_assert(Size != 0u);
  static_assert(Size % sizeof(std::uint32_t) == 0u);

  std::array<std::uint32_t, Size / sizeof(std::uint32_t)> words = {};
  for (std::size_t index = 0u; index < words.size(); ++index) {
    const auto byte_index = index * sizeof(std::uint32_t);
    words[index] = static_cast<std::uint32_t>(bytes[byte_index])
                   | (static_cast<std::uint32_t>(bytes[byte_index + 1u])
                      << 8u)
                   | (static_cast<std::uint32_t>(bytes[byte_index + 2u])
                      << 16u)
                   | (static_cast<std::uint32_t>(bytes[byte_index + 3u])
                      << 24u);
  }
  return words;
}

alignas(std::uint32_t) constexpr auto kVertexSpirv =
    ToSpirvWords(__doom2016_dlaa_commit_fullscreen_base);
alignas(std::uint32_t) constexpr auto kFragmentSpirv =
    ToSpirvWords(__doom2016_dlaa_commit_color_base);
alignas(std::uint32_t) constexpr auto kPrepareFragmentSpirv =
    ToSpirvWords(__doom2016_dlaa_prepare_graphics_base);

static_assert(kVertexSpirv.front() == UINT32_C(0x07230203));
static_assert(kFragmentSpirv.front() == UINT32_C(0x07230203));
static_assert(kPrepareFragmentSpirv.front() == UINT32_C(0x07230203));

}  // namespace

std::span<const std::uint32_t> GetVertexSpirv() noexcept {
  return kVertexSpirv;
}

std::span<const std::uint32_t> GetFragmentSpirv() noexcept {
  return kFragmentSpirv;
}

std::span<const std::uint32_t> GetPrepareFragmentSpirv() noexcept {
  return kPrepareFragmentSpirv;
}

}  // namespace renodx::games::doom2016::effects::dlss::graphics_commit_shaders
