# Suzy documentation drift check, used as
#   cmake -DROOT=<repository or fixture root> -P docs_suzy_drift.cmake
# Fault prevented: the Suzy math documentation, the older documents and the
# public header drifting back to a state that contradicts the mapped Suzy
# behavior (Phase 7) and the math write wait (Phase 07.1) without anything
# failing. It reports every finding in a fixed order, then fails:
#   1. docs/suzy-math.md must record the current skeleton golden (the last
#      non-comment line of tests/golden/skeleton.digest).
#   2. docs/*.md and README.md must not contain the three retired phrases.
#   3. include/lynxplosion.h must name the math write wait.
# Reads are whitespace-collapsed so a wrapped phrase still matches.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
if(NOT DEFINED ROOT OR "${ROOT}" STREQUAL "")
  message(FATAL_ERROR "docs_suzy_drift: -DROOT is required")
endif()

set(findings "")

function(read_flat name path out)
  if(NOT EXISTS "${path}")
    set(findings "${findings}docs_suzy_drift: ${name}: file is missing\n" PARENT_SCOPE)
    set(${out} "" PARENT_SCOPE)
    return()
  endif()
  file(READ "${path}" text)
  string(REGEX REPLACE "[ \t\r\n]+" " " text "${text}")
  set(${out} "${text}" PARENT_SCOPE)
endfunction()

# 1. The last non-comment line of the golden appears in docs/suzy-math.md.
set(golden "")
if(EXISTS "${ROOT}/tests/golden/skeleton.digest")
  file(STRINGS "${ROOT}/tests/golden/skeleton.digest" golden_lines)
  foreach(line IN LISTS golden_lines)
    if(NOT line MATCHES "^[ \t]*(#|$)")
      string(STRIP "${line}" golden)
    endif()
  endforeach()
endif()
if(NOT golden MATCHES "^[0-9a-f]+$")
  string(APPEND findings "docs_suzy_drift: tests/golden/skeleton.digest: no digest line\n")
endif()
read_flat(suzy-math.md "${ROOT}/docs/suzy-math.md" suzy_math)
if(golden MATCHES "^[0-9a-f]+$")
  string(FIND "${suzy_math}" "${golden}" pos)
  if(pos EQUAL -1)
    string(APPEND findings "docs_suzy_drift: suzy-math.md: does not record the current skeleton golden\n")
  endif()
endif()

# 2. Retired phrases must not return (docs/*.md and README.md).
set(forbidden "Other Suzy registers remain unavailable" "models only the input-owned"
              "skeleton golden is unchanged")
file(GLOB doc_files "${ROOT}/docs/*.md")
list(APPEND doc_files "${ROOT}/README.md")
foreach(doc IN LISTS doc_files)
  file(RELATIVE_PATH rel "${ROOT}" "${doc}")
  read_flat("${rel}" "${doc}" text)
  foreach(phrase IN LISTS forbidden)
    string(FIND "${text}" "${phrase}" pos)
    if(NOT pos EQUAL -1)
      string(APPEND findings "docs_suzy_drift: ${rel}: stale phrase \"${phrase}\"\n")
    endif()
  endforeach()
endforeach()

# 3. The header names the math write wait.
read_flat(lynxplosion.h "${ROOT}/include/lynxplosion.h" header)
string(FIND "${header}" "math write wait" pos)
if(pos EQUAL -1)
  string(APPEND findings "docs_suzy_drift: lynxplosion.h: lynx_advance text does not mention the math write wait\n")
endif()

# Findings go out through echo: message() re-wraps every line at 79 columns,
# status lines included, which would split a long finding across lines.
if(NOT findings STREQUAL "")
  string(STRIP "${findings}" findings)
  execute_process(COMMAND ${CMAKE_COMMAND} -E echo "${findings}")
  message(FATAL_ERROR "docs_suzy_drift: findings above")
endif()
message(STATUS "docs_suzy_drift: ok")
