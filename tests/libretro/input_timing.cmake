# Builds the pinned av_probe fixture in owned scratch and runs the adapter's
# poll-at-top input-timing control against it. The scratch is removed on
# success and av_probe.bll is never written under build/toolchain.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

foreach(required ROOT TEST_BINARY WORK CA65 LD65 SOURCE CONFIG MANIFEST)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "input_timing: -D${required} is required")
  endif()
endforeach()

# Own the scratch before touching it: it must live under the build tree's
# libretro scratch directory and be named for this case.
set(expected_build_input "${ROOT}/build")
cmake_path(NORMAL_PATH expected_build_input OUTPUT_VARIABLE expected_build)
set(work_input "${WORK}")
cmake_path(NORMAL_PATH work_input OUTPUT_VARIABLE work_normal)
string(FIND "${work_normal}" "${expected_build}/" build_position)
cmake_path(GET work_normal FILENAME work_name)
cmake_path(GET work_normal PARENT_PATH work_parent)
cmake_path(GET work_parent FILENAME work_parent_name)
if(NOT build_position EQUAL 0 OR NOT work_name STREQUAL "input_timing" OR
   NOT work_parent_name STREQUAL "libretro")
  message(FATAL_ERROR "input_timing: refusing scratch outside its owned build directory: ${WORK}")
endif()

set(pin_dir "${ROOT}/build/pins/cc65")
set(tool_files "${pin_dir}/.lynx-build-files")
if(NOT EXISTS "${CA65}" OR NOT EXISTS "${LD65}" OR NOT EXISTS "${tool_files}")
  message(FATAL_ERROR "input_timing: pinned ca65/ld65 build is missing; scripts/check.sh owns pin preparation")
endif()
file(STRINGS "${ROOT}/pins.txt" cc65_pin_row REGEX "^cc65 ")
list(LENGTH cc65_pin_row cc65_pin_count)
if(NOT cc65_pin_count EQUAL 1)
  message(FATAL_ERROR "input_timing: cc65 source pin is missing or ambiguous")
endif()
string(REGEX REPLACE "^[^ ]+ +[^ ]+ +[^ ]+ +([^ ]+)$" "\\1" cc65_pin "${cc65_pin_row}")
file(READ "${pin_dir}/.lynx-pin" cc65_pin_marker)
string(STRIP "${cc65_pin_marker}" cc65_pin_marker)
file(STRINGS "${pin_dir}/.lynx-build" cc65_stamp_pin REGEX "^pin_sha256 = ")
file(STRINGS "${pin_dir}/.lynx-build" cc65_stamp_recipe REGEX "^recipe = ")
file(STRINGS "${tool_files}" cc65_record_pin REGEX "^# pin_sha256 = ")
file(STRINGS "${tool_files}" cc65_record_recipe REGEX "^# recipe = ")
if(NOT cc65_pin_marker STREQUAL cc65_pin OR
   NOT cc65_stamp_pin STREQUAL "pin_sha256 = ${cc65_pin}" OR
   NOT cc65_stamp_recipe STREQUAL "recipe = 1" OR
   NOT cc65_record_pin STREQUAL "# pin_sha256 = ${cc65_pin}" OR
   NOT cc65_record_recipe STREQUAL "# recipe = 1")
  message(FATAL_ERROR "input_timing: cc65 build record is not bound to the pinned source and recipe")
endif()
file(SHA256 "${CA65}" ca65_sha)
file(SHA256 "${LD65}" ld65_sha)
file(STRINGS "${tool_files}" ca65_record REGEX "^[0-9a-f]+ bin/ca65$")
file(STRINGS "${tool_files}" ld65_record REGEX "^[0-9a-f]+ bin/ld65$")
if(NOT ca65_record MATCHES "^${ca65_sha} bin/ca65$" OR
   NOT ld65_record MATCHES "^${ld65_sha} bin/ld65$")
  message(FATAL_ERROR "input_timing: pinned assembler/linker bytes differ from their local successful build record")
endif()

