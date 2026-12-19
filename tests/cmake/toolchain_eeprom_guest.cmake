# EEPROM guest image identity check, run as
#   cmake -DGUEST_DIR=... -DMANIFEST_DIR=... -DIMAGES=... -P toolchain_eeprom_guest.cmake
# Fault prevented: a pinned-cc65 EEPROM guest image whose built output differs
# from the one its manifest and fixtures/eeprom/images.sha256 record. The six
# .lnx images are built by the pinned cl65 in the shim-fixtures step of
# scripts/check.sh; each SHA-256 must equal its manifest's "sha256" key and the
# matching line of images.sha256.
cmake_minimum_required(VERSION 3.25)
foreach(var GUEST_DIR MANIFEST_DIR IMAGES)
  if("${${var}}" STREQUAL "")
    message(FATAL_ERROR "toolchain.eeprom_guest: -D${var} is required")
  endif()
endforeach()

set(names
  93c46-16
  93c66-16
  93c86-16
  93c46-8
  93c66-8
  93c86-8)

if(NOT EXISTS "${IMAGES}")
  message(FATAL_ERROR "toolchain.eeprom_guest: ${IMAGES} missing")
endif()
file(STRINGS "${IMAGES}" image_lines)

foreach(name IN LISTS names)
  set(image "${GUEST_DIR}/${name}.lnx")
  set(manifest "${MANIFEST_DIR}/eeprom-${name}.manifest")
  # FATAL_ERROR wraps long lines, so the finding is printed whole with NOTICE
  # and the error that follows only fails the run.
  if(NOT EXISTS "${image}")
    message(NOTICE "toolchain.eeprom_guest: ${image} missing; run scripts/check.sh")
    message(FATAL_ERROR "toolchain.eeprom_guest: failed")
  endif()
  if(NOT EXISTS "${manifest}")
    message(FATAL_ERROR "toolchain.eeprom_guest: ${manifest} missing")
  endif()
  file(STRINGS "${manifest}" sha_lines REGEX "^sha256 = ")
  list(LENGTH sha_lines sha_count)
  if(NOT sha_count EQUAL 1)
    message(FATAL_ERROR "toolchain.eeprom_guest: ${manifest} has ${sha_count} sha256 lines, not 1")
  endif()
  string(REGEX REPLACE "^sha256 = " "" want "${sha_lines}")
  file(SHA256 "${image}" got)
  if(NOT got STREQUAL want)
    message(NOTICE
      "toolchain.eeprom_guest: ${name}.lnx sha256 ${got} differs from ${manifest} (${want})")
    message(FATAL_ERROR "toolchain.eeprom_guest: failed")
  endif()
  list(FIND image_lines "${got}  ${name}.lnx" image_index)
  if(image_index EQUAL -1)
    message(NOTICE
      "toolchain.eeprom_guest: ${IMAGES} has no '${got}  ${name}.lnx' line")
    message(FATAL_ERROR "toolchain.eeprom_guest: failed")
  endif()
  message(STATUS "toolchain.eeprom_guest: ${name}.lnx sha256 ${got} matches the manifest")
endforeach()
