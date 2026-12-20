cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

# det.eeprom_fresh: two fresh processes produce and restore the same snapshot
# and the same EEPROM save bytes. Fault prevented: a snapshot or save that only
# round-trips inside one process, or a restore that accepts a different content
# identity and writes output anyway.
#
# Usage: cmake -DTEST=... -DCONTENT=... -DMISMATCH_CONTENT=... -DWORK=...
#              -P fresh.cmake
foreach(var TEST CONTENT MISMATCH_CONTENT WORK)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "eeprom fresh: -D${var} is required")
  endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/a" "${WORK}/b" "${WORK}/refuse")

execute_process(
  COMMAND "${TEST}" fresh_save "${CONTENT}" "${WORK}/a/snapshot.bin"
    "${WORK}/a/save.bin"
  RESULT_VARIABLE save_rc OUTPUT_VARIABLE save_out ERROR_VARIABLE save_err
  TIMEOUT 120)
if(NOT save_rc EQUAL 0)
  message(FATAL_ERROR
    "eeprom.fresh: fresh_save failed: exit=${save_rc}\n${save_out}${save_err}")
endif()
if(NOT EXISTS "${WORK}/a/snapshot.bin" OR NOT EXISTS "${WORK}/a/save.bin")
  message(FATAL_ERROR "eeprom.fresh: fresh_save wrote no snapshot.bin or save.bin")
endif()

execute_process(
  COMMAND "${TEST}" fresh_restore "${CONTENT}" "${WORK}/a/snapshot.bin"
    "${WORK}/b/save.bin" "${WORK}/b/snapshot.bin"
  RESULT_VARIABLE restore_rc OUTPUT_VARIABLE restore_out
  ERROR_VARIABLE restore_err TIMEOUT 120)
if(NOT restore_rc EQUAL 0)
  message(FATAL_ERROR
    "eeprom.fresh: fresh_restore failed: exit=${restore_rc}\n${restore_out}${restore_err}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/a/save.bin"
    "${WORK}/b/save.bin"
  RESULT_VARIABLE save_same)
if(NOT save_same EQUAL 0)
  message(FATAL_ERROR
    "eeprom.fresh: save.bin differs between the save and restore processes")
endif()
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/a/snapshot.bin"
    "${WORK}/b/snapshot.bin"
  RESULT_VARIABLE snapshot_same)
if(NOT snapshot_same EQUAL 0)
  message(FATAL_ERROR
    "eeprom.fresh: snapshot.bin differs between the save and restore processes")
endif()

# The refusal control: a different-content image must refuse the snapshot and
# write neither output. The refuse directory exists, so an accepted restore
# would leave the files behind and fail the control.
execute_process(
  COMMAND "${TEST}" fresh_restore "${MISMATCH_CONTENT}"
    "${WORK}/a/snapshot.bin" "${WORK}/refuse/save.bin"
    "${WORK}/refuse/snapshot.bin"
  RESULT_VARIABLE refuse_rc OUTPUT_VARIABLE refuse_out
  ERROR_VARIABLE refuse_err TIMEOUT 120)
if(refuse_rc EQUAL 0)
  message(FATAL_ERROR "eeprom.fresh: a wrong-content restore was accepted")
endif()
if(EXISTS "${WORK}/refuse/save.bin" OR EXISTS "${WORK}/refuse/snapshot.bin")
  message(FATAL_ERROR
    "eeprom.fresh: a refused restore wrote output: eeprom.fresh.refusal")
endif()

file(REMOVE_RECURSE "${WORK}")
message(STATUS
  "eeprom.fresh: two processes agree on save.bin and snapshot.bin; the mismatch is refused")
