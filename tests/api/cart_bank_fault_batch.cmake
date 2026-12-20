cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

foreach(required SOURCE_DIR BUILD_DIR API_TEST_BINARY C_COMPILER FAULT_IDS)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "cart bank fault batch: -D${required} is required")
  endif()
endforeach()

# One CTest entry drives several cart-bank mutants. Each fault reuses the
# proven copy-mutate-rebuild harness, which requires the mutant to compile,
# exit 1 and fail exactly one named assertion.
string(REPLACE "," ";" fault_ids "${FAULT_IDS}")
foreach(fault IN LISTS fault_ids)
  if("${fault}" STREQUAL "")
    message(FATAL_ERROR "cart bank fault batch: empty fault id in '${FAULT_IDS}'")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      "-DSOURCE_DIR=${SOURCE_DIR}"
      "-DBUILD_DIR=${BUILD_DIR}"
      "-DAPI_TEST_BINARY=${API_TEST_BINARY}"
      "-DC_COMPILER=${C_COMPILER}"
      "-DFAULT_ID=${fault}"
      -P "${CMAKE_CURRENT_LIST_DIR}/cart_fault_controls.cmake"
    RESULT_VARIABLE fault_result
    OUTPUT_VARIABLE fault_out
    ERROR_VARIABLE fault_err)
  if(NOT "${fault_result}" STREQUAL "0")
    message(FATAL_ERROR
      "cart bank fault batch: fault '${fault}' failed (exit ${fault_result})\n"
      "${fault_out}${fault_err}")
  endif()
  message(STATUS "cart bank fault proof: ${fault}\n${fault_out}${fault_err}")
endforeach()
