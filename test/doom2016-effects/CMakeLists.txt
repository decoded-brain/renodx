find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(DOOM2016_EFFECTS_SOURCE_DIR
    "${RENODX_TEST_REPO_ROOT}/src/games/doom2016-effects")
set(DOOM2016_EFFECTS_EXE "" CACHE FILEPATH
    "Optional exact Steam Build 13954591 DOOMx64vk.exe")
set(DOOM2016_EFFECTS_TEMPORAL_SPIRV "" CACHE FILEPATH
    "Optional captured 0x09C364F3 temporal SPIR-V")
set(DOOM2016_EFFECTS_CONSUMER_SPIRV "" CACHE FILEPATH
    "Optional captured 0x2AB648CD first-consumer SPIR-V")
set(DOOM2016_EFFECTS_SPIRV_VAL
    "${RENODX_TEST_REPO_ROOT}/bin/spirv-val.exe")
set(DOOM2016_EFFECTS_SPIRV_CROSS
    "${RENODX_TEST_REPO_ROOT}/bin/spirv-cross.exe")
set(DOOM2016_EFFECTS_ADAPTER_EMBED_DIR
    "${CMAKE_BINARY_DIR}/src/games/doom2016-effects/dlss/doom2016-effects-dlss-embedded.include/embed")

add_test(
  NAME doom2016_effects_source_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test_source_contract.py
          --source-dir ${DOOM2016_EFFECTS_SOURCE_DIR}
)
set_tests_properties(doom2016_effects_source_contract PROPERTIES
  LABELS "doom2016-effects;contract;cpu;ownership"
)

add_test(
  NAME doom2016_effects_metadata_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_metadata.py
          --metadata ${DOOM2016_EFFECTS_SOURCE_DIR}/metadata.json
          --schema ${RENODX_TEST_REPO_ROOT}/renodx-metadata-schema.json
          --doom-test-dir ${CMAKE_CURRENT_SOURCE_DIR}/../doom2016
)

add_test(
  NAME doom2016_effects_hook_chain_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test_hook_chain_contract.py
          --effects-source
          ${DOOM2016_EFFECTS_SOURCE_DIR}/temporal/vulkan_observer.hpp
          --hdr-source
          ${RENODX_TEST_REPO_ROOT}/src/games/doom2016/pipeline_variants.hpp
          --addon-source
          ${DOOM2016_EFFECTS_SOURCE_DIR}/addon.cpp
)

set(DOOM2016_EFFECTS_TEMPORAL_CONTRACT_ARGS
    --expected ${CMAKE_CURRENT_SOURCE_DIR}/expected_temporal_interface.json
    --supported-build ${DOOM2016_EFFECTS_SOURCE_DIR}/supported_build.hpp
    --spirv-val ${DOOM2016_EFFECTS_SPIRV_VAL}
    --spirv-cross ${DOOM2016_EFFECTS_SPIRV_CROSS})
if(DOOM2016_EFFECTS_TEMPORAL_SPIRV)
  list(APPEND DOOM2016_EFFECTS_TEMPORAL_CONTRACT_ARGS
       --temporal-spirv ${DOOM2016_EFFECTS_TEMPORAL_SPIRV})
endif()
if(DOOM2016_EFFECTS_CONSUMER_SPIRV)
  list(APPEND DOOM2016_EFFECTS_TEMPORAL_CONTRACT_ARGS
       --consumer-spirv ${DOOM2016_EFFECTS_CONSUMER_SPIRV})
endif()
add_test(
  NAME doom2016_effects_temporal_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_temporal_contract.py
          ${DOOM2016_EFFECTS_TEMPORAL_CONTRACT_ARGS})
set_tests_properties(doom2016_effects_temporal_contract PROPERTIES
  LABELS "doom2016-effects;contract;static;shader;spirv;vulkan;temporal;routing")
set_tests_properties(doom2016_effects_hook_chain_contract PROPERTIES
  LABELS "doom2016-effects;contract;static;cpu;vulkan;hooks;coexistence"
)

add_test(
  NAME doom2016_effects_adapter_shader_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_adapter_shader.py
          --spirv
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_prepare_color_motion.spv
          --embed
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_prepare_color_motion.h
          --source
          ${DOOM2016_EFFECTS_SOURCE_DIR}/dlss/shaders/doom2016_dlaa_prepare_color_motion.comp.slang
          --spirv-val ${DOOM2016_EFFECTS_SPIRV_VAL}
          --spirv-cross ${DOOM2016_EFFECTS_SPIRV_CROSS})
set_tests_properties(doom2016_effects_adapter_shader_contract PROPERTIES
  LABELS "doom2016-effects;contract;static;shader;spirv;vulkan;adapter;foundation")

add_test(
  NAME doom2016_effects_graphics_commit_shader_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_graphics_commit_shader.py
          --vertex-spirv
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_commit_fullscreen.spv
          --fragment-spirv
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_commit_color.spv
          --prepare-spirv
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_prepare_graphics.spv
          --vertex-embed
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_commit_fullscreen.h
          --fragment-embed
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_commit_color.h
          --prepare-embed
          ${DOOM2016_EFFECTS_ADAPTER_EMBED_DIR}/doom2016_dlaa_prepare_graphics.h
          --vertex-source
          ${DOOM2016_EFFECTS_SOURCE_DIR}/dlss/shaders/doom2016_dlaa_commit_fullscreen.vert.slang
          --fragment-source
          ${DOOM2016_EFFECTS_SOURCE_DIR}/dlss/shaders/doom2016_dlaa_commit_color.frag.slang
          --prepare-source
          ${DOOM2016_EFFECTS_SOURCE_DIR}/dlss/shaders/doom2016_dlaa_prepare_graphics.frag.slang
          --spirv-val ${DOOM2016_EFFECTS_SPIRV_VAL}
          --spirv-cross ${DOOM2016_EFFECTS_SPIRV_CROSS})
