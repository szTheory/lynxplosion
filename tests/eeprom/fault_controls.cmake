cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

# One CTest entry drives the EEPROM transcript/command/save mutants. Each fault
# copies the source tree, mutates exactly one anchor in core/eeprom.c, rebuilds
# lynx-test-eeprom with the project warning and sanitizer flags, and requires
# the mutant to exit 1 with its named assertion as the first ASSERT line. The
# clean case runs before and after the mutation so a broken harness cannot look
# like semantic detection.
foreach(required SOURCE_DIR BUILD_DIR TEST_BINARY C_COMPILER TRANSCRIPT GUEST_DIR FAULT_IDS)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "eeprom fault control: -D${required} is required")
  endif()
endforeach()

function(count_literal_occurrences text needle output_var)
  string(LENGTH "${needle}" needle_length)
  set(rest "${text}")
  set(count 0)
  while(TRUE)
    string(FIND "${rest}" "${needle}" position)
    if(position EQUAL -1)
      break()
    endif()
    math(EXPR count "${count} + 1")
    math(EXPR next "${position} + ${needle_length}")
    string(SUBSTRING "${rest}" ${next} -1 rest)
  endwhile()
  set(${output_var} "${count}" PARENT_SCOPE)
endfunction()

# run_case BINARY CASE OUTPUT: run one case with its fixed arguments and return
# the combined output and exit status.
function(run_case binary case output_var result_var)
  if(case STREQUAL "transcript")
    set(case_args "${GUEST_DIR}/93c46-16.lnx" "${TRANSCRIPT}" "${GUEST_DIR}")
  else()
    set(case_args "")
  endif()
  execute_process(
    COMMAND "${binary}" "${case}" ${case_args}
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
  set(${output_var} "${out}${err}" PARENT_SCOPE)
  set(${result_var} "${result}" PARENT_SCOPE)
endfunction()

function(require_clean label case)
  run_case("${TEST_BINARY}" "${case}" clean_output clean_result)
  if(NOT "${clean_result}" STREQUAL "0" OR
     clean_output MATCHES "ASSERT [^\r\n]* failed|CHECK\\([^\r\n]*\\) failed| == .* failed:")
    message(FATAL_ERROR
      "eeprom fault control: ${label} clean case '${case}' failed: exit=${clean_result}\n${clean_output}")
  endif()
endfunction()

string(REPLACE "," ";" fault_ids "${FAULT_IDS}")
if(fault_ids STREQUAL "")
  message(FATAL_ERROR "eeprom fault control: empty fault id in '${FAULT_IDS}'")
endif()

foreach(fault IN LISTS fault_ids)
  if("${fault}" STREQUAL "")
    message(FATAL_ERROR "eeprom fault control: empty fault id in '${FAULT_IDS}'")
  endif()

  if(fault STREQUAL "one_access_per_edge")
    set(case "transcript")
    set(assertion "eeprom\\.transcript\\.edge")
    set(mutant_source "core/eeprom.c")
    # Both clock edges advance the READ index: one access is treated as one
    # edge, so the decoded DO bits no longer match the transcript.
    set(anchor [=[        } else if (clk == 0u && e->clk != 0u) {
            /* CLK falling: the command-final edge and every READ edge are
               non-advancing dummies; the WRITE data-end commits. */
            if (e->phase == LYNX__EEPROM_PHASE_WRITE_DATA) {
]=])
    set(replacement [=[        } else if (clk == 0u && e->clk != 0u) {
            if (e->phase == LYNX__EEPROM_PHASE_READ) {
                const uint8_t mutant_read_bits = lynx__eeprom_data_bits(e->config);
                if (e->bit_count < mutant_read_bits) {
                    e->bit_count = (uint8_t)(e->bit_count + 1u);
                }
            }
            if (e->phase == LYNX__EEPROM_PHASE_WRITE_DATA) {
]=])
  elseif(fault STREQUAL "do_from_latch")
    set(case "transcript")
    set(assertion "eeprom\\.transcript\\.edge")
    set(mutant_source "core/eeprom.c")
    # The READ output is the raw IODAT latch, not the device bit. The busy
    # branch still gates poll_ready, so the guest reaches its marker and the
    # first named failure is the transcript edge.
    set(anchor [=[        output = eeprom_read_output_bit(e);]=])
    set(replacement [=[        output = (uint8_t)((m->cart.iodat >> 4) & 1u);
        (void)eeprom_read_output_bit(e);]=])
  elseif(fault STREQUAL "ewen_strict")
    set(case "commands")
    set(assertion "eeprom\\.ewen\\.93c46")
    set(mutant_source "core/eeprom.c")
    # Require the all-ones address field for EWEN, so the pinned 93C46 110000
    # field is ignored and the named EWEN assertion fails.
    set(anchor [=[        if (top_two == 0x03u) {
            e->ewen = 1u;]=])
    set(replacement [=[        if (address == (uint16_t)((1u << addr_bits) - 1u)) {
            e->ewen = 1u;]=])
  elseif(fault STREQUAL "busy_ignored")
    set(case "commands")
    set(assertion "eeprom\\.busy\\.window")
    set(mutant_source "core/eeprom.c")
    # A committed write sets no busy window, so the first busy-window check
    # fails; the write itself still commits, keeping the failure single.
    set(anchor [=[                    if (e->ewen != 0u) {
                        eeprom_unit_write(e, e->shift);
                        e->busy_until = eeprom_busy_until(tick);
                    }]=])
    set(replacement [=[                    if (e->ewen != 0u) {
                        eeprom_unit_write(e, e->shift);
                        e->busy_until = 0u;
                    }]=])
  elseif(fault STREQUAL "key_ignores_config")
    set(case "save")
    set(assertion "eeprom\\.key\\.config")
    set(mutant_source "core/eeprom.c")
    # The key omits the config byte, so two device configs share a key.
    set(anchor [=[    lynx__sha256_update(&hash, &m->eeprom.config, 1u);]=])
    set(replacement [=[    /* MUTANT: the config byte is omitted from the key. */]=])
  else()
    message(FATAL_ERROR "eeprom fault control: unsupported fault '${fault}'")
  endif()

  require_clean("before mutation" "${case}")

  file(REAL_PATH "${SOURCE_DIR}" source_root)
  file(REAL_PATH "${BUILD_DIR}" build_root)
  if(NOT IS_DIRECTORY "${source_root}" OR NOT IS_DIRECTORY "${build_root}")
    message(FATAL_ERROR "eeprom fault control: source and build roots must already exist")
  endif()

  string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef invocation_nonce)
  set(scratch "${build_root}/scratch/eeprom-fault-${fault}-${invocation_nonce}")
  if(EXISTS "${scratch}" OR IS_SYMLINK "${scratch}")
    message(FATAL_ERROR "eeprom fault control: invocation scratch path already exists")
  endif()
  file(MAKE_DIRECTORY "${scratch}")
  file(COPY "${source_root}/core" DESTINATION "${scratch}")
  file(COPY "${source_root}/include" DESTINATION "${scratch}")
  file(COPY "${source_root}/runner" DESTINATION "${scratch}")
  file(MAKE_DIRECTORY "${scratch}/tests/eeprom")
  file(COPY_FILE "${source_root}/tests/eeprom/test_eeprom.c"
       "${scratch}/tests/eeprom/test_eeprom.c")
  file(COPY_FILE "${source_root}/tests/check.h" "${scratch}/tests/check.h")
  if(NOT EXISTS "${build_root}/generated/build_id.c")
    message(FATAL_ERROR "eeprom fault control: current generated build identity is missing")
  endif()
  file(COPY_FILE "${build_root}/generated/build_id.c" "${scratch}/core/build_id.c")

  set(mutated_file "${scratch}/${mutant_source}")
  file(READ "${mutated_file}" source_before)
  count_literal_occurrences("${source_before}" "${anchor}" anchor_count)
  if(NOT anchor_count EQUAL 1)
    message(FATAL_ERROR
      "eeprom fault control: ${mutant_source} anchor matched ${anchor_count} times; exactly one is required")
  endif()
  string(REPLACE "${anchor}" "${replacement}" source_mutated "${source_before}")
  if(source_mutated STREQUAL source_before)
    message(FATAL_ERROR "eeprom fault control: ${mutant_source} mutation did not change the copied source")
  endif()
  file(WRITE "${mutated_file}" "${source_mutated}")

  file(WRITE "${scratch}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(lynx_eeprom_fault LANGUAGES C)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
add_executable(lynx-test-eeprom
  tests/eeprom/test_eeprom.c
  core/audio.c core/bus.c core/cart.c core/cpu.c core/cpu_profile.c core/input.c core/machine.c
  core/eeprom.c core/sha256.c core/snapshot.c core/suzy.c core/timer.c core/uart.c core/video.c core/build_id.c
  runner/bundle.c)
target_include_directories(lynx-test-eeprom PRIVATE include core runner tests)
target_compile_definitions(lynx-test-eeprom PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(lynx-test-eeprom PRIVATE
  -Wall -Wextra -Wpedantic -pedantic-errors -Wconversion -Wshadow -Werror
  -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
  -ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=.
  -ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=build)
target_link_options(lynx-test-eeprom PRIVATE -fsanitize=address,undefined)
]=])

  set(variant_build "${scratch}/build")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${scratch}" -B "${variant_build}" -G Ninja
      "-DCMAKE_C_COMPILER=${C_COMPILER}"
    RESULT_VARIABLE configure_result OUTPUT_VARIABLE configure_out
    ERROR_VARIABLE configure_err TIMEOUT 120)
  if(NOT "${configure_result}" STREQUAL "0")
    message(FATAL_ERROR
      "eeprom fault control: ${fault} mutant configure failed: ${configure_result}\n${configure_out}${configure_err}")
  endif()
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${variant_build}" --target lynx-test-eeprom
    RESULT_VARIABLE build_result OUTPUT_VARIABLE build_out ERROR_VARIABLE build_err
    TIMEOUT 300)
  if(NOT "${build_result}" STREQUAL "0")
    message(FATAL_ERROR
      "eeprom fault control: ${fault} mutant build failed: ${build_result}\n${build_out}${build_err}")
  endif()

  run_case("${variant_build}/lynx-test-eeprom" "${case}" mutant_output mutant_result)
  string(REGEX MATCH "ASSERT [^\r\n]* failed" first_assert "${mutant_output}")
  if("${mutant_result}" STREQUAL "Process terminated due to timeout" OR
     mutant_output MATCHES "AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:")
    message(FATAL_ERROR
      "eeprom fault control: ${fault} mutant runtime timeout/sanitizer fault\n${mutant_output}")
  endif()
  if(NOT "${mutant_result}" STREQUAL "1" OR first_assert STREQUAL "" OR
     NOT first_assert MATCHES "ASSERT ${assertion} failed")
    message(FATAL_ERROR
      "eeprom fault control: ${fault} mutant did not fail at '${assertion}' first: exit=${mutant_result} first_assert='${first_assert}'\n${mutant_output}")
  endif()

  require_clean("after mutation" "${case}")
  file(REMOVE_RECURSE "${scratch}")
  message(STATUS "eeprom fault proof: ${fault} case=${case} assertion=${assertion}")
endforeach()
