find_package(Vulkan REQUIRED)

# Both add-ons share an output directory. Use the same SDK for headers,
# import libraries and the single runtime copy. Honor existing DOOM builds.
set(RENODX_DLSS_SDK_ROOT "" CACHE PATH
    "Shared NVIDIA DLSS SDK root. DOOM presets L/M require 310.5.0 or newer")
if(NOT RENODX_DLSS_SDK_ROOT)
  if(DOOM2016_EFFECTS_DLSS_SDK_ROOT)
    set(RENODX_DLSS_SDK_ROOT "${DOOM2016_EFFECTS_DLSS_SDK_ROOT}")
  elseif(EXISTS "${PROJECT_SOURCE_DIR}/bin/dlss-sdk-310.7.0/include/nvsdk_ngx_vk.h")
    set(RENODX_DLSS_SDK_ROOT "${PROJECT_SOURCE_DIR}/bin/dlss-sdk-310.7.0")
  else()
    set(RENODX_DLSS_SDK_ROOT "${PROJECT_SOURCE_DIR}/external/DLSS")
  endif()
endif()
set(RENODX_DLSS_SDK_ROOT "${RENODX_DLSS_SDK_ROOT}" PARENT_SCOPE)

foreach(required_file IN ITEMS
    include/nvsdk_ngx_vk.h
    lib/Windows_x86_64/khr/x64/nvsdk_ngx_khr_s.lib
    lib/Windows_x86_64/khr/x64/nvsdk_ngx_khr_s_dbg.lib
    lib/Windows_x86_64/rel/nvngx_dlss.dll)
  if(NOT EXISTS "${RENODX_DLSS_SDK_ROOT}/${required_file}")
    message(FATAL_ERROR "DLSS requires ${RENODX_DLSS_SDK_ROOT}/${required_file}")
  endif()
endforeach()

add_library(renodx_dlss_vulkan STATIC
  ngx_vulkan.cpp
  ngx_vulkan.hpp
  feature_lifetime.hpp
  vulkan_barriers.hpp
)
target_compile_features(renodx_dlss_vulkan PUBLIC cxx_std_20)
target_compile_definitions(renodx_dlss_vulkan PRIVATE VK_NO_PROTOTYPES)
target_include_directories(renodx_dlss_vulkan
  PUBLIC
    "${PROJECT_SOURCE_DIR}/src"
    "${RENODX_DLSS_SDK_ROOT}/include"
)
target_link_libraries(renodx_dlss_vulkan PUBLIC Vulkan::Vulkan)

function(renodx_link_dlss_addon target)
  set(lib_dir "${RENODX_DLSS_SDK_ROOT}/lib/Windows_x86_64/khr/x64")
  target_include_directories(${target} BEFORE PRIVATE "${RENODX_DLSS_SDK_ROOT}/include")
  target_link_libraries(${target} PRIVATE
    renodx_dlss_vulkan
    "$<$<CONFIG:Debug>:${lib_dir}/nvsdk_ngx_khr_s_dbg.lib>"
    "$<$<NOT:$<CONFIG:Debug>>:${lib_dir}/nvsdk_ngx_khr_s.lib>"
  )
  if(NOT TARGET renodx_dlss_runtime_copy)
    add_custom_target(renodx_dlss_runtime_copy
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${RENODX_DLSS_SDK_ROOT}/lib/Windows_x86_64/rel/nvngx_dlss.dll"
        "$<TARGET_FILE_DIR:${target}>/nvngx_dlss.dll"
      VERBATIM
    )
  endif()
  add_dependencies(${target} renodx_dlss_runtime_copy)
endfunction()
