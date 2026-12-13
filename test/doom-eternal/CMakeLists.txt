find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(DOOM_ETERNAL_SOURCE_DIR
    "${RENODX_TEST_REPO_ROOT}/src/games/doom-eternal")
set(DOOM_ETERNAL_GENERATED_EMBED_DIR
    "${CMAKE_BINARY_DIR}/doom-eternal.include/embed")
set(DOOM_ETERNAL_SPIRV_VAL
    "${RENODX_TEST_REPO_ROOT}/bin/spirv-val.exe")
set(DOOM_ETERNAL_SPIRV_CROSS
    "${RENODX_TEST_REPO_ROOT}/bin/spirv-cross.exe")
set(DOOM_ETERNAL_SPIRV_DIS
    "${RENODX_TEST_REPO_ROOT}/bin/spirv-dis.exe")
set(DOOM_ETERNAL_EXE "" CACHE FILEPATH
    "Optional inspected retail DOOMEternalx64vk.exe for provenance verification")

foreach(DOOM_ETERNAL_SPIRV_TOOL IN ITEMS
    DOOM_ETERNAL_SPIRV_VAL
    DOOM_ETERNAL_SPIRV_CROSS
    DOOM_ETERNAL_SPIRV_DIS)
  if(NOT EXISTS "${${DOOM_ETERNAL_SPIRV_TOOL}}")
    message(FATAL_ERROR
      "DOOM Eternal shader contract requires repo-local tool: ${${DOOM_ETERNAL_SPIRV_TOOL}}")
  endif()
endforeach()

add_test(
  NAME doom_eternal_source_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_contract.py
          source
          --source-dir ${DOOM_ETERNAL_SOURCE_DIR}
)
set_tests_properties(doom_eternal_source_contract PROPERTIES
  LABELS "doom-eternal;contract;source;abi;vulkan"
)

add_test(
  NAME doom_eternal_math_behavior_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_math_behavior.py
          --source-dir ${DOOM_ETERNAL_SOURCE_DIR}
)
set_tests_properties(doom_eternal_math_behavior_contract PROPERTIES
  LABELS "doom-eternal;contract;shader;math;behavior;hdr"
)

add_test(
  NAME doom_eternal_shader_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_shader_contract.py
          --expected ${CMAKE_CURRENT_SOURCE_DIR}/expected_shader_interfaces.json
          --embed-dir ${DOOM_ETERNAL_GENERATED_EMBED_DIR}
          --spirv-val ${DOOM_ETERNAL_SPIRV_VAL}
          --spirv-cross ${DOOM_ETERNAL_SPIRV_CROSS}
          --spirv-dis ${DOOM_ETERNAL_SPIRV_DIS}
)
set_tests_properties(doom_eternal_shader_contract PROPERTIES
  LABELS "doom-eternal;shader;spirv;vulkan;abi"
)

add_test(
  NAME doom_eternal_metadata_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_contract.py
          metadata
          --metadata ${DOOM_ETERNAL_SOURCE_DIR}/metadata.json
          --schema ${RENODX_TEST_REPO_ROOT}/renodx-metadata-schema.json
)
set_tests_properties(doom_eternal_metadata_contract PROPERTIES
  LABELS "doom-eternal;contract;metadata;steam;vulkan"
)

add_test(
  NAME doom_eternal_runtime_identity_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_contract.py
          runtime-identity
          --source-dir ${DOOM_ETERNAL_SOURCE_DIR}
)
set_tests_properties(doom_eternal_runtime_identity_contract PROPERTIES
  LABELS "doom-eternal;contract;exe;identity;vulkan"
)

if(DOOM_ETERNAL_EXE)
  add_test(
    NAME doom_eternal_inspected_executable_contract
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/verify_contract.py
            inspected-executable
            --exe ${DOOM_ETERNAL_EXE}
  )
  set_tests_properties(doom_eternal_inspected_executable_contract PROPERTIES
    LABELS "doom-eternal;contract;exe;provenance;steam"
  )
endif()

add_executable(
  doom_eternal_supported_build_contract
  supported_build_contract_tests.cpp)
target_compile_features(
  doom_eternal_supported_build_contract PRIVATE cxx_std_20)
target_include_directories(
  doom_eternal_supported_build_contract PRIVATE ${RENODX_TEST_REPO_ROOT})
add_dependencies(
  renodx_test_suites
  doom_eternal_supported_build_contract)

add_test(
  NAME doom_eternal_supported_build_contract
  COMMAND doom_eternal_supported_build_contract
)
set_tests_properties(doom_eternal_supported_build_contract PROPERTIES
  LABELS "doom-eternal;contract;cpp;abi;vulkan"
)
