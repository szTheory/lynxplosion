# Anti-boot-ROM claims gate, used as
#   cmake -DROOT=<repository or fixture root> -P docs_boot_claims.cmake
# Fault prevented: a shim run described as a boot-ROM boot, a shim claim that
# omits its evidence tier or boot path, a missing public shim label, and a
# rights-clean claim while owner decision O6 remains a draft. Findings are
# reported in a fixed order, then the gate fails:
#   1. every boot-ROM term must share its clause with a whole-word negation
#      marker; a negation elsewhere on the line does not count;
#   2. a shim claim carries evidence_tier = R and boot_path = shim;
#   3. the public header carries the label cc65-stage1-substitute;
#   4. no claim says rights-clean while O6 is a draft.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
if(NOT DEFINED ROOT OR "${ROOT}" STREQUAL "")
  message(FATAL_ERROR "docs_boot_claims: -DROOT is required")
endif()

set(findings "")
# `closed` is deliberately absent: it describes the boundary (O3/O4 stay
# closed) rather than negating the boot-ROM claim.
set(NEGATION_MARKERS not never without refused refuse "out of scope" "does not" "do not")

file(GLOB_RECURSE doc_files "${ROOT}/docs/*.md")
file(GLOB claim_files "${ROOT}/docs/claims/*.claim")
set(header_file "${ROOT}/include/lynxplosion.h")
set(readme_file "${ROOT}/README.md")

set(scan_files ${doc_files} ${claim_files})
if(EXISTS "${header_file}")
  list(APPEND scan_files "${header_file}")
endif()
if(EXISTS "${readme_file}")
  list(APPEND scan_files "${readme_file}")
endif()

if(NOT doc_files OR NOT claim_files OR NOT EXISTS "${header_file}"
    OR NOT EXISTS "${readme_file}")
  string(APPEND findings "docs_boot_claims: the scan set is empty\n")
endif()

# 1. A boot-ROM term must share its clause with a whole-word negation marker.
# The clause boundary is `;`, `.` or `:`: a negation elsewhere on the line (for
# example after a semicolon) does not negate this claim. The $FF80 reset-vector
# address is matched as a standalone token, so a hash that ends in ff80 is not
# a boot-ROM claim.
set(boot_terms "boot rom" "boot-rom" "bootrom" "ff80")
foreach(file IN LISTS scan_files)
  file(RELATIVE_PATH rel "${ROOT}" "${file}")
  file(STRINGS "${file}" lines)
  foreach(line IN LISTS lines)
    string(TOLOWER "${line}" lower)
    string(REPLACE ";" "\n" clauses "${lower}")
    string(REPLACE "." "\n" clauses "${clauses}")
    string(REPLACE ":" "\n" clauses "${clauses}")
    string(REPLACE "\n" ";" clause_list "${clauses}")
    foreach(clause IN LISTS clause_list)
      set(has_term FALSE)
      foreach(term IN LISTS boot_terms)
        if(term STREQUAL "ff80")
          string(REGEX MATCH "(^|[^a-z0-9_])ff80([^a-z0-9_]|$)" hit "${clause}")
        else()
          string(REGEX MATCH "(^|[^a-z0-9])${term}([^a-z0-9]|$)" hit "${clause}")
        endif()
        if(NOT hit STREQUAL "")
          set(has_term TRUE)
        endif()
      endforeach()
      if(has_term)
        set(negated FALSE)
        foreach(marker IN LISTS NEGATION_MARKERS)
          string(REGEX MATCH "(^|[^a-z0-9_])${marker}([^a-z0-9_]|$)" hit "${clause}")
          if(NOT hit STREQUAL "")
            set(negated TRUE)
          endif()
        endforeach()
        if(NOT negated)
          string(APPEND findings "docs_boot_claims: ${rel}: boot-ROM claim without a negation: ${line}\n")
        endif()
      endif()
    endforeach()
  endforeach()
endforeach()

# 2. A shim claim carries evidence_tier = R and boot_path = shim.
foreach(file IN LISTS claim_files)
  file(RELATIVE_PATH rel "${ROOT}" "${file}")
  file(STRINGS "${file}" lines)
  set(is_shim FALSE)
  set(has_evidence FALSE)
  set(has_boot_path FALSE)
  foreach(line IN LISTS lines)
    if(line MATCHES "^startup_tier = shim$")
      set(is_shim TRUE)
    endif()
    if(line MATCHES "^evidence_tier = R$")
      set(has_evidence TRUE)
    endif()
    if(line MATCHES "^boot_path = shim$")
      set(has_boot_path TRUE)
    endif()
  endforeach()
  if(is_shim AND (NOT has_evidence OR NOT has_boot_path))
    string(APPEND findings "docs_boot_claims: ${rel}: shim claim must carry evidence_tier = R and boot_path = shim\n")
  endif()
endforeach()

# 3. The public header carries the shim label.
if(EXISTS "${header_file}")
  file(READ "${header_file}" header_text)
  string(FIND "${header_text}" "cc65-stage1-substitute" label_pos)
  if(label_pos EQUAL -1)
    string(APPEND findings "docs_boot_claims: the shim label cc65-stage1-substitute is missing\n")
  endif()
else()
  string(APPEND findings "docs_boot_claims: the shim label cc65-stage1-substitute is missing\n")
endif()

# 4. No claim says rights-clean while O6 is a draft.
foreach(file IN LISTS claim_files)
  file(RELATIVE_PATH rel "${ROOT}" "${file}")
  file(STRINGS "${file}" lines)
  foreach(line IN LISTS lines)
    string(TOLOWER "${line}" lower)
    string(FIND "${lower}" "rights-clean" pos)
    if(NOT pos EQUAL -1)
      string(APPEND findings "docs_boot_claims: ${rel}: a claim must not say rights-clean while O6 is a draft\n")
    endif()
  endforeach()
endforeach()

# Findings go out through echo: message() re-wraps every line at 79 columns,
# status lines included, which would split a long finding across lines.
if(NOT findings STREQUAL "")
  string(STRIP "${findings}" findings)
  execute_process(COMMAND ${CMAKE_COMMAND} -E echo "${findings}")
  message(FATAL_ERROR "docs_boot_claims: findings above")
endif()
message(STATUS "docs_boot_claims: ok")
