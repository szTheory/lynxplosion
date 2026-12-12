# Headless UART and timer suite observations

The unchanged guests from the pinned MIT `lynx-tests` revision
`b583dc43d532d3c41563a6fa35420614fbcead89` ran through tier A BS93
direct load with UART enabled. Each run watched the first mapped SERCTL
write with MAPCTL `$0c`, confirmed the selected profile using the guest
probe, and stopped on the wrapper completion write after a real return.
The UART family used `LEGACY_FLAT5`; `timers2` used `VIDEO_POLICY2` to
support its final four-bit display-mode write.

| Guest | Profile | First SERCTL tick | Return tick | TX frames observed | Source assertions matched |
| --- | --- | ---: | ---: | ---: | ---: |
| uart | lynx1 | 283,240 | 8,589,101 | 120 | 18/24 |
| uart | lynx2 | 283,260 | 8,589,126 | 120 | 18/24 |
| uart2 | lynx1 | 16,100 | 468,641 | 23 | 11/13 |
| uart2 | lynx2 | 16,120 | 468,886 | 23 | 11/13 |
| uart3 | lynx1 | 16,210 | 243,451 | 35 | 11/11 |
| uart3 | lynx2 | 16,230 | 243,426 | 35 | 11/11 |
| timers2 | lynx1 | 12,486 | 108,893 | 0 | 14/16 |
| timers2 | lynx2 | 12,504 | 108,887 | 0 | 14/16 |

## UART results

The arrays preserve all 27 positions in order, including source debug, extra
and reserved bytes. The oracle classifies each position and compares the
source-checked subset. Values are hexadecimal.

| Guest | Profile | Ordered result bytes |
| --- | --- | --- |
| uart | lynx1 | `15 55 a9 04 03 0e 1a 01 24 8f 1f 06 12 49 90 03 11 48 8f 04 01 06 0e 00 00 00 00` |
| uart | lynx2 | `16 54 aa 03 03 0e 1a 01 24 8f 1f 06 12 48 8f 03 11 48 8f 04 01 06 0e 00 00 00 00` |
| uart2 | lynx1 | `01 00 00 00 00 00 00 00 00 00 00 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| uart2 | lynx2 | `01 00 00 00 00 00 00 00 00 00 00 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| uart3 | lynx1 | `c7 00 b2 00 07 01 01 00 01 01 00 00 00 00 d8 e4 01 06 01 01 06 01 3c 01 01 3c 00` |
| uart3 | lynx2 | `c7 00 af 00 07 01 01 00 01 01 00 00 00 00 d8 e4 01 06 01 01 06 01 3c 01 01 3c 00` |

| Guest | Row and test | Source hex | Lynx I | Lynx II |
| --- | --- | --- | --- | --- |
| uart | 0, idle TXEMPTY | `14,15` | `15` | `16` |
| uart | 1, idle TXEMPTY | `53,54` | `55` | `54` |
| uart | 16, time to IRQ | `12,13` | `11` | `11` |
| uart | 20, break release to TXRDY | `02,03,04` | `01` | `01` |
| uart | 21, break release to TXRDY | `46,47` | `06` | `06` |
| uart | 22, break release to TXRDY | `8f,90` | `0e` | `0e` |
| uart | 23, break release to TXRDY | `03,04` | `00` | `00` |
| uart2 | 0, overrun after two unread frames | `00` | `01` | `01` |
| uart2 | 11, holding full and receive order | `00` | `03` | `03` |

Both profiles’ eight idle TXEMPTY/TXRDY bytes fit the frozen nominal
phase-only predictions. One idle source byte per profile still falls
outside the independent source allowances. The two-bit idle start and
ten-bit echo stage remain suite-described, unverified model choices.
[Preregistered UART predictions](uart-source-predictions.md)

The model relaxes a held break on the next full bit boundary. A
temporary software trace measured the four release-to-handoff intervals
as 1,446, 5,589, 13,077 and 19 guest ticks on Lynx I and 1,453, 5,580,
13,068 and 10 on Lynx II. Each current interval fits within one bit.
The source break-release stopwatch reports a longer wait, especially at
the slow dividers. The source arrays also put IRQ readiness later in the
Timer 6 count on both profiles. Both need independent release and IRQ
phase evidence before changing the stage model.

The model applies the Epyx overrun description to one unread receive byte
and replaces it with the newest frame. This agrees with the fastest
`uart3` burst tests. [Epyx UART chapter](https://www.monlynx.de/lynx/lynx8a.html)
The `uart2` tests use Timer 4 backup 12 and expect two unread echoes in
order before overrun on the third. The implemented latch loses the earlier
byte, explaining the two comparison failures. The `uart3` divider sweep
rows are raw observations. A sample at each evidenced divider and an
independent account of when the extra byte is retained are needed before
choosing a rate-dependent policy.

## Timer results

The ten status bytes are `00 00 00 00 00 00 01 01 00 00` on both
profiles. Source expects `00` for all ten. Statuses 6 and 7 (timer
reads and writes) disagree on both profiles. The raw final debug arrays
are `48 48 f5 d5 f5 f2 4d 4e 50 08` on Lynx I and
`48 48 f3 d5 f5 f5 4e 4d 4f 08` on Lynx II.

Each method in Test 9 writes the same debug location. The runner captures
all six writes individually, in their guest order.
All samples fit the independent accepted set `4f,50`.

| Method | Lynx I tick | Lynx I hex | Lynx II tick | Lynx II hex |
| --- | ---: | --- | ---: | --- |
| RAM read | 99,689 | `4f` | 99,681 | `4f` |
| RAM write | 101,196 | `4f` | 101,189 | `50` |
| INTSET read | 102,706 | `50` | 102,713 | `4f` |
| INTRST write | 104,229 | `4f` | 104,220 | `4f` |
| SERCTL read | 105,738 | `4f` | 105,722 | `50` |
| SERCTL write | 107,245 | `50` | 107,251 | `4f` |

## Reproduction and scope

The fixture build verifies the original test source, the project wrapper,
the MIT notice, the pinned tools, the linked BLL and labels, and the
source oracle. Both profiles used the same BLL for each suite.

| Guest | BLL SHA-256 |
| --- | --- |
| uart | `67080ceeefee5a8010acd5bd360a8b84dd4cafd4dc5c4b2be7f0a18837dd00fd` |
| uart2 | `0d0e42919e5ff8503728b0257eae31234fdfeeb2f036afee3b591c55192b742e` |
| uart3 | `06b0ac922ab07a858ffb8221f7c6bd47aa183e8579e01fc550eb47081f9fa07a` |
| timers2 | `b27f6d13686d56cd7506b553f320778bd2b07a7c67410ba6ca8fd59cf0fd2c99` |

Each run records those identities and the hashes of its raw and comparison
records. The controls check the previous UART-disabled
first SERCTL refusal, the selected suite and profile, modified linked
labels, and short, extra, duplicate and malformed result rows.

```sh
cmake --preset check
cmake --build --preset check
ctest --preset check --no-tests=error --output-on-failure -V \
  -R '^suite\.(uart[23]?|timers2)\.observation\.|^suite\.serial\.source_controls$'
```

Observation succeeds only after a bounded real return with a valid
profile and result witness. It reports any remaining mismatch. The
`strict serial` runner exits with failure on those same mismatches and
retains the raw rows. These comparisons establish software behavior
against the named source tests. Physical profiles and link timing remain
unqualified.
