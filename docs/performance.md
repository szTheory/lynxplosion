# Fixed A/V workload baseline

This baseline measures one source-built, input-responsive guest through the public A/V API. It is a software throughput and repeatability observation for a named build; it does not measure hardware accuracy or represent performance on other machines.

## Workload identity

| Item | Value |
| --- | --- |
| Tested source/build identity | `93959ca26a0017a0130ffa0abd71856ffad8262c` |
| Build mode and compiler | Debug, AppleClang 21.0.0.21000101 |
| Host | Darwin 25.6.0, arm64; exact CPU model unavailable because the host metadata query was denied |
| Clock | `CLOCK_MONOTONIC`, nanosecond report precision |
| Guest fixture | Project-authored `fixtures/diagnostic/av_probe.s`, built with pinned ca65 (`--cpu 65SC02`) and ld65; 220-byte BLL, SHA-256 `79cf9d23aec06364f9a9704f90c8bdb72ae89e3aea6ac99a311a906a55802774` |
| Input timeline | 12 fixed input events, 127 bytes, SHA-256 `24220e8011cf154c552ae2eee954e2f22c8f18d27697c66a7df689093c0de83b` |
| Profile and policies | `none`, `video-policy1-unverified`, `digital-1` |
| Bounded guest work | Window limit 1,253,985 ticks; actual successful progress 1,248,256 ticks across 34 `lynx_advance_av` calls |
| Captured extents per run | 22 frames, 3,120 PCM frames, 1,706 audio events, 12 applied inputs, 13 output streams |
| Combined output identity | SHA-256 `ed77c90bbc0287adc4fd9f672bf292c7b657047096df9e2c8e8a2d66380971f2` |

The window limit is a bound. The measured completion tick is accumulated public progress, and each report validates `guest_ticks == guest_endpoint_tick <= guest_window_bound_tick`. All five fresh runs matched the fixture, timeline, profile, policies, work extents, every stream size and digest, and the combined output digest. The test also checked the published bundles with the independent A/V artifact checker.

## Five native samples

The API interval sums host-clock durations immediately around the public `lynx_advance_av` calls. It excludes fixture and timeline parsing, checkpoint-sidecar prefix hashing, frame encoding, output assembly, checksums, and filesystem publication. No clock or filesystem work is performed in the emulated core.

| Run | API advance (ns) | Frame capture/encoding (ns) | Stream assembly (ns) | Publication (ns) | Full consumer (ns) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 164,738,000 | 85,123,000 | 195,187,000 | 4,441,000 | 2,697,818,000 |
| 2 | 218,932,000 | 114,954,000 | 253,738,000 | 4,787,000 | 3,639,186,000 |
| 3 | 199,861,000 | 102,967,000 | 194,940,000 | 4,115,000 | 3,099,807,000 |
| 4 | 182,802,000 | 94,632,000 | 197,890,000 | 3,817,000 | 2,925,093,000 |
| 5 | 184,878,000 | 95,348,000 | 219,243,000 | 2,740,000 | 2,955,953,000 |

| Measure | Median | Minimum–maximum |
| --- | ---: | ---: |
| Public API advance time | 184,878,000 ns | 164,738,000–218,932,000 ns |
| Guest ticks per API second | 6,751,782.256 ticks/s | 5,701,569.437–7,577,219.585 ticks/s |
| Frame capture/encoding | 95,348,000 ns | 85,123,000–114,954,000 ns |
| Stream assembly and report hashing | 197,890,000 ns | 194,940,000–253,738,000 ns |
| Filesystem publication | 4,115,000 ns | 2,740,000–4,787,000 ns |
| Full consumer operation | 2,955,953,000 ns | 2,697,818,000–3,639,186,000 ns |

The five-run measurement is from the exact source/build identity above. Throughput is calculated per run as actual guest ticks divided by the summed API advance duration; the table reports the median and the observed minimum/maximum. The full-consumer duration includes host work through publication and must not be read as core throughput.

## Parser evidence and CI timing

