# Opt-in fuzz lane gates. LYNX_FUZZ is OFF in the check preset, so this build
# never compiles or registers a fuzzer. These cases verify the opt-in surface
# and drive the four harness entry points on a fixed input set under the same
# ASan/UBSan warning set the core uses. The libFuzzer mutation loop itself is
# run only through scripts/fuzz.sh on a host with an LLVM libFuzzer runtime.
set(LYNX_FUZZ_GATE_SCRIPTS ${PROJECT_SOURCE_DIR}/tests/gates)

lynx_add_test(NAME fuzz.surface
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_surface.cmake
  LABELS fuzz TIMEOUT 30)

# The planted control for fuzz.surface: two fixture roots mirror every file the
# surface check reads, each with one edit that must be reported. Fixture A
# removes the bounded seconds from the weekly workflow; fixture B removes one
# harness name from CMakeLists.txt. Each edit is asserted to have changed the
# text, so a silently-missed mutation cannot make the control vacuous.
set(lynx_fuzz_surface_fixture ${LYNX_SCRATCH_DIR}/gates/fuzz-surface)
file(REMOVE_RECURSE ${lynx_fuzz_surface_fixture})

foreach(lynx_fuzz_surface_root
    ${lynx_fuzz_surface_fixture}/seconds ${lynx_fuzz_surface_fixture}/harness)
  file(MAKE_DIRECTORY ${lynx_fuzz_surface_root}
    ${lynx_fuzz_surface_root}/scripts
    ${lynx_fuzz_surface_root}/.github/workflows
    ${lynx_fuzz_surface_root}/fuzz)
  file(COPY
    ${PROJECT_SOURCE_DIR}/CMakeLists.txt
    ${PROJECT_SOURCE_DIR}/CMakePresets.json
    ${PROJECT_SOURCE_DIR}/.gitignore
    DESTINATION ${lynx_fuzz_surface_root})
  file(COPY ${PROJECT_SOURCE_DIR}/scripts/fuzz.sh
    DESTINATION ${lynx_fuzz_surface_root}/scripts)
  file(COPY ${PROJECT_SOURCE_DIR}/.github/workflows/fuzz.yml
    DESTINATION ${lynx_fuzz_surface_root}/.github/workflows)
  file(COPY ${PROJECT_SOURCE_DIR}/fuzz/fuzz_common.h
    ${PROJECT_SOURCE_DIR}/fuzz/fuzz_load_bll.c
    DESTINATION ${lynx_fuzz_surface_root}/fuzz)
endforeach()

# Fixture A: the weekly lane loses its bounded seconds argument.
file(READ ${lynx_fuzz_surface_fixture}/seconds/.github/workflows/fuzz.yml
  lynx_fuzz_workflow_before)
string(REPLACE "--seconds 180" ""
  lynx_fuzz_workflow_after "${lynx_fuzz_workflow_before}")
if(lynx_fuzz_workflow_after STREQUAL lynx_fuzz_workflow_before)
  message(FATAL_ERROR "fuzz.surface.self_test: removing --seconds 180 changed nothing")
endif()
file(WRITE ${lynx_fuzz_surface_fixture}/seconds/.github/workflows/fuzz.yml
  "${lynx_fuzz_workflow_after}")

# Fixture B: the build loses one of the four harness names.
file(READ ${lynx_fuzz_surface_fixture}/harness/CMakeLists.txt
  lynx_fuzz_cmake_before)
string(REPLACE "fuzz_cart_eeprom" ""
  lynx_fuzz_cmake_after "${lynx_fuzz_cmake_before}")
if(lynx_fuzz_cmake_after STREQUAL lynx_fuzz_cmake_before)
  message(FATAL_ERROR "fuzz.surface.self_test: removing fuzz_cart_eeprom changed nothing")
endif()
file(WRITE ${lynx_fuzz_surface_fixture}/harness/CMakeLists.txt
  "${lynx_fuzz_cmake_after}")

set(lynx_fuzz_seconds_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_fuzz_surface_fixture}/seconds
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_surface.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_fuzz_seconds_cmd "${lynx_fuzz_seconds_cmd}")
set(lynx_fuzz_harness_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_fuzz_surface_fixture}/harness
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_surface.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_fuzz_harness_cmd "${lynx_fuzz_harness_cmd}")

