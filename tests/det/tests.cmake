# Determinism tests: the runner is driven as separate fresh processes.
# Workload: fixtures/cpu/churn-loop (a never-ending loop of opcodes both Lynx
# profiles define identically, reading seeded RAM) under profile none.
set(LYNX_CPU_LOOP_CONTENT ${PROJECT_SOURCE_DIR}/fixtures/cpu/churn-loop.hex)

# Workload values (set in plan 02-09 for the CPU loop).
# LYNX_DET_CONTENT_SHA256: SHA-256 of the accepted image bytes (det.two_runs).
# LYNX_DET_FLIP_*: the one place a byte of the image is changed for the content
#   sensitivity check; FROM must occur exactly once in the image text. The flip
#   changes the LDY data byte, so ADC ($40),Y reads another seeded byte (not an
#   opcode byte, so the digest changes for the intended reason).
# LYNX_DET_TRAP_*: the image with a stopping opcode planted (det.manifest_fields:
#   FROM must occur exactly once), and the ticks consumed and stop reason a run of
#   it must report. LYNX_DET_CLI_TRAP_*: the one-instruction image runner.cli
#   runs with the largest budget, and its expected ticks and stop reason.
set(LYNX_DET_CONTENT_SHA256 dcee7216a88ff2ffaf3e4a2794c3369676fc47493d710f26cd8bbadd19745b77)
set(LYNX_DET_FLIP_FROM "a0 08")
set(LYNX_DET_FLIP_TO "a0 09")
# NOP then the bit-op slot $07: one 2-cycle instruction (10 ticks at flat5),
# then profile none stops before the $07.
set(LYNX_DET_TRAP_FROM "a2 00 a0 08")
set(LYNX_DET_TRAP_TO "ea 07 a0 08")
set(LYNX_DET_TRAP_TICKS 10)
set(LYNX_DET_TRAP_STOP undefined)
set(LYNX_DET_CLI_TRAP_HEX 07)
set(LYNX_DET_CLI_TRAP_TICKS 0)
set(LYNX_DET_CLI_TRAP_STOP undefined)

lynx_add_test(NAME det.two_runs
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_CPU_LOOP_CONTENT}
    -DWORK=${LYNX_SCRATCH_DIR}/det/two_runs
    -P ${CMAKE_CURRENT_LIST_DIR}/two_runs.cmake
  LABELS det TIMEOUT 30)

lynx_add_test(NAME runner.cli
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_CPU_LOOP_CONTENT}
    -DTRAP_HEX=${LYNX_DET_CLI_TRAP_HEX}
    -DTRAP_TICKS=${LYNX_DET_CLI_TRAP_TICKS}
    -DTRAP_STOP=${LYNX_DET_CLI_TRAP_STOP}
    -DC_COMPILER=${CMAKE_C_COMPILER}
    -DINCLUDE_DIR=${PROJECT_SOURCE_DIR}/include
    -DCORE_LIBRARY=$<TARGET_FILE:lynx_core_plain>
    -DWORK=${LYNX_SCRATCH_DIR}/det/runner_cli
    -P ${CMAKE_CURRENT_LIST_DIR}/runner_cli.cmake
  LABELS runner TIMEOUT 30)

# The runner's opt-in save path: the 93C46 guest writes one identity-keyed
# .lsv through host/save_file and a second process reloads it byte-identically;
# the no-flag, absent-directory and no-EEPROM controls write nothing.
set(LYNX_RUNNER_SAVE_CONTENT ${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c46-16.lnx)
set(LYNX_RUNNER_SAVE_NO_EEPROM ${PROJECT_SOURCE_DIR}/build/toolchain/shim-cart.lnx)
lynx_add_test(NAME runner.save
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_RUNNER_SAVE_CONTENT}
    -DNO_EEPROM_CONTENT=${LYNX_RUNNER_SAVE_NO_EEPROM}
    -DWORK=${LYNX_SCRATCH_DIR}/det/runner_save
    -P ${CMAKE_CURRENT_LIST_DIR}/runner_save.cmake
  LABELS runner TIMEOUT 120)

