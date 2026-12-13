add_renodx_runtime_executable(
  thelastofuspart1_descriptor_tracker_tests
  tests.cpp
)
add_dependencies(
  renodx_test_suites
  thelastofuspart1_descriptor_tracker_tests
)

add_test(
  NAME thelastofuspart1_descriptor_tracker
  COMMAND thelastofuspart1_descriptor_tracker_tests
)
set_tests_properties(
  thelastofuspart1_descriptor_tracker
  PROPERTIES
    LABELS "thelastofuspart1;descriptor;race"
    TIMEOUT 60
)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(
  NAME thelastofuspart1_shader_contract
  COMMAND
    ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/../thelastofuspart1/test_psychov_contract.py
)
set_tests_properties(
  thelastofuspart1_shader_contract
  PROPERTIES
    LABELS "thelastofuspart1;contract"
    TIMEOUT 60
)
