# det.shim_lynx1 / det.shim_lynx2: two fresh runner processes boot the
# project-authored cc65 cartridge through the shim under one profile.
# Usage: cmake -DRUNNER=... -DCONTENT=... -DMANIFEST=... -DPROFILE=...
#        -DSH=... -DVALIDATE=... -DWORK=... -P shim.cmake
#
# Fault prevented: a shim boot whose evidence depends on the process (an
# address, a clock, a path, an uninitialised byte) or a run manifest that does
# not record the shim identity would still pass a single-run test.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
foreach(var RUNNER CONTENT MANIFEST PROFILE SH VALIDATE WORK)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "shim: -D${var}= is required and must not be empty")
  endif()
endforeach()

set(required
  profile content_format startup startup_tier content_sha256 content_load_addr entry_addr object_len
  payload_addr payload_len input_digest tick_budget ticks_consumed stop_reason core_build
  ram_policy ram_seed evidence_tier)
string(REPLACE ";" " " required_text "${required}")

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# The built cartridge must be the one the manifest records.
file(STRINGS "${MANIFEST}" sha_lines REGEX "^sha256 = ")
list(LENGTH sha_lines sha_count)
if(NOT sha_count EQUAL 1)
  message(FATAL_ERROR "shim: ${MANIFEST} has ${sha_count} sha256 lines, not 1")
endif()
string(REGEX REPLACE "^sha256 = " "" manifest_sha "${sha_lines}")
file(SHA256 "${CONTENT}" content_sha)
if(NOT content_sha STREQUAL manifest_sha)
  message(FATAL_ERROR "shim: ${CONTENT} sha256 ${content_sha} differs from the manifest ${manifest_sha}")
endif()
file(SIZE "${CONTENT}" object_len)
math(EXPR payload_len "${object_len} - 64")

# value(<tag> <key> <out var>): the value of a manifest key, which must exist.
function(value tag key out)
  file(STRINGS "${WORK}/${tag}/run.manifest" lines)
  foreach(line IN LISTS lines)
    if(line MATCHES "^${key} = (.*)$")
      set(${out} "${CMAKE_MATCH_1}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  message(FATAL_ERROR "shim: ${tag}: no ${key} in run.manifest")
endfunction()

foreach(run a b)
  execute_process(
    COMMAND "${RUNNER}" --format lnx --content "${CONTENT}" --profile "${PROFILE}"
      --ram-policy splitmix64 --ram-seed 0123456789abcdef --ticks 200000
      --out "${WORK}/${run}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out_${run} ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "shim: run ${run}: expected exit 0, got ${rc}: ${err}")
  endif()

  # stdout is exactly the two labelled digest lines.
  string(REGEX REPLACE "\n$" "" trimmed "${out_${run}}")
  string(REPLACE "\n" ";" lines "${trimmed}")
  list(LENGTH lines line_count)
  if(NOT line_count EQUAL 2)
    message(FATAL_ERROR "shim: run ${run}: expected 2 stdout lines, got ${line_count}")
  endif()
  set(want observation bundle)
  set(index 0)
  foreach(line IN LISTS lines)
    list(GET want ${index} kind)
    if(NOT line MATCHES "^${kind}_digest ([0-9a-f]+) \\(repeatability \\(R\\), not accuracy\\)$")
      message(FATAL_ERROR "shim: run ${run}: bad ${kind} digest line: ${line}")
    endif()
    string(LENGTH "${CMAKE_MATCH_1}" digits)
    if(NOT digits EQUAL 64)
      message(FATAL_ERROR "shim: run ${run}: ${kind} digest has ${digits} digits, expected 64")
    endif()
    set(${kind}_${run} "${CMAKE_MATCH_1}")
    math(EXPR index "${index} + 1")
  endforeach()
endforeach()

# The strict validator accepts the shim run manifest, with the A/shim
# vocabulary and no host data.
execute_process(
  COMMAND "${SH}" "${VALIDATE}" --required "${required_text}"
    --startup-tiers "A shim" --no-host-data "${WORK}/a/run.manifest"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "shim: validate-kv rejected the shim run manifest:\n${out}")
endif()

value(a content_format content_format)
value(a startup startup)
value(a startup_tier startup_tier)
value(a content_sha256 run_sha)
value(a content_load_addr content_load_addr)
value(a entry_addr entry_addr)
value(a payload_addr payload_addr)
value(a payload_len run_payload_len)
value(a object_len run_object_len)
value(a profile profile)
value(a ram_policy ram_policy)
value(a ram_seed ram_seed)
value(a stop_reason stop_reason)
value(a ticks_consumed ticks_consumed)
value(a evidence_tier evidence_tier)
if(NOT content_format STREQUAL "lnx" OR NOT startup STREQUAL "shim" OR
   NOT startup_tier STREQUAL "shim" OR NOT run_sha STREQUAL "${manifest_sha}" OR
   NOT content_load_addr STREQUAL "0x0000" OR NOT entry_addr STREQUAL "0xfe00" OR
   NOT payload_addr STREQUAL "0x0000" OR NOT run_payload_len STREQUAL "${payload_len}" OR
   NOT run_object_len STREQUAL "${object_len}" OR NOT profile STREQUAL "${PROFILE}" OR
   NOT ram_policy STREQUAL "splitmix64" OR NOT ram_seed STREQUAL "0x0123456789abcdef" OR
   NOT stop_reason STREQUAL "budget" OR NOT ticks_consumed STREQUAL "200000" OR
   NOT evidence_tier STREQUAL "R")
  message(FATAL_ERROR
    "shim: manifest identity mismatch: format=${content_format}, startup=${startup}/${startup_tier}, sha=${run_sha}, load=${content_load_addr}, entry=${entry_addr}, payload=${payload_addr}/${run_payload_len}, object=${run_object_len}, profile=${profile}, policy=${ram_policy}, seed=${ram_seed}, stop=${stop_reason}/${ticks_consumed}, tier=${evidence_tier}")
endif()

# The two processes agree on every byte of evidence.
foreach(name digests.txt run.manifest obs.ram.hex obs.regs.hex obs.state.hex obs.time.hex)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/a/${name}" "${WORK}/b/${name}"
    RESULT_VARIABLE same)
  if(NOT same EQUAL 0)
    message(FATAL_ERROR "shim: ${name} differs between the two runs")
  endif()
endforeach()
if(NOT out_a STREQUAL out_b)
  message(FATAL_ERROR "shim: stdout differs between the two runs:\n${out_a}\n${out_b}")
endif()
file(REMOVE_RECURSE "${WORK}")
message(STATUS "shim: ok ${PROFILE} observation ${observation_a} bundle ${bundle_a}")
