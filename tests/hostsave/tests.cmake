# Host save-file unit tests. The module is compiled into the test executable
# directly: the shipped adapter links the same host/save_file.c and must stay
# unsanitized, so there is deliberately no shared static library.
add_executable(lynx-test-hostsave
  ${CMAKE_CURRENT_LIST_DIR}/test_hostsave.c
  ${PROJECT_SOURCE_DIR}/host/save_file.c)
target_include_directories(lynx-test-hostsave PRIVATE
  ${PROJECT_SOURCE_DIR}/tests
  ${PROJECT_SOURCE_DIR}/host)
target_compile_definitions(lynx-test-hostsave PRIVATE _POSIX_C_SOURCE=200809L)
lynx_warnings(lynx-test-hostsave)
lynx_sanitize(lynx-test-hostsave)
set_target_properties(lynx-test-hostsave PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

lynx_add_test(NAME hostsave.format
  COMMAND lynx-test-hostsave format ${LYNX_SCRATCH_DIR}/hostsave/format
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.refusal
  COMMAND lynx-test-hostsave refusal ${LYNX_SCRATCH_DIR}/hostsave/refusal
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.key
  COMMAND lynx-test-hostsave key ${LYNX_SCRATCH_DIR}/hostsave/key
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.disabled
  COMMAND lynx-test-hostsave disabled ${LYNX_SCRATCH_DIR}/hostsave/disabled
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.change
  COMMAND lynx-test-hostsave change ${LYNX_SCRATCH_DIR}/hostsave/change
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.atomic
  COMMAND lynx-test-hostsave atomic ${LYNX_SCRATCH_DIR}/hostsave/atomic
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.hardening
  COMMAND lynx-test-hostsave hardening ${LYNX_SCRATCH_DIR}/hostsave/hardening
  LABELS hostsave TIMEOUT 60)
lynx_add_test(NAME hostsave.modes
  COMMAND lynx-test-hostsave modes ${LYNX_SCRATCH_DIR}/hostsave/modes
  LABELS hostsave TIMEOUT 60)
