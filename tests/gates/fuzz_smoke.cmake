# Fuzz harness smoke driver, used as
#   cmake -DROOT=... -DCC=... -DCORE_LIB=... -DWORK=... -DHARNESS=... \
#         -DMODE=<load|restore> -P fuzz_smoke.cmake
#
# Fault prevented: a harness that no longer compiles warning-clean, aborts on a
# malformed input, or silently stops reaching the paths it exists to cover.
# This builds the harness and tests/gates/fuzz_driver.c against the check
# build's ASan core, then runs the driver's fixed input set. It never starts
# libFuzzer; the mutation loop belongs to scripts/fuzz.sh.
if(NOT ROOT OR NOT CC OR NOT CORE_LIB OR NOT WORK OR NOT HARNESS OR NOT MODE)
  message(FATAL_ERROR "fuzz_smoke: ROOT, CC, CORE_LIB, WORK, HARNESS and MODE are required")
endif()
if(NOT EXISTS "${HARNESS}")
  message(FATAL_ERROR "fuzz_smoke: harness ${HARNESS} does not exist")
endif()
if(NOT EXISTS "${CORE_LIB}")
  message(FATAL_ERROR "fuzz_smoke: core library ${CORE_LIB} does not exist")
endif()
if(MODE STREQUAL "load")
  set(defines -DFUZZ_HARNESS_STATS)
elseif(MODE STREQUAL "restore")
  set(defines -DFUZZ_HARNESS_STATS -DDRIVER_RESTORE)
elseif(MODE STREQUAL "lnx")
  set(defines -DFUZZ_HARNESS_STATS -DDRIVER_LNX)
elseif(MODE STREQUAL "cart_eeprom")
  set(defines -DFUZZ_HARNESS_STATS -DDRIVER_CART_EEPROM)
else()
  message(FATAL_ERROR "fuzz_smoke: MODE must be load, restore, lnx or cart_eeprom, not '${MODE}'")
endif()

file(MAKE_DIRECTORY "${WORK}")
set(out "${WORK}/fuzz-${MODE}")
set(flags -std=c17
  -I${ROOT}/include -I${ROOT}/core -I${ROOT}/fuzz
  -Wall -Wextra -Wpedantic -pedantic-errors -Wconversion -Wshadow -Werror)
set(sanitized -fsanitize=address,undefined -fno-sanitize-recover=all
  -fno-omit-frame-pointer)

execute_process(
  COMMAND ${CC} ${flags} ${sanitized} ${defines}
    "${HARNESS}" "${ROOT}/tests/gates/fuzz_driver.c" "${CORE_LIB}"
    ${sanitized} -o "${out}"
  RESULT_VARIABLE build_rc OUTPUT_VARIABLE build_out ERROR_VARIABLE build_err)
if(NOT build_rc EQUAL 0)
  message(FATAL_ERROR "fuzz_smoke: the ${MODE} harness did not build (${build_rc}):\n${build_out}\n${build_err}")
endif()

execute_process(
  COMMAND "${out}"
  RESULT_VARIABLE run_rc OUTPUT_VARIABLE run_out ERROR_VARIABLE run_err)
if(NOT run_rc EQUAL 0)
  message(FATAL_ERROR "fuzz_smoke: the ${MODE} driver failed (${run_rc}):\n${run_out}\n${run_err}")
endif()
# A passing case removes its scratch so no toolchain-output binary is left in
# the rights scan's "other" zone; a failing case keeps it for diagnosis.
file(REMOVE_RECURSE "${WORK}")
message(STATUS "fuzz_smoke: ${MODE} driver passed: ${run_out}${run_err}")
