# Page-mode predictions before the enabled run

These are source-derived predictions for two direct-load observations, one
each under `lynx1` and `lynx2`. The returning wrapper in
`fixtures/suites/page-mode-wrapper.s` sets up Timer 0 and Timer 2 for
VBlank and leaves display DMA disabled. The observations exercise CPU
access timing under those conditions. A separate DMA-enabled probe is
needed to observe burst timing.

The MIT page-mode guide and six-byte source oracle are from the
`lynx-tests` revision in `pins.txt`. The table preserves array order and
the original allowed alternatives.
[Pinned guide](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/lynx-page-mode.md) ·
[Pinned result source](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/page-mode/main.c)

| Result index | Workload | Page mode | Predicted hex byte |
| --- | --- | --- | --- |
| 0 | NOP stream | On | `35` |
| 1 | NOP stream | Off | `41` |
| 2 | LDX immediate stream | On | `69` |
| 3 | LDX immediate stream | Off | `81` |
| 4 | LDA absolute stream | On | `74` or `75` |
| 5 | LDA absolute stream | Off | `81` |

Signed, decimal on-minus-off differences use the raw unsigned bytes as
integers before subtracting:

| Workload | Pair | Predicted difference |
| --- | --- | --- |
| NOP | result 0 minus result 1 | −12 |
| LDX immediate | result 2 minus result 3 | −24 |
| LDA absolute | result 4 minus result 5 | −13 or −12 |

Report every raw result, whether it agrees with the source set, and the
three observed differences for each profile. These are software observations
under the recorded wrapper and timing policy.
