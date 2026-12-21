# runner.save: the runner's opt-in --save-dir path writes one identity-keyed
# .lsv through host/save_file and reloads it on a second process, while every
# negative control writes nothing and logs at most one line.
# Usage: cmake -DRUNNER=... -DCONTENT=... -DNO_EEPROM_CONTENT=... -DWORK=...
#        -P runner_save.cmake
#
# Fault prevented: a runner save that only round-trips inside one process, a
# second path builder or writer, a save that leaks into standard output, a run
# that leaves a .srm beside the core-owned file, a no-flag run that writes
# anyway, a missing directory that fails the run, a store that runs after a
# disabled open, or no-EEPROM content that writes a file or logs twice.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
foreach(var RUNNER CONTENT NO_EEPROM_CONTENT WORK)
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

# stderr_lines(CASE ERR OUT): count the standard-error lines. The count comes
# from newline matches, never from splitting on ";", because a reason string
# may contain a semicolon.
function(stderr_lines case err out)
  if("${err}" STREQUAL "")
    set(${out} 0 PARENT_SCOPE)
    return()
  endif()
  string(REGEX MATCHALL "\n" newlines "${err}")
  list(LENGTH newlines count)
  string(REGEX MATCH "\n$" trailing "${err}")
  if(trailing STREQUAL "")
    math(EXPR count "${count} + 1")
  endif()
  set(${out} ${count} PARENT_SCOPE)
endfunction()

# assert_no_files(CASE ROOT PATTERN): no file matching PATTERN is under ROOT.
function(assert_no_files case root pattern)
  file(GLOB_RECURSE found LIST_DIRECTORIES false "${root}/${pattern}")
  list(LENGTH found count)
  if(NOT count EQUAL 0)
    message(FATAL_ERROR "runner_save: ${case}: unexpected file(s): ${found}")
  endif()
endfunction()

# assert_no_dir_named(CASE ROOT NAME): no directory called NAME is under ROOT.
function(assert_no_dir_named case root name)
  file(GLOB_RECURSE entries LIST_DIRECTORIES true "${root}/*")
  foreach(entry IN LISTS entries)
    get_filename_component(entry_name "${entry}" NAME)
    if(entry_name STREQUAL "${name}")
      message(FATAL_ERROR "runner_save: ${case}: found a ${name} directory at ${entry}")
    endif()
  endforeach()
endfunction()

file(REMOVE_RECURSE "${WORK}")
# The module creates only its own lynxplosion/ subdirectory, so the frontend
# save directories must already exist. The absent-directory control relies on
# its own parent staying genuinely absent.
file(MAKE_DIRECTORY "${WORK}" "${WORK}/saves" "${WORK}/saves-noeeprom")

# No flag: the runner writes nothing and creates no core-owned directory.
execute_process(
  COMMAND "${RUNNER}" --format lnx --content "${CONTENT}" --ticks 8000000
    --out "${WORK}/no-flag"
  RESULT_VARIABLE noflag_rc OUTPUT_VARIABLE noflag_out ERROR_VARIABLE noflag_err
  TIMEOUT 120)
if(NOT noflag_rc EQUAL 0)
  message(FATAL_ERROR "runner_save: no flag: exit ${noflag_rc}: ${noflag_err}")
endif()
assert_digests("no flag" "${noflag_out}")
assert_no_files("no flag" "${WORK}" "*.lsv")
assert_no_dir_named("no flag" "${WORK}" "lynxplosion")
message(STATUS "runner_save: no flag writes nothing: ok")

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
assert_no_files("first save run" "${WORK}" "*.srm")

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
message(STATUS "runner_save: two runs leave one byte-identical .lsv and unchanged stdout: ok")

# A missing save directory disables persistence with exactly one line: a second
# line would mean the store ran against a disabled open. The parent must stay
# absent, so the module never creates a directory it does not own.
execute_process(
  COMMAND "${RUNNER}" --format lnx --content "${CONTENT}" --ticks 8000000
    --save-dir "${WORK}/absent/saves" --out "${WORK}/absent-out"
  RESULT_VARIABLE absent_rc OUTPUT_VARIABLE absent_out ERROR_VARIABLE absent_err
  TIMEOUT 120)
if(NOT absent_rc EQUAL 0)
  message(FATAL_ERROR
    "runner_save: absent directory: exit ${absent_rc}: ${absent_err}")
endif()
assert_digests("absent directory" "${absent_out}")
stderr_lines("absent directory" "${absent_err}" absent_lines)
string(FIND "${absent_err}" "save directory" absent_at)
if(NOT absent_lines EQUAL 1 OR absent_at EQUAL -1)
  message(FATAL_ERROR
    "runner_save: absent directory: expected one disabled line, got '${absent_err}'")
endif()
if(EXISTS "${WORK}/absent")
  message(FATAL_ERROR "runner_save: absent directory: the parent was created")
endif()
assert_no_files("absent directory" "${WORK}/absent-out" "*.lsv")
message(STATUS "runner_save: a missing save directory logs one line and exits 0: ok")

# Content with no EEPROM (the shim cart's byte 60 is zero) logs one line and
# writes nothing; the module is never opened.
execute_process(
  COMMAND "${RUNNER}" --format lnx --content "${NO_EEPROM_CONTENT}" --ticks 8000000
    --save-dir "${WORK}/saves-noeeprom" --out "${WORK}/noeeprom-out"
  RESULT_VARIABLE noeeprom_rc OUTPUT_VARIABLE noeeprom_out ERROR_VARIABLE noeeprom_err
  TIMEOUT 120)
if(NOT noeeprom_rc EQUAL 0)
  message(FATAL_ERROR
    "runner_save: no EEPROM: exit ${noeeprom_rc}: ${noeeprom_err}")
endif()
assert_digests("no EEPROM" "${noeeprom_out}")
stderr_lines("no EEPROM" "${noeeprom_err}" noeeprom_lines)
string(FIND "${noeeprom_err}" "no EEPROM" noeeprom_at)
if(NOT noeeprom_lines EQUAL 1 OR noeeprom_at EQUAL -1)
  message(FATAL_ERROR
    "runner_save: no EEPROM: expected one no-EEPROM line, got '${noeeprom_err}'")
endif()
assert_no_files("no EEPROM" "${WORK}/saves-noeeprom" "*.lsv")
message(STATUS "runner_save: content with no EEPROM logs one line and writes nothing: ok")

file(REMOVE_RECURSE "${WORK}")
message(STATUS "runner_save: save, reload and every negative control agree")
