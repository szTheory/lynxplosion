# Negative control for the reference-capture assertions. Each planted fault
# must exit 1 and print exactly one ASSERT line, and that line must be its
# named assertion: a control that passes on any failure would hide a recorder
# that refused for the wrong reason or printed two problems at once.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

if(NOT DEFINED DET OR "${DET}" STREQUAL "")
  message(FATAL_ERROR "capture assertions control: -DDET is required")
endif()

function(require_named_failure case pattern)
  execute_process(COMMAND "${DET}" "${case}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
  string(REGEX MATCHALL "ASSERT [^\r\n]* failed" lines "${out}")
  list(LENGTH lines count)
  if(NOT rc STREQUAL "1" OR NOT count EQUAL 1)
    message(FATAL_ERROR
      "capture assertions control: ${case} exited ${rc} with ${count} assertion line(s), expected exit 1 and exactly one\n${out}")
  endif()
  list(GET lines 0 assertion)
  if(NOT assertion MATCHES "^ASSERT ${pattern} failed$")
    message(FATAL_ERROR
      "capture assertions control: ${case} printed '${assertion}', expected ^ASSERT ${pattern} failed$\n${out}")
  endif()
endfunction()

require_named_failure(capture_frame_fault "capture[.]frame[.]nondegenerate")
require_named_failure(capture_pcm_fault "capture[.]pcm[.]clip-bound")

message(STATUS "capture assertions: both planted faults failed only their named assertion")
