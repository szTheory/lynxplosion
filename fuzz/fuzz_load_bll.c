/* libFuzzer harness for lynx_load_bll.

   Mode: arbitrary bytes are the candidate BS93/BLL object. The harness rejects
   an empty input, copies the bytes into an owned buffer clamped to 65534 bytes
   (below UINT16_MAX), initialises a fresh machine with a fixed identity and
   zeroed RAM, and calls lynx_load_bll. Every refusal is a normal return: the
   harness never aborts on malformed input. When the load is accepted, the
   guest runs a bounded budget in fixed slices so a hostile image cannot loop
   or consume unbounded time; every documented stop reason ends the loop.
   The machine and the owned copy are freed on every path. */
#include "fuzz_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *owned;
    size_t length;
    fuzz_machine slot;
    lynx_config config;

    if (data == NULL || size == 0u) {
        return 0;
    }
    length = size > (size_t)FUZZ_LOAD_INPUT_MAX ? (size_t)FUZZ_LOAD_INPUT_MAX : size;
    owned = (uint8_t *)malloc(length);
    if (owned == NULL) {
        return 0;
    }
    memcpy(owned, data, length);

    fuzz_fixed_config(&config, LYNX_TIMING_POLICY_LEGACY_FLAT5);
    if (fuzz_machine_open(&slot, &config)) {
        if (lynx_load_bll(slot.machine, owned, length) == LYNX_OK) {
            fuzz_run_bounded(slot.machine, 4096u, 8u);
        }
        fuzz_machine_close(&slot);
    }

    free(owned);
    return 0;
}

#ifdef FUZZ_HARNESS_STATS
/* Test-only counters, compiled in by tests/gates/fuzz_smoke.cmake. The fuzz
   build never defines FUZZ_HARNESS_STATS, so the lane carries no counters. */
unsigned long long fuzz_stats_apply = 0u;
unsigned long long fuzz_stats_refused = 0u;
#endif