set_tests_properties(doom2016_effects_graphics_commit_shader_contract PROPERTIES
  LABELS "doom2016-effects;contract;static;shader;spirv;vulkan;adapter;prepare;commit")

add_test(
  NAME doom2016_effects_graphics_commit_source_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test_graphics_commit_contract.py
          --source-root ${RENODX_TEST_REPO_ROOT})
set_tests_properties(doom2016_effects_graphics_commit_source_contract PROPERTIES
  LABELS "doom2016-effects;contract;static;vulkan;adapter;prepare;commit;ownership")

add_test(
  NAME doom2016_effects_highlight_reference_math
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/test_highlight_reference_math.py)
set_tests_properties(doom2016_effects_highlight_reference_math PROPERTIES
  LABELS "doom2016-effects;contract;cpu;shader;dlss;highlight;temporal")
set_tests_properties(doom2016_effects_metadata_contract PROPERTIES
  LABELS "doom2016-effects;contract;metadata;steam;vulkan"
)

add_test(
  NAME doom2016_effects_binary_contract
  COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/verify_binary_contract.py
          --addon $<TARGET_FILE:doom2016-effects>)
set_tests_properties(doom2016_effects_binary_contract PROPERTIES
  LABELS "doom2016-effects;contract;static;binary;native;vulkan"
)

add_executable(
  doom2016_effects_dlss_policy_tests
  dlss_policy_tests.cpp)
target_compile_features(
  doom2016_effects_dlss_policy_tests PRIVATE cxx_std_20)
target_include_directories(
  doom2016_effects_dlss_policy_tests PRIVATE
  ${DOOM2016_EFFECTS_SOURCE_DIR})
add_dependencies(
  renodx_test_suites
  doom2016_effects_dlss_policy_tests)
add_test(
  NAME doom2016_effects_dlss_policy
  COMMAND doom2016_effects_dlss_policy_tests)
set_tests_properties(doom2016_effects_dlss_policy PROPERTIES
  LABELS "doom2016-effects;contract;static;cpu;dlss;policy;generation;foundation"
)

add_executable(
  doom2016_effects_temporal_abi_tests
  temporal_abi_tests.cpp)
target_compile_features(
  doom2016_effects_temporal_abi_tests PRIVATE cxx_std_20)
target_include_directories(
  doom2016_effects_temporal_abi_tests PRIVATE
  ${DOOM2016_EFFECTS_SOURCE_DIR})
add_dependencies(
  renodx_test_suites
  doom2016_effects_temporal_abi_tests)
add_test(
  NAME doom2016_effects_temporal_abi
  COMMAND doom2016_effects_temporal_abi_tests)
set_tests_properties(doom2016_effects_temporal_abi PROPERTIES
  LABELS "doom2016-effects;contract;cpu;abi;temporal;vulkan"
)

find_package(Vulkan REQUIRED)
add_executable(
  doom2016_effects_vulkan_observer_state_tests
  vulkan_observer_state_tests.cpp)
target_compile_features(
  doom2016_effects_vulkan_observer_state_tests PRIVATE cxx_std_20)
target_include_directories(
  doom2016_effects_vulkan_observer_state_tests PRIVATE
  ${DOOM2016_EFFECTS_SOURCE_DIR}
  ${RENODX_TEST_REPO_ROOT}/external/Detours/include
  ${RENODX_TEST_REPO_ROOT}/external/reshade)
target_link_libraries(
  doom2016_effects_vulkan_observer_state_tests PRIVATE
  detours
  Vulkan::Vulkan)
add_dependencies(
  renodx_test_suites
  doom2016_effects_vulkan_observer_state_tests)
add_test(
  NAME doom2016_effects_vulkan_observer_state
  COMMAND doom2016_effects_vulkan_observer_state_tests)
set_tests_properties(doom2016_effects_vulkan_observer_state PROPERTIES
  LABELS "doom2016-effects;contract;cpu;vulkan;lifecycle;descriptor"
)

if(DOOM2016_EFFECTS_EXE)
  add_test(
    NAME doom2016_effects_executable_contract
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/verify_executable.py
            --exe ${DOOM2016_EFFECTS_EXE})
  set_tests_properties(doom2016_effects_executable_contract PROPERTIES
    LABELS "doom2016-effects;contract;exe;steam")
endif()

add_custom_target(doom2016_effects_test_sources SOURCES
  CMakeLists.txt
  dlss_policy_tests.cpp
  expected_temporal_interface.json
  temporal_abi_tests.cpp
  vulkan_observer_state_tests.cpp
  test_hook_chain_contract.py
  verify_temporal_contract.py
  test_source_contract.py
  verify_executable.py
  verify_adapter_shader.py
  verify_graphics_commit_shader.py
  test_graphics_commit_contract.py
  test_highlight_reference_math.py
  verify_binary_contract.py
  verify_metadata.py
)
add_dependencies(
  renodx_test_suites
  doom2016_effects_test_sources)
