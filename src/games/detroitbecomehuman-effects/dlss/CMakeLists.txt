renodx_link_dlss_addon(detroitbecomehuman-effects)

build_shader_target(
  detroitbecomehuman_dlss_embedded
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
)
if(TARGET renodx_test_suites)
  add_dependencies(renodx_test_suites detroitbecomehuman_dlss_embedded-shaders)
endif()

target_sources(detroitbecomehuman-effects PRIVATE
  vulkan_layer.cpp
  extension_probe.cpp
  embedded_bootstrap.hpp
  evaluation_trace.hpp
  adapter_runtime.cpp
  adapter_runtime.hpp
  adapter_shaders.cpp
  adapter_shaders.hpp
  feature_recording_registry.hpp
)
add_dependencies(
  detroitbecomehuman-effects
  detroitbecomehuman_dlss_embedded-shaders
)
target_compile_definitions(
  detroitbecomehuman-effects PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
)
target_include_directories(detroitbecomehuman-effects PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/.."
  "${CMAKE_CURRENT_BINARY_DIR}/detroitbecomehuman_dlss_embedded.include"
)

if(TARGET detroitbecomehuman_rgb9e5_adapter_tests)
  target_sources(detroitbecomehuman_rgb9e5_adapter_tests PRIVATE adapter_shaders.cpp)
  target_include_directories(detroitbecomehuman_rgb9e5_adapter_tests PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/detroitbecomehuman_dlss_embedded.include"
  )
  add_dependencies(
    detroitbecomehuman_rgb9e5_adapter_tests
    detroitbecomehuman_dlss_embedded-shaders
  )
endif()