# In-process determinism: two instances in one process, whole bundles compared,
# and the committed cross-compiler golden. Host side (stdio, mkdir), so the test
# executable defines _POSIX_C_SOURCE itself in its source file.
set(LYNX_CPU_LOOP_GOLDEN ${PROJECT_SOURCE_DIR}/tests/golden/skeleton.digest)

add_executable(lynx-test-det ${CMAKE_CURRENT_LIST_DIR}/test_det.c)
target_link_libraries(lynx-test-det PRIVATE lynx_bundle)
# check.h lives in tests/; core/internal.h is white-box use by state_sensitivity only.
target_include_directories(lynx-test-det PRIVATE ${PROJECT_SOURCE_DIR}/core ${PROJECT_SOURCE_DIR}/tests)
lynx_warnings(lynx-test-det)
lynx_sanitize(lynx-test-det)
set_target_properties(lynx-test-det PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

set(LYNX_DET_AV_DRIVER ${CMAKE_CURRENT_LIST_DIR}/av_driver.cmake)

lynx_add_test(NAME det.golden
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_CPU_LOOP_CONTENT}
    -DGOLDEN=${LYNX_CPU_LOOP_GOLDEN}
    -DWORK=${LYNX_SCRATCH_DIR}/det/golden
    -P ${CMAKE_CURRENT_LIST_DIR}/golden.cmake
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.golden.self_test
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_CPU_LOOP_CONTENT}
    -DGOLDEN=${LYNX_CPU_LOOP_GOLDEN}
    -DWORK=${LYNX_SCRATCH_DIR}/det/golden_self_test
    -DSCRIPTS=${PROJECT_SOURCE_DIR}/tests/cmake
    -P ${CMAKE_CURRENT_LIST_DIR}/golden_self_test.cmake
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.two_instances
  COMMAND lynx-test-det two_instances ${LYNX_CPU_LOOP_CONTENT} ${LYNX_CPU_LOOP_GOLDEN}
    ${LYNX_SCRATCH_DIR}/det/two_instances
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.sensitivity
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_CPU_LOOP_CONTENT}
    "-DFLIP_FROM=${LYNX_DET_FLIP_FROM}"
    "-DFLIP_TO=${LYNX_DET_FLIP_TO}"
    -DWORK=${LYNX_SCRATCH_DIR}/det/sensitivity
    -P ${CMAKE_CURRENT_LIST_DIR}/sensitivity.cmake
  LABELS det TIMEOUT 60)

# The golden workload is profile-independent: none, lynx1 and lynx2 give the same
# registers, RAM, guest time and observation digest (the committed golden).
lynx_add_test(NAME det.profile_agreement
  COMMAND lynx-test-det profile_agreement ${LYNX_CPU_LOOP_CONTENT} ${LYNX_CPU_LOOP_GOLDEN}
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.sensitivity_state
  COMMAND lynx-test-det state_sensitivity ${LYNX_CPU_LOOP_CONTENT}
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.suzy_sensitivity
  COMMAND lynx-test-det suzy_sensitivity
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.suzy_paths
  COMMAND lynx-test-det suzy_paths
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.timer_paths
  COMMAND lynx-test-det timer_paths
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.video_paths
  COMMAND lynx-test-det video_paths
  LABELS det TIMEOUT 120)

lynx_add_test(NAME det.video_sensitivity
  COMMAND lynx-test-det video_sensitivity
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.audio_paths
  COMMAND ${CMAKE_COMMAND}
    "-DROOT=${PROJECT_SOURCE_DIR}"
    "-DWORK=${LYNX_SCRATCH_DIR}/det"
    "-DCASE=audio_paths"
    "-DDET=$<TARGET_FILE:lynx-test-det>"
    -P "${LYNX_DET_AV_DRIVER}"
  LABELS det TIMEOUT 300)

lynx_add_test(NAME det.audio_sensitivity
  COMMAND ${CMAKE_COMMAND}
    "-DROOT=${PROJECT_SOURCE_DIR}"
    "-DWORK=${LYNX_SCRATCH_DIR}/det"
    "-DCASE=audio_sensitivity"
    "-DDET=$<TARGET_FILE:lynx-test-det>"
    -P "${LYNX_DET_AV_DRIVER}"
  LABELS det TIMEOUT 120)

