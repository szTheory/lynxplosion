add_executable(lynx-test-eeprom ${CMAKE_CURRENT_LIST_DIR}/test_eeprom.c)
target_link_libraries(lynx-test-eeprom PRIVATE lynx_bundle)
# The white-box checks read the instance layout and the cart seam.
target_include_directories(lynx-test-eeprom PRIVATE ${PROJECT_SOURCE_DIR}/core ${PROJECT_SOURCE_DIR}/tests)
lynx_warnings(lynx-test-eeprom)
lynx_sanitize(lynx-test-eeprom)
set_target_properties(lynx-test-eeprom PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

lynx_add_test(NAME api.eeprom_roundtrip COMMAND lynx-test-eeprom roundtrip LABELS api TIMEOUT 60)
lynx_add_test(NAME api.eeprom_commands COMMAND lynx-test-eeprom commands LABELS api TIMEOUT 120)
lynx_add_test(NAME api.eeprom_select COMMAND lynx-test-eeprom select LABELS api TIMEOUT 120)
lynx_add_test(NAME api.eeprom_save COMMAND lynx-test-eeprom save LABELS api TIMEOUT 120)
lynx_add_test(NAME api.eeprom_snapshot COMMAND lynx-test-eeprom snapshot LABELS api TIMEOUT 60)
lynx_add_test(NAME api.eeprom_snapshot_refusal COMMAND lynx-test-eeprom snapshot_refusal LABELS api TIMEOUT 120)
lynx_add_test(NAME toolchain.eeprom_guest
  COMMAND ${CMAKE_COMMAND}
    -DGUEST_DIR=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom
    -DMANIFEST_DIR=${PROJECT_SOURCE_DIR}/fixtures/manifests
    -DIMAGES=${PROJECT_SOURCE_DIR}/fixtures/eeprom/images.sha256
    -P ${PROJECT_SOURCE_DIR}/tests/cmake/toolchain_eeprom_guest.cmake
  LABELS toolchain TIMEOUT 60)
lynx_add_test(NAME det.eeprom_transcript
  COMMAND lynx-test-eeprom transcript
    ${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c46-16.lnx
    ${PROJECT_SOURCE_DIR}/fixtures/eeprom/93c46-16-transcript.txt
    ${PROJECT_SOURCE_DIR}/build/toolchain/eeprom
  LABELS det TIMEOUT 300)
lynx_add_test(NAME det.eeprom_transcript.self_test
  COMMAND ${CMAKE_COMMAND}
    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
    -DBUILD_DIR=${PROJECT_BINARY_DIR}
    -DTEST_BINARY=$<TARGET_FILE:lynx-test-eeprom>
    -DC_COMPILER=${CMAKE_C_COMPILER}
    -DTRANSCRIPT=${PROJECT_SOURCE_DIR}/fixtures/eeprom/93c46-16-transcript.txt
    -DGUEST_DIR=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom
    -DFAULT_IDS=one_access_per_edge,do_from_latch,ewen_strict,busy_ignored,key_ignores_config
    -P ${PROJECT_SOURCE_DIR}/tests/eeprom/fault_controls.cmake
  LABELS det TIMEOUT 600)
lynx_add_test(NAME det.eeprom_fresh
  COMMAND ${CMAKE_COMMAND}
    -DTEST=$<TARGET_FILE:lynx-test-eeprom>
    -DCONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c46-16.lnx
    -DMISMATCH_CONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c66-16.lnx
    -DWORK=${LYNX_SCRATCH_DIR}/det/eeprom_fresh
    -P ${PROJECT_SOURCE_DIR}/tests/eeprom/fresh.cmake
  LABELS det TIMEOUT 120)
