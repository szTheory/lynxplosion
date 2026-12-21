# EEPROM claims gate, used as
#   cmake -DROOT=<repository or fixture root> -P docs_eeprom_claims.cmake
# Fault prevented: the eight EEPROM claims drift from their guest-image
# evidence, lose their profile/tier/boot-path/evidence keys or their
# deterministic-software-model wording, or the EEPROM docs make an unnegated
# hardware-accuracy claim. Findings are reported in a fixed order, then the
# gate fails:
#   1. each of the eight required claims exists;
#   2. each scoped EEPROM document exists, so deleting one cannot silently
#      remove it from the scan set;
#   3. each existing required claim carries profile = none, startup_tier = shim,
#      boot_path = shim and evidence_tier = R;
#   4. each existing required claim's claim = line names a deterministic
#      software model;
#   5. the eight claims and docs/eeprom.md never make an unnegated
#      hardware-accuracy claim;
#   6. each existing required claim's content_sha256 matches the pinned
#      EEPROM_*_SHA256 constant line in tests/eeprom/test_eeprom.c.
# The scan set is deliberately scoped: docs_boot_claims still scans every docs
# file, while this gate owns only the eight EEPROM claims, docs/eeprom.md and
# docs/host-save.md (the host save format that consumes the EEPROM image).
cmake_minimum_required(VERSION 3.25)
cmake_policy(VERSION 3.25)
if(NOT DEFINED ROOT OR "${ROOT}" STREQUAL "")
  message(FATAL_ERROR "docs_eeprom_claims: -DROOT is required")
endif()

set(findings "")
set(claim_dir "${ROOT}/docs/claims")
set(required_claims
  eeprom-93c46.claim
  eeprom-93c66.claim
  eeprom-93c86.claim
  eeprom-8bit.claim
  eeprom-refusal.claim
  eeprom-save-key.claim
  eeprom-snapshot.claim
  eeprom-transcript.claim)
set(scoped_docs docs/eeprom.md docs/host-save.md)
# The guest-image digest constant each claim binds to in tests/eeprom/test_eeprom.c.
set(claim_constants
  "eeprom-93c46.claim|EEPROM_93C46_SHA256"
  "eeprom-93c66.claim|EEPROM_93C66_SHA256"
  "eeprom-93c86.claim|EEPROM_93C86_SHA256"
  "eeprom-8bit.claim|EEPROM_8BIT_SHA256"
  "eeprom-refusal.claim|EEPROM_REFUSAL_SHA256"
  "eeprom-save-key.claim|EEPROM_93C46_SHA256"
  "eeprom-snapshot.claim|EEPROM_93C46_SHA256"
  "eeprom-transcript.claim|EEPROM_93C46_SHA256")

# 1. Every required claim exists.
foreach(name IN LISTS required_claims)
  if(NOT EXISTS "${claim_dir}/${name}")
    string(APPEND findings "docs_eeprom_claims: docs/claims/${name}: missing claim\n")
  endif()
endforeach()

# 2. Every scoped document exists. The scan set below only appends a document
# that exists, so without this rule deleting docs/eeprom.md would remove the
# only EEPROM-specific hardware-accuracy scan and the gate would still pass.
foreach(rel IN LISTS scoped_docs)
  if(NOT EXISTS "${ROOT}/${rel}")
    string(APPEND findings "docs_eeprom_claims: ${rel}: missing document\n")
  endif()
endforeach()

# 3. Every existing required claim carries the four fixed keys.
foreach(name IN LISTS required_claims)
  set(path "${claim_dir}/${name}")
  if(NOT EXISTS "${path}")
    continue()
  endif()
  file(STRINGS "${path}" lines)
  set(has_profile FALSE)
  set(has_tier FALSE)
  set(has_boot_path FALSE)
  set(has_evidence FALSE)
  foreach(line IN LISTS lines)
    if(line MATCHES "^profile = none$")
      set(has_profile TRUE)
    endif()
    if(line MATCHES "^startup_tier = shim$")
      set(has_tier TRUE)
    endif()
    if(line MATCHES "^boot_path = shim$")
      set(has_boot_path TRUE)
    endif()
    if(line MATCHES "^evidence_tier = R$")
      set(has_evidence TRUE)
    endif()
  endforeach()
  if(NOT (has_profile AND has_tier AND has_boot_path AND has_evidence))
    string(APPEND findings "docs_eeprom_claims: docs/claims/${name}: claim must carry profile = none, startup_tier = shim, boot_path = shim and evidence_tier = R\n")
  endif()
endforeach()

# 4. Every existing required claim names a deterministic software model.
foreach(name IN LISTS required_claims)
  set(path "${claim_dir}/${name}")
  if(NOT EXISTS "${path}")
    continue()
  endif()
  file(STRINGS "${path}" lines)
  set(has_phrase FALSE)
  foreach(line IN LISTS lines)
    if(line MATCHES "^claim = ")
      string(FIND "${line}" "deterministic software model" pos)
      if(NOT pos EQUAL -1)
        set(has_phrase TRUE)
      endif()
    endif()
  endforeach()
  if(NOT has_phrase)
    string(APPEND findings "docs_eeprom_claims: docs/claims/${name}: claim must name a deterministic software model\n")
  endif()
endforeach()

# 5. A hardware-accuracy claim must share its clause with a whole-word negation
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
          string(APPEND findings "docs_eeprom_claims: ${rel}: hardware-accuracy claim without a negation: ${line}\n")
        endif()
      endif()
    endforeach()
  endforeach()
endforeach()

# 6. Each existing required claim's content_sha256 equals its pinned constant.
set(test_eeprom "${ROOT}/tests/eeprom/test_eeprom.c")
set(test_eeprom_text "")
if(EXISTS "${test_eeprom}")
  file(READ "${test_eeprom}" test_eeprom_text)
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
  if(NOT test_eeprom_text STREQUAL "" AND NOT value STREQUAL "")
    string(FIND "${test_eeprom_text}" "${constant}[] = \"${value}\"" pos)
    if(NOT pos EQUAL -1)
      set(pinned TRUE)
    endif()
  endif()
  if(NOT pinned)
    string(APPEND findings "docs_eeprom_claims: docs/claims/${name}: content_sha256 does not match the pinned constant\n")
  endif()
endforeach()

# Findings go out through echo: message() re-wraps every line at 79 columns,
# status lines included, which would split a long finding across lines.
if(NOT findings STREQUAL "")
  string(STRIP "${findings}" findings)
  execute_process(COMMAND ${CMAKE_COMMAND} -E echo "${findings}")
  message(FATAL_ERROR "docs_eeprom_claims: findings above")
endif()
message(STATUS "docs_eeprom_claims: ok")
