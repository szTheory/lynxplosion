# Documentation gates: the draft clean-room policy and exposure record, the
# provenance list of adapted code, the Suzy documentation drift check and the
# claim template. Each
# self-test builds its fixture at configure time under ${LYNX_SCRATCH_DIR}, from
# the real documents with one edit per fault, and aborts configure if an edit
# changed nothing (an edit that silently misses would make the control vacuous).
set(LYNX_TEST_SCRIPTS ${PROJECT_SOURCE_DIR}/tests/cmake)
find_program(LYNX_SH sh REQUIRED)

# docs.policy: the draft banner, the named emulators and one exposure row per
# research source are present. The self-test removes the banner from the policy,
# the Holani row from the exposure record and the commit from the provenance
# notice, and requires all three findings, in the order the check reports them.
lynx_add_test(NAME docs.policy
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_TEST_SCRIPTS}/docs_policy.cmake
  LABELS docs TIMEOUT 30)

set(lynx_policy_fixture ${LYNX_SCRATCH_DIR}/gates/docs_policy)
file(REMOVE_RECURSE ${lynx_policy_fixture})

file(READ ${PROJECT_SOURCE_DIR}/docs/policy/clean-room.md lynx_doc_before)
string(REPLACE "DRAFT pending owner decision O6" "" lynx_doc_after "${lynx_doc_before}")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.policy.self_test: removing the banner changed nothing")
endif()
file(WRITE ${lynx_policy_fixture}/docs/policy/clean-room.md "${lynx_doc_after}")

file(READ ${PROJECT_SOURCE_DIR}/docs/policy/exposure-record.md lynx_doc_before)
string(REGEX REPLACE "(^|\n)\\|[ ]*Holani[^\n]*" "\\1" lynx_doc_after "${lynx_doc_before}")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.policy.self_test: removing the Holani row changed nothing")
endif()
file(WRITE ${lynx_policy_fixture}/docs/policy/exposure-record.md "${lynx_doc_after}")

file(READ ${PROJECT_SOURCE_DIR}/docs/provenance.md lynx_doc_before)
string(REPLACE "7fd0386" "" lynx_doc_after "${lynx_doc_before}")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.policy.self_test: removing the commit changed nothing")
endif()
file(WRITE ${lynx_policy_fixture}/docs/provenance.md "${lynx_doc_after}")

set(lynx_policy_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_policy_fixture} -P ${LYNX_TEST_SCRIPTS}/docs_policy.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_policy_cmd "${lynx_policy_cmd}")
lynx_add_test(NAME docs.policy.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_policy_cmd}" -DCODE=1
    "-DREGEX=clean-room[.]md: missing banner.*exposure-record[.]md: no row for Holani.*provenance[.]md: missing 7fd0386"
    -P ${LYNX_TEST_SCRIPTS}/expect_fail.cmake
  LABELS docs TIMEOUT 30)

# docs.provenance: every code file whose header says it was adapted from the owner
# project is listed in docs/provenance.md. The self-test checks the real tree
# against a copy of the list without the line that names tests/cmake/expect_fail.cmake.
lynx_add_test(NAME docs.provenance
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -DPROVENANCE=${PROJECT_SOURCE_DIR}/docs/provenance.md
    -P ${LYNX_TEST_SCRIPTS}/provenance.cmake
  LABELS docs TIMEOUT 30)

set(lynx_prov_fixture ${LYNX_SCRATCH_DIR}/gates/provenance)
file(REMOVE_RECURSE ${lynx_prov_fixture})
file(READ ${PROJECT_SOURCE_DIR}/docs/provenance.md lynx_doc_before)
string(REGEX REPLACE "\n[^\n]*tests/cmake/expect_fail[.]cmake[^\n]*" ""
  lynx_doc_after "${lynx_doc_before}")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.provenance.self_test: dropping the expect_fail line changed nothing")
endif()
file(WRITE ${lynx_prov_fixture}/provenance.md "${lynx_doc_after}")

set(lynx_prov_cmd
  ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -DPROVENANCE=${lynx_prov_fixture}/provenance.md
    -P ${LYNX_TEST_SCRIPTS}/provenance.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_prov_cmd "${lynx_prov_cmd}")