lynx_add_test(NAME fuzz.surface.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_fuzz_seconds_cmd}" -DCODE=1
    "-DREGEX=fuzz[.]yml lacks --seconds 180"
    "-DCMD2=${lynx_fuzz_harness_cmd}" -DCODE2=1
    "-DREGEX2=CMakeLists[.]txt lacks fuzz_cart_eeprom"
    -P ${PROJECT_SOURCE_DIR}/tests/cmake/expect_fail.cmake
  LABELS fuzz TIMEOUT 30)

# The load harness: arbitrary bytes are copied into an owned, length-clamped
# buffer and, on acceptance, execute under a bounded guest budget. The driver
# feeds the minimal BLL, truncation, an oversized declared length, and the
# 65534-byte clamp. Any abort fails the case.
lynx_add_test(NAME fuzz.load_smoke
  COMMAND ${CMAKE_COMMAND}
    -DROOT=${PROJECT_SOURCE_DIR}
    -DCC=${CMAKE_C_COMPILER}
    -DCORE_LIB=$<TARGET_FILE:lynx_core>
    -DWORK=${LYNX_SCRATCH_DIR}/gates/fuzz-load
    -DHARNESS=${PROJECT_SOURCE_DIR}/fuzz/fuzz_load_bll.c
    -DMODE=load
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_smoke.cmake
  LABELS fuzz TIMEOUT 60)

# The restore harness: the driver initialises the harness (its seed must be a
# real save that rebuilds identity and payload SHA and restores), reaches apply
# on the clean seed, and mutates each of the 17 header fields in turn. Every
# header refusal must leave the machine byte-identical; the harness aborts
# otherwise, so a non-zero exit fails this case.
lynx_add_test(NAME fuzz.restore_smoke
  COMMAND ${CMAKE_COMMAND}
    -DROOT=${PROJECT_SOURCE_DIR}
    -DCC=${CMAKE_C_COMPILER}
    -DCORE_LIB=$<TARGET_FILE:lynx_core>
    -DWORK=${LYNX_SCRATCH_DIR}/gates/fuzz-restore
    -DHARNESS=${PROJECT_SOURCE_DIR}/fuzz/fuzz_snapshot_restore.c
    -DMODE=restore
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_smoke.cmake
  LABELS fuzz TIMEOUT 60)

# The .lnx parser harness: the driver feeds the minimal BLL, a truncated image,
# the header-shaped seed and the pinned-cc65 shim seed. The direct loader and
# the fresh-machine shim loader must both be reached without an abort.
lynx_add_test(NAME fuzz.lnx_smoke
  COMMAND ${CMAKE_COMMAND}
    -DROOT=${PROJECT_SOURCE_DIR}
    -DCC=${CMAKE_C_COMPILER}
    -DCORE_LIB=$<TARGET_FILE:lynx_core>
    -DWORK=${LYNX_SCRATCH_DIR}/gates/fuzz-lnx
    -DHARNESS=${PROJECT_SOURCE_DIR}/fuzz/fuzz_load_lnx.c
    -DMODE=lnx
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_smoke.cmake
  LABELS fuzz TIMEOUT 60)

# The cartridge/EEPROM harness: the driver seeds a valid .lnx, runs a bounded
# guest budget, and drives the EEPROM key/load/save and snapshot round trip
# across every accepted byte-60 selector class without an abort.
lynx_add_test(NAME fuzz.cart_eeprom_smoke
  COMMAND ${CMAKE_COMMAND}
    -DROOT=${PROJECT_SOURCE_DIR}
    -DCC=${CMAKE_C_COMPILER}
    -DCORE_LIB=$<TARGET_FILE:lynx_core>
    -DWORK=${LYNX_SCRATCH_DIR}/gates/fuzz-cart-eeprom
    -DHARNESS=${PROJECT_SOURCE_DIR}/fuzz/fuzz_cart_eeprom.c
    -DMODE=cart_eeprom
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_smoke.cmake
  LABELS fuzz TIMEOUT 60)
