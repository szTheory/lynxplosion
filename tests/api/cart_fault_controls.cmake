cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

foreach(required SOURCE_DIR BUILD_DIR API_TEST_BINARY C_COMPILER FAULT_ID)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "cart fault control: -D${required} is required")
  endif()
endforeach()

# Each control mutates exactly one cart rule in a copied source tree, rebuilds
# the API test binary and requires the mutant to fail exactly its named
# assertion with exit 1. The clean case runs before and after the mutation.
if(FAULT_ID STREQUAL "counter_width")
  set(API_CASE "cart_counter")
  set(API_TAP_CASE "cart_counter")
  set(MUTANT_SOURCE "core/cart.c")
  # The mask literal also bounds the format-11 record validator, so anchor the
  # trailing-edge increment by its context to keep exactly one mutation site.
  set(anchor [=[& LYNX__CART_COUNTER_MASK]=])
  set(replacement [=[& 0xFFFu]=])
  set(assertion_id "cart.fault.counter-width-is-11-bits")
  set(assertion_pattern "cart\\.fault\\.counter-width-is-11-bits")
elseif(FAULT_ID STREQUAL "early_grant")
  set(API_CASE "cart_hold")
  set(API_TAP_CASE "cart_hold")
  set(MUTANT_SOURCE "core/machine.c")
  set(anchor [=[    if (at < lynx__cart_hold_until(m)) at = lynx__cart_hold_until(m);
]=])
  set(replacement [=[]=])
  set(assertion_id "cart.fault.sprite-grant-waits-for-cart-hold")
  set(assertion_pattern "cart\\.fault\\.sprite-grant-waits-for-cart-hold")
elseif(FAULT_ID STREQUAL "shim_counter_drift")
  set(API_CASE "lnx_shim_load")
  set(API_TAP_CASE "lnx_shim_load")
  # The recipe guarantees the four-byte loop tail occurs exactly once in the
  # image and the header initializer is one line, so the anchor is unique.
  set(MUTANT_SOURCE "core/shim_image.h")
  set(anchor [=[0xE8, 0xE0, 0x34, 0xD0]=])
  set(replacement [=[0xE8, 0xE0, 0x33, 0xD0]=])
  set(assertion_id "shim.fault.counter-is-52-at-jump")
  set(assertion_pattern "shim\\.fault\\.counter-is-52-at-jump")
elseif(FAULT_ID STREQUAL "block_shift_11")
  set(API_CASE "cart_bank_map")
  set(API_TAP_CASE "cart_bank_map")
  set(MUTANT_SOURCE "core/cart.c")
  # A fixed shift-11 is right only for a 2048-byte block, so the 512 and 1024
  # sweeps must fail while the 2048 sweep still passes.
  set(anchor [=[(uint32_t)cart->block * cart->block_size +]=])
  set(replacement [=[((uint32_t)cart->block << 11) +]=])
  set(assertion_id "cart.fault.bank-map-address-composition")
  set(assertion_pattern "cart\\.fault\\.bank-map-address-composition")
elseif(FAULT_ID STREQUAL "fixed_block_1024")
  set(API_CASE "cart_bank_map")
  set(API_TAP_CASE "cart_bank_map")
  set(MUTANT_SOURCE "core/cart.c")
  # A fixed 1024-byte block is right only for the 256 KiB size.
  set(anchor [=[(uint32_t)cart->block * cart->block_size +]=])
  set(replacement [=[(uint32_t)cart->block * 1024u +]=])
  set(assertion_id "cart.fault.bank-map-address-composition")
  set(assertion_pattern "cart\\.fault\\.bank-map-address-composition")
elseif(FAULT_ID STREQUAL "constant_pattern")
  set(API_CASE "cart_bank_map")
  set(API_TAP_CASE "cart_bank_map")
  set(MUTANT_SOURCE "tests/api/test_api.c")
  # Dropping the page term leaves the pattern constant across pages at the
  # same offset, so two page signatures alias and distinctness must fail.
  set(anchor [=[(absolute / page0) * 73u]=])
  set(replacement [=[0u * 73u]=])
  set(assertion_id "cart.fault.bank-map-distinct-pages")
  set(assertion_pattern "cart\\.fault\\.bank-map-distinct-pages")
elseif(FAULT_ID STREQUAL "bank1_ignored")
  set(API_CASE "cart_bank1_compose")
  set(API_TAP_CASE "cart_bank1_compose")
  set(MUTANT_SOURCE "core/cart.c")
  # The full bank-1 composition prefix matches exactly once: the supplied-end
  # helper returns capacity + data_len1 and bank 0 has no capacity term.
  set(anchor [=[return cart->capacity + (uint32_t)cart->block * cart->block_size1 +]=])
  set(replacement [=[return 0u +]=])
  set(assertion_id "cart.fault.bank1-address-composition")
  set(assertion_pattern "cart\\.fault\\.bank1-address-composition")