`consumer.av_benchmark_controls` builds one separate five-run real baseline, validates its 13 streams and identities, then derives malformed records from that immutable corpus. Those named parser controls reject missing, duplicate, extra, incomplete, unlike, non-progressing, invalid-duration, overflow, and nonmonotonic records. The mutated records are parser evidence; they are not benchmark samples.

The benchmark/control selector passed on native AppleClang 21.0.0.21000101 and GNU 13.3.0. The GNU run was synchronized by fast-forward to committed source SHA `38fd41d4d74a499afa5d3f65882257c6c256854d`; both selectors executed two tests and passed both. Each control invocation independently ran its five real guests once, then exercised the 28 static parser mutations.

CI queue, setup, build, CTest, hygiene and history timings are a separate category, recorded below and in Phase6 qualification. They are not combined with this guest-throughput result. No core performance optimization was made for this baseline.


## Final-source qualification capture

The historical baseline above remains unchanged. A later readonly host probe
reported model identifier `Mac17,9`; the final native capture reported
`Apple M5 Pro`. This adds context after the original sandbox-denied query and
does not retroactively alter its raw measurements.

The final canonical native gate used clean source
`bc943eecc7a498b4405a150961c036e6d911e60e`, the same Debug AppleClang configuration,
and the full named workload. Five fresh runs again matched all13 streams and
1,248,256 actual guest ticks. API durations were280,126,000;268,575,000;
267,343,000;322,470,000;309,991,000ns. Their median was280,126,000ns and range
267,343,000–322,470,000ns; median throughput was4,456,051.919 guest ticks/s.
Frame encoding median139,186,000ns, assembly271,974,000ns, publication5,584,000ns,
and complete consumer4,320,873,000ns remain separate host measurements.

The five-run combined output identity was
`4f8394b4587431b22180ca01d05a8631ada163fbebf77a18e5a95d4ac20759b4`.
That identity includes `av.manifest`, which records the build ID; different
commits therefore do not define the same combined output identity. This capture
was part of broad qualification, not a controlled comparison with the historical
baseline. No core performance optimization or cross-host accuracy claim follows.
Final qualification and separate CI costs are recorded in the Phase6
qualification artifact.


## Post-Phase 7 observation (2026-11-14)

The `93959ca` baseline above remains historical. It was not re-run: PERF-01 was
not repeated after Phase 7 added the Suzy math device or after Phase 07.1 added
the math write wait, and no new median is recorded because no controlled
comparison exists. The fixture `fixtures/diagnostic/av_probe.s` makes only
three Suzy accesses, one write to `$FC92` and reads of `$FCB0` and `$FCB1`, and
never touches a math register, so the wait does not apply to this workload. The
scheduler check the wait added short-circuits while no Suzy operation is
pending. This is argued from the code and the fixture, not measured.
`consumer.av_benchmark` still runs in the canonical suite.


## Hosted CI cost

