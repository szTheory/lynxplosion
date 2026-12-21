cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

# libretro.save_persist / save_corrupt / save_reset / save_periodic /
# save_unserialize: drive the adapter's save lifecycle through one or two
# separate processes against one save directory.
#
# The frontend save directory is created here because host/save_file creates
# only its own lynxplosion/ subdirectory; a missing parent would silently
# disable persistence and the case would pass vacuously. WORK is removed on
# success so no .lsv reaches the artifact scan.
#
# Usage: cmake -DTEST=... -DCONTENT=... -DWRONG_CONTENT=... -DWORK=...
#              -DCASE=persist|corrupt|reset|periodic|unserialize -P save_persist.cmake
foreach(var TEST CONTENT WRONG_CONTENT WORK CASE)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "save_persist: -D${var} is required")
  endif()
endforeach()

function(save_run)
  # save_run(<case> <content> [mode])
  set(args "${ARGV0}" "${ARGV1}" "${WORK}/saves")
  if(ARGC GREATER 2)
    list(APPEND args "${ARGV2}")
  endif()
  execute_process(
    COMMAND "${TEST}" ${args}
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR
      "save_persist ${CASE}: ${ARGV0} failed: exit=${rc}\n${out}${err}")
  endif()
endfunction()

function(expect_one_lsv)
  file(GLOB lsv "${WORK}/saves/lynxplosion/*.lsv")
  list(LENGTH lsv count)
  if(NOT count EQUAL 1)
    message(FATAL_ERROR
      "save_persist ${CASE}: expected exactly one .lsv, found ${count}: ${lsv}")
  endif()
  set(LYNX_LSV "${lsv}" PARENT_SCOPE)
endfunction()

function(expect_no_srm)
  file(GLOB_RECURSE srm "${WORK}/saves/*.srm")
  if(srm)
    message(FATAL_ERROR "save_persist ${CASE}: a .srm was created: ${srm}")
  endif()
endfunction()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/saves")

if(CASE STREQUAL "persist")
  # Process 1: save, exit. Exactly one identity-and-config-keyed file, no .srm.
  save_run(save_write "${CONTENT}")
  expect_one_lsv()
  set(first_lsv "${LYNX_LSV}")
  expect_no_srm()
  file(SHA256 "${first_lsv}" first_hash)

  # Process 2: reload with no guest progress. The file must stay byte-identical.
  save_run(save_reload "${CONTENT}" read)
  file(SHA256 "${first_lsv}" reload_hash)
  if(NOT reload_hash STREQUAL first_hash)
    message(FATAL_ERROR "save_persist: the reload changed the save file")
  endif()

  # Process 3: a different content identity. It must add its own keyed file and
  # leave the first content's file untouched.
  save_run(save_reload "${WRONG_CONTENT}" noread)
  file(GLOB lsv "${WORK}/saves/lynxplosion/*.lsv")
  list(LENGTH lsv count)
  if(NOT count EQUAL 2)
    message(FATAL_ERROR
      "save_persist: expected one .lsv per key, found ${count}: ${lsv}")
  endif()
  if(NOT EXISTS "${first_lsv}")
    message(FATAL_ERROR "save_persist: the wrong content removed the first save")
  endif()
  file(SHA256 "${first_lsv}" after_hash)
  if(NOT after_hash STREQUAL first_hash)
    message(FATAL_ERROR "save_persist: the wrong content changed the first save")
  endif()
  expect_no_srm()
elseif(CASE STREQUAL "corrupt")
  save_run(save_corrupt "${CONTENT}")
  expect_one_lsv()
  expect_no_srm()
elseif(CASE STREQUAL "reset")
  save_run(save_reset "${CONTENT}")
  expect_one_lsv()
  expect_no_srm()
elseif(CASE STREQUAL "periodic")
  save_run(save_periodic "${CONTENT}")
  expect_one_lsv()
  expect_no_srm()
elseif(CASE STREQUAL "unserialize")
  save_run(save_unserialize "${CONTENT}")
  expect_one_lsv()
  expect_no_srm()
else()
  message(FATAL_ERROR "save_persist: unknown CASE ${CASE}")
endif()

file(REMOVE_RECURSE "${WORK}")
message(STATUS "save_persist ${CASE}: ok")
