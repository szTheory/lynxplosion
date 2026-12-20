# Adapted from muhtari (MIT, owner project) at commit 7fd0386.
# Negative-control runner, used as
#   cmake -DCMD=<command list> -DCODE=<n> -DREGEX=<rule> -P expect_fail.cmake
#   cmake -DCMD=<command list> -DCODE=<n> -DREGEX=<rule>
#         -DCMD2=<command list> -DCODE2=<n> -DREGEX2=<rule> -P expect_fail.cmake
# Fault prevented: a negative control that passes on any failure. A bare
# WILL_FAIL accepts a crash, a typo or a missing file as success; this passes
# only when CMD exits with exactly CODE and its output matches REGEX. The
# optional second triple lets one registered test assert two independent faults
# (for example two fixtures) without adding an inventory row.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
foreach(var CMD CODE REGEX)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "expect_fail: -D${var} is required")
  endif()
endforeach()
if(DEFINED CMD2 AND NOT "${CMD2}" STREQUAL "")
  foreach(var CODE2 REGEX2)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
      message(FATAL_ERROR "expect_fail: -D${var} is required with -DCMD2")
    endif()
  endforeach()
endif()

# Naming one variable for both pipes merges them in the order produced.
execute_process(COMMAND ${CMD} RESULT_VARIABLE rc
  OUTPUT_VARIABLE out ERROR_VARIABLE out)
if(NOT rc STREQUAL CODE OR NOT out MATCHES "${REGEX}")
  message(FATAL_ERROR "expect_fail: expected exit ${CODE} and output matching\n"
    "  ${REGEX}\ngot exit ${rc} and output\n${out}")
endif()
message(STATUS "expect_fail: exit ${rc} and output matching ${REGEX}")

if(DEFINED CMD2 AND NOT "${CMD2}" STREQUAL "")
  execute_process(COMMAND ${CMD2} RESULT_VARIABLE rc2
    OUTPUT_VARIABLE out2 ERROR_VARIABLE out2)
  if(NOT rc2 STREQUAL CODE2 OR NOT out2 MATCHES "${REGEX2}")
    message(FATAL_ERROR "expect_fail: second check: expected exit ${CODE2} and output matching\n"
      "  ${REGEX2}\ngot exit ${rc2} and output\n${out2}")
  endif()
  message(STATUS "expect_fail: second check: exit ${rc2} and output matching ${REGEX2}")
endif()
