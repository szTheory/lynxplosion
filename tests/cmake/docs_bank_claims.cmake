# Banking claims gate, used as
#   cmake -DROOT=<repository or fixture root> -P docs_bank_claims.cmake
# Fault prevented: the five banking claims drift from their synthetic evidence,
# lose their profile/tier/evidence keys or their synthetic-model wording, or the
# banking docs make an unnegated hardware-accuracy claim. Findings are reported
# in a fixed order, then the gate fails:
#   1. each of the five required claims exists;
#   2. each existing required claim carries profile = none, startup_tier = cart
#      and evidence_tier = R;
#   3. each existing required claim's claim = line names a synthetic software
#      model;
#   4. the five claims and the two banking docs never make an unnegated
#      hardware-accuracy claim;
#   5. each existing required claim's content_sha256 matches the pinned
#      BANK_*_SHA256 constant line in tests/api/test_api.c.
# The scan set is deliberately scoped: docs_boot_claims still scans every docs
# file, while this gate owns only the five banking claims and the two banking
# docs, so pre-existing unnegated hardware-accuracy clauses in unrelated docs do
# not fail it.
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
if(NOT DEFINED ROOT OR "${ROOT}" STREQUAL "")
  message(FATAL_ERROR "docs_bank_claims: -DROOT is required")
endif()

set(findings "")
set(claim_dir "${ROOT}/docs/claims")
set(required_claims
  bank-128k.claim
  bank-256k.claim
  bank-512k.claim
  bank-cs1.claim
  bank-1mb-refusal.claim)
set(scoped_docs docs/cartridge.md docs/snapshot-cart.md)
# The fixture-digest constant each claim binds to in tests/api/test_api.c.
set(claim_constants
  "bank-128k.claim|BANK_128K_SHA256"
  "bank-256k.claim|BANK_256K_SHA256"
  "bank-512k.claim|BANK_512K_SHA256"
  "bank-cs1.claim|BANK_CS1_SHA256"
  "bank-1mb-refusal.claim|BANK_1MB_REFUSED_SHA256")

# 1. Every required claim exists.
foreach(name IN LISTS required_claims)
  if(NOT EXISTS "${claim_dir}/${name}")
    string(APPEND findings "docs_bank_claims: docs/claims/${name}: missing claim\n")
  endif()
endforeach()

# 2. Every existing required claim carries the three fixed keys.
foreach(name IN LISTS required_claims)
  set(path "${claim_dir}/${name}")
  if(NOT EXISTS "${path}")
    continue()
  endif()
  file(STRINGS "${path}" lines)
  set(has_profile FALSE)
  set(has_tier FALSE)
  set(has_evidence FALSE)
  foreach(line IN LISTS lines)
    if(line MATCHES "^profile = none$")
      set(has_profile TRUE)
    endif()
    if(line MATCHES "^startup_tier = cart$")
      set(has_tier TRUE)
    endif()
    if(line MATCHES "^evidence_tier = R$")
      set(has_evidence TRUE)
    endif()
  endforeach()
  if(NOT (has_profile AND has_tier AND has_evidence))
    string(APPEND findings "docs_bank_claims: docs/claims/${name}: claim must carry profile = none, startup_tier = cart and evidence_tier = R\n")
  endif()
endforeach()

# 3. Every existing required claim names a synthetic software model.
foreach(name IN LISTS required_claims)
  set(path "${claim_dir}/${name}")
  if(NOT EXISTS "${path}")
    continue()
  endif()
  file(STRINGS "${path}" lines)
  set(has_phrase FALSE)
  foreach(line IN LISTS lines)
    if(line MATCHES "^claim = ")
      string(FIND "${line}" "synthetic software model" pos)
      if(NOT pos EQUAL -1)
        set(has_phrase TRUE)
      endif()
    endif()
  endforeach()
  if(NOT has_phrase)
    string(APPEND findings "docs_bank_claims: docs/claims/${name}: claim must name a synthetic software model\n")
  endif()
