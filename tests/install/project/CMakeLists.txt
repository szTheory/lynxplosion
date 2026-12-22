# An out-of-tree project that consumes the installed package. It resolves the
# package only through CMAKE_PREFIX_PATH (set by install_driver.cmake to the
# temporary prefix), never from the build tree.
cmake_minimum_required(VERSION 3.25)
project(lynx_install_consumer LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# No version pin: this case proves the installed package is consumable and that
# its imported target is the installed release target. Version selection is the
# `install.consumer.version_refusal` case's job (it requests 99.0 and must be
# refused), so pinning a release number here would only break on every bump.
find_package(Lynxplosion CONFIG REQUIRED)

if(NOT DEFINED EXPECTED_PREFIX OR "${EXPECTED_PREFIX}" STREQUAL "")
  message(FATAL_ERROR "EXPECTED_PREFIX is required")
endif()

# The imported target must be the installed release target: its include
# directory is exactly the temporary prefix's include directory and it carries
# no sanitizer in its interface link options.
get_target_property(imported_includes Lynxplosion::lynx_core
  INTERFACE_INCLUDE_DIRECTORIES)
if(NOT imported_includes)
  message(FATAL_ERROR "imported target has no INTERFACE_INCLUDE_DIRECTORIES")
endif()
set(expected_include "${EXPECTED_PREFIX}/include")
if(NOT "${imported_includes}" STREQUAL "${expected_include}")
  message(FATAL_ERROR
    "imported include directory is '${imported_includes}', expected exactly '${expected_include}'")
endif()

get_target_property(imported_link_options Lynxplosion::lynx_core
  INTERFACE_LINK_OPTIONS)
if(imported_link_options)
  string(JOIN " " link_options_text ${imported_link_options})
  if(link_options_text MATCHES "-fsanitize|libasan|libubsan|AddressSanitizer")
    message(FATAL_ERROR
      "imported target carries sanitizer link options: ${link_options_text}")
  endif()
endif()

get_target_property(imported_location Lynxplosion::lynx_core IMPORTED_LOCATION)
if(imported_location AND NOT imported_location MATCHES "^${EXPECTED_PREFIX}/")
  message(FATAL_ERROR
    "imported archive '${imported_location}' is not under '${EXPECTED_PREFIX}'")
endif()

add_executable(consumer "${CMAKE_CURRENT_LIST_DIR}/../consumer.c")
target_link_libraries(consumer PRIVATE Lynxplosion::lynx_core)
if(NOT MSVC)
  target_compile_options(consumer PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
endif()
