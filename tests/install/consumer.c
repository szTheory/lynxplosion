/* An independent consumer of the installed package. It includes only the
   public header and standard C headers: everything it uses must come through
   the exported target and the package config file.

   The program pins the API version it was written against at compile time and
   asserts the same value at run time, then drives one machine through load,
   advance, digest and one snapshot save/restore. */
#include "lynxplosion.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What this consumer was written for. A compile error here means the public
   API changed and this consumer must be revisited. */
#define CONSUMER_API_VERSION 5u
_Static_assert(LYNX_API_VERSION == CONSUMER_API_VERSION,
               "consumer was written against another API version");

/* A minimal project-authored BLL: the 0x80 0x08 marker, load address 0x0200,
   total object length 12, the BS93 tag and a two-byte branch-to-self. */
static const uint8_t program[] = {
    0x80u, 0x08u, 0x02u, 0x00u, 0x00u, 0x0cu, 'B', 'S', '9', '3',
    0x80u, 0xfeu
};

/* A synthetic 66-byte .lnx: the LYNX magic, a 512-byte bank0 block size, no
   bank1, header version 1 and two (zero) data bytes. The remaining header
   bytes are zero. */
static const uint8_t lnx_image[66] = {
    'L', 'Y', 'N', 'X',
    0x00u, 0x02u, /* bank0 block size 512, little-endian */
    0x00u, 0x00u, /* bank1 block size 0 */
    0x01u, 0x00u, /* header version 1, little-endian */
};

static int fail(const char *what)
{
    fprintf(stderr, "consumer: %s\n", what);
    return 1;
}

