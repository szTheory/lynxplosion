/* Shared helpers for the two libFuzzer harnesses.

   Every harness is a pure function of its input: it allocates its machine,
   copies the input it needs, and frees everything before returning. Nothing
   here reads a file, a clock, an environment variable or the network, so a
   crash artifact is reproducible on any host. The helpers are static inline
   so a harness that uses only some of them stays warning-clean under -Werror. */
#ifndef LYNX_FUZZ_COMMON_H
#define LYNX_FUZZ_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "lynxplosion.h"

/* The loader's input clamp: one byte below UINT16_MAX, the largest length a
   BLL's 16-bit declared object length can describe. */
#define FUZZ_LOAD_INPUT_MAX 65534u

/* The project-authored BLL every harness runs: the 0x80 0x08 marker, load
   address 0x0200, total object length 12, the BS93 tag and a two-byte
   branch-to-self. Nothing in it is rights-bearing. */
static const uint8_t fuzz_minimal_bll[] = {
    0x80u, 0x08u, 0x02u, 0x00u, 0x00u, 0x0cu, 'B', 'S', '9', '3',
    0x80u, 0xfeu
};

typedef struct fuzz_machine {
    unsigned char *raw;
    lynx_machine *machine;
} fuzz_machine;

/* A fixed identity for both harnesses: profile, zero RAM, no seed. The timing
   policy is named by the caller because the restore harness needs the final
   format-10 policy while the load harness stays on the legacy default. */
static inline void fuzz_fixed_config(lynx_config *cfg, uint32_t timing_policy)
{
    lynx_config_default(cfg);
    cfg->profile = LYNX_PROFILE_LYNX2;
    cfg->ram_policy = LYNX_RAM_POLICY_ZERO;
    cfg->ram_seed = 0u;
    cfg->timing_policy = timing_policy;
}

/* Allocates the aligned machine memory, initialises the instance and returns
   1 on success. A failure leaves the slot empty; it is not a harness bug. */
static inline int fuzz_machine_open(fuzz_machine *slot, const lynx_config *cfg)
{
    const size_t size = lynx_machine_size();
    const size_t align = lynx_machine_align();

    slot->raw = NULL;
    slot->machine = NULL;
    if (size == 0u || align == 0u) {
        return 0;
    }
    slot->raw = (unsigned char *)malloc(size + align - 1u);
    if (slot->raw == NULL) {
        return 0;
    }
    const uintptr_t base = (uintptr_t)slot->raw;
    void *aligned = (void *)((base + align - 1u) / align * align);
    if (lynx_machine_init(aligned, size, cfg, &slot->machine) != LYNX_OK) {
        free(slot->raw);
        slot->raw = NULL;
        slot->machine = NULL;
        return 0;
    }
    return 1;
}

static inline void fuzz_machine_close(fuzz_machine *slot)
{
    if (slot->machine != NULL) {
        lynx_machine_deinit(slot->machine);
    }
    free(slot->raw);
    slot->raw = NULL;
    slot->machine = NULL;
}

/* The complete machine image, padding included. A refused restore must leave
   every byte equal to this copy. */
static inline unsigned char *fuzz_machine_bytes(const fuzz_machine *slot)
{
    const size_t size = lynx_machine_size();
    unsigned char *copy = (unsigned char *)malloc(size);
    if (copy != NULL) {
        memcpy(copy, (const void *)slot->machine, size);
    }
    return copy;
}

/* Runs a bounded guest budget in fixed slices. A non-BUDGET stop
   (UNDEFINED/UNAVAILABLE), an error or a zero-consumed tick ends the loop, so
   every accepted input executes at most slice * iterations audio/video ticks
   and no input can loop forever. */
static inline void fuzz_run_bounded(lynx_machine *m, uint64_t slice,
                                    unsigned iterations)
{
    unsigned index;
    for (index = 0u; index < iterations; index++) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_BUDGET;
        const lynx_status status = lynx_advance(m, slice, &consumed, &stop);
        if (status != LYNX_OK || stop != LYNX_STOP_BUDGET || consumed == 0u) {
            return;
        }
    }
}

#endif /* LYNX_FUZZ_COMMON_H */