elseif(FAULT_ID STREQUAL "bank1_block_size")
  set(API_CASE "cart_bank1_compose")
  set(API_TAP_CASE "cart_bank1_compose")
  set(MUTANT_SOURCE "core/cart.c")
  # The bank-1 branch must use page1 (block_size1), not the bank-0 block size.
  # The 512+1024 fixture makes the two sizes distinct, so substituting the
  # bank-0 field misaddresses bank 1 and fails the single composed assertion.
  set(anchor [=[        return cart->capacity + (uint32_t)cart->block * cart->block_size1 +
               ((uint32_t)cart->counter & (cart->block_size1 - 1u));
]=])
  set(replacement [=[        return cart->capacity + (uint32_t)cart->block * cart->block_size +
               ((uint32_t)cart->counter & (cart->block_size - 1u));
]=])
  set(assertion_id "cart.fault.bank1-address-composition")
  set(assertion_pattern "cart\\.fault\\.bank1-address-composition")
elseif(FAULT_ID STREQUAL "cs1_no_advance")
  set(API_CASE "cart_bank_cs1")
  set(API_TAP_CASE "cart_bank_cs1")
  set(MUTANT_SOURCE "core/cart.c")
  # The absent-CS1 if line is unique even though the two assignment lines
  # also appear in the beyond-supplied branch.
  set(anchor [=[    if (bank1 && m->cart.capacity1 == 0u) {
        m->cart.read_addr = LYNX__CART_READ_ADDR_NONE;
        m->cart.read_data = LYNX__CART_OPEN_BUS;
]=])
  set(replacement [=[    if (bank1 && m->cart.capacity1 == 0u) {
        m->cart.read_addr = LYNX__CART_READ_ADDR_NONE;
        m->cart.read_data = LYNX__CART_OPEN_BUS;
        m->cart.read_pending = 0u;
        m->cart.release_tick = 0u;
]=])
  set(assertion_id "cart.fault.cs1-absent-read-advances")
  set(assertion_pattern "cart\\.fault\\.cs1-absent-read-advances")
else()
  message(FATAL_ERROR "cart fault control: unsupported fault '${FAULT_ID}'")
endif()

file(REAL_PATH "${SOURCE_DIR}" source_root)
file(REAL_PATH "${BUILD_DIR}" build_root)
if(NOT IS_DIRECTORY "${source_root}" OR NOT IS_DIRECTORY "${build_root}")
  message(FATAL_ERROR "cart fault control: source and build roots must already exist")
endif()

string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef invocation_nonce)
set(scratch "${build_root}/scratch/cart-fault-${FAULT_ID}-${invocation_nonce}")
set(owner_file "${scratch}/.lynx-fault-owner")
set(owner_value "source=${source_root}\nfault=${FAULT_ID}\nnonce=${invocation_nonce}\n")
if(EXISTS "${scratch}" OR IS_SYMLINK "${scratch}")
  message(FATAL_ERROR "cart fault control: invocation scratch path already exists")
endif()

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

function(run_clean_case stage output_failure output_seconds)
  string(TIMESTAMP started "%s" UTC)
  execute_process(
    COMMAND "${API_TEST_BINARY}" "${API_CASE}"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 20)
  string(TIMESTAMP ended "%s" UTC)
  math(EXPR elapsed "${ended} - ${started}")
  set(output "${out}${err}")
  if(NOT "${result}" STREQUAL "0" OR
     NOT output MATCHES "ok 1 - api\\.${API_TAP_CASE}" OR
     output MATCHES "ASSERT [^\r\n]* failed|CHECK\\([^\r\n]*\\) failed| == .* failed:")
    set(${output_failure} "${stage} fresh clean API positive failed: exit=${result}\n${output}" PARENT_SCOPE)
    set(${output_seconds} "${elapsed}" PARENT_SCOPE)
    return()
  endif()
  set(${output_failure} "" PARENT_SCOPE)
  set(${output_seconds} "${elapsed}" PARENT_SCOPE)
endfunction()

function(run_semantic_fault output_failure output_result)
  file(MAKE_DIRECTORY "${scratch}")
  file(REAL_PATH "${scratch}" scratch_root)
  string(FIND "${scratch_root}/" "${build_root}/" contained_at)
  if(NOT contained_at EQUAL 0 OR scratch_root STREQUAL build_root OR
     IS_SYMLINK "${scratch}" OR IS_SYMLINK "${owner_file}" OR EXISTS "${owner_file}")
    set(${output_failure} "refusing scratch outside build root, via symlink, or with a preexisting owner marker" PARENT_SCOPE)
    return()
  endif()
  file(WRITE "${owner_file}" "${owner_value}")

  set(variant_source "${scratch_root}/src")
  set(variant_build "${scratch_root}/build")
  file(MAKE_DIRECTORY "${variant_source}/runner" "${variant_source}/tests/api"
       "${variant_source}/tests/cpu")
  file(COPY "${source_root}/core" DESTINATION "${variant_source}")
  file(COPY "${source_root}/include" DESTINATION "${variant_source}")
  file(SHA256 "${source_root}/core/uart.c" sentinel_source_sha256)
  file(SHA256 "${variant_source}/core/uart.c" copied_sentinel_sha256)
  if(NOT copied_sentinel_sha256 STREQUAL sentinel_source_sha256)
    set(${output_failure} "clean copied sentinel source identity differs" PARENT_SCOPE)
    return()
  endif()
  foreach(relative IN ITEMS
      runner/bundle.c runner/bundle.h tests/api/test_api.c tests/check.h
      tests/cpu/flat_bus.h)
    file(COPY_FILE "${source_root}/${relative}" "${variant_source}/${relative}")
  endforeach()
  if(NOT EXISTS "${build_root}/generated/build_id.c")
    set(${output_failure} "current generated build identity is missing" PARENT_SCOPE)
    return()
  endif()
  file(COPY_FILE "${build_root}/generated/build_id.c"
       "${variant_source}/core/build_id.c")

  set(mutated_file "${variant_source}/${MUTANT_SOURCE}")
  file(READ "${mutated_file}" source_before)
  file(SHA256 "${source_root}/${MUTANT_SOURCE}" clean_source_sha256)
  file(SHA256 "${mutated_file}" copied_source_sha256)
  if(NOT copied_source_sha256 STREQUAL clean_source_sha256)
    set(${output_failure} "clean copied-source hash does not match the live source" PARENT_SCOPE)
    return()
  endif()
  count_literal_occurrences("${source_before}" "${anchor}" anchor_count)
  if(NOT anchor_count EQUAL 1)
    set(${output_failure} "${MUTANT_SOURCE} anchor matched ${anchor_count} times; exactly one is required" PARENT_SCOPE)
    return()
  endif()
  string(REPLACE "${anchor}" "${replacement}" source_mutated "${source_before}")
  if(source_mutated STREQUAL source_before)
    set(${output_failure} "${MUTANT_SOURCE} mutation did not change copied source" PARENT_SCOPE)
    return()
  endif()
  file(WRITE "${mutated_file}" "${source_mutated}")
  file(SHA256 "${mutated_file}" mutant_source_sha256)
  if(mutant_source_sha256 STREQUAL clean_source_sha256)
    set(${output_failure} "mutated source hash did not change" PARENT_SCOPE)
    return()
  endif()

  file(WRITE "${variant_source}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.25)
project(lynx_cart_fault LANGUAGES C)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
add_executable(lynx-test-api
  tests/api/test_api.c
  core/audio.c core/bus.c core/cart.c core/cpu.c core/cpu_profile.c core/input.c core/machine.c
  core/eeprom.c core/sha256.c core/snapshot.c core/suzy.c core/timer.c core/uart.c core/video.c core/build_id.c
  runner/bundle.c)
target_include_directories(lynx-test-api PRIVATE include core runner tests tests/cpu)
target_compile_definitions(lynx-test-api PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(lynx-test-api PRIVATE
  -Wall -Wextra -Wpedantic -pedantic-errors -Wconversion -Wshadow -Werror
  -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
  -ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=.
  -ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=build)
target_link_options(lynx-test-api PRIVATE -fsanitize=address,undefined)
]=])

  file(SHA256 "${variant_source}/CMakeLists.txt" mutant_config_sha256)
  file(SHA256 "${variant_source}/core/build_id.c" build_id_sha256)
  string(TIMESTAMP configure_started "%s" UTC)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${variant_source}" -B "${variant_build}" -G Ninja
      "-DCMAKE_C_COMPILER=${C_COMPILER}"
    RESULT_VARIABLE configure_result OUTPUT_VARIABLE configure_out
    ERROR_VARIABLE configure_err TIMEOUT 60)
  if(NOT "${configure_result}" STREQUAL "0")
    set(${output_failure} "mutant configure failed; not semantic detection: ${configure_result}\n${configure_out}${configure_err}" PARENT_SCOPE)
    return()
  endif()
  string(TIMESTAMP configure_ended "%s" UTC)
  math(EXPR configure_seconds "${configure_ended} - ${configure_started}")

  string(TIMESTAMP build_started "%s" UTC)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${variant_build}" --target lynx-test-api
    RESULT_VARIABLE build_result OUTPUT_VARIABLE build_out ERROR_VARIABLE build_err
    TIMEOUT 120)
  if(NOT "${build_result}" STREQUAL "0")
    set(${output_failure} "mutant compile/link failed; not semantic detection: ${build_result}\n${build_out}${build_err}" PARENT_SCOPE)
    return()
  endif()
  string(TIMESTAMP build_ended "%s" UTC)
  math(EXPR build_seconds "${build_ended} - ${build_started}")

  string(TIMESTAMP child_started "%s" UTC)
  execute_process(
    COMMAND "${variant_build}/lynx-test-api" "${API_CASE}"
    RESULT_VARIABLE mutant_result OUTPUT_VARIABLE mutant_out ERROR_VARIABLE mutant_err
    TIMEOUT 20)
  string(TIMESTAMP child_ended "%s" UTC)
  math(EXPR child_seconds "${child_ended} - ${child_started}")
  set(mutant_output "${mutant_out}${mutant_err}")
  string(REGEX MATCHALL "ASSERT [^\r\n]* failed" mutant_assertions "${mutant_output}")
  list(LENGTH mutant_assertions assertion_count)
  if("${mutant_result}" STREQUAL "Process terminated due to timeout" OR
     mutant_output MATCHES "AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:")
    set(${output_failure} "mutant runtime timeout/sanitizer fault; not semantic detection: exit=${mutant_result}\n${mutant_output}" PARENT_SCOPE)
    return()
  endif()
  if(NOT "${mutant_result}" STREQUAL "1" OR NOT assertion_count EQUAL 1 OR
     NOT mutant_output MATCHES "ASSERT ${assertion_pattern} failed" OR
     mutant_output MATCHES "CHECK\\([^\r\n]*\\) failed| == .* failed:" OR
     NOT mutant_output MATCHES "not ok 1 - api\\.${API_TAP_CASE}")
    set(${output_failure} "mutant did not fail exactly its intended assertion with exit 1: exit=${mutant_result}\n${mutant_output}" PARENT_SCOPE)
    return()
  endif()

  file(SHA256 "${variant_build}/lynx-test-api" mutant_binary_sha256)
  set(${output_result}
      "fault=${FAULT_ID} case=api.${API_TAP_CASE} assertion=${assertion_id} exit=1 profile=none policy=legacy_flat5 clean_source=${clean_source_sha256} mutant_source=${mutant_source_sha256} sentinel_source=${sentinel_source_sha256} build_id=${build_id_sha256} config=${mutant_config_sha256} binary=${mutant_binary_sha256} configure_s=${configure_seconds} build_s=${build_seconds} child_s=${child_seconds} nonce=${invocation_nonce}"
      PARENT_SCOPE)
  set(${output_failure} "" PARENT_SCOPE)
