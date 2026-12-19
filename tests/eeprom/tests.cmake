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
