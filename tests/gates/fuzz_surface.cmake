# Opt-in fuzz surface check, used as
#   cmake -DROOT=<source dir> -P fuzz_surface.cmake
#
# Fault prevented: the fuzz lane silently becomes part of the normal check
# build, its preset stops being Clang-only, the corpus gets tracked, a harness
# name disappears from the build or the script, or the weekly lane loses its
# bounded seconds. This check reads the real files and never builds a fuzzer.
cmake_minimum_required(VERSION 3.25)
if(NOT EXISTS "${ROOT}/CMakeLists.txt")
  message(FATAL_ERROR "fuzz_surface: -DROOT=<source dir> is required")
endif()

set(problems "")
function(needle file text needle_text)
  string(FIND "${text}" "${needle_text}" found)
  if(found EQUAL -1)
    set(problems "${problems}  fuzz_surface: ${file} lacks ${needle_text}\n" PARENT_SCOPE)
  endif()
endfunction()

# --- the opt-in option, the instrumented core and all four harnesses --------
file(READ "${ROOT}/CMakeLists.txt" cmake_lists)
needle(CMakeLists.txt "${cmake_lists}" "option(LYNX_FUZZ")
needle(CMakeLists.txt "${cmake_lists}" "fuzzer-no-link,address,undefined")
needle(CMakeLists.txt "${cmake_lists}" "lynx_core_fuzz")
needle(CMakeLists.txt "${cmake_lists}" "fuzz_load_bll")
needle(CMakeLists.txt "${cmake_lists}" "fuzz_snapshot_restore")
needle(CMakeLists.txt "${cmake_lists}" "fuzz_load_lnx")
needle(CMakeLists.txt "${cmake_lists}" "fuzz_cart_eeprom")

# --- the weekly lane keeps its four bounded harnesses ----------------------
# The `--harness` default is `all`, so the seconds argument is the only lane
# sizing in the workflow; removing it would make the lane run unbounded.
file(READ "${ROOT}/.github/workflows/fuzz.yml" fuzz_workflow)
needle(.github/workflows/fuzz.yml "${fuzz_workflow}" "--seconds 180")

# --- presets: fuzz is Clang, Debug, LYNX_FUZZ=ON, LYNX_TESTS=OFF; check is
# --- untouched and never selects LYNX_FUZZ ---------------------------------
file(READ "${ROOT}/CMakePresets.json" presets)
string(JSON preset_count LENGTH "${presets}" configurePresets)
math(EXPR preset_last "${preset_count} - 1")
set(fuzz_index -1)
set(check_index -1)
foreach(index RANGE 0 ${preset_last})
  string(JSON preset_name GET "${presets}" configurePresets ${index} name)
  if(preset_name STREQUAL "fuzz")
    set(fuzz_index ${index})
  elseif(preset_name STREQUAL "check")
    set(check_index ${index})
  endif()
endforeach()
if(fuzz_index EQUAL -1)
  string(APPEND problems "  fuzz_surface: CMakePresets.json has no fuzz configure preset\n")
else()
  string(JSON fuzz_compiler GET "${presets}" configurePresets ${fuzz_index} cacheVariables CMAKE_C_COMPILER)
  string(JSON fuzz_type GET "${presets}" configurePresets ${fuzz_index} cacheVariables CMAKE_BUILD_TYPE)
  string(JSON fuzz_on GET "${presets}" configurePresets ${fuzz_index} cacheVariables LYNX_FUZZ)
  string(JSON fuzz_tests GET "${presets}" configurePresets ${fuzz_index} cacheVariables LYNX_TESTS)
  if(NOT fuzz_compiler STREQUAL "clang")
    string(APPEND problems "  fuzz_surface: the fuzz preset compiler is '${fuzz_compiler}', not clang\n")
  endif()
  if(NOT fuzz_type STREQUAL "Debug")
    string(APPEND problems "  fuzz_surface: the fuzz preset build type is '${fuzz_type}', not Debug\n")
  endif()
  if(NOT fuzz_on STREQUAL "ON")
    string(APPEND problems "  fuzz_surface: the fuzz preset LYNX_FUZZ is '${fuzz_on}', not ON\n")
  endif()
  if(NOT fuzz_tests STREQUAL "OFF")
    string(APPEND problems "  fuzz_surface: the fuzz preset LYNX_TESTS is '${fuzz_tests}', not OFF\n")
  endif()
