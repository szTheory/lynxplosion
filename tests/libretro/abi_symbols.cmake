# Prove one symbol is a global (text) symbol in a built library.
#
#   cmake -DLIB=<path> -DNM=<nm> -DSYMBOL=<name> -DSYSTEM=<system> \
#         -P abi_symbols.cmake
#
# A missing symbol, a non-global type, or an nm failure fails the check with a
# message naming the symbol, so the negative control can assert the reason.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
foreach(var LIB NM SYMBOL SYSTEM)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "abi_symbols: -D${var} is required")
  endif()
endforeach()

execute_process(COMMAND "${NM}" -P "${LIB}"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc STREQUAL "0")
  message(FATAL_ERROR "abi_symbols: ${LIB}: ${NM} -P failed: ${err}")
endif()

string(REPLACE "\r\n" "\n" out "${out}")
string(REPLACE "\n" ";" lines "${out}")

set(found FALSE)
foreach(line IN LISTS lines)
  if(line STREQUAL "")
    continue()
  endif()
  separate_arguments(fields UNIX_COMMAND "${line}")
  list(LENGTH fields count)
  if(count LESS 2)
    continue()
  endif()
  list(GET fields 0 name)
  list(GET fields 1 type)
  # Darwin prefixes every C symbol with one underscore.
  if(SYSTEM MATCHES "Darwin" AND name MATCHES "^_")
    string(SUBSTRING "${name}" 1 -1 name)
  endif()
  if(name STREQUAL "${SYMBOL}" AND (type STREQUAL "T" OR type STREQUAL "t"))
    set(found TRUE)
  endif()
endforeach()

if(NOT found)
  message(FATAL_ERROR "abi_symbols: ${LIB}: ${SYMBOL} is not a global symbol")
endif()
message(STATUS "abi_symbols: ${LIB}: ${SYMBOL} is a global symbol")
