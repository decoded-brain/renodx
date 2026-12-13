build_shader_target(
  doom2016-effects-dlss-embedded
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
)

renodx_link_dlss_addon(doom2016-effects)

target_sources(doom2016-effects PRIVATE
  adapter_runtime.cpp
  adapter_runtime.hpp
  dlaa_runtime.cpp
  dlaa_runtime.hpp
  ngx_runtime.cpp
  ngx_runtime.hpp
)
target_link_libraries(doom2016-effects PRIVATE
  bcrypt
  version
)

add_library(doom2016_effects_adapter_shaders STATIC
  adapter_shaders.cpp
  adapter_shaders.hpp
  graphics_commit_shaders.cpp
  graphics_commit_shaders.hpp
)
target_compile_features(doom2016_effects_adapter_shaders PRIVATE cxx_std_20)
target_include_directories(doom2016_effects_adapter_shaders PRIVATE
  "${CMAKE_CURRENT_BINARY_DIR}/doom2016-effects-dlss-embedded.include"
)
add_dependencies(
  doom2016_effects_adapter_shaders
  doom2016-effects-dlss-embedded-shaders
)
target_link_libraries(doom2016-effects PRIVATE
  doom2016_effects_adapter_shaders
)
if(TARGET renodx_test_suites)
  add_dependencies(
    renodx_test_suites
    doom2016_effects_adapter_shaders
  )
endif()
if(TARGET doom2016_effects_temporal_abi_tests)
  add_dependencies(
    doom2016_effects_temporal_abi_tests
    doom2016_effects_adapter_shaders
  )
endif()
