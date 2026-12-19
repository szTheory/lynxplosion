# Release output-parity gates: the per-stream equality comparator and its
# planted controls. The parity case proves two bundles that differ only in the
# compiler-specific av.manifest build_id line compare equal; the self-test
# derives one fault at a time from that baseline and requires the comparator to
# exit non-zero at its named stream or line.
set(LYNX_RELEASE_SCRIPTS ${PROJECT_SOURCE_DIR}/tests/gates)
find_program(LYNX_SH sh REQUIRED)

lynx_add_test(NAME release.output_parity
  COMMAND ${LYNX_SH} ${LYNX_RELEASE_SCRIPTS}/release_controls.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/release-parity parity
  LABELS release TIMEOUT 30)

lynx_add_test(NAME release.output_parity.self_test
  COMMAND ${LYNX_SH} ${LYNX_RELEASE_SCRIPTS}/release_controls.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/release-controls controls
  LABELS release TIMEOUT 30)

# The platform gate refuses a skipped or failed Windows job, a commit with no
# successful run, an unreadable gh and a commit off origin/main, and accepts an
# older complete run behind a newer skipped one. The control is fully offline:
# a local bare origin plus a fake gh prepended on PATH, with no production
# bypass in the release gate.
lynx_add_test(NAME release.platform_gate.self_test
  COMMAND ${LYNX_SH} ${PROJECT_SOURCE_DIR}/tests/gates/platform_gate_control.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/platform_gate
  LABELS release TIMEOUT 60)

# The tracked notices file is generated deterministically; the fast gate fails
# when it is stale, partial or missing a component. No network is used.
lynx_add_test(NAME release.notices
  COMMAND ${LYNX_SH} ${PROJECT_SOURCE_DIR}/scripts/generate-notices.sh --check
  LABELS release TIMEOUT 30)

# The shipped Deck preview round trip: a synthetic archive with the exact
# payload members and a matching sidecar passes; planted member, checksum and
# SHA256SUMS-completeness faults each fail at their named diagnostic.
lynx_add_test(NAME release.deck_roundtrip
  COMMAND ${LYNX_SH} ${LYNX_RELEASE_SCRIPTS}/deck_roundtrip_controls.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/deck-roundtrip positive
  LABELS release TIMEOUT 60)

lynx_add_test(NAME release.deck_roundtrip.self_test
  COMMAND ${LYNX_SH} ${LYNX_RELEASE_SCRIPTS}/deck_roundtrip_controls.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/deck-roundtrip-controls controls
  LABELS release TIMEOUT 60)

# The local-only dry run refuses a dirty tree, a commit other than HEAD and a
# failing platform gate before writing an archive; its positive case asserts
# exact members against git ls-tree, SOURCE-COMMIT and the SHA-256 sidecar.
lynx_add_test(NAME release.dry_run_controls
  COMMAND ${LYNX_SH} ${LYNX_RELEASE_SCRIPTS}/release_dry_run_controls.sh
    ${PROJECT_SOURCE_DIR} ${LYNX_SCRATCH_DIR}/gates/release-dry-run
  LABELS release TIMEOUT 60)