lynx_add_test(NAME docs.provenance.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_prov_cmd}" -DCODE=1
    "-DREGEX=expect_fail[.]cmake: adapted from muhtari but not listed"
    -P ${LYNX_TEST_SCRIPTS}/expect_fail.cmake
  LABELS docs TIMEOUT 30)

# docs.suzy_drift: docs/suzy-math.md records the current skeleton golden, none of
# the three retired Suzy phrases is back in docs/*.md or README.md, and the header
# names the math write wait. The self-test copies the real documents, the golden and
# the header, then makes exactly one edit per fault: it removes the golden from
# docs/suzy-math.md, appends a retired phrase to docs/input-replay.md and removes the
# needle from the header. It requires all three findings, in the order reported.
lynx_add_test(NAME docs.suzy_drift
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_TEST_SCRIPTS}/docs_suzy_drift.cmake
  LABELS docs TIMEOUT 30)

set(lynx_suzy_fixture ${LYNX_SCRATCH_DIR}/gates/suzy_drift)
file(REMOVE_RECURSE ${lynx_suzy_fixture})
file(GLOB lynx_suzy_docs RELATIVE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/docs/*.md)
foreach(lynx_suzy_rel IN LISTS lynx_suzy_docs ITEMS
    README.md tests/golden/skeleton.digest include/lynxplosion.h)
  # configure_file also re-runs configure when a copied document changes, so the
  # fixture cannot go stale against the real tree.
  configure_file(${PROJECT_SOURCE_DIR}/${lynx_suzy_rel}
    ${lynx_suzy_fixture}/${lynx_suzy_rel} COPYONLY)
endforeach()

# The golden is the last non-comment line of the real file, as the check reads it.
set(lynx_suzy_golden "")
file(STRINGS ${PROJECT_SOURCE_DIR}/tests/golden/skeleton.digest lynx_suzy_golden_lines)
foreach(lynx_suzy_line IN LISTS lynx_suzy_golden_lines)
  if(NOT lynx_suzy_line MATCHES "^[ \t]*(#|$)")
    string(STRIP "${lynx_suzy_line}" lynx_suzy_golden)
  endif()
endforeach()
if(NOT lynx_suzy_golden MATCHES "^[0-9a-f]+$")
  message(FATAL_ERROR "docs.suzy_drift.self_test: the golden has no digest line")
endif()

file(READ ${lynx_suzy_fixture}/docs/suzy-math.md lynx_doc_before)
string(REPLACE "${lynx_suzy_golden}" "" lynx_doc_after "${lynx_doc_before}")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.suzy_drift.self_test: removing the golden changed nothing")
endif()
file(WRITE ${lynx_suzy_fixture}/docs/suzy-math.md "${lynx_doc_after}")

file(READ ${lynx_suzy_fixture}/docs/input-replay.md lynx_doc_before)
set(lynx_doc_after "${lynx_doc_before}\nOther Suzy registers remain unavailable.\n")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.suzy_drift.self_test: adding a retired phrase changed nothing")
endif()
file(WRITE ${lynx_suzy_fixture}/docs/input-replay.md "${lynx_doc_after}")

file(READ ${lynx_suzy_fixture}/include/lynxplosion.h lynx_doc_before)
string(REPLACE "math write wait" "" lynx_doc_after "${lynx_doc_before}")
if(lynx_doc_after STREQUAL lynx_doc_before)
  message(FATAL_ERROR "docs.suzy_drift.self_test: removing the needle changed nothing")
endif()
file(WRITE ${lynx_suzy_fixture}/include/lynxplosion.h "${lynx_doc_after}")

set(lynx_suzy_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_suzy_fixture} -P ${LYNX_TEST_SCRIPTS}/docs_suzy_drift.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_suzy_cmd "${lynx_suzy_cmd}")
lynx_add_test(NAME docs.suzy_drift.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_suzy_cmd}" -DCODE=1
    "-DREGEX=docs_suzy_drift: suzy-math[.]md: does not record the current skeleton golden.*docs_suzy_drift: docs/input-replay[.]md: stale phrase.*docs_suzy_drift: lynxplosion[.]h: lynx_advance text does not mention the math write wait"
    -P ${LYNX_TEST_SCRIPTS}/expect_fail.cmake
  LABELS docs TIMEOUT 30)

# docs.boot_claims: the README, every docs/**/*.md, the public header and the
# claims never describe a shim run as a boot-ROM boot, a shim claim carries
# evidence_tier = R and boot_path = shim, the header carries the shim label, and
# no claim says rights-clean while O6 is a draft. The self-test copies the real
# documents, README, header and claims, then plants exactly one fault per rule it
# must catch: a positive boot-ROM sentence that also contains the word
# substitute, two clause-scoped bypasses (a marker that describes the boundary
# and a negation in a later clause), a shim claim without boot_path, the removed
# label and a rights-clean claim.
# A 64-hex digest ending in ff80 is planted first and must not be flagged, so a
# false finding there would displace the anchored first match.
# It requires all findings, in the order reported.
lynx_add_test(NAME docs.boot_claims
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_TEST_SCRIPTS}/docs_boot_claims.cmake
  LABELS docs TIMEOUT 30)

