add_executable(lynx-test-suzy ${CMAKE_CURRENT_LIST_DIR}/test_suzy.c)
target_link_libraries(lynx-test-suzy PRIVATE lynx_core)
target_include_directories(lynx-test-suzy PRIVATE ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/core)
lynx_warnings(lynx-test-suzy)
lynx_sanitize(lynx-test-suzy)
set_target_properties(lynx-test-suzy PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

lynx_add_test(NAME suzy.tracer COMMAND lynx-test-suzy tracer LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.painter.literal COMMAND lynx-test-suzy painter_literal LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.painter.packed COMMAND lynx-test-suzy painter_packed LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.painter.geometry COMMAND lynx-test-suzy painter_geometry LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.painter.collision COMMAND lynx-test-suzy painter_collision LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.painter.alias COMMAND lynx-test-suzy painter_alias LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.painter.bounds COMMAND lynx-test-suzy painter_bounds LABELS suzy TIMEOUT 120)
lynx_add_test(NAME suzy.painter.seeded COMMAND lynx-test-suzy painter_seeded LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.snapshot_tracer COMMAND lynx-test-suzy snapshot_tracer LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.arithmetic COMMAND lynx-test-suzy arithmetic LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.busy_wait COMMAND lynx-test-suzy busy_wait LABELS suzy TIMEOUT 120)
lynx_add_test(NAME suzy.flags COMMAND lynx-test-suzy flags LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.registers COMMAND lynx-test-suzy registers LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.lifecycle COMMAND lynx-test-suzy lifecycle LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.coarse_deadline COMMAND lynx-test-suzy coarse_deadline LABELS suzy TIMEOUT 60)
lynx_add_test(NAME suzy.snapshot_refusal COMMAND lynx-test-suzy snapshot_refusal LABELS suzy TIMEOUT 60)

foreach(fault_id IN ITEMS decoder result completion snapshot wait)
  lynx_add_test(NAME suzy.fault.${fault_id}
    COMMAND ${CMAKE_COMMAND}
      "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
      "-DSUZY_TEST_BINARY=$<TARGET_FILE:lynx-test-suzy>"
      "-DC_COMPILER=${CMAKE_C_COMPILER}"
      "-DFAULT_ID=${fault_id}"
      -P ${CMAKE_CURRENT_LIST_DIR}/fault_controls.cmake
    LABELS suzy TIMEOUT 360)
endforeach()

# Single-change painter mutants. Each focused selector runs only the guest case
# owned by its paired assertion so the copied source must fail semantically.
foreach(fault_id IN ITEMS painter_scale painter_clip painter_collision_write painter_bounds)
  lynx_add_test(NAME suzy.fault.${fault_id}
    COMMAND ${CMAKE_COMMAND}
      "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
      "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
      "-DSUZY_TEST_BINARY=$<TARGET_FILE:lynx-test-suzy>"
      "-DC_COMPILER=${CMAKE_C_COMPILER}"
      "-DFAULT_ID=${fault_id}"
      -P ${CMAKE_CURRENT_LIST_DIR}/fault_controls.cmake
    LABELS suzy TIMEOUT 360)
endforeach()
