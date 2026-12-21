# The one shared compatibility ladder and its order gate. The ladder is data:
# scripts/check-ladder.sh reads fixtures/compat/ladder.txt and requires exactly
# the eight rungs in order with the two skip markers. The self-test copies the
# real file, swaps the video and changing lines, and requires the rung-order
# finding.
set(LYNX_COMPAT_SCRIPTS ${PROJECT_SOURCE_DIR}/tests/cmake)
find_program(LYNX_SH sh REQUIRED)

lynx_add_test(NAME toolchain.ladder
  COMMAND ${LYNX_SH} ${PROJECT_SOURCE_DIR}/scripts/check-ladder.sh
    --root ${PROJECT_SOURCE_DIR}
  LABELS toolchain TIMEOUT 30)

set(lynx_ladder_fixture ${LYNX_SCRATCH_DIR}/gates/ladder)
file(REMOVE_RECURSE ${lynx_ladder_fixture})
file(MAKE_DIRECTORY ${lynx_ladder_fixture}/fixtures/compat)
file(READ ${PROJECT_SOURCE_DIR}/fixtures/compat/ladder.txt lynx_ladder_text)
string(REPLACE "video\nchanging\n" "changing\nvideo\n" lynx_ladder_mutant
  "${lynx_ladder_text}")
if(lynx_ladder_mutant STREQUAL lynx_ladder_text)
  message(FATAL_ERROR
    "toolchain.ladder.self_test: the planted rung swap did not change the text")
endif()
file(WRITE ${lynx_ladder_fixture}/fixtures/compat/ladder.txt "${lynx_ladder_mutant}")
set(lynx_ladder_cmd
  ${LYNX_SH} ${PROJECT_SOURCE_DIR}/scripts/check-ladder.sh --root ${lynx_ladder_fixture})
string(REPLACE ";" "$<SEMICOLON>" lynx_ladder_cmd "${lynx_ladder_cmd}")
lynx_add_test(NAME toolchain.ladder.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_ladder_cmd}" -DCODE=1
    "-DREGEX=check-ladder: rung 3 is 'changing', expected 'video'"
    -P ${LYNX_COMPAT_SCRIPTS}/expect_fail.cmake
  LABELS toolchain TIMEOUT 30)
