#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <vector>

#include <bcrypt.h>
#include <Windows.h>

#include "supported_build.hpp"

namespace renodx::games::doom2016::effects::executable_gate {

[[nodiscard]] inline std::wstring GetModulePath(HMODULE module) {
  std::vector<wchar_t> buffer(1024u);
  for (;;) {
    const DWORD length = GetModuleFileNameW(
        module,
        buffer.data(),
        static_cast<DWORD>(buffer.size()));
    if (length == 0u) return {};
    if (length < buffer.size() - 1u) {
      return std::wstring(buffer.data(), length);
    }
    buffer.resize(buffer.size() * 2u);
  }
}

[[nodiscard]] inline bool HashFileSha256(
    const std::filesystem::path& path,
    std::array<std::uint8_t, 32u>* digest) {
  if (digest == nullptr) return false;

  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  HANDLE file = INVALID_HANDLE_VALUE;
  std::vector<std::uint8_t> hash_object;
  bool success = false;
  do {
    if (BCryptOpenAlgorithmProvider(
            &algorithm,
            BCRYPT_SHA256_ALGORITHM,
            nullptr,
            0u)
        < 0) {
      break;
    }
    DWORD object_size = 0u;
    DWORD copied = 0u;
    if (BCryptGetProperty(
            algorithm,
            BCRYPT_OBJECT_LENGTH,
            reinterpret_cast<PUCHAR>(&object_size),
            sizeof(object_size),
            &copied,
            0u)
        < 0) {
      break;
    }
    hash_object.resize(object_size);
    if (BCryptCreateHash(
            algorithm,
            &hash,
            hash_object.data(),
            static_cast<ULONG>(hash_object.size()),
            nullptr,
            0u,
            0u)
        < 0) {
      break;
    }

    file = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) break;

    std::array<std::uint8_t, 64u * 1024u> buffer = {};
    for (;;) {
      DWORD bytes_read = 0u;
      if (ReadFile(
              file,
              buffer.data(),
              static_cast<DWORD>(buffer.size()),
              &bytes_read,
              nullptr)
          == FALSE) {
        break;
      }
      if (bytes_read == 0u) {
        success = BCryptFinishHash(
                      hash,
                      digest->data(),
                      static_cast<ULONG>(digest->size()),
                      0u)
                  >= 0;
        break;
      }
      if (BCryptHashData(hash, buffer.data(), bytes_read, 0u) < 0) break;
    }
  } while (false);

  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  if (hash != nullptr) BCryptDestroyHash(hash);
  if (algorithm != nullptr) BCryptCloseAlgorithmProvider(algorithm, 0u);
  return success;
}

[[nodiscard]] inline bool CheckSupportedHostExecutable() {
  const std::filesystem::path executable(GetModulePath(nullptr));
  if (executable.empty()
      || _wcsicmp(
             executable.filename().c_str(),
             std::filesystem::path(supported_build::kExecutableName)
                 .wstring()
                 .c_str())
             != 0) {
    return false;
  }

  WIN32_FILE_ATTRIBUTE_DATA attributes = {};
  if (GetFileAttributesExW(
          executable.c_str(),
          GetFileExInfoStandard,
          &attributes)
      == FALSE) {
    return false;
  }
  const std::uint64_t size =
      static_cast<std::uint64_t>(attributes.nFileSizeHigh) << 32u
      | attributes.nFileSizeLow;
  std::array<std::uint8_t, 32u> digest = {};
  return HashFileSha256(executable, &digest)
         && supported_build::MatchesExecutableIdentity(size, digest);
}

[[nodiscard]] inline bool CheckSupportedHostExecutableFast() {
  const std::filesystem::path executable(GetModulePath(nullptr));
  if (executable.empty()
      || _wcsicmp(
             executable.filename().c_str(),
             std::filesystem::path(supported_build::kExecutableName)
                 .wstring()
                 .c_str())
             != 0) {
    return false;
  }
  WIN32_FILE_ATTRIBUTE_DATA attributes = {};
  if (GetFileAttributesExW(
          executable.c_str(), GetFileExInfoStandard, &attributes)
      == FALSE) {
    return false;
  }
  const std::uint64_t size =
      static_cast<std::uint64_t>(attributes.nFileSizeHigh) << 32u
      | attributes.nFileSizeLow;
  return size == supported_build::kExecutableSize;
}

[[nodiscard]] inline bool IsSupportedHostExecutable() {
  static std::once_flag once;
  static bool supported = false;
  std::call_once(once, [] { supported = CheckSupportedHostExecutable(); });
  return supported;
}

[[nodiscard]] inline bool IsSupportedHostExecutableFast() {
  static const bool supported = CheckSupportedHostExecutableFast();
  return supported;
}

}  // namespace renodx::games::doom2016::effects::executable_gate