set(lynx_boot_fixture ${LYNX_SCRATCH_DIR}/gates/boot_claims)
file(REMOVE_RECURSE ${lynx_boot_fixture})
file(GLOB_RECURSE lynx_boot_docs RELATIVE ${PROJECT_SOURCE_DIR}
  ${PROJECT_SOURCE_DIR}/docs/*)
foreach(lynx_boot_rel IN LISTS lynx_boot_docs ITEMS
    README.md include/lynxplosion.h)
  # configure_file also re-runs configure when a copied document changes, so the
  # fixture cannot go stale against the real tree.
  configure_file(${PROJECT_SOURCE_DIR}/${lynx_boot_rel}
    ${lynx_boot_fixture}/${lynx_boot_rel} COPYONLY)
endforeach()

file(READ ${lynx_boot_fixture}/docs/shim-boot.md lynx_boot_before)
# A 64-hex digest that ends in ff80 must not be read as the $FF80 address. It
# is planted first, so a false finding would displace the anchored first match.
string(REPEAT "a" 60 lynx_boot_hash)
set(lynx_boot_hash "${lynx_boot_hash}ff80")
set(lynx_boot_after
  "${lynx_boot_before}\ncontent_sha256 = ${lynx_boot_hash}\nThe shim boots the cart through the boot ROM via the substitute loader.\nThe boot ROM is closed.\nThe shim boots the cart through the boot ROM; it does not use HLE.\n")
if(lynx_boot_after STREQUAL lynx_boot_before)
  message(FATAL_ERROR "docs.boot_claims.self_test: planting a positive boot-ROM sentence changed nothing")
endif()
file(WRITE ${lynx_boot_fixture}/docs/shim-boot.md "${lynx_boot_after}")

file(READ ${lynx_boot_fixture}/include/lynxplosion.h lynx_boot_before)
string(REPLACE "cc65-stage1-substitute" "" lynx_boot_after "${lynx_boot_before}")
if(lynx_boot_after STREQUAL lynx_boot_before)
  message(FATAL_ERROR "docs.boot_claims.self_test: removing the shim label changed nothing")
endif()
file(WRITE ${lynx_boot_fixture}/include/lynxplosion.h "${lynx_boot_after}")

file(READ ${lynx_boot_fixture}/docs/claims/shim-boot-lynx1.claim lynx_boot_before)
string(REPLACE "boot_path = shim\n" "" lynx_boot_after "${lynx_boot_before}")
if(lynx_boot_after STREQUAL lynx_boot_before)
  message(FATAL_ERROR "docs.boot_claims.self_test: removing boot_path changed nothing")
endif()
file(WRITE ${lynx_boot_fixture}/docs/claims/shim-boot-lynx1.claim "${lynx_boot_after}")

file(READ ${lynx_boot_fixture}/docs/claims/shim-boot-lynx1.claim lynx_boot_before)
set(lynx_boot_after "${lynx_boot_before}\nThe evidence is rights-clean.\n")
if(lynx_boot_after STREQUAL lynx_boot_before)
  message(FATAL_ERROR "docs.boot_claims.self_test: planting a rights-clean claim changed nothing")
endif()
file(WRITE ${lynx_boot_fixture}/docs/claims/shim-boot-lynx1.claim "${lynx_boot_after}")

set(lynx_boot_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_boot_fixture} -P ${LYNX_TEST_SCRIPTS}/docs_boot_claims.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_boot_cmd "${lynx_boot_cmd}")
lynx_add_test(NAME docs.boot_claims.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_boot_cmd}" -DCODE=1
    "-DREGEX=^docs_boot_claims: docs/shim-boot[.]md: boot-ROM claim without a negation: The shim boots the cart through the boot ROM via the substitute loader[.].*docs_boot_claims: docs/shim-boot[.]md: boot-ROM claim without a negation: The boot ROM is closed[.].*docs_boot_claims: docs/shim-boot[.]md: boot-ROM claim without a negation: The shim boots the cart through the boot ROM.*docs_boot_claims: docs/claims/shim-boot-lynx1[.]claim: shim claim must carry evidence_tier = R and boot_path = shim.*docs_boot_claims: the shim label cc65-stage1-substitute is missing.*docs_boot_claims: docs/claims/shim-boot-lynx1[.]claim: a claim must not say rights-clean while O6 is a draft"
    -P ${LYNX_TEST_SCRIPTS}/expect_fail.cmake
  LABELS docs TIMEOUT 30)

# docs.bank_claims: the five banking claims carry profile = none,
# startup_tier = cart, evidence_tier = R and synthetic software model wording,
# each content_sha256 matches its pinned BANK_*_SHA256 constant, and the five
# claims plus docs/cartridge.md and docs/snapshot-cart.md make no unnegated
# hardware-accuracy claim. The self-test copies the real docs tree and the API
# test, then plants one fault per rule it must catch: a missing claim, a
# removed startup_tier, a removed synthetic phrase, an appended
# hardware-accuracy sentence, an underscore hardware-accuracy spelling and a
# wrong content_sha256. It requires all six findings, in rule order, with the
# regex anchored so a spurious extra finding cannot hide behind .*.
lynx_add_test(NAME docs.bank_claims
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_TEST_SCRIPTS}/docs_bank_claims.cmake
  LABELS docs TIMEOUT 30)

set(lynx_bank_fixture ${LYNX_SCRATCH_DIR}/gates/bank_claims)
file(REMOVE_RECURSE ${lynx_bank_fixture})
file(GLOB_RECURSE lynx_bank_docs RELATIVE ${PROJECT_SOURCE_DIR}
  ${PROJECT_SOURCE_DIR}/docs/*)
foreach(lynx_bank_rel IN LISTS lynx_bank_docs ITEMS tests/api/test_api.c)
  # configure_file also re-runs configure when a copied document changes, so the
  # fixture cannot go stale against the real tree.
  configure_file(${PROJECT_SOURCE_DIR}/${lynx_bank_rel}
    ${lynx_bank_fixture}/${lynx_bank_rel} COPYONLY)
endforeach()

if(NOT EXISTS ${lynx_bank_fixture}/docs/claims/bank-256k.claim)
  message(FATAL_ERROR "docs.bank_claims.self_test: bank-256k.claim was not copied")
endif()
file(REMOVE ${lynx_bank_fixture}/docs/claims/bank-256k.claim)

file(READ ${lynx_bank_fixture}/docs/claims/bank-cs1.claim lynx_bank_before)
string(REPLACE "startup_tier = cart\n" "" lynx_bank_after "${lynx_bank_before}")
if(lynx_bank_after STREQUAL lynx_bank_before)
  message(FATAL_ERROR "docs.bank_claims.self_test: removing startup_tier changed nothing")
endif()
file(WRITE ${lynx_bank_fixture}/docs/claims/bank-cs1.claim "${lynx_bank_after}")

file(READ ${lynx_bank_fixture}/docs/claims/bank-512k.claim lynx_bank_before)
string(REPLACE "synthetic software model" "" lynx_bank_after "${lynx_bank_before}")
if(lynx_bank_after STREQUAL lynx_bank_before)
  message(FATAL_ERROR "docs.bank_claims.self_test: removing the synthetic phrase changed nothing")
endif()
file(WRITE ${lynx_bank_fixture}/docs/claims/bank-512k.claim "${lynx_bank_after}")

file(READ ${lynx_bank_fixture}/docs/claims/bank-1mb-refusal.claim lynx_bank_before)
set(lynx_bank_after "${lynx_bank_before}\nThe model has hardware accuracy.\n")
if(lynx_bank_after STREQUAL lynx_bank_before)
  message(FATAL_ERROR "docs.bank_claims.self_test: appending a hardware-accuracy sentence changed nothing")
endif()
file(WRITE ${lynx_bank_fixture}/docs/claims/bank-1mb-refusal.claim "${lynx_bank_after}")

# Rule 4 robustness: an underscore spelling must not evade the scan.
file(READ ${lynx_bank_fixture}/docs/snapshot-cart.md lynx_bank_before)
set(lynx_bank_after "${lynx_bank_before}\nThe model has hardware_accuracy.\n")
if(lynx_bank_after STREQUAL lynx_bank_before)
  message(FATAL_ERROR "docs.bank_claims.self_test: appending an underscore hardware-accuracy sentence changed nothing")
endif()
file(WRITE ${lynx_bank_fixture}/docs/snapshot-cart.md "${lynx_bank_after}")

# Rule 5: a wrong 64-hex digest must be reported for the claim that names it.
file(READ ${lynx_bank_fixture}/docs/claims/bank-128k.claim lynx_bank_before)
string(REGEX REPLACE "content_sha256 = [0-9a-f]+"
  "content_sha256 = 0000000000000000000000000000000000000000000000000000000000000000"
  lynx_bank_after "${lynx_bank_before}")
if(lynx_bank_after STREQUAL lynx_bank_before)
  message(FATAL_ERROR "docs.bank_claims.self_test: replacing the content digest changed nothing")
endif()
file(WRITE ${lynx_bank_fixture}/docs/claims/bank-128k.claim "${lynx_bank_after}")

set(lynx_bank_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_bank_fixture} -P ${LYNX_TEST_SCRIPTS}/docs_bank_claims.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_bank_cmd "${lynx_bank_cmd}")
lynx_add_test(NAME docs.bank_claims.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_bank_cmd}" -DCODE=1
    "-DREGEX=^docs_bank_claims: docs/claims/bank-256k[.]claim: missing claim\ndocs_bank_claims: docs/claims/bank-cs1[.]claim: claim must carry profile = none, startup_tier = cart and evidence_tier = R\ndocs_bank_claims: docs/claims/bank-512k[.]claim: claim must name a synthetic software model\ndocs_bank_claims: docs/claims/bank-1mb-refusal[.]claim: hardware-accuracy claim without a negation: The model has hardware accuracy[.]\ndocs_bank_claims: docs/snapshot-cart[.]md: hardware-accuracy claim without a negation: The model has hardware_accuracy[.]\ndocs_bank_claims: docs/claims/bank-128k[.]claim: content_sha256 does not match the pinned fixture digest\nCMake Error at .*$"
    -P ${LYNX_TEST_SCRIPTS}/expect_fail.cmake
  LABELS docs TIMEOUT 30)

# docs.claim_template: the claim template has exactly the claim keys, and every
# claim under docs/claims is valid, names a supported profile and holds
# the SHA-256 of the live tests/inventory/fast.txt. The self-test builds isolated
# trees and requires each fault (no profile, stale inventory hash, an unknown profile,
# a repeated key, an empty value, a reordered inventory, a template without a key)
# to be reported, and a claims directory holding only the template to pass.
lynx_add_test(NAME docs.claim_template
  COMMAND ${LYNX_SH} ${PROJECT_SOURCE_DIR}/scripts/check-claims.sh
    --root ${PROJECT_SOURCE_DIR}
  LABELS docs TIMEOUT 30)

lynx_add_test(NAME docs.claim_template.self_test
  COMMAND ${LYNX_SH} ${PROJECT_SOURCE_DIR}/tests/gates/claims_controls.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/claims
  LABELS docs TIMEOUT 30)

# docs.eeprom_claims: the eight EEPROM claims carry profile = none,
# startup_tier = shim, boot_path = shim, evidence_tier = R and deterministic
# software model wording, each content_sha256 matches its pinned EEPROM_*_SHA256
# constant, the scoped EEPROM document exists, and the eight claims plus
# docs/eeprom.md make no unnegated hardware-accuracy claim. The self-test copies
# the real docs tree and the EEPROM test, then plants exactly one fault per rule
# it must catch: a missing claim, a removed startup_tier, a removed boot_path, a
# removed deterministic phrase, an appended hardware-accuracy sentence in
# docs/eeprom.md, an underscore hardware_accuracy spelling in a claim and a wrong
# content_sha256. A second fixture removes docs/eeprom.md to prove the
# missing-document rule. It requires all eight findings, in rule order, with the
# regex anchored so a spurious extra finding cannot hide behind .*.
lynx_add_test(NAME docs.eeprom_claims
  COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
    -P ${LYNX_TEST_SCRIPTS}/docs_eeprom_claims.cmake
  LABELS docs TIMEOUT 30)

set(lynx_eeprom_fixture ${LYNX_SCRATCH_DIR}/gates/eeprom_claims)
file(REMOVE_RECURSE ${lynx_eeprom_fixture})
file(GLOB_RECURSE lynx_eeprom_docs RELATIVE ${PROJECT_SOURCE_DIR}
  ${PROJECT_SOURCE_DIR}/docs/*)
foreach(lynx_eeprom_rel IN LISTS lynx_eeprom_docs ITEMS tests/eeprom/test_eeprom.c)
  # configure_file also re-runs configure when a copied document changes, so the
  # fixture cannot go stale against the real tree.
  configure_file(${PROJECT_SOURCE_DIR}/${lynx_eeprom_rel}
    ${lynx_eeprom_fixture}/${lynx_eeprom_rel} COPYONLY)
endforeach()

# Rule 2 (missing document): the same tree with docs/eeprom.md removed. The gate
# must report the missing document and fail instead of silently dropping the
# document from its hardware-accuracy scan.
set(lynx_eeprom_missing_fixture ${LYNX_SCRATCH_DIR}/gates/eeprom_claims_missing_doc)
file(REMOVE_RECURSE ${lynx_eeprom_missing_fixture})
foreach(lynx_eeprom_rel IN LISTS lynx_eeprom_docs ITEMS tests/eeprom/test_eeprom.c)
  configure_file(${PROJECT_SOURCE_DIR}/${lynx_eeprom_rel}
    ${lynx_eeprom_missing_fixture}/${lynx_eeprom_rel} COPYONLY)
endforeach()
if(NOT EXISTS ${lynx_eeprom_missing_fixture}/docs/eeprom.md)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: docs/eeprom.md was not copied")
endif()
file(REMOVE ${lynx_eeprom_missing_fixture}/docs/eeprom.md)

if(NOT EXISTS ${lynx_eeprom_fixture}/docs/claims/eeprom-93c66.claim)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: eeprom-93c66.claim was not copied")
endif()
file(REMOVE ${lynx_eeprom_fixture}/docs/claims/eeprom-93c66.claim)

file(READ ${lynx_eeprom_fixture}/docs/claims/eeprom-93c86.claim lynx_eeprom_before)
string(REPLACE "startup_tier = shim\n" "" lynx_eeprom_after "${lynx_eeprom_before}")
if(lynx_eeprom_after STREQUAL lynx_eeprom_before)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: removing startup_tier changed nothing")
endif()
file(WRITE ${lynx_eeprom_fixture}/docs/claims/eeprom-93c86.claim "${lynx_eeprom_after}")

file(READ ${lynx_eeprom_fixture}/docs/claims/eeprom-save-key.claim lynx_eeprom_before)
string(REPLACE "boot_path = shim\n" "" lynx_eeprom_after "${lynx_eeprom_before}")
if(lynx_eeprom_after STREQUAL lynx_eeprom_before)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: removing boot_path changed nothing")
endif()
file(WRITE ${lynx_eeprom_fixture}/docs/claims/eeprom-save-key.claim "${lynx_eeprom_after}")

file(READ ${lynx_eeprom_fixture}/docs/claims/eeprom-8bit.claim lynx_eeprom_before)
string(REPLACE "deterministic software model" "" lynx_eeprom_after "${lynx_eeprom_before}")
if(lynx_eeprom_after STREQUAL lynx_eeprom_before)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: removing the deterministic phrase changed nothing")
endif()
file(WRITE ${lynx_eeprom_fixture}/docs/claims/eeprom-8bit.claim "${lynx_eeprom_after}")

file(READ ${lynx_eeprom_fixture}/docs/eeprom.md lynx_eeprom_before)
set(lynx_eeprom_after "${lynx_eeprom_before}\nThe model has hardware accuracy.\n")
if(lynx_eeprom_after STREQUAL lynx_eeprom_before)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: appending a hardware-accuracy sentence changed nothing")
endif()
file(WRITE ${lynx_eeprom_fixture}/docs/eeprom.md "${lynx_eeprom_after}")

# Rule 4 robustness: an underscore spelling must not evade the scan.
file(READ ${lynx_eeprom_fixture}/docs/claims/eeprom-save-key.claim lynx_eeprom_before)
set(lynx_eeprom_after "${lynx_eeprom_before}\nThe model has hardware_accuracy.\n")
if(lynx_eeprom_after STREQUAL lynx_eeprom_before)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: appending an underscore hardware-accuracy sentence changed nothing")
endif()
file(WRITE ${lynx_eeprom_fixture}/docs/claims/eeprom-save-key.claim "${lynx_eeprom_after}")

# Rule 5: a wrong 64-hex digest must be reported for the claim that names it.
file(READ ${lynx_eeprom_fixture}/docs/claims/eeprom-refusal.claim lynx_eeprom_before)
string(REGEX REPLACE "content_sha256 = [0-9a-f]+"
  "content_sha256 = 0000000000000000000000000000000000000000000000000000000000000000"
  lynx_eeprom_after "${lynx_eeprom_before}")
if(lynx_eeprom_after STREQUAL lynx_eeprom_before)
  message(FATAL_ERROR "docs.eeprom_claims.self_test: replacing the content digest changed nothing")
endif()
file(WRITE ${lynx_eeprom_fixture}/docs/claims/eeprom-refusal.claim "${lynx_eeprom_after}")

set(lynx_eeprom_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_eeprom_fixture} -P ${LYNX_TEST_SCRIPTS}/docs_eeprom_claims.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_eeprom_cmd "${lynx_eeprom_cmd}")
set(lynx_eeprom_missing_cmd
  ${CMAKE_COMMAND} -DROOT=${lynx_eeprom_missing_fixture}
    -P ${LYNX_TEST_SCRIPTS}/docs_eeprom_claims.cmake)
string(REPLACE ";" "$<SEMICOLON>" lynx_eeprom_missing_cmd "${lynx_eeprom_missing_cmd}")
lynx_add_test(NAME docs.eeprom_claims.self_test
  COMMAND ${CMAKE_COMMAND} "-DCMD=${lynx_eeprom_cmd}" -DCODE=1
    "-DREGEX=^docs_eeprom_claims: docs/claims/eeprom-93c66[.]claim: missing claim\ndocs_eeprom_claims: docs/claims/eeprom-93c86[.]claim: claim must carry profile = none, startup_tier = shim, boot_path = shim and evidence_tier = R\ndocs_eeprom_claims: docs/claims/eeprom-save-key[.]claim: claim must carry profile = none, startup_tier = shim, boot_path = shim and evidence_tier = R\ndocs_eeprom_claims: docs/claims/eeprom-8bit[.]claim: claim must name a deterministic software model\ndocs_eeprom_claims: docs/claims/eeprom-save-key[.]claim: hardware-accuracy claim without a negation: The model has hardware_accuracy[.]\ndocs_eeprom_claims: docs/eeprom[.]md: hardware-accuracy claim without a negation: The model has hardware accuracy[.]\ndocs_eeprom_claims: docs/claims/eeprom-refusal[.]claim: content_sha256 does not match the pinned constant\nCMake Error at .*$"
    "-DCMD2=${lynx_eeprom_missing_cmd}" -DCODE2=1
    "-DREGEX2=^docs_eeprom_claims: docs/eeprom[.]md: missing document\nCMake Error at .*$"
    -P ${LYNX_TEST_SCRIPTS}/expect_fail.cmake
  LABELS docs TIMEOUT 30)
