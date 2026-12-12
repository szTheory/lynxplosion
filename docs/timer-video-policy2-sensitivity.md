# Timer source results across VIDEO_POLICY2 hold widths

The pinned timer guest ran under both named CPU profiles with BS93 direct
load. The VIDEO_POLICY1 and VIDEO_POLICY2 runs use the existing frozen,
DMA-enabled environment. VIDEO_POLICY2 holds the bus for 40 guest ticks per
group in production. The isolated experiment changes only that hold over the
inclusive 1–48 tick range. The sweep uses the same pinned suite, refresh
schedule, CPU stream rules, group phase and register configuration.

| Stock policy | Lynx I row 14 | Lynx II row 14 | Other strict mismatches |
| --- | --- | --- | --- |
| LEGACY_FLAT5 | `0c` | `0c` | None |
| VIDEO_POLICY1 | `0f` | `0f` | None |
| VIDEO_POLICY2, 40 ticks | `0e` | `0e` | Lynx II row 11 observed `38` |

The pinned source expects row 14 to be `0d` and row 11 to be `35`, `36`
or `37`. The experiment compares every meaningful result and verifies both
reserved positions. The isolated 40-tick binaries reproduced each stock
VIDEO_POLICY2 observation, including the display grant count.

| Profile | Widths yielding `0c` | Widths yielding `0d` | Widths yielding `0e` | Widths satisfying all 16 comparisons |
| --- | --- | --- | --- | --- |
| Lynx I | 1–18 | 19–33 | 34–48 | 19–30, 32–33 |
| Lynx II | 1–17 | 18–33 | 34–48 | 18–27, 29–31, 33 |

The matching widths shared by both profiles are 19–27, 29–30 and 33. Row 14
changes monotonically across this sweep. Row 11 creates holes in the full
source agreement, including width 31 on Lynx I and widths 28 and 32 on Lynx II.
Each isolated run observed 1,341–1,367 actual display grants. The stock
40-tick runs each observed 1,361 grants.

EVD-02 remains open. An independent bound for how long a display group holds
the bus is needed to explain the strict timer discrepancy. Epyx documents
exclusive ownership and requester priority. The pinned video guide describes
group cadence and the 8–12 tick start offset. These sources support the
experiment's structure and leave the hold width undetermined.
[Epyx system bus](https://www.monlynx.de/lynx/lynx11.html),
[pinned video timing guide](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/lynx-video-timing.md).

## Reproduction

```sh
cmake --preset check
sweep_work=$(mktemp -d)
trap 'rm -rf -- "$sweep_work"' EXIT
cmake -DROOT=. -DWORK="$sweep_work" -P tests/suites/policy2_sensitivity.cmake
```

The command emits the fixture and source identities followed by 102 run
records. Each record carries the executable identity, measured guest ticks,
actual grant count and first/last grant bounds, all 18 raw bytes and the
indices that disagreed with the source. The probe checks profile, actual
guest return and display activity. The compiler builds experimental video
objects in invocation-owned temporary storage. The stock core and snapshot
interfaces keep their fixed policy values.
