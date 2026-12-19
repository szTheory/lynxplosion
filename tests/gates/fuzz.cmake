# Opt-in fuzz lane gates. LYNX_FUZZ is OFF in the check preset, so this build
# never compiles or registers a fuzzer. These cases verify the opt-in surface
# and drive the two harness entry points on a fixed input set under the same
# ASan/UBSan warning set the core uses. The libFuzzer mutation loop itself is
# run only through scripts/fuzz.sh on a host with an LLVM libFuzzer runtime.
set(LYNX_FUZZ_GATE_SCRIPTS ${PROJECT_SOURCE_DIR}/tests/gates)

lynx_add_test(NAME fuzz.surface
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_FUZZ_GATE_SCRIPTS}/fuzz_surface.cmake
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
