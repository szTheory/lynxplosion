# Sprite suite software observations (Phase 10)

Scope: the five pinned `lynx-tests` sprite suites (`sprites1` through
`sprites5`) run from fresh tier-A direct-load machines under the `SUZY1`
software policy on the named Lynx I and Lynx II profiles. This report records
source-comparable software observations for the reviewed source commit
`e057b6f` of this repository and pinned source revision
`b583dc43d532d3c41563a6fa35420614fbcead89` (`lynx-tests` 1.4.9, MIT).

A match below means the emulator's 8-bit video and collision CRC results equal
the values derived from the pinned source's expected tables for that row. The
16-bit timing words are recorded as observations only; they are not part of any
verdict and no hardware timing claim is made.

## Verdict summary

Each suite builds and verifies its pinned direct-load guest once, then runs
Lynx I and Lynx II from independently witnessed fresh machines.

| Suite | Eligible rows | Lynx I (video/collision) | Lynx II (video/collision) | Run ticks (I/II) |
| --- | --- | --- | --- | --- |
| sprites1 | 8 | 8/8 agree, 0 mismatches | 8/8 agree, 0 mismatches | 62,874,891 / 62,874,891 |
| sprites2 | 7 (row 8 withheld) | 7/7 agree, 0 mismatches | 7/7 agree, 0 mismatches | 54,582,911 / 54,582,911 |
| sprites3 | 8 | 8/8 agree, 0 mismatches | 8/8 agree, 0 mismatches | 62,404,684 / 62,404,684 |
| sprites4 | 8 | 8/8 agree, 0 mismatches | 8/8 agree, 0 mismatches | 63,672,033 / 63,671,958 |
| sprites5 | 8 | 8/8 agree, 0 mismatches | 8/8 agree, 0 mismatches | 62,292,567 / 62,292,823 |

