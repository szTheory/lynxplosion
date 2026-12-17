# Pinned sdoneack observations

The unchanged MIT-licensed `lynx-tests` version 1.4.9 guest runs on fresh
startup-tier A machines with the opt-in `SUZY1` policy and UART disabled.
The builder verifies the source pin, assembly, toolchain, linker symbols
and notice. The separate oracle derives 20 expected bytes from the pinned C
source. The observer confirms entry into the original `_run_tests`,
captures 20 ordered result writes, and checks the linked return and wrapper
completion before comparing the result bytes with the oracle.

| Profile | Probe / marker | Guest ticks | Source bytes matched |
| --- | --- | ---: | ---: |
| Lynx I | `01 / a1` | 162,832 | 20 / 20 |
| Lynx II | `00 / a2` | 162,852 | 20 / 20 |

Both profiles returned the following flags and IRQ counts.

| Source case | Flags | IRQ count |
| --- | --- | --- |
| ACK BEFORE | `01` | `00` |
| ACK AFTER | `01` | `00` |
| REARM ONCE | `01` | `00` |
| REARM STICKY | `07` | `00` |
| ACK VALUE | `01` | `00` |
| IRQ RESLEEP | `01` | `01` |
| IRQ PENDING | `01` | `00` |
| IDLE SLEEP | `00` | `00` |
| BUS OFF GO | `01` | `00` |
| BUS OFF SLEEP | `01` | `00` |

Before background video writes were implemented, the sprite finished
before Timer 6 could wake the CPU, so both IRQ RESLEEP bytes read `00`. The
forward literal sprite now occupies the RAM bus for its real video writes
under the existing software RAM-cycle price. The corrected one-pen decode
paints eight columns per row rather than sixteen, which halved that probe's
video-byte work. Each emitted row now pays a measured 72-tick row-start price
as well, so the probe stays busy past the early Timer 6 wake instead of
finishing first. The fixture's timer, guest logic and expected bytes are
unchanged. The narrow painter's buffer contents, nibble preservation,
clipping and in-flight grants are tested with an independent guest. The ten
handshake mutations also cover forced `SPRGO=0` cancellation, which the
pinned guest uses during error recovery.

Reproduce the comparison and controls after the usual pinned toolchain
setup and check build.

```sh
ctest --preset check --no-tests=error --output-on-failure -R '^suite[.]sdoneack[.]'
```

The verdict establishes source agreement for these software profiles and
this fixture. Physical sprite timing and broader game
compatibility remain unverified. See the [SUZY1 timing policy](bus-video-policy.md#suzy1).
