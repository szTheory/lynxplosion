/* libFuzzer harness for the strict .lnx parser and the pinned-cc65 shim.

   Mode: arbitrary bytes are the candidate `.lnx` image. The harness rejects an
   empty input, copies the bytes into an owned buffer clamped to
   64 + 524288 bytes (the largest image the loader accepts), initialises a
   fresh machine with a fixed identity and zeroed RAM, and calls
   `lynx_load_lnx`. On `LYNX_ERR_LNX_NO_ENTRY` it retries the shim loader on the
   same machine. It then opens a second fresh machine and calls
   `lynx_load_lnx_shim` unconditionally on the same copied bytes, so the
   signature validator sees arbitrary bytes even when the direct loader
   returned some other status. Every acceptance runs a bounded guest budget;
   every refusal is a normal return and the harness never aborts on malformed
   input. The machines and the owned copy are freed on every path. */
#include "fuzz_common.h"

/* 64-byte header plus the 512 KiB maximum data region. */
#define FUZZ_LNX_INPUT_MAX (64u + 524288u)

#ifdef FUZZ_HARNESS_STATS
/* Test-only counters, compiled in by tests/gates/fuzz_smoke.cmake. The fuzz
   build never defines FUZZ_HARNESS_STATS, so the lane carries no counters. */
unsigned long long fuzz_stats_apply = 0u;
unsigned long long fuzz_stats_refused = 0u;
#define FUZZ_COUNT(apply, refused) \
    do { fuzz_stats_apply += (apply); fuzz_stats_refused += (refused); } while (0)
#else
#define FUZZ_COUNT(apply, refused) do { (void)(apply); (void)(refused); } while (0)
#endif

/* Runs a bounded budget after an accepted load and records the outcome. */
static void accept(fuzz_machine *slot)
{
    FUZZ_COUNT(1u, 0u);
    fuzz_run_bounded(slot->machine, 4096u, 8u);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *owned;
    size_t length;
    lynx_config config;
    fuzz_machine slot;
    fuzz_machine shim_slot;
    lynx_status status;

    if (data == NULL || size == 0u) {
        return 0;
    }
    length = size > (size_t)FUZZ_LNX_INPUT_MAX ? (size_t)FUZZ_LNX_INPUT_MAX : size;
    owned = (uint8_t *)malloc(length);
    if (owned == NULL) {
        return 0;
    }
    memcpy(owned, data, length);

    fuzz_fixed_config(&config, LYNX_TIMING_POLICY_VIDEO_POLICY1);

    /* Same-machine path: the direct loader first, then the shim only when the
       direct loader found no cart reset vector. */
    if (fuzz_machine_open(&slot, &config)) {
        status = lynx_load_lnx(slot.machine, owned, length);
        if (status == LYNX_OK) {
            accept(&slot);
        } else {
            FUZZ_COUNT(0u, 1u);
            if (status == LYNX_ERR_LNX_NO_ENTRY) {
                if (lynx_load_lnx_shim(slot.machine, owned, length) == LYNX_OK) {
                    accept(&slot);
                } else {
                    FUZZ_COUNT(0u, 1u);
                }
            }
        }
        fuzz_machine_close(&slot);
    }

    /* Fresh-machine path: the shim validator sees arbitrary bytes even when the
       direct loader returned a status other than LYNX_ERR_LNX_NO_ENTRY. */
    if (fuzz_machine_open(&shim_slot, &config)) {
        if (lynx_load_lnx_shim(shim_slot.machine, owned, length) == LYNX_OK) {
            accept(&shim_slot);
        } else {
            FUZZ_COUNT(0u, 1u);
        }
        fuzz_machine_close(&shim_slot);
    }

    free(owned);
    return 0;
}
