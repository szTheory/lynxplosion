# Contract tests for the libretro adapter. The executable links the shipped
# shared library, not the core: lynx_core_plain is built with hidden
# visibility, so the identity assertions must call the project-owned exported
# accessor rather than the internal lynx_get_identity. Do not add core/ to the
# include dirs; the fixtures are self-contained.
add_executable(lynx-test-libretro ${CMAKE_CURRENT_LIST_DIR}/test_libretro.c)
target_include_directories(lynx-test-libretro PRIVATE
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_SOURCE_DIR}/third_party/libretro
  ${PROJECT_SOURCE_DIR}/frontend/libretro)
target_link_libraries(lynx-test-libretro PRIVATE lynxplosion_libretro)
lynx_warnings(lynx-test-libretro)
set_target_properties(lynx-test-libretro PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

lynx_add_test(NAME libretro.load_bll
  COMMAND lynx-test-libretro load_bll LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.load_lnx
  COMMAND lynx-test-libretro load_lnx LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.reset
  COMMAND lynx-test-libretro reset LABELS libretro TIMEOUT 30)