[Exact-source run43448772929](https://github.com/szTheory/lynxplosion/actions/runs/43448772929)
qualified the final source above. Workflow creation to job start3s, setup1s,
checkout2s, canonical command236s. Pinned cc65 build21s, configure/build about
7–8s, CTest151.50s, JUnit1s, artifacts2s, full history43s. Pending timer controls
(72.06s) and result controls (56.16s) were the longest cases; benchmark controls
28.64s, benchmark25.59s and the full frame replay matrix12.97s were separate
observed test costs. The one job has no duplicate broad job or matrix.

The replay harness reduction retains full semantic/profile/input proofs and
unchanged limits; its GNU final case passed138.69s after a234.34s pass and240.01s
timeout of the older repeated matrix. These are test-workload observations,
not core optimization or a controlled throughput comparison. Current evidence
does not justify adding caches, concurrency, dependencies or CI lanes. Full
history and strict source-comparison controls remain required.

## Phase 11 Release baseline (2026-12-18)

This is a new, dated record. It does not alter or re-run the historical
baselines above, and it makes no cross-host or hardware-accuracy claim.

The workload is the existing source-built `av_probe` guest and its 12-event
timeline driven through the public A/V API. The Release numbers come from
`lynx-consume-plain`, which links the uninstrumented `lynx_core_release` and
takes its optimisation from `CMAKE_BUILD_TYPE=Release`; it is not a fixed `-O2`
label and carries no sanitizer. The Debug columns come from `lynx-consume`,
which links the ASan/UBSan `lynx_core` in the `check` configuration. The
`consumer.av_benchmark_plain` CTest case runs the same workload five times with
the driver's complete stream, identity and five-run-equality checks; it is also
registered in the `check` preset, where the plain binary is Debug-built and
uninstrumented. The recorded Release values below are from the `release`
preset, not from that check-preset binary.

### Workload identity

| Item | Value |
| --- | --- |
| Tested source | `265654fea3a425a15c2e1f444fb907aced6bc674` (code under test; the commit that adds this record changes documentation only) |
| Host | macOS 26.6.2, Darwin 25.6.0, arm64; Apple M5 Pro |
| Compilers | AppleClang 21.0.0.21000101; GNU 16.2.0 (Homebrew GCC) |
| Guest fixture | Project-authored `fixtures/diagnostic/av_probe.s`, pinned ca65 `--cpu 65SC02` and ld65; 220-byte BLL, SHA-256 `79cf9d23aec06364f9a9704f90c8bdb72ae89e3aea6ac99a311a906a55802774` |
| Input timeline | 12 fixed events, 127 bytes, SHA-256 `24220e8011cf154c552ae2eee954e2f22c8f18d27697c66a7df689093c0de83b` |
| Profile and policies | `none`, `video-policy1-unverified`, `digital-1` |
| Bounded guest work | 1,248,256 ticks across 34 `lynx_advance_av` calls |
| Captured extents per run | 22 frames, 3,120 PCM frames, 1,709 audio events, 12 applied inputs, 13 output streams |

### Configuration matrix

| Configuration | Build type | Instrumentation | How built |
| --- | --- | --- | --- |
| `clang-release-plain` | Release | none | `cmake --preset release`, target `lynx-consume-plain` |
| `gcc-release-plain` | Release | none | Equivalent Release configure with `-DCMAKE_C_COMPILER=gcc-16` (the preset fixes the default compiler), target `lynx-consume-plain` |
| `clang-debug-asan` | Debug | ASan/UBSan | `cmake --preset check`, target `lynx-consume` |
| `gcc-debug-asan` | Debug | ASan/UBSan | Equivalent Debug configure with `-DCMAKE_C_COMPILER=gcc-16`, target `lynx-consume` |

### Per-run timings (nanoseconds)

| Configuration | Run | API advance | Frame encode | Assembly | Publication | Full consumer |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| clang-release-plain | 1 | 7,123,000 | 3,705,000 | 7,616,000 | 1,886,000 | 119,572,000 |
| clang-release-plain | 2 | 6,909,000 | 3,632,000 | 8,485,000 | 2,009,000 | 117,377,000 |
| clang-release-plain | 3 | 7,159,000 | 3,802,000 | 7,698,000 | 2,065,000 | 121,412,000 |
| clang-release-plain | 4 | 6,905,000 | 3,600,000 | 7,643,000 | 2,394,000 | 117,289,000 |
| clang-release-plain | 5 | 6,923,000 | 3,705,000 | 7,811,000 | 2,577,000 | 116,989,000 |
| gcc-release-plain | 1 | 6,789,000 | 7,009,000 | 15,267,000 | 4,597,000 | 225,284,000 |
| gcc-release-plain | 2 | 6,811,000 | 7,036,000 | 16,068,000 | 2,152,000 | 228,541,000 |
| gcc-release-plain | 3 | 6,919,000 | 7,045,000 | 14,818,000 | 1,913,000 | 227,102,000 |
| gcc-release-plain | 4 | 6,818,000 | 7,071,000 | 14,953,000 | 2,614,000 | 225,065,000 |
| gcc-release-plain | 5 | 6,811,000 | 6,998,000 | 14,999,000 | 2,032,000 | 225,913,000 |
| clang-debug-asan | 1 | 135,245,000 | 63,658,000 | 136,077,000 | 3,205,000 | 2,015,055,000 |
| clang-debug-asan | 2 | 134,713,000 | 62,514,000 | 128,654,000 | 2,871,000 | 1,941,296,000 |
| clang-debug-asan | 3 | 131,678,000 | 61,512,000 | 134,870,000 | 2,586,000 | 1,921,995,000 |
| clang-debug-asan | 4 | 133,031,000 | 61,981,000 | 129,088,000 | 2,033,000 | 1,941,240,000 |
| clang-debug-asan | 5 | 130,558,000 | 60,333,000 | 123,769,000 | 2,337,000 | 1,909,496,000 |
| gcc-debug-asan | 1 | 67,563,000 | 37,700,000 | 77,830,000 | 2,267,000 | 1,196,840,000 |
| gcc-debug-asan | 2 | 69,156,000 | 38,495,000 | 81,022,000 | 2,526,000 | 1,208,477,000 |
| gcc-debug-asan | 3 | 125,271,000 | 90,176,000 | 80,519,000 | 2,170,000 | 2,201,137,000 |
| gcc-debug-asan | 4 | 72,165,000 | 40,349,000 | 79,591,000 | 1,801,000 | 1,245,777,000 |
| gcc-debug-asan | 5 | 69,579,000 | 39,263,000 | 78,534,000 | 2,499,000 | 1,235,192,000 |

The API interval is the summed host-clock time immediately around the public
`lynx_advance_av` calls. Frame encoding, stream assembly and filesystem
publication are separate host measurements and are never added into the API
rate. A single advance call can complete inside one clock tick in an
uninstrumented build; such a sample is recorded as zero, while the aggregate
interval and the first/last clock boundaries remain positive and monotonic.

### Throughput (median, minimum and maximum of five runs)

| Configuration | Guest ticks per API second (median) | Minimum | Maximum |
| --- | ---: | ---: | ---: |
| clang-release-plain | 180,305,647.840 | 174,361,782.371 | 180,775,669.804 |
| gcc-release-plain | 183,270,591.689 | 180,409,885.821 | 183,864,486.669 |
| clang-debug-asan | 9,383,196.397 | 9,229,590.742 | 9,560,930.774 |
| gcc-debug-asan | 17,940,125.612 | 9,964,445.083 | 18,475,437.739 |

Every cell is guest ticks divided by the summed API advance interval, reported
in ticks per second. The driver accumulates this rate as `rate_milli` (ticks/s
x 1000; `tests/consumer/av_driver.cmake` computes it as
`guest_ticks * 10^12 / api_ns`). The table divides each `rate_milli` value by
1000 and truncates to three decimals, exactly as the driver prints it
(`median rate=<whole>.<fraction> ticks/s`). For example
`1,248,256 guest ticks / 6,923,000 ns = 180,305,647.840532 ticks/s`, which the
driver and this table report as `180,305,647.840`. The historical table above
uses the same ticks-per-second unit.

The Debug-sanitized rows are instrumentation cost, not a core throughput
target. The GNU Debug row's third run is a visible outlier (125,271,000 ns
against a 69,579,000 ns median); it is reported as measured and was not
discarded.