endforeach()

# 4. A hardware-accuracy claim must share its clause with a whole-word negation
# marker. The clause boundary is `;`, `.` or `:`, so a negation elsewhere on the
# line does not count. Claims come first, in the fixed order, then the docs.
set(NEGATION_MARKERS not never without refused refuse "out of scope" "does not" "do not")
set(scan_files "")
foreach(name IN LISTS required_claims)
  if(EXISTS "${claim_dir}/${name}")
    list(APPEND scan_files "${claim_dir}/${name}")
  endif()
endforeach()
foreach(rel IN LISTS scoped_docs)
  if(EXISTS "${ROOT}/${rel}")
    list(APPEND scan_files "${ROOT}/${rel}")
  endif()
endforeach()
foreach(file IN LISTS scan_files)
  file(RELATIVE_PATH rel "${ROOT}" "${file}")
  file(STRINGS "${file}" lines)
  foreach(line IN LISTS lines)
    string(TOLOWER "${line}" lower)
    # Treat an underscore or hyphen as a word separator so a spelling such as
    # hardware_accuracy cannot evade the whole-word scan.
    string(REPLACE "_" " " lower "${lower}")
    string(REPLACE "-" " " lower "${lower}")
    string(REPLACE ";" "\n" clauses "${lower}")
    string(REPLACE "." "\n" clauses "${clauses}")
    string(REPLACE ":" "\n" clauses "${clauses}")
    string(REPLACE "\n" ";" clause_list "${clauses}")
    foreach(clause IN LISTS clause_list)
      string(REGEX MATCH "(^|[^a-z0-9_])hardware([^a-z0-9_]|$)" hit "${clause}")
      if(NOT hit STREQUAL "")
        set(negated FALSE)
        foreach(marker IN LISTS NEGATION_MARKERS)
          string(REGEX MATCH "(^|[^a-z0-9_])${marker}([^a-z0-9_]|$)" found "${clause}")
          if(NOT found STREQUAL "")
            set(negated TRUE)
          endif()
        endforeach()
        if(NOT negated)
          string(APPEND findings "docs_bank_claims: ${rel}: hardware-accuracy claim without a negation: ${line}\n")
        endif()
      endif()
    endforeach()
  endforeach()
endforeach()

# 5. Each existing required claim's content_sha256 equals its pinned constant.
set(test_api "${ROOT}/tests/api/test_api.c")
set(test_api_text "")
if(EXISTS "${test_api}")
  file(READ "${test_api}" test_api_text)
endif()
foreach(spec IN LISTS claim_constants)
  string(REPLACE "|" ";" fields "${spec}")
  list(GET fields 0 name)
  list(GET fields 1 constant)
  set(path "${claim_dir}/${name}")
  if(NOT EXISTS "${path}")
    continue()
  endif()
  file(STRINGS "${path}" lines)
  set(value "")
  foreach(line IN LISTS lines)
    if(line MATCHES "^content_sha256 = ")
      string(REGEX REPLACE "^content_sha256 = " "" value "${line}")
    endif()
  endforeach()
  set(pinned FALSE)
  if(NOT test_api_text STREQUAL "" AND NOT value STREQUAL "")
    string(FIND "${test_api_text}" "${constant}[] = \"${value}\"" pos)
    if(NOT pos EQUAL -1)
      set(pinned TRUE)
    endif()
  endif()
  if(NOT pinned)
    string(APPEND findings "docs_bank_claims: docs/claims/${name}: content_sha256 does not match the pinned fixture digest\n")
  endif()
endforeach()

# Findings go out through echo: message() re-wraps every line at 79 columns,
# status lines included, which would split a long finding across lines.
if(NOT findings STREQUAL "")
  string(STRIP "${findings}" findings)
  execute_process(COMMAND ${CMAKE_COMMAND} -E echo "${findings}")
  message(FATAL_ERROR "docs_bank_claims: findings above")
endif()
message(STATUS "docs_bank_claims: ok")
