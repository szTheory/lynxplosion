# Contract tests for the libretro adapter. The executable links the shipped
# shared library, not the core: lynx_core_plain is built with hidden
# visibility, so the identity assertions must call the project-owned exported
# accessor rather than the internal lynx_get_identity. Do not add core/ to the
# include dirs; the fixtures are self-contained.
# The save cases call the shared host module directly (the adapter's copy is
# hidden inside the shared library), so it is compiled into the test too.
add_executable(lynx-test-libretro ${CMAKE_CURRENT_LIST_DIR}/test_libretro.c
  ${PROJECT_SOURCE_DIR}/host/save_file.c)
target_include_directories(lynx-test-libretro PRIVATE
  ${PROJECT_SOURCE_DIR}/include
  ${PROJECT_SOURCE_DIR}/third_party/libretro
  ${PROJECT_SOURCE_DIR}/frontend/libretro
  ${PROJECT_SOURCE_DIR}/host)
target_compile_definitions(lynx-test-libretro PRIVATE _POSIX_C_SOURCE=200809L)
target_link_libraries(lynx-test-libretro PRIVATE lynxplosion_libretro lynx_core_plain)
lynx_warnings(lynx-test-libretro)
set_target_properties(lynx-test-libretro PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

lynx_add_test(NAME libretro.load_bll
  COMMAND lynx-test-libretro load_bll LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.load_lnx
  COMMAND lynx-test-libretro load_lnx LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.reset
  COMMAND lynx-test-libretro reset LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.identity
  COMMAND lynx-test-libretro identity LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.load_large
  COMMAND lynx-test-libretro load_large LABELS libretro TIMEOUT 30)
# HOST-04: the committed .info must equal the binary's reported values, its
# captured environment calls and a live cartridge load. The mutation control
# (libretro.info_contract.self_test) proves each asserted .info field fails for
# its own reason.
lynx_add_test(NAME libretro.info_contract
  COMMAND lynx-test-libretro info_contract
    ${PROJECT_SOURCE_DIR}/frontend/libretro/lynxplosion_libretro.info
  LABELS libretro TIMEOUT 30)

# The per-field mutation control needs its scratch parent at configure time so
# a clean build does not depend on another libretro test running first.
find_program(LYNX_LIBRETRO_SH sh REQUIRED)
file(MAKE_DIRECTORY "${LYNX_SCRATCH_DIR}/libretro")
lynx_add_test(NAME libretro.info_contract.self_test
  COMMAND ${LYNX_LIBRETRO_SH} ${CMAKE_CURRENT_LIST_DIR}/info_controls.sh
    ${PROJECT_SOURCE_DIR}
    $<TARGET_FILE:lynx-test-libretro>
    ${PROJECT_SOURCE_DIR}/frontend/libretro/lynxplosion_libretro.info
    ${LYNX_SCRATCH_DIR}/libretro/info-controls
  LABELS libretro TIMEOUT 60)
lynx_add_test(NAME libretro.serialize_unloaded
  COMMAND lynx-test-libretro serialize_unloaded LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.serialize
  COMMAND lynx-test-libretro serialize LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.serialize_cross_build
  COMMAND lynx-test-libretro serialize_cross_build LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.input_descriptors
  COMMAND lynx-test-libretro input_descriptors LABELS libretro TIMEOUT 30)
lynx_add_test(NAME libretro.input_empty
  COMMAND lynx-test-libretro input_empty LABELS libretro TIMEOUT 30)
# SAVE-01/02/08: two separate processes save through the adapter, exit and
# reload the 93C46 EEPROM guest. The driver creates the frontend save directory
# (the module creates only its own lynxplosion/ subdirectory) and removes WORK
# on success so no .lsv reaches the artifact scan.
lynx_add_test(NAME libretro.save_persist
  COMMAND ${CMAKE_COMMAND}
    -DTEST=$<TARGET_FILE:lynx-test-libretro>
    -DCONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c46-16.lnx
    -DWRONG_CONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c66-16.lnx
    -DWORK=${PROJECT_BINARY_DIR}/scratch/libretro/save_persist
    -DCASE=persist
    -P ${PROJECT_SOURCE_DIR}/tests/libretro/save_persist.cmake
  LABELS libretro TIMEOUT 120)
lynx_add_test(NAME libretro.save_corrupt
  COMMAND ${CMAKE_COMMAND}
    -DTEST=$<TARGET_FILE:lynx-test-libretro>
    -DCONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c46-16.lnx
    -DWRONG_CONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c66-16.lnx
    -DWORK=${PROJECT_BINARY_DIR}/scratch/libretro/save_corrupt
    -DCASE=corrupt
    -P ${PROJECT_SOURCE_DIR}/tests/libretro/save_persist.cmake
  LABELS libretro TIMEOUT 120)

# SAVE-04/05: reset flushes then re-applies, the 300-call periodic flush is
# visible before unload, and a restored snapshot publishes its EEPROM bytes.
foreach(lynx_save_case reset periodic unserialize)
  lynx_add_test(NAME libretro.save_${lynx_save_case}
    COMMAND ${CMAKE_COMMAND}
      -DTEST=$<TARGET_FILE:lynx-test-libretro>
      -DCONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c46-16.lnx
      -DWRONG_CONTENT=${PROJECT_SOURCE_DIR}/build/toolchain/eeprom/93c66-16.lnx
      -DWORK=${PROJECT_BINARY_DIR}/scratch/libretro/save_${lynx_save_case}
      -DCASE=${lynx_save_case}
      -P ${PROJECT_SOURCE_DIR}/tests/libretro/save_persist.cmake
    LABELS libretro TIMEOUT 120)
endforeach()

lynx_add_test(NAME libretro.input_timing
  COMMAND ${CMAKE_COMMAND}
    -DROOT=${PROJECT_SOURCE_DIR}
    -DTEST_BINARY=$<TARGET_FILE:lynx-test-libretro>
    -DWORK=${PROJECT_BINARY_DIR}/scratch/libretro/input_timing
    -DCA65=${PROJECT_SOURCE_DIR}/build/pins/cc65/bin/ca65
    -DLD65=${PROJECT_SOURCE_DIR}/build/pins/cc65/bin/ld65
    -DSOURCE=${PROJECT_SOURCE_DIR}/fixtures/diagnostic/av_probe.s
    -DCONFIG=${PROJECT_SOURCE_DIR}/fixtures/diagnostic/av_probe.cfg
    -DMANIFEST=${PROJECT_SOURCE_DIR}/fixtures/manifests/av-probe.manifest
    -P ${PROJECT_SOURCE_DIR}/tests/libretro/input_timing.cmake
  LABELS libretro TIMEOUT 60)

# The exported-symbol proof. The positive check reads the shipped adapter; the
# negative control reads the core twin, which cannot define the accessor, so a
# symbol check that silently passed would be caught.
set(lynx_libretro_nm ${CMAKE_NM})
if(NOT lynx_libretro_nm)
  find_program(LYNX_LIBRETRO_NM NAMES llvm-nm nm REQUIRED)
  set(lynx_libretro_nm ${LYNX_LIBRETRO_NM})
endif()

lynx_add_test(NAME libretro.abi_symbols
  COMMAND ${CMAKE_COMMAND}
    -DLIB=$<TARGET_FILE:lynxplosion_libretro>
    -DNM=${lynx_libretro_nm}
    -DSYMBOL=lynxplosion_libretro_identity
    -DSYSTEM=${CMAKE_SYSTEM_NAME}
    -P ${PROJECT_SOURCE_DIR}/tests/libretro/abi_symbols.cmake
  LABELS libretro TIMEOUT 30)

set(lynx_libretro_abi_self_cmd ${CMAKE_COMMAND}
  -DLIB=$<TARGET_FILE:lynx_core_plain>
  -DNM=${lynx_libretro_nm}
  -DSYMBOL=lynxplosion_libretro_identity
  -DSYSTEM=${CMAKE_SYSTEM_NAME}
  -P ${PROJECT_SOURCE_DIR}/tests/libretro/abi_symbols.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_libretro_abi_self_cmd "${lynx_libretro_abi_self_cmd}")
lynx_add_test(NAME libretro.abi_symbols.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_libretro_abi_self_cmd}" -DCODE=1
    "-DREGEX=lynxplosion_libretro_identity"
    -P ${PROJECT_SOURCE_DIR}/tests/cmake/expect_fail.cmake
  LABELS libretro TIMEOUT 30)