endif()
string(JSON build_count LENGTH "${presets}" buildPresets)
math(EXPR build_last "${build_count} - 1")
set(fuzz_build FALSE)
foreach(index RANGE 0 ${build_last})
  string(JSON build_name GET "${presets}" buildPresets ${index} name)
  if(build_name STREQUAL "fuzz")
    set(fuzz_build TRUE)
  endif()
endforeach()
if(NOT fuzz_build)
  string(APPEND problems "  fuzz_surface: CMakePresets.json has no fuzz build preset\n")
endif()
if(check_index EQUAL -1)
  string(APPEND problems "  fuzz_surface: CMakePresets.json has no check configure preset\n")
else()
  string(JSON check_tests GET "${presets}" configurePresets ${check_index} cacheVariables LYNX_TESTS)
  if(NOT check_tests STREQUAL "ON")
    string(APPEND problems "  fuzz_surface: the check preset LYNX_TESTS is '${check_tests}', not ON\n")
  endif()
  string(JSON check_keys LENGTH "${presets}" configurePresets ${check_index} cacheVariables)
  math(EXPR check_last "${check_keys} - 1")
  foreach(index RANGE 0 ${check_last})
    string(JSON check_key MEMBER "${presets}" configurePresets ${check_index} cacheVariables ${index})
    if(check_key STREQUAL "LYNX_FUZZ")
      string(APPEND problems "  fuzz_surface: the check preset selects LYNX_FUZZ\n")
    endif()
  endforeach()
endif()

# --- the corpus and artifacts stay untracked ------------------------------
file(READ "${ROOT}/.gitignore" ignore)
needle(.gitignore "${ignore}" "/fuzz/corpus/")
needle(.gitignore "${ignore}" "/fuzz/artifacts/")

# --- the shared header and load harness sources exist ---------------------
# The restore harness is required by fuzz.restore_smoke, which also proves it
# compiles and runs; this surface check stays about the build contract.
foreach(source fuzz/fuzz_common.h fuzz/fuzz_load_bll.c)
  if(NOT EXISTS "${ROOT}/${source}")
    string(APPEND problems "  fuzz_surface: ${source} does not exist\n")
  endif()
endforeach()

# --- the local script is bounded and names all four harnesses --------------
if(NOT EXISTS "${ROOT}/scripts/fuzz.sh")
  string(APPEND problems "  fuzz_surface: scripts/fuzz.sh does not exist\n")
else()
  find_program(LYNX_SHELL sh REQUIRED)
  execute_process(
    COMMAND ${LYNX_SHELL} "${ROOT}/scripts/fuzz.sh" --help
    RESULT_VARIABLE help_rc OUTPUT_VARIABLE help_out ERROR_VARIABLE help_err)
  if(NOT help_rc EQUAL 0)
    string(APPEND problems "  fuzz_surface: scripts/fuzz.sh --help exited ${help_rc}\n")
  else()
    foreach(option "--seconds" "--harness" "fuzz_load_bll" "fuzz_snapshot_restore"
        "fuzz_load_lnx" "fuzz_cart_eeprom")
      string(FIND "${help_out}" "${option}" found)
      if(found EQUAL -1)
        string(APPEND problems "  fuzz_surface: scripts/fuzz.sh --help does not name ${option}\n")
      endif()
    endforeach()
  endif()
endif()

if(problems)
  message(FATAL_ERROR "fuzz_surface: the opt-in fuzz surface is incomplete:\n${problems}")
endif()
message(STATUS "fuzz_surface: opt-in build, presets, corpus policy and bounded script are present")
