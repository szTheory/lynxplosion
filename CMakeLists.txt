cmake_minimum_required(VERSION 3.25)
project(lynxplosion LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(LYNX_TESTS "Build and register the tests" OFF)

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
set(LYNX_CORE_SOURCES core/audio.c core/bus.c core/cpu.c core/cpu_profile.c core/input.c core/machine.c core/sha256.c core/snapshot.c core/suzy.c core/timer.c core/uart.c core/video.c "${PROJECT_BINARY_DIR}/generated/build_id.c")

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

add_executable(lynx-run runner/main.c)
target_link_libraries(lynx-run PRIVATE lynx_bundle)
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
endif()

if(LYNX_TESTS)
  enable_testing()
  include(cmake/Tests.cmake)
  include(tests/tests.cmake)
endif()

option(LYNX_LIBRETRO "Build the experimental libretro frontend" OFF)
if(LYNX_LIBRETRO)
  add_library(lynxplosion_libretro SHARED frontend/libretro/core.c)
  target_include_directories(lynxplosion_libretro SYSTEM PUBLIC third_party/libretro)
  target_link_libraries(lynxplosion_libretro PRIVATE lynx_core_plain)
  set_target_properties(lynxplosion_libretro PROPERTIES
    PREFIX "" C_VISIBILITY_PRESET hidden)
  lynx_warnings(lynxplosion_libretro)

  add_executable(lynx-libretro-smoke frontend/libretro/smoke.c)
  target_link_libraries(lynx-libretro-smoke PRIVATE lynxplosion_libretro)
  lynx_warnings(lynx-libretro-smoke)
endif()
