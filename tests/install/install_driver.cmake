# Install-package driver. Installs the completed check build into a private
# temporary prefix, then configures, builds and runs an independent project
# outside the source tree against that prefix only.
#
# Required: SOURCE_DIR, BUILD_DIR, WORK. MODE is "consumer" (default) or
# "version_refusal".
# The scratch directory under WORK is owned by this script: it is recreated on
# entry, removed on success and preserved on failure for inspection.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)

if(NOT DEFINED MODE OR "${MODE}" STREQUAL "")
  set(MODE consumer)
endif()

foreach(required IN ITEMS SOURCE_DIR BUILD_DIR WORK)
  if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
    message(FATAL_ERROR "install driver: -D${required} is required")
  endif()
endforeach()

set(prefix "${WORK}/prefix")

function(install_fail stage output)
  message(FATAL_ERROR
    "install driver: stage '${stage}' failed\n"
    "  prefix: ${prefix}\n"
    "  scratch (preserved): ${WORK}\n"
    "${output}")
endfunction()

# WORK is caller-supplied and recursively deleted below. Refuse a path that
# could destroy the source tree, the build tree, the filesystem root or the
# home directory before any delete runs, and refuse a symlinked WORK so the
# delete cannot follow a link outside the intended scratch.
if(EXISTS "${WORK}")
  file(REAL_PATH "${WORK}" work_abs)
else()
  cmake_path(ABSOLUTE_PATH WORK NORMALIZE OUTPUT_VARIABLE work_abs)
endif()
file(REAL_PATH "${SOURCE_DIR}" source_abs)
file(REAL_PATH "${BUILD_DIR}" build_abs)
if(IS_SYMLINK "${WORK}")
  message(FATAL_ERROR "install driver: refusing to delete a symlinked WORK: ${WORK}")
endif()
foreach(dangerous IN ITEMS "/" "${source_abs}" "${build_abs}" "$ENV{HOME}")
  if("${work_abs}" STREQUAL "${dangerous}")
    message(FATAL_ERROR "install driver: refusing to delete ${WORK}")
  endif()
endforeach()
foreach(protected IN ITEMS "${source_abs}" "${build_abs}")
  string(FIND "${protected}/" "${work_abs}/" protected_under_work)
  if(protected_under_work EQUAL 0)
    message(FATAL_ERROR
      "install driver: ${WORK} is an ancestor of ${protected}; refusing to delete it")
  endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

execute_process(
  COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${prefix}"
  RESULT_VARIABLE install_rc
  OUTPUT_VARIABLE install_out
  ERROR_VARIABLE install_err)
if(NOT install_rc EQUAL 0)
  install_fail("install" "${install_out}${install_err}")
endif()

if(MODE STREQUAL "version_refusal")
  # An independent project requesting an incompatible version must not
  # configure, and the refusal must name the version as unsuitable or missing.
  execute_process(
    COMMAND "${CMAKE_COMMAND}"
      -G Ninja
      -S "${SOURCE_DIR}/tests/install/version_probe"
      -B "${WORK}/build"
      "-DCMAKE_PREFIX_PATH=${prefix}"
      -DCMAKE_BUILD_TYPE=Debug
    RESULT_VARIABLE probe_rc
    OUTPUT_VARIABLE probe_out
    ERROR_VARIABLE probe_err)
  if(probe_rc EQUAL 0)
    install_fail("version refusal"
      "a 99.0 request configured successfully; the version file is not refusing it")
  endif()
  set(probe_text "${probe_out}${probe_err}")
  if(NOT probe_text MATCHES "[Cc]ompatible|[Ss]uitable|[Vv]ersion")
    install_fail("version refusal"
      "the failure did not name the version as unsuitable or missing:\n${probe_text}")
  endif()
  file(REMOVE_RECURSE "${WORK}")
  return()
elseif(NOT MODE STREQUAL "consumer")
  message(FATAL_ERROR "install driver: unknown MODE '${MODE}'")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}"
    -G Ninja
    -S "${SOURCE_DIR}/tests/install/project"
    -B "${WORK}/build"
    "-DCMAKE_PREFIX_PATH=${prefix}"
    "-DEXPECTED_PREFIX=${prefix}"
    -DCMAKE_BUILD_TYPE=Debug
  RESULT_VARIABLE configure_rc
  OUTPUT_VARIABLE configure_out
  ERROR_VARIABLE configure_err)
if(NOT configure_rc EQUAL 0)
  install_fail("configure" "${configure_out}${configure_err}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${WORK}/build"
  RESULT_VARIABLE build_rc
  OUTPUT_VARIABLE build_out
  ERROR_VARIABLE build_err)
if(NOT build_rc EQUAL 0)
  install_fail("build" "${build_out}${build_err}")
endif()

execute_process(
  COMMAND /usr/bin/env -i "PATH=/usr/bin:/bin" "${WORK}/build/consumer"
  RESULT_VARIABLE run_rc
  OUTPUT_VARIABLE run_out
  ERROR_VARIABLE run_err)
if(NOT run_rc EQUAL 0)
  install_fail("run" "${run_out}${run_err}")
endif()

# The prefix carries the two licences the archive's sources need.
foreach(licence IN ITEMS
    "${prefix}/share/doc/lynxplosion/LICENSE"
    "${prefix}/share/doc/lynxplosion/licenses/muhtari-MIT.txt")
  if(NOT EXISTS "${licence}")
    install_fail("contents" "installed licence is missing: ${licence}")
  endif()
endforeach()

# Only the public header is installed as a header.
file(GLOB_RECURSE installed_headers RELATIVE "${prefix}/include"
  "${prefix}/include/*")
if(NOT "${installed_headers}" STREQUAL "lynxplosion.h")
  install_fail("contents"
    "installed headers are '${installed_headers}', expected only lynxplosion.h")
endif()

# No test material, pin record or internal document crosses into the prefix.
foreach(forbidden IN ITEMS
    "${prefix}/fixtures"
    "${prefix}/third_party"
    "${prefix}/pins.txt"
    "${prefix}/docs/performance.md"
    "${prefix}/docs/provenance.md"
    "${prefix}/docs/policy")
  if(EXISTS "${forbidden}")
    install_fail("contents" "non-publishable material was installed: ${forbidden}")
  endif()
endforeach()

# The prefix and the out-of-tree build are both owned here.
file(REMOVE_RECURSE "${WORK}")