int main(void)
{
    const size_t size = lynx_machine_size();
    const size_t align = lynx_machine_align();
    unsigned char *raw;
    uintptr_t base;
    unsigned char *aligned;
    lynx_machine *machine = NULL;
    lynx_config config;
    uint8_t digest[32];
    uint8_t restored_digest[32];
    uint8_t *snapshot;
    size_t snapshot_size = 0;
    size_t written = 0;
    uint64_t consumed = 0;
    uint64_t ticks = 0u;
    const uint64_t ticks_sentinel = 0x5a5a5a5a5a5a5a5au;
    lynx_stop_reason stop = LYNX_STOP_HALT;
    const char *build_id;
    lynx_identity identity;

    if (lynx_api_version() != LYNX_API_VERSION) {
        return fail("run-time API version differs from the header");
    }
    build_id = lynx_build_id();
    if (build_id == NULL || build_id[0] == '\0') {
        return fail("build id is empty");
    }
    if (strstr(build_id, "git=") == NULL || strstr(build_id, "cc=") == NULL) {
        return fail("build id lacks git= or cc=");
    }

    if (size == 0u || align == 0u) {
        return fail("machine geometry is empty");
    }
    raw = malloc(size + align - 1u);
    if (raw == NULL) {
        return fail("out of memory");
    }
    base = (uintptr_t)raw;
    aligned = (unsigned char *)((base + align - 1u) / align * align);

    lynx_config_default(&config);
    if (lynx_machine_init(aligned, size, &config, &machine) != LYNX_OK) {
        free(raw);
        return fail("machine init was refused");
    }
    if (machine == NULL) {
        free(raw);
        return fail("machine init published no instance");
    }

    if (lynx_load_bll(machine, program, sizeof program) != LYNX_OK) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("minimal BLL load was refused");
    }
    if (lynx_advance(machine, 10000u, &consumed, &stop) != LYNX_OK) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("advance returned an error");
    }
    if (consumed > 10000u) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("advance consumed more than its budget");
    }
    if (lynx_state_digest(machine, digest) != LYNX_OK) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("state digest was refused");
    }

    if (lynx_snapshot_size(machine, &snapshot_size) != LYNX_OK ||
        snapshot_size == 0u) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("snapshot size was refused");
    }
    snapshot = malloc(snapshot_size);
    if (snapshot == NULL) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("out of memory for the snapshot");
    }
    if (lynx_snapshot_save(machine, snapshot, snapshot_size, &written) != LYNX_OK ||
        written != snapshot_size) {
        free(snapshot);
        lynx_machine_deinit(machine);
        free(raw);
        return fail("snapshot save was refused");
    }
    if (lynx_snapshot_restore(machine, snapshot, snapshot_size) != LYNX_OK) {
        free(snapshot);
        lynx_machine_deinit(machine);
        free(raw);
        return fail("snapshot restore was refused");
    }
    free(snapshot);
    if (lynx_state_digest(machine, restored_digest) != LYNX_OK ||
        memcmp(digest, restored_digest, sizeof digest) != 0) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("restored state digest differs from the saved one");
    }

    /* Refusals leave their outputs untouched. */
    ticks = ticks_sentinel;
    if (lynx_guest_ticks(NULL, &ticks) != LYNX_ERR_ARGUMENT ||
        ticks != ticks_sentinel) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("NULL guest-ticks refusal wrote output or returned another status");
    }
    ticks = ticks_sentinel;
    if (lynx_guest_ticks(machine, &ticks) != LYNX_OK || ticks == 0u) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("guest ticks did not advance");
    }
    if (lynx_set_input(NULL, 0u) != LYNX_ERR_ARGUMENT) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("NULL input was not refused with ARGUMENT");
    }
    if (lynx_set_input(machine, 0xffffffffu) != LYNX_ERR_ARGUMENT) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("unknown input bits were not refused with ARGUMENT");
    }

    /* The zero reset vector of this unpadded image is refused: the pinned cc65
       .lnx supplies no reset vector, so no silent PC = 0 start exists. */
    if (lynx_load_lnx(machine, lnx_image, sizeof lnx_image) != LYNX_ERR_LNX_NO_ENTRY) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("zero-vector .lnx load was not refused with LNX_NO_ENTRY");
    }

    /* A full-capacity image carries its own JMP $FE00 stub and the 0xFE00
       vector at capacity-4, so it loads and reports the cart tier and
       entry. */
    const size_t lnx_capacity = 131072u;
    uint8_t *padded = calloc(64u + lnx_capacity, 1u);
    if (padded == NULL) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("out of memory for the padded .lnx image");
    }
    padded[0] = 'L';
    padded[1] = 'Y';
    padded[2] = 'N';
    padded[3] = 'X';
    padded[4] = 0x00u; /* bank0 block size 512, little-endian */
    padded[5] = 0x02u;
    padded[8] = 0x01u; /* header version 1, little-endian */
    padded[9] = 0x00u;
    padded[64u + lnx_capacity - 512u] = 0x4Cu; /* JMP $FE00 */
    padded[64u + lnx_capacity - 511u] = 0x00u;
    padded[64u + lnx_capacity - 510u] = 0xFEu;
    padded[64u + lnx_capacity - 4u] = 0x00u; /* vector 0xFE00 */
    padded[64u + lnx_capacity - 3u] = 0xFEu;
    if (lynx_load_lnx(machine, padded, 64u + lnx_capacity) != LYNX_OK) {
        free(padded);
        lynx_machine_deinit(machine);
        free(raw);
        return fail("vector-bearing .lnx load was refused");
    }
    free(padded);
    if (lynx_get_identity(machine, &identity) != LYNX_OK ||
        identity.content_format != LYNX_CONTENT_LNX ||
        identity.startup_tier != LYNX_STARTUP_CART ||
        identity.entry_addr != 0xFE00u) {
        lynx_machine_deinit(machine);
        free(raw);
        return fail("vector-bearing .lnx identity was not reported");
    }

    lynx_machine_deinit(machine);
    /* A deinitialised instance is the documented "not initialised" case. */
    if (lynx_set_input(machine, 0u) != LYNX_ERR_STATE) {
        free(raw);
        return fail("deinitialised instance was not refused with STATE");
    }
    free(raw);
    return 0;
}
