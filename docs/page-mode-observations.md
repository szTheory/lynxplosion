# Headless page-mode observations

The unchanged pinned guest completed under both named CPU profiles using tier
A BS93 direct load, UART enabled, VIDEO_POLICY2 and display DMA disabled.
The harness independently detected the selected CPU, watched the source's
first SERCTL write, and observed the post-return completion byte with the
wrapper stack restored. These observations include the 256-tick software
refresh schedule. The source predictions were recorded before this execution.
[Source predictions](page-mode-predictions.md)

| Result | Workload | Page mode | Source hex | Lynx I hex | Lynx II hex |
| --- | --- | --- | --- | --- | --- |
| 0 | NOP stream | On | `35` | `36` | `35` |
| 1 | NOP stream | Off | `41` | `41` | `41` |
| 2 | LDX immediate | On | `69` | `69` | `69` |
| 3 | LDX immediate | Off | `81` | `81` | `81` |
| 4 | LDA absolute | On | `74` or `75` | `74` | `75` |
| 5 | LDA absolute | Off | `81` | `81` | `81` |

| Pair | Predicted on minus off | Lynx I | Lynx II |
| --- | --- | --- | --- |
| NOP | −12 | −11 | −12 |
| LDX immediate | −24 | −24 | −24 |
| LDA absolute | −13 or −12 | −13 | −12 |

Lynx I reached the completion watch at 806,478 guest ticks with five source
matches. Lynx II reached it at 806,511 ticks with six source matches. The
Lynx I NOP-on byte and signed pair remain a software-model disagreement.
The source assertions and expected bytes are unchanged.

The runner verifies the selected pin, source and notice, wrapper, tools,
linked labels, BLL, build record and source oracle before execution. Its raw
record has six rows, and its comparison record recomputes the three signed
pairs from those bytes. With UART disabled under VIDEO_POLICY1, the control
reaches the original `$FD8C` write and retains the observed refusal. The
fixture identifies the data as software timing evidence. Display-group
timing and physical profile qualification use separate evidence.

```sh
cmake --preset check
cmake --build --preset check
ctest --preset check --no-tests=error --output-on-failure \
  -R '^suite\.page_mode\.(observation\.(lynx1|lynx2)|controls)$'
```
