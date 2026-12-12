# UART timing predictions before the enabled run

The independent inputs are the Epyx baud formula and the pinned `uart3`
suite description. The comparison target is the separate `uart` result
array. All suite inputs use the MIT revision recorded in `pins.txt`.
The planned observations use direct load on both `lynx1` and `lynx2`.
[Epyx UART chapter](https://www.monlynx.de/lynx/lynx8a.html) ·
[Pinned suite descriptions](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/README.md#uart3)

## Idle start and echo

Use an 11-bit frame. The `uart3` text describes an idle echo about one
bit later than a frame alone, and one bit before TXEMPTY. A nominal
interpretation is a two-bit idle write-to-start delay, echo at the end of
the tenth transmitted bit, and TXEMPTY after the eleventh transmitted bit.
This places TXRDY at 2 bit times, the echo at 12, and TXEMPTY at 13 after
an idle write. These are unverified suite-described stage choices. The
primary reference does not establish the idle delay or echo stage.

For a Timer 4 backup of `N` at the one-microsecond source, a bit spans
`8 × (N + 1) × 16` master ticks. Timer 6 runs on the 1,024-tick grid.
From the Timer 6 enable write to the measured SERDAT write, the
instructions cost 30 ticks on the flat-five policy. For the phase-only
prediction, count the one-microsecond Timer 4 source from the nominal write
edge and bound Timer 6 phase over its full 1,024-tick grid. For a transition
`D` master ticks after the write, the nominal count is either
`floor((D + 30) / 1024)` or `ceil((D + 30) / 1024)`.
This counting approximation omits readiness-versus-DONE poll ordering,
asynchronous divider alignment, and a pending Timer 6 status at enable.
Keep those as separate timing effects in later comparisons rather than
changing the source array.
[Pinned idle TXEMPTY and TXRDY assembly](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/uart/tests.s)

| UART row | Backup | Bit ticks | Predicted hex set | Source hex set |
| --- | ---: | ---: | --- | --- |
| 0, idle TXEMPTY | 12 | 1664 | `15`, `16` | `14`, `15` |
| 1, idle TXEMPTY | 51 | 6656 | `54`, `55` | `53`, `54` |
| 2, idle TXEMPTY | 103 | 13312 | `a9`, `aa` | `a9`, `aa` |
| 3, idle TXEMPTY | 1 | 256 | `03`, `04` | `03`, `04` |
| 4, idle TXRDY | 12 | 1664 | `03`, `04` | `02`, `03`, `04` |
| 5, idle TXRDY | 51 | 6656 | `0d`, `0e` | `0d`, `0e` |
| 6, idle TXRDY | 103 | 13312 | `1a`, `1b` | `1a`, `1b` |
| 7, idle TXRDY | 1 | 256 | `00`, `01` | `01`, `02` |

The nominal phase-only model predicts the exact source sets for four of
the eight rows and overlaps the others. It therefore does not yet explain
the complete source ranges. Test the software observation against the
unchanged source sets and report where the stage prediction and observation
differ. The remaining source comparisons include pipeline, IRQ and break
release cases plus the pinned result extent. Their exact allowed values
come from the source array. This pre-run prediction covers the idle family.
[Pinned UART result source](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/uart/main.c)

The `uart2` and `uart3` source tests separately describe sticky errors,
holding-byte replacement, parity changes, break release, IRQ re-latch and
the shared-line echo. Keep observed ninth bits, receive errors and hold
behavior separate from any derived time. Treat assembly debug values as
observations unless the source provides an explicit comparison.
