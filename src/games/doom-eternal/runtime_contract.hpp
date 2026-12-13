#pragma once

#include <Windows.h>

#include <cwchar>
#include <string>
#include <vector>

#include "./supported_build.hpp"

namespace renodx::games::doom_eternal::runtime_contract {

inline std::wstring GetExecutablePath() {
  std::vector<wchar_t> buffer(512u);
  for (;;) {
    const DWORD length = GetModuleFileNameW(
        nullptr,
        buffer.data(),
        static_cast<DWORD>(buffer.size()));
    if (length == 0u) return {};
    if (length < buffer.size() - 1u) {
      return std::wstring(buffer.data(), length);
    }
    buffer.resize(buffer.size() * 2u);
  }
}

inline bool IsTargetExecutable() {
  namespace supported_build =
      renodx::games::doom_eternal::supported_build;

  const std::wstring executable = GetExecutablePath();
  if (executable.empty()) return false;

  const std::size_t separator = executable.find_last_of(L"\\/");
  const wchar_t* executable_name =
      executable.c_str()
      + (separator == std::wstring::npos ? 0u : separator + 1u);
  return _wcsicmp(
             executable_name,
             supported_build::kTargetExecutableName.data())
         == 0;
}

}  // namespace renodx::games::doom_eternal::runtime_contract