endfunction()

run_clean_case("before mutation" failure_before positive_before_seconds)
if(NOT "${failure_before}" STREQUAL "")
  message(FATAL_ERROR "cart fault control: ${failure_before}")
endif()
run_semantic_fault(failure_mutant mutant_result)
if(NOT "${failure_mutant}" STREQUAL "")
  message(FATAL_ERROR "cart fault control: ${failure_mutant}; owned diagnostic scratch retained at ${scratch}")
endif()
run_clean_case("after mutation" failure_after positive_after_seconds)
if(NOT "${failure_after}" STREQUAL "")
  message(FATAL_ERROR "cart fault control: ${failure_after}; owned diagnostic scratch retained at ${scratch}")
endif()

file(REAL_PATH "${scratch}" final_scratch_root)
string(FIND "${final_scratch_root}/" "${build_root}/" final_contained_at)
if(NOT final_contained_at EQUAL 0 OR final_scratch_root STREQUAL build_root OR
   IS_SYMLINK "${scratch}" OR IS_SYMLINK "${owner_file}" OR NOT EXISTS "${owner_file}")
  message(FATAL_ERROR "cart fault control: scratch containment/owner proof failed; retained at ${scratch}")
endif()
file(READ "${owner_file}" final_owner)
if(NOT final_owner STREQUAL owner_value)
  message(FATAL_ERROR "cart fault control: owner nonce/source/fault changed; retained at ${scratch}")
endif()
file(REMOVE_RECURSE "${final_scratch_root}")
if(EXISTS "${scratch}" OR IS_SYMLINK "${scratch}")
  message(FATAL_ERROR "cart fault control: verified scratch cleanup did not complete")
endif()
message(STATUS "cart fault proof: ${mutant_result}; clean positives=${positive_before_seconds}s/${positive_after_seconds}s; scratch=removed-after-owner-check")