### Equality result

Within each configuration, all five fresh runs produced identical stream
inventory, content and timeline identities, all 13 stream extents and digests,
and one build identity. Across all four configurations, the 12 non-manifest
streams are byte-identical and the `av.manifest` files differ only in their
single `build_id` line. `scripts/compare-release-outputs.sh` passed both the
intra-configuration five-run comparisons and every pairwise comparison:
`clang-release-plain` vs `gcc-release-plain`, `clang-debug-asan` vs
`gcc-debug-asan`, `clang-release-plain` vs `clang-debug-asan`, and
`gcc-release-plain` vs `gcc-debug-asan`. No non-`build_id` difference was
found, so HOST-04 is not recorded as a failing requirement.

The combined output digest is equal within one compiler across Debug and
Release (AppleClang `95a4d307…b7b5`, GNU `4ba253c2…4641`) and differs across
compilers, because the manifest is part of it. That is the expected result of
the interpretation below, not a stream difference.

### HOST-04 interpretation (owner-visible)

HOST-04's literal wording, "digests held equal across Debug, Release, GNU and
Clang", cannot be satisfied by the combined output digest. `av.manifest`
embeds `lynx_build_id()`, which names the compiler and version, so the combined
digest necessarily differs across GNU and Clang even when every other byte
matches. The equality set used here and by `scripts/compare-release-outputs.sh`
is therefore the 12 non-manifest streams byte-for-byte plus the manifest with
exactly its one `build_id` line excluded. Reaching literal combined-digest
equality would require a product change that removes the build id from the
manifest; that change is not made here. The build id stays in the manifest.
This interpretation is deliberate and must not be read as a silent weakening of
HOST-04.