Thirty-nine eligible rows agree on both CRCs on both profiles. Every row was
observed; the result extent (32 bytes except sprites2's 28) and 34 ordered
guest writes (30 for sprites2) cover the linked result table exactly. Each run
reached the linked `_run_tests` entry and the direct return site with the
completion sentinel.

## Per-row observations

Columns: `window` is the pinned source's in-game 16-bit timing window (hex);
`L1`/`L2` are the measured 16-bit words; `tick` is the guest tick at which the
row's result bytes were committed (decimal). `video`/`collision` are the
measured 8-bit CRCs, identical to the pinned expected values on both profiles.

### sprites1

| Row | Name | Window | L1 | L1 tick | L2 | L2 tick | video | collision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | LIT 1B FULL | 09d1-09f1 | 0eed | 3567611 | 0eed | 3567587 | db | 4b |
| 1 | LIT 2B FULL | 0a0a-0a2a | 115d | 11324058 | 115d | 11324091 | d8 | 4b |
| 2 | LIT 3B FULL | 0ab8-0ad8 | 1b80 | 19111992 | 1b7f | 19112082 | de | 4b |
| 3 | LIT 4B FULL | 0bf9-0c19 | 1665 | 27104690 | 1664 | 27104703 | db | 4b |
| 4 | LIT 1B W20 | 0a0b-0a2b | 09ab | 35066220 | 09ab | 35066265 | 78 | 4b |
| 5 | LIT 4B W20 | 09da-09fa | 114a | 42843849 | 114a | 42843890 | 78 | 4b |
| 6 | EXPAND W8 | 023e-025e | 028f | 50530020 | 028f | 50530030 | c5 | 4b |
| 7 | EXPAND W64 | 0504-0524 | 061d | 58291059 | 061d | 58291074 | 99 | 4b |

### sprites2 (O7 subset)

| Row | Name | Window | L1 | L1 tick | L2 | L2 tick | video | collision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | ALIGN 1B X0 | 0313-0333 | 03f4 | 3522418 | 03f4 | 3522448 | 1b | 4b |
| 1 | ALIGN 1B X1 | 02ec-030c | 04b8 | 11272021 | 04b7 | 11272098 | 4b | 4b |
| 2 | ALIGN 4B X1 | 0300-0320 | 0949 | 19037235 | 094a | 19037265 | 8d | 4b |
| 3 | CLIP RIGHT | 01c9-01e9 | 090f | 26782831 | 090f | 26782808 | 78 | 4b |
| 4 | CLIP LEFT | 01c9-01e9 | 090f | 34529263 | 090f | 34529263 | 17 | 4b |
| 5 | SUPER CLIP | 012f-014f | 08d5 | 42274791 | 08d4 | 42274886 | 28 | 4b |
| 6 | VCLIP DOWN | 0010-0030 | 0037 | 49985966 | 0037 | 49985986 | c0 | 4b |

### sprites3

| Row | Name | Window | L1 | L1 tick | L2 | L2 tick | video | collision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | TYPE BG | 0633-0653 | 09cc | 3546594 | 09cc | 3546553 | cf | aa |
| 1 | TYPE BGNC | 055f-057f | 06c0 | 11280522 | 06bf | 11280610 | cf | 4b |
| 2 | TYPE BSHD | 06f5-0715 | 08fc | 19036199 | 08fc | 19036196 | f9 | d2 |
| 3 | TYPE BNDY | 0762-0782 | 0b04 | 26790990 | 0b04 | 26791072 | f9 | c5 |
| 4 | TYPE NORM | 0762-0782 | 0c08 | 34541627 | 0c08 | 34541686 | b7 | c5 |
| 5 | TYPE NCOL | 055f-057f | 05f0 | 42263143 | 05f0 | 42263143 | b7 | 4b |
| 6 | TYPE XOR | 0839-0859 | 0d0c | 50038757 | 0d0d | 50038777 | c3 | d2 |
| 7 | TYPE SHDW | 06f4-0714 | 0a00 | 57772783 | 0a01 | 57772772 | b7 | d2 |

### sprites4

| Row | Name | Window | L1 | L1 tick | L2 | L2 tick | video | collision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | PACK RLE W32 | 0392-03b2 | 0456 | 3524184 | 0456 | 3524189 | 4b | 4b |
| 1 | PACK RLE W64 | 055f-057f | 06bf | 11280542 | 06bf | 11280542 | f9 | 4b |
| 2 | PACK LIT W64 | 05d3-05f3 | 16c0 | 19092558 | 16c0 | 19092589 | f9 | 4b |
| 3 | PACK PEN E | 0632-0652 | 06bf | 26773527 | 06c0 | 26773514 | 1e | 4b |
| 4 | PACK XOR F | 0982-09a2 | 12f1 | 34569920 | 12f1 | 34569923 | cf | 8b |
| 5 | LINK 2 SCB | 0027-0047 | 0041 | 42239874 | 0041 | 42239874 | 36 | 4b |
| 6 | LINK 4 SCB | 004c-006c | 0073 | 49987145 | 0073 | 49987145 | d8 | 4b |
| 7 | DMA EXP W24 | 0332-0352 | 0443 | 58283531 | 0443 | 58283519 | bb | 4b |

### sprites5

| Row | Name | Window | L1 | L1 tick | L2 | L2 tick | video | collision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | ZOOM OUT .5 | 0048-0068 | 0098 | 3508877 | 0098 | 3508884 | 50 | 4b |
| 1 | ZOOM 16X8 | 003b-005b | 0054 | 11254228 | 0053 | 11254260 | 99 | 4b |
| 2 | STRETCH +.5 | 0039-0059 | 004e | 19000615 | 004e | 19000656 | 69 | 4b |
| 3 | STRETCH -1 | 003b-005b | 0050 | 26747190 | 0051 | 26747174 | 36 | 4b |
| 4 | TILT +.5 | 0043-0063 | 004f | 34493606 | 004f | 34493606 | 21 | 4b |
| 5 | TILT +1 | 0042-0062 | 004f | 42240097 | 004f | 42240097 | 4d | 4b |
| 6 | TILT -1 | 0042-0062 | 004e | 49986555 | 004e | 49986646 | 14 | 4b |
| 7 | BOTH +1 | 0044-0064 | 0052 | 57733076 | 0051 | 57733150 | 55 | 4b |

The pinned window status is `within` for every sprites5 row except row 0, for
sprites4 row 5, and for no sprites1, sprites2 or sprites3 row. Elsewhere the
measured word sits above (or, for sprites1 row 4, below) the pinned window by a
row-dependent margin. That is an observation about this software policy, not a
verdict: the CRC columns are the only compared values.

## Timing status

- Software timing policy: `suzy1`, recorded as `timing_policy_status=unverified`.
  The measured 16-bit words above are not within most pinned hardware windows,
  so the policy is not a timing-accuracy claim. The one measured price this
  phase does pin is the 72-tick row-start frontier added to each emitted
  destination row's first source fetch (a 77-tick grant), derived from the
  pinned sprite-performance guide's warm-row `72 + 2 * outputs` rule.
- Palette page-cross behavior: unverified. No scoped row exercises a pen fetch
  that crosses a palette page boundary.
- End-of-row pad-byte behavior: unverified. The literal decoder closes a row at
  its declared length and one stop bit; no scoped row contains padding bytes
  past that stop.
- Hardware accuracy and named-profile qualification remain unresolved. These
  are headless software observations from tier-A direct-load machines.

## O7 exclusion: sprites2 row 8

The pinned `sprites2` assembly declares eight tests. The project's O7
disposition withholds the eighth (`ALPINE FLIP`) from execution: the only
authorized subset omits it, so the built guest declares `TEST_COUNT-7`, its
result extent is 28 bytes (not 32) and its test count is seven. The
transformation is fixed and checked:

- pinned `tests.s` SHA-256
  `1778bfde99c518078988ce9da390e31e1543a0c15d1fd4f58f6e26caefa7ada3`
  (replaced line 6 value `TEST_COUNT-8` with `TEST_COUNT-7`; omitted lines 7,
  31-36, 50-65, 74, 81-89 and 93-103);
- derived source SHA-256
  `d5bf480480d0a27b4281c062addaf6ecba2fb1d537d623cb137cbff76f8f91e7`.

The oracle reader, the run record and the linked descriptor all bind seven
rows; an attempted eighth row is rejected before either profile runs. The
evidence extent is therefore seven rows and 28 bytes for this suite only.

## Controls and verification lanes

Fast registered checks (part of the default gate):

- `suzy.painter.literal|packed|geometry|collision|alias|bounds|seeded` —
  per-semantic painter cases on both profiles, including the seeded isolation
  run (two explicit nonzero seeds, exact written/untouched footprint,
  fresh-repeat, sliced and restored agreement).
- `suzy.fault.painter_scale|painter_clip|painter_collision_write|painter_bounds`
  — one copied-source mutation each, isolated in fresh scratch with a unique
  anchor, required to fail exactly its paired assertion and to leave the real
  source tree untouched. The runner also rejects a stale needle, a wrong
  assertion, a missing setup argument and a timeout instead of scoring them as
  detection.
- `suite.sprite.pair.sprites1..5` and `suite.sprite.controls` — the paired
  source-CRC evidence and its transport/comparator/identity/withheld-row
  controls.

Directly runnable heavier lane (not part of the fast gate):

```sh
sh scripts/check-sprite-evidence.sh --qualification
```

That command is the strict union of the five pairs, the sprite controls, the
four painter mutants and the seeded run, with per-case wall time and failure
accounting. Focused forms are `--suite spritesN`, `--all`, `--controls`,
`--painter-controls`, `--seeded` and `--transport-only`.

## Reproduction

```sh
cmake --preset check && cmake --build --preset check
sh scripts/check-sprite-evidence.sh --all
sh scripts/check-sprite-evidence.sh --suite sprites2
sh scripts/check-sprite-evidence.sh --controls
sh scripts/check-sprite-evidence.sh --painter-controls
sh scripts/check-sprite-evidence.sh --seeded
sh scripts/check-sprite-evidence.sh --qualification
```

Each suite run builds and verifies the pinned guest once, then captures Lynx I
and Lynx II from independent fresh machines. Raw result tables, comparison
tables and the hash-binding run record are written to private disposable
scratch and removed after a verified successful run; only this public-safe
summary is tracked.

## Measured cost and placement

Measured on the reviewed source with the check build (ASan) on the same host:

- Five paired suites under CTest `jobs=4`: 84.12, 54.68, 84.28, 85.43 and
  83.54 seconds of label time (392.04 s CPU) and 138.23 s wall; the direct
  `--qualification` lane runs them serially at 40-48 s per suite.
- `suite.sprite.controls`: 80.22 s.
- The eleven fast painter and painter-mutant tests: 19.22 s CPU, 5.54 s wall.
- Full `--qualification`: 12 cases, 0 failed, 291 s and 311 s on two runs.

Placement decision: the five pairs and their controls stay in the fast
inventory. They are an existing test obligation, they overlap under `jobs=4`
to 138 s of critical path, and they are the only per-PR source-CRC verdict;
removing them would leave that class of failure unrun in CI. The heavier union
stays in `--qualification` for handoff and release runs.

## Open limits

- No physical Lynx hardware was used; timing and profile qualification remain
  unverified.
- The 16-bit timing words are software observations under an unverified policy.
- Palette page-cross and end-of-row pad-byte behavior have no scoped row.
- These observations establish software agreement for the exact pinned source
  and reviewed emulator commit, not hardware accuracy.
