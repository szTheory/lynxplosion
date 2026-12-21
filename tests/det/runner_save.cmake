# runner.save: the runner's opt-in --save-dir path writes one identity-keyed
# .lsv through host/save_file and reloads it on a second process, without
# changing the two-line standard output or the bundle.
# Usage: cmake -DRUNNER=... -DCONTENT=... -DWORK=... -P runner_save.cmake
#
# Fault prevented: a runner save that only round-trips inside one process, a
# second path builder or writer, a save that leaks into standard output, or a
# run that leaves a .srm beside the core-owned file.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
foreach(var RUNNER CONTENT WORK)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "runner_save: -D${var}= is required and must not be empty")
  endif()
endforeach()

# assert_digests(CASE OUT): standard output is exactly the two labelled lines.
function(assert_digests case out)
  string(REGEX REPLACE "\n$" "" trimmed "${out}")
  string(REPLACE "\n" ";" lines "${trimmed}")
  list(LENGTH lines line_count)
  if(NOT line_count EQUAL 2)
    message(FATAL_ERROR
      "runner_save: ${case}: expected 2 stdout lines, got ${line_count}:\n${out}")
  endif()
  set(want observation bundle)
  set(index 0)
  foreach(line IN LISTS lines)
    list(GET want ${index} kind)
    if(NOT line MATCHES "^${kind}_digest ([0-9a-f]+) \\(repeatability \\(R\\), not accuracy\\)$")
      message(FATAL_ERROR "runner_save: ${case}: bad ${kind} digest line: ${line}")
    endif()
    string(LENGTH "${CMAKE_MATCH_1}" digits)
    if(NOT digits EQUAL 64)
      message(FATAL_ERROR
        "runner_save: ${case}: ${kind} digest has ${digits} digits, expected 64")
    endif()
    math(EXPR index "${index} + 1")
  endforeach()
endfunction()

file(REMOVE_RECURSE "${WORK}")
# The module creates only its own lynxplosion/ subdirectory, so the frontend
# save directory must already exist.
file(MAKE_DIRECTORY "${WORK}" "${WORK}/saves")

# First process: no save exists, so the advance starts from power-on.
execute_process(
  COMMAND "${RUNNER}" --format lnx --content "${CONTENT}" --ticks 8000000
    --save-dir "${WORK}/saves" --out "${WORK}/save-a"
  RESULT_VARIABLE save_a_rc OUTPUT_VARIABLE save_a_out ERROR_VARIABLE save_a_err
  TIMEOUT 120)
if(NOT save_a_rc EQUAL 0)
  message(FATAL_ERROR
    "runner_save: first save run: exit ${save_a_rc}: ${save_a_err}")
endif()
assert_digests("first save run" "${save_a_out}")

file(GLOB saved_files LIST_DIRECTORIES false "${WORK}/saves/lynxplosion/*.lsv")
list(LENGTH saved_files saved_count)
if(NOT saved_count EQUAL 1)
  message(FATAL_ERROR
    "runner_save: first save run: ${saved_count} .lsv files under lynxplosion/, expected 1")
endif()
list(GET saved_files 0 saved_file)
file(SHA256 "${saved_file}" save_hash_a)
file(GLOB_RECURSE srm_files LIST_DIRECTORIES false "${WORK}/*.srm")
list(LENGTH srm_files srm_count)
if(NOT srm_count EQUAL 0)
  message(FATAL_ERROR "runner_save: first save run: a .srm appeared: ${srm_files}")
endif()

# Second process: it loads the first file, advances the same ticks and stores.
execute_process(
  COMMAND "${RUNNER}" --format lnx --content "${CONTENT}" --ticks 8000000
    --save-dir "${WORK}/saves" --out "${WORK}/save-b"
  RESULT_VARIABLE save_b_rc OUTPUT_VARIABLE save_b_out ERROR_VARIABLE save_b_err
  TIMEOUT 120)
if(NOT save_b_rc EQUAL 0)
  message(FATAL_ERROR
    "runner_save: second save run: exit ${save_b_rc}: ${save_b_err}")
endif()
assert_digests("second save run" "${save_b_out}")

file(GLOB saved_files LIST_DIRECTORIES false "${WORK}/saves/lynxplosion/*.lsv")
list(LENGTH saved_files saved_count)
if(NOT saved_count EQUAL 1)
  message(FATAL_ERROR
    "runner_save: second save run: ${saved_count} .lsv files under lynxplosion/, expected 1")
endif()
list(GET saved_files 0 saved_file)
file(SHA256 "${saved_file}" save_hash_b)
if(NOT save_hash_a STREQUAL save_hash_b)
  message(FATAL_ERROR
    "runner_save: the .lsv changed between two identical runs (${save_hash_a} != ${save_hash_b})")
endif()

file(REMOVE_RECURSE "${WORK}")
message(STATUS "runner_save: two runs leave one byte-identical .lsv and unchanged stdout")
