cmake_minimum_required(VERSION 3.25)
# The package version is release semver for the installable core. It is
# independent of the GSD milestone number and of LYNX_API_VERSION.
project(lynxplosion VERSION 0.2.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(LYNX_TESTS "Build and register the tests" OFF)
# Opt-in coverage-instrumented core and libFuzzer harnesses (HOST-06). OFF by
# default, and never selected by the check or release presets, so the normal
# build compiles and registers no fuzzer. See docs/fuzzing.md.
option(LYNX_FUZZ "Build the coverage-instrumented core and the libFuzzer harnesses" OFF)

# Warnings are errors. Applied per target.
# MSVC is the exception: its warning set differs, so /W4 is used without /WX
# until a green Windows run records which warnings are real. Tighten to /WX
# after that, with any required suppressions named.
function(lynx_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
  else()
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -pedantic-errors -Wconversion -Wshadow -Werror)
  endif()
endfunction()

# AddressSanitizer and UndefinedBehaviorSanitizer that stop the program on a
# finding: without -fno-sanitize-recover the default UBSan prints and exits 0.
# Set per target, never through CMAKE_C_FLAGS, so an uninstrumented twin of the
# core can be built later for symbol checks.
function(lynx_sanitize target)
  # MSVC has no UBSan, and the project's ASan gate is GCC/Clang only. The
  # Windows job builds the same sources without instrumentation.
  if(MSVC)
    return()
  endif()
  target_compile_options(${target} PRIVATE
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(${target} PRIVATE -fsanitize=address,undefined)
endfunction()

# Build identity (cmake/BuildId.cmake): git=<rev>[+dirty] cc=<id>-<version>
# sys=<name>-<processor>, baked into the core as read-only data. It is recomputed
# whenever the checkout's HEAD, branch ref or index changes, not only at the first
# configure.
set(LYNX_BUILD_ID_TEMPLATE "${PROJECT_SOURCE_DIR}/core/build_id.c.in")
include(cmake/BuildId.cmake)

# Every source of the core. Later plans append to this list.
set(LYNX_CORE_SOURCES core/audio.c core/bus.c core/cart.c core/eeprom.c core/cpu.c core/cpu_profile.c core/input.c core/machine.c core/sha256.c core/snapshot.c core/suzy.c core/timer.c core/uart.c core/video.c "${PROJECT_BINARY_DIR}/generated/build_id.c")

add_library(lynx_core STATIC ${LYNX_CORE_SOURCES})
target_include_directories(lynx_core PUBLIC include PRIVATE core)
# No absolute host path reaches an object file.
if(NOT MSVC)
  target_compile_options(lynx_core PRIVATE
    -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
    -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)
endif()
lynx_warnings(lynx_core)
lynx_sanitize(lynx_core)
# The sanitizer runtime must be linked by whatever links the core.
if(NOT MSVC)
  target_link_options(lynx_core PUBLIC -fsanitize=address,undefined)
endif()

# Uninstrumented twin of the core, for the link-surface checks. Sanitized
# objects carry writable data and runtime symbols, so every nm check reads this
# library and never lynx_core. It is built from the same sources, with the
# flags a release build would use, and never with a sanitizer.
add_library(lynx_core_plain STATIC ${LYNX_CORE_SOURCES})
target_include_directories(lynx_core_plain PUBLIC include PRIVATE core)
if(MSVC)
  target_compile_options(lynx_core_plain PRIVATE /O2)
else()
  target_compile_options(lynx_core_plain PRIVATE
    -O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-stack-protector
    -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
    -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)
endif()
lynx_warnings(lynx_core_plain)
set_target_properties(lynx_core_plain PROPERTIES
  C_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON)

# The installable core. It is never sanitized and its optimisation follows the
# selected configuration (CMAKE_C_FLAGS_<CONFIG>), so a Release build is not a
# fixed -O2 label. It reads the same sources as lynx_core and is exported as
# Lynxplosion::lynx_core; lynx_core itself is never exported because its public
# link options carry the sanitizer runtime.
add_library(lynx_core_release STATIC ${LYNX_CORE_SOURCES})
target_include_directories(lynx_core_release
  PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
  PRIVATE
    ${PROJECT_SOURCE_DIR}/core)
if(NOT MSVC)
  target_compile_options(lynx_core_release PRIVATE
    -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
    -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)
endif()
lynx_warnings(lynx_core_release)
set_target_properties(lynx_core_release PROPERTIES
  EXPORT_NAME lynx_core
  C_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON)

# Installed package: the archive, the public header and the two licences the
# archive's sources carry (Apache-2.0 and the adapted muhtari MIT notice). No
# fixture, vector, pin, third_party header or internal document is installed.
install(TARGETS lynx_core_release EXPORT LynxplosionTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${PROJECT_SOURCE_DIR}/include/lynxplosion.h
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES ${PROJECT_SOURCE_DIR}/LICENSE
  DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES ${PROJECT_SOURCE_DIR}/docs/licenses/muhtari-MIT.txt
  DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses)

set(LYNX_CMAKE_INSTALL_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/Lynxplosion)
install(EXPORT LynxplosionTargets
  FILE LynxplosionTargets.cmake
  NAMESPACE Lynxplosion::
  DESTINATION ${LYNX_CMAKE_INSTALL_DIR})
configure_package_config_file(
  ${PROJECT_SOURCE_DIR}/cmake/LynxplosionConfig.cmake.in
  ${PROJECT_BINARY_DIR}/LynxplosionConfig.cmake
  INSTALL_DESTINATION ${LYNX_CMAKE_INSTALL_DIR})
# SameMinorVersion keeps the pre-1.0 line honest: 0.2 does not satisfy a 0.1
# request and 0.1 does not satisfy a 0.2 request.
write_basic_package_version_file(
  ${PROJECT_BINARY_DIR}/LynxplosionConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMinorVersion)
install(FILES
  ${PROJECT_BINARY_DIR}/LynxplosionConfig.cmake
  ${PROJECT_BINARY_DIR}/LynxplosionConfigVersion.cmake
  DESTINATION ${LYNX_CMAKE_INSTALL_DIR})

# Opt-in fuzz lane (HOST-06). A separate coverage-instrumented core keeps the
# fuzzer's coverage feedback in the core instead of the test driver, and the
# harnesses link it with the libFuzzer runtime. Nothing here is exported,
# installed or registered with CTest; the check preset never sets LYNX_FUZZ.
if(LYNX_FUZZ)
  if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR
      "LYNX_FUZZ requires Clang (found ${CMAKE_C_COMPILER_ID}); libFuzzer is LLVM-only")
  endif()
  # The planned instrumentation is fuzzer coverage plus ASan and UBSan. A host
  # whose compiler-rt AddressSanitizer cannot initialise (observed with
  # Homebrew LLVM on macOS 26: a trivial ASan program spins in
  # InitializeShadowMemory) can lower this to "fuzzer-no-link,undefined" for a
  # recorded run. The harness set replaces fuzzer-no-link with fuzzer.
  set(LYNX_FUZZ_SANITIZERS "fuzzer-no-link,address,undefined" CACHE STRING
    "Sanitizer set for the opt-in fuzz core; the harnesses use the same set with fuzzer")
  string(REPLACE "fuzzer-no-link" "fuzzer"
    lynx_fuzz_harness_sanitizers "${LYNX_FUZZ_SANITIZERS}")
  add_library(lynx_core_fuzz STATIC ${LYNX_CORE_SOURCES})
  target_include_directories(lynx_core_fuzz PUBLIC include PRIVATE core)
  target_compile_options(lynx_core_fuzz PRIVATE
    -fsanitize=${LYNX_FUZZ_SANITIZERS}
    -fno-sanitize-recover=all -fno-omit-frame-pointer
    -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
    -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)
  lynx_warnings(lynx_core_fuzz)

  # Each harness is built from its own source. The sources are added by the
  # plan tasks that write them, so this loop names every harness present and
  # never registers one with CTest.
  foreach(lynx_fuzz_harness fuzz_load_bll fuzz_snapshot_restore fuzz_load_lnx
      fuzz_cart_eeprom)
    if(NOT EXISTS ${PROJECT_SOURCE_DIR}/fuzz/${lynx_fuzz_harness}.c)
      message(STATUS "fuzz: ${lynx_fuzz_harness} has no source; not built")
      continue()
    endif()
    add_executable(${lynx_fuzz_harness} fuzz/${lynx_fuzz_harness}.c)
    target_include_directories(${lynx_fuzz_harness} PRIVATE include core fuzz)
    target_link_libraries(${lynx_fuzz_harness} PRIVATE lynx_core_fuzz)
    target_compile_options(${lynx_fuzz_harness} PRIVATE
      -fsanitize=${lynx_fuzz_harness_sanitizers} -fno-sanitize-recover=all
      -fno-omit-frame-pointer
      -ffile-prefix-map=${CMAKE_SOURCE_DIR}=.
      -ffile-prefix-map=${CMAKE_BINARY_DIR}=build)
    target_link_options(${lynx_fuzz_harness} PRIVATE
      -fsanitize=${lynx_fuzz_harness_sanitizers})
    lynx_warnings(${lynx_fuzz_harness})
    set_target_properties(${lynx_fuzz_harness} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/fuzz)
  endforeach()
endif()

# The public header compiled alone: warnings only, no sanitizer. It links the
# plain twin because its function-pointer table names every public function.
add_executable(lynx-test-header tests/header/header.c)
target_link_libraries(lynx-test-header PRIVATE lynx_core_plain)
lynx_warnings(lynx-test-header)
set_target_properties(lynx-test-header PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/tests)

# The runner is host side: it may use stdio, stdlib and POSIX mkdir, so it is
# defined here and never inside core/. _POSIX_C_SOURCE is set on the runner
# targets only, because CMAKE_C_EXTENSIONS is OFF and hides POSIX declarations.
# These host targets are POSIX-only; Windows builds the core and the header test.
if(NOT WIN32)
add_library(lynx_bundle STATIC runner/bundle.c)
# core/ is private: the bundle writer needs sha256.h and nothing else from it.
target_include_directories(lynx_bundle PUBLIC runner PRIVATE core)
target_link_libraries(lynx_bundle PUBLIC lynx_core)
target_compile_definitions(lynx_bundle PRIVATE _POSIX_C_SOURCE=200809L)
lynx_warnings(lynx_bundle)
lynx_sanitize(lynx_bundle)

# host/save_file.c is compiled into the runner directly, so the runner uses the
# same module source as the adapter. runner/main.c includes save_file.h, whose
# directory is host/, not the runner's own directory.
add_executable(lynx-run runner/main.c host/save_file.c)
target_link_libraries(lynx-run PRIVATE lynx_bundle)
target_include_directories(lynx-run PRIVATE ${PROJECT_SOURCE_DIR}/host)
target_compile_definitions(lynx-run PRIVATE _POSIX_C_SOURCE=200809L)
lynx_warnings(lynx-run)
lynx_sanitize(lynx-run)
set_target_properties(lynx-run PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/runner)

# Independent public-API consumer for the Phase 3 diagnostic snapshot. Its only
# project include surface and linked library come from lynx_core's public API.
add_executable(lynx-consume consumer/main.c)
target_link_libraries(lynx-consume PRIVATE lynx_core)
target_compile_definitions(lynx-consume PRIVATE _POSIX_C_SOURCE=200809L)
lynx_warnings(lynx-consume)
lynx_sanitize(lynx-consume)
set_target_properties(lynx-consume PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/consumer)

# The same consumer built against the uninstrumented release target. It is
# never sanitized, so a throughput number measured through it is not an
# ASan/UBSan-instrumented rate. Its optimisation follows the selected
# configuration, like lynx_core_release.
add_executable(lynx-consume-plain consumer/main.c)
target_link_libraries(lynx-consume-plain PRIVATE lynx_core_release)
target_compile_definitions(lynx-consume-plain PRIVATE _POSIX_C_SOURCE=200809L)
lynx_warnings(lynx-consume-plain)
set_target_properties(lynx-consume-plain PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/consumer)
endif()

option(LYNX_LIBRETRO "Build the experimental libretro frontend" OFF)
if(LYNX_LIBRETRO)
  # host/save_file.c is compiled into the adapter directly, never a sanitized
  # static library: the shipped adapter stays uninstrumented.
  add_library(lynxplosion_libretro SHARED frontend/libretro/core.c host/save_file.c)
  target_include_directories(lynxplosion_libretro SYSTEM PUBLIC third_party/libretro)
  target_include_directories(lynxplosion_libretro PRIVATE ${PROJECT_SOURCE_DIR}/host)
  target_compile_definitions(lynxplosion_libretro PRIVATE _POSIX_C_SOURCE=200809L)
  target_link_libraries(lynxplosion_libretro PRIVATE lynx_core_plain)
  set_target_properties(lynxplosion_libretro PROPERTIES
    PREFIX "" C_VISIBILITY_PRESET hidden)
  lynx_warnings(lynxplosion_libretro)

  add_executable(lynx-libretro-smoke frontend/libretro/smoke.c)
  target_link_libraries(lynx-libretro-smoke PRIVATE lynxplosion_libretro)
  lynx_warnings(lynx-libretro-smoke)
endif()

if(LYNX_TESTS)
  enable_testing()
  include(cmake/Tests.cmake)
  include(tests/tests.cmake)
endif()