### No rate gate

No rate floor, ratio, timeout-derived threshold or comparison against a
previous run exists in the tests. The only verdicts are structural validity,
five-run equality and the per-stream comparator controls. No rate assertion
runs in pull-request CI. Any optimisation must cite a measured bottleneck, and
every CI cache or matrix change needs its own measurement; neither is part of
this record.

## Phase 17 new-path baseline (2026-12-19)

This is a new, dated record for the Phase 17 host paths. It does not alter or
re-run the historical baselines above and makes no cross-host or
hardware-accuracy claim. It measures four workloads: the strict `.lnx` parser,
the pinned cc65 shim loader, a synthetic cartridge-port read guest and the
pinned EEPROM bit-bang guest.

The benchmark target `lynx-path-benchmark` links `lynx_core_plain`, the
uninstrumented twin that is compiled `-O2` with no ASan/UBSan in both presets.
The target itself is never sanitized. The `check` and `release` numbers
therefore differ only in the benchmark driver's own `CMAKE_BUILD_TYPE` flags
(Debug driver vs Release driver over the same `-O2` core); they are not a
sanitizer comparison, and both sets are uninstrumented. The benchmark asserts
only five-run structural equality and that each fixed workload completed.

### Workload identity

| Item | Value |
| --- | --- |
| Tested source | `13da18e92ce613970ca45761190ad1dd1ffc2b7e` (the commit that adds the benchmark; this record changes documentation only) |
| Build id | `git=13da18e92ce613970ca45761190ad1dd1ffc2b7e+dirty cc=AppleClang-21.0.0.21000101 sys=Darwin-arm64`; the `+dirty` reflects an unrelated pre-existing `AGENTS.md` worktree edit, not a benchmark-source change |
| Host | macOS 26.6.2, Darwin 25.6.0, arm64; Apple M5 Pro |
| Compiler | AppleClang 21.0.0.21000101 |
| Clock | `CLOCK_MONOTONIC`, nanosecond report precision |
| `.lnx` parser fixture | Synthetic 64 + 524,288-byte `.lnx`, page0 2048, vector 0xFE00, built in memory |
| Shim loader fixture | `build/toolchain/shim-cart.lnx`, 594 bytes, SHA-256 `08e891ea9cbb96763f1aa6d9b647c081beb34142abc84406f2b84fbc16bdb891` |
| Cartridge read guest | Synthetic 128 KiB `.lnx` with `AD B2 FC` (`LDA $FCB2`), `8D 00 04` (`STA $0400`) and `4C 00 FE` (`JMP $FE00`); 100,000-tick budget |
| EEPROM guest fixture | `build/toolchain/eeprom/93c46-16.lnx`, 1,756 bytes, SHA-256 `6a7c6a80f1a7b765913d53fe58ca9de636bb36483ec4256e8558c3025d8ad1bf`; 2,000,000-tick budget |
| Profiles and policies | `none`; `LEGACY_FLAT5` for the parser, shim and cart guest; `SUZY1` plus the additive UART feature for the EEPROM guest, because the pinned cc65 startup writes those registers |
| Bounded guest work | Cartridge guest 100,000 master ticks; EEPROM guest 2,000,000 master ticks advanced in 1,000-tick A/V slices |

The fixture SHA-256 values are copied from `fixtures/manifests/shim-cart.manifest`
and `fixtures/manifests/eeprom-93c46-16.manifest`; the full check's manifest
gate verifies the built files against those values. The benchmark reads only
these pinned paths; a missing fixture is a named failure instructing the reader
to run the check `shim-fixtures` step, never a skip.

