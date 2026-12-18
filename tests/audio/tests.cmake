add_executable(lynx-test-audio ${CMAKE_CURRENT_LIST_DIR}/test_audio.c)
target_link_libraries(lynx-test-audio PRIVATE lynx_bundle)
target_include_directories(lynx-test-audio PRIVATE ${PROJECT_SOURCE_DIR}/core)
lynx_warnings(lynx-test-audio)
lynx_sanitize(lynx-test-audio)
set_target_properties(lynx-test-audio PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

lynx_add_test(NAME audio.registers COMMAND lynx-test-audio registers LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.lfsr COMMAND lynx-test-audio lfsr LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.counter COMMAND lynx-test-audio counter LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.cadence COMMAND lynx-test-audio cadence LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.integrator COMMAND lynx-test-audio integrator LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.stereo COMMAND lynx-test-audio stereo LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.mix COMMAND lynx-test-audio mix LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.order COMMAND lynx-test-audio order LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.links COMMAND lynx-test-audio links LABELS audio TIMEOUT 30)
lynx_add_test(NAME audio.ring_zero COMMAND lynx-test-audio ring_zero LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.span_refusal COMMAND lynx-test-audio span_refusal LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.span_alias COMMAND lynx-test-audio span_alias LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.capacity COMMAND lynx-test-audio capacity LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.stops COMMAND lynx-test-audio stops LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.snapshot COMMAND lynx-test-audio snapshot LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.snapshot_refusal COMMAND lynx-test-audio snapshot_refusal LABELS audio TIMEOUT 60)
lynx_add_test(NAME audio.volume_sweep COMMAND lynx-test-audio volume_sweep LABELS audio TIMEOUT 60)

foreach(fault_id IN ITEMS
    lfsr_tap integrator_clip link_a1 link_a2 link_a3 ring_return
    stereo_left stereo_right cadence_399 snapshot_phase volume_table)
  lynx_add_test(NAME audio.fault.${fault_id}
    COMMAND ${CMAKE_COMMAND}
      "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
      "-DAUDIO_TEST_BINARY=$<TARGET_FILE:lynx-test-audio>"
      "-DC_COMPILER=${CMAKE_C_COMPILER}"
      "-DFAULT_ID=${fault_id}"
      -P ${PROJECT_SOURCE_DIR}/tests/audio/fault_controls.cmake
    LABELS audio TIMEOUT 360)
endforeach()
