#!/bin/sh
# Claim validator: every docs/claims/*.claim is a valid claim bound to the exact
# test inventory, and docs/claims/claim.template carries exactly the claim keys.
#
#   sh scripts/check-claims.sh [--root DIR]     check the claims under DIR (default: repository)
#   sh scripts/check-claims.sh --inventory-sha256 [--root DIR]
#                                               print the value a claim must hold for
#                                               inventory_sha256, then exit
#
# Rules:
#   - the template has exactly the keys claim profile content_sha256 startup_tier
#     evidence_tier inventory_sha256 evidence, each once, and says that a same-core
#     digest is repeatability (R), not accuracy; boot_path is allowed but optional;
#   - each claim passes scripts/validate-kv.sh with those keys (no repeated key,
#     no empty value, content_sha256 and inventory_sha256 are 64 hex digits,
#     startup_tier A, none, cart or shim, boot_path shim when present,
#     evidence_tier T1..T7 or R);
#   - a shim claim carries boot_path = shim and evidence_tier = R, and
#     boot_path = shim requires startup_tier = shim;
#   - profile is one of ALLOWED_PROFILES (default "none lynx1 lynx2");
#   - inventory_sha256 equals the SHA-256 of ROOT/tests/inventory/fast.txt, computed
#     over its exact bytes, so a change to the inventory (a test added or removed,
#     or the order or format touched) makes every existing claim stale;
#   - every token in evidence names a test in that inventory or an existing file
#     under ROOT, so a claim cannot cite evidence that does not exist.
# Findings are printed as "check-claims: <file>: ..." on standard error.
# Exit status: 0 clean, 1 findings, 2 usage error.
#
# Fault prevented: a claim that no longer describes its evidence inventory,
# omits the specific profile that produced the observation, or cites a test or
# bundle file that does not exist.
LC_ALL=C
export LC_ALL

KEYS="claim profile content_sha256 startup_tier evidence_tier inventory_sha256 evidence"
ALLOWED_KEYS="$KEYS boot_path"
ALLOWED_PROFILES=${ALLOWED_PROFILES:-none lynx1 lynx2}

usage() {
  printf 'usage: check-claims.sh [--inventory-sha256] [--root DIR]\n' >&2
  exit 2
}

here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/.." && pwd -P)
print_sha=0
while [ $# -gt 0 ]; do
  case "$1" in
    --root)
      [ $# -ge 2 ] || usage
      root=$(cd "$2" 2>/dev/null && pwd -P) || {
        printf 'check-claims: --root %s: not a directory\n' "$2" >&2
        exit 2
      }
      shift 2
      ;;
    --inventory-sha256)
      print_sha=1
      shift
      ;;
    *)
      usage
      ;;
  esac
done

# sha256 of one file (hex only).
sha_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha_out=$(sha256sum "$1")
  else
    sha_out=$(shasum -a 256 "$1")
  fi
  printf '%s\n' "${sha_out%% *}"
}

inventory=$root/tests/inventory/fast.txt
if [ ! -f "$inventory" ]; then
  printf 'check-claims: tests/inventory/fast.txt: cannot read the inventory\n' >&2
  exit 1
fi
inventory_sha=$(sha_of "$inventory")
if [ "$print_sha" -eq 1 ]; then
  printf '%s\n' "$inventory_sha"
  exit 0
fi

status=0
claims_dir=$root/docs/claims

# The template: exact key set, once each, plus the repeatability statement.
template=$claims_dir/claim.template
if [ ! -f "$template" ]; then
  printf 'check-claims: claim.template: cannot read the template\n' >&2
  status=1