### Configuration matrix

| Configuration | Driver build | Core | Instrumentation | How built |
| --- | --- | --- | --- | --- |
| `check` | Debug | `lynx_core_plain`, `-O2` | none | `cmake --preset check`, target `lynx-path-benchmark` |
| `release` | Release | `lynx_core_plain`, `-O2` | none | `cmake --preset release`, target `lynx-path-benchmark` |

### Equality result

Each workload ran five fresh times.

- The parser loaded the same 524,352-byte synthetic image five times. All five
  runs produced equal `content_sha256`, `payload_sha256`, `object_len` and
  `content_len`.
- The shim loader loaded the same 594-byte pinned fixture five times. All five
  runs produced equal `content_sha256`, `payload_sha256`, `object_len` and
  `content_len`.
- The cartridge guest ran the fixed 100,000-tick budget five times. One untimed
  calibration run with the public trace ring counted the cartridge reads, and
  all five timed runs matched that run's `lynx_state_digest`; the deterministic
  workload therefore made the same reads in every timed run.
- The EEPROM guest ran the fixed 2,000,000-tick budget five times through
  `lynx_advance_av` (the A/V entry point drains the output the pinned cc65
  startup produces). All five runs matched `lynx_state_digest`.

No run was discarded and no rate was compared with a previous run.

### Rates (median, minimum and maximum of five runs)

| Measurement | Preset | Median | Minimum | Maximum | Unit |
| --- | --- | ---: | ---: | ---: | --- |
| `.lnx` parser | check | 101,618,604.651 | 81,840,486.967 | 116,367,509.986 | bytes/s |
| `.lnx` parser | release | 129,214,391.325 | 100,972,848.064 | 129,693,791.738 | bytes/s |
| `.lnx` parser | check | 193.798 | 156.079 | 221.926 | loads/s |
| `.lnx` parser | release | 246.426 | 192.566 | 247.341 | loads/s |
| Shim loader | check | 54,000,000.000 | 49,500,000.000 | 59,400,000.000 | bytes/s |
| Shim loader | release | 54,000,000.000 | 54,000,000.000 | 59,400,000.000 | bytes/s |
| Shim loader | check | 90,909.090 | 83,333.333 | 100,000.000 | loads/s |
| Shim loader | release | 90,909.090 | 90,909.090 | 100,000.000 | loads/s |
| Cartridge guest | check | 87,032,201.914 | 49,975,012.493 | 89,525,514.771 | ticks/s |
| Cartridge guest | release | 85,034,013.605 | 38,986,354.775 | 89,928,057.553 | ticks/s |
| Cartridge port | check | 1,582,245.430 | 908,545.727 | 1,627,573.858 | reads/s |
| Cartridge port | release | 1,545,918.367 | 708,771.929 | 1,634,892.086 | reads/s |
| EEPROM guest | check | 49,852,933.845 | 37,286,998.023 | 54,417,326.476 | ticks/s |
| EEPROM guest | release | 50,022,510.129 | 48,460,177.848 | 54,832,076.764 | ticks/s |

Each rate is the workload count divided by the summed host-clock interval
around the public calls, reported in the same ticks-per-second and
bytes-per-second units as the Phase 11 record. The parser and shim rates cover
the loader call; the cartridge and EEPROM rates cover the bounded advance loop.
The shim fixture is small enough that its interval quantizes to a few
microseconds, so its loads/s and bytes/s values are correspondingly coarse. The
ranges are the observed run-to-run variance on one shared host, not a
controlled comparison; the check and release ranges overlap for every
measurement. The benchmark prints one `name rate=<value> unit=<unit>` line per
measurement plus the five per-run samples used for this table.

No rate floor, ratio, timeout-derived threshold or comparison against a
previous run exists in the tests. The benchmark asserts only five-run
structural equality and that each fixed workload completed. No rate assertion
runs in pull-request CI. Any optimisation must cite a measured bottleneck; no
CI cache, concurrency or matrix change is part of this record.