# The reference-capture predicates: a synthetic positive case over the pens
# and PCM bounds plus both recorders, and a planted-fault control requiring
# each fault to fail only its named assertion.
lynx_add_test(NAME det.capture_assertions
  COMMAND lynx-test-det capture_assertions
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.capture_assertions.self_test
  COMMAND ${CMAKE_COMMAND} "-DDET=$<TARGET_FILE:lynx-test-det>"
    -P ${CMAKE_CURRENT_LIST_DIR}/capture_assertions_control.cmake
  LABELS det TIMEOUT 60)

# The strict key = value validator, over real runner manifests and over built
# faulty ones. Both tests run under /bin/sh through the CMake-found shell.
find_program(LYNX_SH sh REQUIRED)
lynx_add_test(NAME det.manifest_fields
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_CPU_LOOP_CONTENT}
    "-DTRAP_FROM=${LYNX_DET_TRAP_FROM}"
    "-DTRAP_TO=${LYNX_DET_TRAP_TO}"
    -DTRAP_TICKS=${LYNX_DET_TRAP_TICKS}
    -DTRAP_STOP=${LYNX_DET_TRAP_STOP}
    -DWORK=${LYNX_SCRATCH_DIR}/det/manifest_fields
    -DSH=${LYNX_SH}
    -DVALIDATE=${PROJECT_SOURCE_DIR}/scripts/validate-kv.sh
    -P ${CMAKE_CURRENT_LIST_DIR}/manifest_fields.cmake
  LABELS det TIMEOUT 30)

lynx_add_test(NAME det.manifest_fields.self_test
  COMMAND ${LYNX_SH} ${CMAKE_CURRENT_LIST_DIR}/manifest_controls.sh
    ${LYNX_SCRATCH_DIR}/det/manifest_controls
  LABELS det TIMEOUT 30)

# The project-authored cc65 cartridge booted through the shim, as two fresh
# runner processes per profile. The .lnx is built by the shim-fixtures step of
# scripts/check.sh and its SHA-256 must equal the shim-cart manifest.
set(LYNX_SHIM_CART_CONTENT ${PROJECT_SOURCE_DIR}/build/toolchain/shim-cart.lnx)
set(LYNX_SHIM_CART_MANIFEST ${PROJECT_SOURCE_DIR}/fixtures/manifests/shim-cart.manifest)
lynx_add_test(NAME det.shim_lynx1
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_SHIM_CART_CONTENT}
    -DMANIFEST=${LYNX_SHIM_CART_MANIFEST}
    -DPROFILE=lynx1
    -DSH=${LYNX_SH}
    -DVALIDATE=${PROJECT_SOURCE_DIR}/scripts/validate-kv.sh
    -DWORK=${LYNX_SCRATCH_DIR}/det/shim_lynx1
    -P ${CMAKE_CURRENT_LIST_DIR}/shim.cmake
  LABELS det TIMEOUT 60)

lynx_add_test(NAME det.shim_lynx2
  COMMAND ${CMAKE_COMMAND}
    -DRUNNER=$<TARGET_FILE:lynx-run>
    -DCONTENT=${LYNX_SHIM_CART_CONTENT}
    -DMANIFEST=${LYNX_SHIM_CART_MANIFEST}
    -DPROFILE=lynx2
    -DSH=${LYNX_SH}
    -DVALIDATE=${PROJECT_SOURCE_DIR}/scripts/validate-kv.sh
    -DWORK=${LYNX_SCRATCH_DIR}/det/shim_lynx2
    -P ${CMAKE_CURRENT_LIST_DIR}/shim.cmake
  LABELS det TIMEOUT 60)

# Two fresh in-process instances per profile: the post-boot checkpoint hashes
# identically and every field is pinned; a planted state-byte mutation must
# change the digest.
lynx_add_test(NAME det.shim_state
  COMMAND lynx-test-det shim_state ${LYNX_SHIM_CART_CONTENT}
    ${LYNX_SCRATCH_DIR}/det/shim_state
  LABELS det TIMEOUT 60)