file(SHA256 "${SOURCE}" source_sha)
file(SHA256 "${CONFIG}" config_sha)
file(STRINGS "${MANIFEST}" manifest_source REGEX "^sha256 = ")
file(STRINGS "${MANIFEST}" manifest_config REGEX "^av_config_sha256 = ")
if(NOT manifest_source STREQUAL "sha256 = ${source_sha}" OR
   NOT manifest_config STREQUAL "av_config_sha256 = ${config_sha}")
  message(FATAL_ERROR "input_timing: source/config disagree with the fixture provenance manifest")
endif()

file(REMOVE_RECURSE "${work_normal}")
file(MAKE_DIRECTORY "${work_normal}")
file(REAL_PATH "${work_normal}" work_real)
if(NOT work_real STREQUAL work_normal)
  message(FATAL_ERROR "input_timing: refusing redirected scratch directory: ${work_normal}")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=/usr/bin:/bin"
    "CC65_HOME=${pin_dir}" "${CA65}" --cpu 65SC02
    -o "${work_normal}/av_probe.o" "${SOURCE}"
  WORKING_DIRECTORY "${work_normal}" TIMEOUT 30 RESULT_VARIABLE ca_rc
  OUTPUT_VARIABLE ca_out ERROR_VARIABLE ca_err)
if(NOT ca_rc STREQUAL "0")
  message(FATAL_ERROR "input_timing: pinned ca65 failed to assemble av_probe.s\n${ca_out}${ca_err}")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PATH=/usr/bin:/bin"
    "CC65_HOME=${pin_dir}" "${LD65}" -C "${CONFIG}"
    -Ln "${work_normal}/av_probe.lbl" -o "${work_normal}/av_probe.bll"
    "${work_normal}/av_probe.o"
  WORKING_DIRECTORY "${work_normal}" TIMEOUT 30 RESULT_VARIABLE ld_rc
  OUTPUT_VARIABLE ld_out ERROR_VARIABLE ld_err)
if(NOT ld_rc STREQUAL "0" OR NOT EXISTS "${work_normal}/av_probe.bll" OR
   NOT EXISTS "${work_normal}/av_probe.lbl")
  message(FATAL_ERROR "input_timing: pinned ld65 failed to link av_probe\n${ld_out}${ld_err}")
endif()
file(REMOVE "${work_normal}/av_probe.o")

file(SHA256 "${work_normal}/av_probe.bll" guest_sha)
file(SIZE "${work_normal}/av_probe.bll" guest_size)
file(STRINGS "${MANIFEST}" manifest_guest REGEX "^av_guest_sha256 = ")
file(STRINGS "${MANIFEST}" manifest_guest_size REGEX "^av_guest_bytes = ")
if(NOT manifest_guest STREQUAL "av_guest_sha256 = ${guest_sha}" OR
   NOT manifest_guest_size STREQUAL "av_guest_bytes = ${guest_size}")
  message(FATAL_ERROR "input_timing: source-built BLL bytes differ from the project fixture manifest")
endif()

execute_process(COMMAND "${TEST_BINARY}" input_timing "${work_normal}/av_probe.bll"
  TIMEOUT 60 RESULT_VARIABLE test_rc
  OUTPUT_VARIABLE test_out ERROR_VARIABLE test_err)
if(NOT test_rc STREQUAL "0")
  message(FATAL_ERROR "input_timing: poll-at-top control failed (${test_rc})\n${test_out}${test_err}\nArtifacts retained under ${work_normal}")
endif()

file(REMOVE_RECURSE "${work_normal}")
if(EXISTS "${work_normal}" OR IS_SYMLINK "${work_normal}")
  message(FATAL_ERROR "input_timing: successful scratch cleanup failed: ${work_normal}")
endif()
if(EXISTS "${ROOT}/build/toolchain/av_probe.bll")
  message(FATAL_ERROR "input_timing: av_probe.bll must never be left in build/toolchain")
endif()

message(STATUS "input_timing: pinned av_probe built in owned scratch; the poll-at-top press landed at its measured frame")
