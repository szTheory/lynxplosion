# Shim-cart identity check, run as
#   cmake -DLNX=<shim-cart.lnx> -DMANIFEST=<shim-cart.manifest> -P toolchain_shim_cart.cmake
# Fault prevented: a pinned-cc65 cartridge fixture whose built output differs
# from the one the shim-cart manifest records. The .lnx is built by the pinned
# cl65 in the shim-fixtures step of scripts/check.sh; its SHA-256 must equal the
# manifest's "sha256" key.
cmake_minimum_required(VERSION 3.25)
foreach(var LNX MANIFEST)
  if("${${var}}" STREQUAL "")
    message(FATAL_ERROR "toolchain.shim_cart: -D${var} is required")
  endif()
endforeach()
# FATAL_ERROR wraps long lines, so the finding is printed whole with NOTICE and
# the error that follows only fails the run.
if(NOT EXISTS "${LNX}")
  message(NOTICE "toolchain.shim_cart: ${LNX} missing; run scripts/check.sh")
  message(FATAL_ERROR "toolchain.shim_cart: failed")
endif()
if(NOT EXISTS "${MANIFEST}")
  message(FATAL_ERROR "toolchain.shim_cart: ${MANIFEST} missing")
endif()
file(STRINGS "${MANIFEST}" sha_lines REGEX "^sha256 = ")
list(LENGTH sha_lines sha_count)
if(NOT sha_count EQUAL 1)
  message(FATAL_ERROR "toolchain.shim_cart: ${MANIFEST} has ${sha_count} sha256 lines, not 1")
endif()
string(REGEX REPLACE "^sha256 = " "" want "${sha_lines}")
file(SHA256 "${LNX}" got)
if(NOT got STREQUAL want)
  message(NOTICE
    "toolchain.shim_cart: shim-cart.lnx sha256 ${got} differs from ${MANIFEST} (${want})")
  message(FATAL_ERROR "toolchain.shim_cart: failed")
endif()
message(STATUS "toolchain.shim_cart: shim-cart.lnx sha256 ${got} matches the manifest")