else
  if ! KV_KEYS=$KEYS KV_ALLOWED=$ALLOWED_KEYS awk '
    BEGIN {
      n = split(ENVIRON["KV_KEYS"], list, " ")
      na = split(ENVIRON["KV_ALLOWED"], allowed, " ")
      for (i = 1; i <= na; i++) { want[allowed[i]] = 1 }
      bad = 0
    }
    /^[ \t]*(#|$)/ { next }
    {
      sep = index($0, " = ")
      key = (sep == 0) ? $0 : substr($0, 1, sep - 1)
      if (sep == 0) {
        printf "check-claims: claim.template: malformed line: %s\n", $0 > "/dev/stderr"; bad = 1; next
      }
      if (!(key in want)) {
        printf "check-claims: claim.template: unexpected template key: %s\n", key > "/dev/stderr"; bad = 1
      }
      if (key in seen) {
        printf "check-claims: claim.template: duplicate template key: %s\n", key > "/dev/stderr"; bad = 1
      }
      seen[key] = 1
    }
    END {
      for (i = 1; i <= n; i++) {
        if (!(list[i] in seen)) {
          printf "check-claims: claim.template: missing template key: %s\n", list[i] > "/dev/stderr"; bad = 1
        }
      }
      exit bad
    }
  ' "$template"; then
    status=1
  fi
  if ! grep -q 'repeatability (R), not accuracy' "$template"; then
    printf 'check-claims: claim.template: missing the statement that a same-core digest is repeatability (R), not accuracy\n' >&2
    status=1
  fi
fi

# The claims. A directory holding only the template has no claim to check.
for claim in "$claims_dir"/*.claim; do
  [ -e "$claim" ] || continue
  name=$(basename "$claim")
  if ! sh "$here/validate-kv.sh" --startup-tiers "A none cart shim" \
    --optional "boot_path" --required "$KEYS" "$claim"; then
    status=1
    continue
  fi
  tier=$(awk 'index($0, "startup_tier = ") == 1 { print substr($0, 16) }' "$claim")
  boot_path=$(awk 'index($0, "boot_path = ") == 1 { print substr($0, 13) }' "$claim")
  evidence=$(awk 'index($0, "evidence_tier = ") == 1 { print substr($0, 17) }' "$claim")
  if [ "$tier" = "shim" ]; then
    if [ "$boot_path" != "shim" ]; then
      printf 'check-claims: %s: a shim claim must carry boot_path = shim\n' "$name" >&2
      status=1
    fi
    if [ "$evidence" != "R" ]; then
      printf 'check-claims: %s: a shim claim must carry evidence_tier = R\n' "$name" >&2
      status=1
    fi
  fi
  if [ "$boot_path" = "shim" ] && [ "$tier" != "shim" ]; then
    printf 'check-claims: %s: boot_path = shim requires startup_tier = shim\n' "$name" >&2
    status=1
  fi
  profile=$(awk 'index($0, "profile = ") == 1 { print substr($0, 11) }' "$claim")
  case " $ALLOWED_PROFILES " in
    *" $profile "*) ;;
    *)
      printf 'check-claims: %s: profile %s is outside the allowed set\n' "$name" "$profile" >&2
      status=1
      ;;
  esac
  claimed=$(awk 'index($0, "inventory_sha256 = ") == 1 { print substr($0, 20) }' "$claim")
  if [ "$claimed" != "$inventory_sha" ]; then
    printf 'check-claims: %s: inventory_sha256 is stale (re-run the evidence and update inventory_sha256; sh scripts/check-claims.sh --inventory-sha256 prints the current value)\n' "$name" >&2
    status=1
  fi
  # Every evidence token must name a test in the inventory or an existing bundle
  # file under ROOT. A token is split on whitespace; the inventory row format is
  # "name<TAB>labels", so the name must lead the row.
  claimed_evidence=$(awk 'index($0, "evidence = ") == 1 { print substr($0, 12) }' "$claim")
  for token in $claimed_evidence; do
    if awk -v name="$token" 'index($0, name "\t") == 1 { found = 1 } END { exit !found }' "$inventory"; then
      continue
    fi
    if [ -f "$root/$token" ]; then
      continue
    fi
    printf 'check-claims: %s: evidence %s names no test in tests/inventory/fast.txt and no file under the root\n' "$name" "$token" >&2
    status=1
  done
done
exit "$status"
