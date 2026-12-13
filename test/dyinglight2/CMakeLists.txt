find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(DYINGLIGHT2_SOURCE_DIR
    "${RENODX_TEST_REPO_ROOT}/src/games/dyinglight2")

add_test(
  NAME dyinglight2_source_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test_source_contract.py
          --source-dir ${DYINGLIGHT2_SOURCE_DIR}
)
set_tests_properties(dyinglight2_source_contract PROPERTIES
  LABELS "dyinglight2;contract;cpu;d3d12;hdr;psychov;abi;provenance"
)

add_test(
  NAME dyinglight2_reference_math
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test_reference_math.py
          --reference ${DYINGLIGHT2_SOURCE_DIR}/tonemapper_reference.hlsli
)
set_tests_properties(dyinglight2_reference_math PROPERTIES
  LABELS "dyinglight2;contract;cpu;hdr;psychov;math;provenance"
)

add_executable(
  dyinglight2_output_state_tests
  output_state_tests.cpp)
set_target_properties(dyinglight2_output_state_tests PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
add_dependencies(renodx_test_suites dyinglight2_output_state_tests)
add_test(
  NAME dyinglight2_output_state
  COMMAND dyinglight2_output_state_tests)
set_tests_properties(dyinglight2_output_state PROPERTIES
  LABELS "dyinglight2;contract;cpu;d3d12;hdr;swapchain;failure-injection"
)

add_test(
  NAME dyinglight2_metadata_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_metadata.py
          --metadata ${DYINGLIGHT2_SOURCE_DIR}/metadata.json
          --schema ${RENODX_TEST_REPO_ROOT}/renodx-metadata-schema.json
)
set_tests_properties(dyinglight2_metadata_contract PROPERTIES
  LABELS "dyinglight2;contract;metadata;steam;d3d12"
)

if(NOT FXC_BIN)
  message(FATAL_ERROR "Dying Light 2 mapper math test requires fxc.exe")
endif()

set(DYINGLIGHT2_MATH_MODES
    vanilla
    psychov17
    psychov22
    psychov24
    psychov25
    psychov30
    renodrt)
set(DYINGLIGHT2_MATH_DXBC)
set(DYINGLIGHT2_MATH_VARIANT -1)
foreach(DYINGLIGHT2_MATH_MODE IN LISTS DYINGLIGHT2_MATH_MODES)
  math(EXPR DYINGLIGHT2_MATH_VARIANT "${DYINGLIGHT2_MATH_VARIANT} + 1")
  set(DYINGLIGHT2_MATH_OUTPUT
      "${CMAKE_CURRENT_BINARY_DIR}/math_${DYINGLIGHT2_MATH_MODE}.cso")
  add_custom_command(
    OUTPUT ${DYINGLIGHT2_MATH_OUTPUT}
    COMMAND ${FXC_BIN}
            /nologo
            /Ges
            /O3
            /T cs_5_1
            /E main
            /D DYINGLIGHT2_MATH_VARIANT=${DYINGLIGHT2_MATH_VARIANT}
            /Fo ${DYINGLIGHT2_MATH_OUTPUT}
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap_math.hlsl
    DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tonemap_math.hlsl
            ${DYINGLIGHT2_SOURCE_DIR}/shared.h
            ${DYINGLIGHT2_SOURCE_DIR}/tonemapper_common.hlsli
            ${DYINGLIGHT2_SOURCE_DIR}/tonemapper_reference.hlsli
            ${DYINGLIGHT2_SOURCE_DIR}/psychov_test24.hlsli
            ${DYINGLIGHT2_SOURCE_DIR}/psychov_test25.hlsli
            ${DYINGLIGHT2_SOURCE_DIR}/psychov_test25_nrg.hlsli
            ${DYINGLIGHT2_SOURCE_DIR}/psychov_test30.hlsli
    VERBATIM
  )
  list(APPEND DYINGLIGHT2_MATH_DXBC ${DYINGLIGHT2_MATH_OUTPUT})
endforeach()

add_custom_target(dyinglight2_tonemap_math_shaders
  DEPENDS ${DYINGLIGHT2_MATH_DXBC})
add_renodx_runtime_executable(
  dyinglight2_tonemap_math_d3d12
  tonemap_math_d3d12.cpp
  d3d12
  d3dcompiler
  dxgi
)
add_dependencies(
  dyinglight2_tonemap_math_d3d12
  dyinglight2_tonemap_math_shaders)
add_dependencies(
  renodx_test_suites
  dyinglight2_tonemap_math_d3d12)

add_test(
  NAME dyinglight2_tonemap_math_d3d12
  COMMAND dyinglight2_tonemap_math_d3d12
          ${DYINGLIGHT2_MATH_DXBC}
)
set_tests_properties(dyinglight2_tonemap_math_d3d12 PROPERTIES
  LABELS "dyinglight2;runtime;gpu;d3d12;offscreen;hdr;psychov;math"
  TIMEOUT 60
)

set(DYINGLIGHT2_COLOR_VOLUME_MATH_DXBC
    "${CMAKE_CURRENT_BINARY_DIR}/color_volume_math.cso")
add_custom_command(
  OUTPUT ${DYINGLIGHT2_COLOR_VOLUME_MATH_DXBC}
  COMMAND ${FXC_BIN}
          /nologo
          /Ges
          /Gis
          /O3
          /T cs_5_1
          /E main
          /Fo ${DYINGLIGHT2_COLOR_VOLUME_MATH_DXBC}
          ${CMAKE_CURRENT_SOURCE_DIR}/shaders/color_volume_math.hlsl
  DEPENDS
          ${CMAKE_CURRENT_SOURCE_DIR}/shaders/color_volume_math.hlsl
          ${DYINGLIGHT2_SOURCE_DIR}/color_volume.hlsli
          ${DYINGLIGHT2_SOURCE_DIR}/wide_gamut_common.hlsli
  VERBATIM
)
add_custom_target(dyinglight2_color_volume_math_shader
  DEPENDS ${DYINGLIGHT2_COLOR_VOLUME_MATH_DXBC})
add_renodx_runtime_executable(
  dyinglight2_color_volume_math_d3d12
  color_volume_math_d3d12.cpp
  d3d12
  d3dcompiler
  dxgi
)
add_dependencies(
  dyinglight2_color_volume_math_d3d12
  dyinglight2_color_volume_math_shader)
add_dependencies(
  renodx_test_suites
  dyinglight2_color_volume_math_d3d12)

add_test(
  NAME dyinglight2_color_volume_math_d3d12
  COMMAND dyinglight2_color_volume_math_d3d12
          ${DYINGLIGHT2_COLOR_VOLUME_MATH_DXBC}
)
set_tests_properties(dyinglight2_color_volume_math_d3d12 PROPERTIES
  LABELS "dyinglight2;runtime;gpu;d3d12;offscreen;hdr;wcg;displayp3;math"
  TIMEOUT 60
)

set(DYINGLIGHT2_OUTPUT_ENCODE_MATH_DXBC
    "${CMAKE_CURRENT_BINARY_DIR}/output_encode_math.cso")
add_custom_command(
  OUTPUT ${DYINGLIGHT2_OUTPUT_ENCODE_MATH_DXBC}
  COMMAND ${FXC_BIN}
          /nologo
          /Ges
          /Gis
          /O3
          /T cs_5_1
          /E main
          /Fo ${DYINGLIGHT2_OUTPUT_ENCODE_MATH_DXBC}
          ${CMAKE_CURRENT_SOURCE_DIR}/shaders/output_encode_math.hlsl
  DEPENDS
          ${CMAKE_CURRENT_SOURCE_DIR}/shaders/output_encode_math.hlsl
          ${DYINGLIGHT2_SOURCE_DIR}/shared.h
          ${DYINGLIGHT2_SOURCE_DIR}/output_bridge.hlsli
  VERBATIM
)
add_custom_target(dyinglight2_output_encode_math_shader
  DEPENDS ${DYINGLIGHT2_OUTPUT_ENCODE_MATH_DXBC})
add_renodx_runtime_executable(
  dyinglight2_output_encode_math_d3d12
  output_encode_math_d3d12.cpp
  d3d12
  d3dcompiler
  dxgi
)
add_dependencies(
  dyinglight2_output_encode_math_d3d12
  dyinglight2_output_encode_math_shader)
add_dependencies(
  renodx_test_suites
  dyinglight2_output_encode_math_d3d12)

add_test(
  NAME dyinglight2_output_encode_math_d3d12
  COMMAND dyinglight2_output_encode_math_d3d12
          ${DYINGLIGHT2_OUTPUT_ENCODE_MATH_DXBC}
)
set_tests_properties(dyinglight2_output_encode_math_d3d12 PROPERTIES
  LABELS "dyinglight2;runtime;gpu;d3d12;offscreen;hdr;hdr10;pq;math"
  TIMEOUT 60
)

add_custom_target(dyinglight2_test_sources SOURCES
  CMakeLists.txt
  color_volume_math_d3d12.cpp
  output_encode_math_d3d12.cpp
  output_state_tests.cpp
  test_reference_math.py
  test_source_contract.py
  verify_metadata.py
  tonemap_math_d3d12.cpp
  shaders/color_volume_math.hlsl
  shaders/output_encode_math.hlsl
  shaders/tonemap_math.hlsl
)
add_dependencies(renodx_test_suites dyinglight2_test_sources)
