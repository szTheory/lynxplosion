# Video and input copied-source fault evidence

The controls in `tests/video/fault_controls.cmake` mutate a unique anchor in a
nonce-owned copy of the current core source. They never modify production
source. Each child is built from the copied current sources with the strict C17
warnings and AddressSanitizer/UndefinedBehaviorSanitizer settings, then run
against the independently named API probe. A control passes only when the
mutant exits exactly 1 at its one intended assertion and fresh clean API
processes pass before and after it. Successful scratch is removed after
containment and owner-marker checks; failures retain their scratch for review.

## Phase 5 video controls

All three ran with profile `none` and timing policy `video_policy1`. On the
final combined eight-control verification, the generated build identity
source SHA-256 was
`fa4f95ef55dac0cfe9ae5c0c79a836f8ed15e5e78e4150e879949d7e32288688`, and the
isolated strict sanitizer CMake configuration SHA-256 was
`948bb3b7977335f3418e261625bdfda7739df6e596c65f80bbddfb87a5a42b42`.

| CTest control | Copied source change | Intended assertion | Clean / mutant source SHA-256 | Mutant binary SHA-256 | CTest time |
| --- | --- | --- | --- | --- | ---: |
| `video.fault.dma_cost_zero` | `video->dma_busy_until = tick + VIDEO_DMA_TICKS` becomes `video->dma_busy_until = tick` | `video.fault.dma-cost-holds-cpu-until-release` | `83f2a82bfb547726b21dcc927afed056512dcc671ded50b39c5674b04b480eff` / `6b5dd9140dfd652afeae3dc9c00c53ba759ca9845f68d8e4bcec22b85c459f60` | `be7c6353f15c277dc1d70e9cb8f169706435e0a52342846b4a5e75dd19e8ce8b` | 5.03 s |
| `video.fault.dma_request_omitted` | `lynx__video_next_dma` reports no active-row request | `video.fault.active-row-receives-video-ram-grant` | `83f2a82bfb547726b21dcc927afed056512dcc671ded50b39c5674b04b480eff` / `25334f3297c54668fa0386086b922853de57c6c943a9d4ff1cdd4051febf7c2e` | `bd87cf9d8201fa71b7b155426071bbff4681083ce5d44d7511eb326ade0cb6a2` | 3.35 s |
| `video.fault.palette_boundary` | The first captured row skips its palette snapshot | `video.fault.palette-row-boundary-late` | `83f2a82bfb547726b21dcc927afed056512dcc671ded50b39c5674b04b480eff` / `9fa1cc3546129dde8e4f3cc947372bebd46b2c2a79af2552e3e4a44c43cb6ae9` | `a99c8c490e85ec70fb3ec2665ee5259d739b5cdb780fd13385a65c9d7401a2e4` | 3.51 s |

The DMA-cost probe compares the complete raw pixel, palette, and line-timestamp
buffers against the expected frame, so the timing-only mutation leaves raw
output unchanged. The request probe also asserts that an idle video state has
no DMA request. Existing `api.video_bus_edges` and `api.palette_boundary`
regressions passed, covering the established tie-order and boundary controls.
An absent `FAULT_ID` was rejected as required, and an unknown selector was
rejected before any scratch was created.

## Remaining evidence scope

## Phase 5 input controls

The five controls below also use profile `none` and timing policy
`video_policy1`, with the same final build identity and isolated strict
sanitizer configuration SHA-256 listed above.

| CTest control | Copied source change | Intended assertion | Clean / mutant source SHA-256 | Mutant binary SHA-256 | CTest time |
| --- | --- | --- | --- | --- | ---: |
| `input.fault.a_b_swapped` | Swap logical A and B register bits | `input.fault.a-b-register-mismatch` | `4cc4a2c6307bcca2ebb7885b6b693e432b52ed096ff30dcfba785c7f9456ae20` / `bb9fc394685a74c7f208e9f1cba76efc3c4278f3c64946b3c006172c8187945b` | `9715fc017769d36168db76981471c1365c99180cf7433a484493bd1c7c7db5ea` | 5.03 s |
| `input.fault.option1_option2_swapped` | Swap Option 1 and Option 2 register bits | `input.fault.option-register-mismatch` | `4cc4a2c6307bcca2ebb7885b6b693e432b52ed096ff30dcfba785c7f9456ae20` / `68723352e05492b7bf33763a18d13ac688624b17073d2acd385c1e0b85de417f` | `822bf9224243f1a1dbc25af4a9d73995a2c2f19bcad1527d71debc33b84bca16` | 4.96 s |
| `input.fault.pause_register` | Make the Pause switch register stay clear | `input.fault.pause-register-mismatch` | `4cc4a2c6307bcca2ebb7885b6b693e432b52ed096ff30dcfba785c7f9456ae20` / `a5efcc01f5bd9085d470723e8c4bf63adba350ecd57f399d7f3e9659154c677e` | `9aaf589a1391a45cd201dac99b8054d8505e0c1955fff698727f8d705f5fda70` | 3.43 s |
| `input.fault.orientation` | Reverse the guest Lefthand direction branch | `input.fault.lefthand-direction-mismatch` | `4cc4a2c6307bcca2ebb7885b6b693e432b52ed096ff30dcfba785c7f9456ae20` / `85bec6ec489227af1e3f700ec1f4da10c42dec3bda4d1da7fc8207386ea56d4b` | `a300ae93ad6c63157d1aeb65e673cf54c26071baf81cec4c907e73a1cf001d4b` | 4.88 s |
| `input.fault.edge_late` | Delay selected joystick/switch CPU grants by one guest tick | `input.fault.sample-edge-at-guest-tick` | `0634eb1878cf58d77c311fef7e4370eb4b2403652d7d604bbb965e1131d6118f` / `7800b5a055da5f8a463da7b34712b106aae0f347a99687f4e22e41652c85c273` | `1134586e1d969fce1c271a21e3c205fe186a39176b454d46ff67ebcc457511aa` | 3.36 s |

Each input probe drives the real guest bus through a pressed read and a later
released read. The sample-edge probe sets the logical A level at the predicted
guest request tick and checks that the next CPU grant is exactly five policy
ticks later; the one-tick mutant fails that named assertion. The orientation
control now mutates the corrected clean line
`if (video->lefthand == 0u) {` to the reverse branch. Existing
`api.input_bits`, `api.input_orientation`, and `api.input_edges` remain the
independent logical-table, handedness, and T-1/T/T+1 edge regressions.

All eight controls passed in 8.40 seconds of CTest wall time on the final
combined run after the d-pad correction. Together they establish only the Phase
5 device-fault slice of EVD-05; the requirement remains partial for the Phase 6
audio obligation. EVD-02 and CON-01 remain pending where their later obligations
apply.
