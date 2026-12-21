# Adapted from muhtari (MIT, owner project) at commit 7fd0386.
# Pins file check, run as
#   cmake -DPINS=<pins.txt> [-DGAME_PINS=<game.pins>] [-DFIXTURE_PINS=<fixture.pins>]
#   -P pins.cmake
# Fault prevented: a pins row that scripts/fetch-pin.sh would misread, or that
# downloads over plain HTTP or with a truncated digest, so a download is not
# what was pinned. Every row other than a comment or a blank line is exactly
# "name version url sha256": a unique name, an https:// URL and a 64-digit
# lower-case hexadecimal SHA-256. GAME_PINS and FIXTURE_PINS are optional and
# are validated by the same rules; neither is in pins.txt.
cmake_minimum_required(VERSION 3.25)
if("${PINS}" STREQUAL "")
  message(FATAL_ERROR "pins: -DPINS is required")
endif()

# validate_pins(FILE): apply the row rules to one pins file and report every
# finding, named by line and row.
function(validate_pins pins_file)
  file(STRINGS "${pins_file}" lines)
  set(bad "")
  set(names "")
  set(n 0)
  foreach(line IN LISTS lines)
    math(EXPR n "${n} + 1")
    if(line MATCHES "^[ \t]*(#|$)")
      continue()
    endif()
    separate_arguments(fields UNIX_COMMAND "${line}")
    list(LENGTH fields count)
    if(NOT count EQUAL 4)
      list(APPEND bad "line ${n}: ${count} fields, not 4 (name version url sha256)")
      continue()
    endif()
    list(GET fields 0 name)
    list(GET fields 2 url)
    list(GET fields 3 digest)
    if(name IN_LIST names)
      list(APPEND bad "line ${n}: ${name} is listed twice")
    endif()
    list(APPEND names "${name}")
    if(NOT url MATCHES "^https://")
      list(APPEND bad "line ${n}: ${name}: the URL is not https://")
    endif()
    string(LENGTH "${digest}" len)
    if(NOT digest MATCHES "^[0-9a-f]+$" OR NOT len EQUAL 64)
      list(APPEND bad "line ${n}: ${name}: the digest is not 64 lower-case hex digits")
    endif()
  endforeach()
  if(NOT names)
    list(APPEND bad "no rows: the file holds no pin rows")
  endif()
  if(bad)
    list(JOIN bad "\n  " bad)
    message(FATAL_ERROR "pins: ${pins_file}:\n  ${bad}")
  endif()
  message(STATUS "pins: ${pins_file} ok")
endfunction()

validate_pins("${PINS}")
if(DEFINED GAME_PINS AND NOT "${GAME_PINS}" STREQUAL "")
  validate_pins("${GAME_PINS}")
endif()
if(DEFINED FIXTURE_PINS AND NOT "${FIXTURE_PINS}" STREQUAL "")
  validate_pins("${FIXTURE_PINS}")
endif()
