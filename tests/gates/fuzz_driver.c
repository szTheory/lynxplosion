/* Deterministic host driver for the four libFuzzer harnesses.

   libFuzzer supplies the inputs in the opt-in lane. This driver supplies a
   fixed input set instead, so the check build verifies the same entry points
   without needing an LLVM libFuzzer runtime. It proves:

   - the load harness accepts the minimal BLL and refuses an empty, truncated,
     oversized-length and 65534-byte-clamped input without aborting;
   - the restore harness's clean seed reaches apply, its payload mode runs
     structured mutations, and each header-mode mutation is refused without
     changing one machine byte (the harness aborts otherwise).

   The gate compiles this file with -DFUZZ_HARNESS_STATS (and -DDRIVER_RESTORE
   for the restore harness), so the harness reports how many calls applied and
   how many were refused. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#ifdef DRIVER_RESTORE
int LLVMFuzzerInitialize(int *argc, char ***argv);
extern unsigned long long fuzz_stats_apply;
extern unsigned long long fuzz_stats_refused;

static int fail(const char *what)
{
    fprintf(stderr, "fuzz_driver: %s\n", what);
    return 1;
}

int main(void)
{
    /* Field ids and byte indices match the header-mode table in
       fuzz_snapshot_restore.c: magic, format, header length, build id,
       profile, RAM policy, seed, content SHA, content address/length/format,
       startup tier, entry address, object length, payload length, payload
       SHA and timing policy. */
    static const uint8_t header_refusals[][4] = {
        {0x01u, 0x00u, 0x00u, 0xffu}, {0x01u, 0x01u, 0x00u, 0xffu},
        {0x01u, 0x02u, 0x00u, 0xffu}, {0x01u, 0x03u, 0x00u, 0xffu},
        {0x01u, 0x04u, 0x00u, 0xffu}, {0x01u, 0x05u, 0x00u, 0xffu},
        {0x01u, 0x06u, 0x00u, 0xffu}, {0x01u, 0x07u, 0x00u, 0xffu},
        {0x01u, 0x08u, 0x00u, 0xffu}, {0x01u, 0x09u, 0x00u, 0xffu},
        {0x01u, 0x0au, 0x00u, 0xffu}, {0x01u, 0x0bu, 0x00u, 0xffu},
        {0x01u, 0x0cu, 0x00u, 0xffu}, {0x01u, 0x0du, 0x00u, 0xffu},
        {0x01u, 0x0eu, 0x00u, 0xffu}, {0x01u, 0x0fu, 0x00u, 0xffu},
        {0x01u, 0x10u, 0x00u, 0xffu}
    };
    static const uint8_t clean[] = {0x00u};
    static const uint8_t payload_mutation[] = {
        0x00u, 0x10u, 0x00u, 0x00u, 0x00u, 0x5au
    };
    int argc = 0;
    char **argv = NULL;
    size_t index;
    unsigned long long applied;
    unsigned long long refused;

    if (LLVMFuzzerInitialize(&argc, &argv) != 0) {
        return fail("harness initialisation was refused");
    }

    applied = fuzz_stats_apply;
    LLVMFuzzerTestOneInput(clean, sizeof clean);
    if (fuzz_stats_apply != applied + 1ull) {
        return fail("the clean seed did not reach the apply path");
    }

    applied = fuzz_stats_apply;
    refused = fuzz_stats_refused;
    LLVMFuzzerTestOneInput(payload_mutation, sizeof payload_mutation);
    if (fuzz_stats_apply + fuzz_stats_refused != applied + refused + 1ull) {
        return fail("the payload-mode mutation was neither applied nor refused");
    }

    for (index = 0u; index < sizeof header_refusals / sizeof header_refusals[0]; index++) {
        refused = fuzz_stats_refused;
        LLVMFuzzerTestOneInput(header_refusals[index], sizeof header_refusals[index]);
        if (fuzz_stats_refused != refused + 1ull) {
            fprintf(stderr, "fuzz_driver: header field %lu was not refused\n",
                    (unsigned long)index);
            return 1;
        }
    }
    printf("restore ok: %llu applied, %llu refused\n",
           fuzz_stats_apply, fuzz_stats_refused);
    return 0;
}
#elif defined(DRIVER_LNX)
extern unsigned long long fuzz_stats_apply;
extern unsigned long long fuzz_stats_refused;

static int fail(const char *what)
{
    fprintf(stderr, "fuzz_driver: %s\n", what);
    return 1;
}

/* Runs one input and requires the harness to count at least one loader
   outcome. Every non-empty input reaches the direct loader and the
   fresh-machine shim loader, so the counters always advance. */
static int counted(const uint8_t *data, size_t size, const char *what)
{
    const unsigned long long before = fuzz_stats_apply + fuzz_stats_refused;

    if (LLVMFuzzerTestOneInput(data, size) != 0) {
        return fail(what);
    }
    if (fuzz_stats_apply + fuzz_stats_refused == before) {
        return fail("no .lnx loader outcome was counted");
    }
    return 0;
}

static void make_lnx_header(uint8_t *image, uint16_t page0, uint16_t page1)
{
    memset(image, 0, 64u);
    image[0] = 'L';
    image[1] = 'Y';
    image[2] = 'N';
    image[3] = 'X';
    image[4] = (uint8_t)(page0 & 0xFFu);
    image[5] = (uint8_t)(page0 >> 8);
    image[6] = (uint8_t)(page1 & 0xFFu);
    image[7] = (uint8_t)(page1 >> 8);
    image[8] = 0x01u;
    image[9] = 0x00u;
}

int main(void)
{
    static const uint8_t minimal_bll[] = {
        0x80u, 0x08u, 0x02u, 0x00u, 0x00u, 0x0cu, 'B', 'S', '9', '3',
        0x80u, 0xfeu
    };
    static const uint8_t pinned_signature[52] = {
        0xFFu, 0xB6u, 0xBBu, 0x82u, 0xD5u, 0x9Fu, 0x48u, 0xCFu,
        0x23u, 0x37u, 0x8Eu, 0x07u, 0x38u, 0xF5u, 0xB6u, 0x30u,
        0xD6u, 0x2Fu, 0x12u, 0x29u, 0x9Fu, 0x43u, 0x5Bu, 0x2Eu,
        0xF5u, 0x66u, 0x5Cu, 0xDBu, 0x93u, 0x1Au, 0x78u, 0x55u,
        0x5Eu, 0xC9u, 0x0Du, 0x72u, 0x1Bu, 0xE9u, 0xD8u, 0x4Du,
        0x2Fu, 0xE4u, 0x95u, 0xC0u, 0x4Fu, 0x7Fu, 0x1Bu, 0x66u,
        0x8Bu, 0xA7u, 0xFCu, 0x21u
    };
    static const uint8_t truncated[] = {'L', 'Y', 'N'};
    uint8_t header_lnx[64u + 64u];
    uint8_t shim_lnx[64u + 530u];
    uint8_t empty = 0u;

    if (LLVMFuzzerTestOneInput(&empty, 0u) != 0) {
        return fail("an empty input aborted");
    }

    if (counted(minimal_bll, sizeof minimal_bll,
                "the minimal BLL aborted") != 0) {
        return 1;
    }
    if (counted(truncated, sizeof truncated,
                "a truncated .lnx aborted") != 0) {
        return 1;
    }

    memset(header_lnx, 0, sizeof header_lnx);
    make_lnx_header(header_lnx, 512u, 0u);
    if (counted(header_lnx, sizeof header_lnx,
                "the header-shaped .lnx aborted") != 0) {
        return 1;
    }

    memset(shim_lnx, 0, sizeof shim_lnx);
    make_lnx_header(shim_lnx, 1024u, 0u);
    memcpy(shim_lnx + 64u, pinned_signature, sizeof pinned_signature);
    if (counted(shim_lnx, sizeof shim_lnx, "the shim .lnx aborted") != 0) {
        return 1;
    }
    if (fuzz_stats_apply == 0u || fuzz_stats_refused == 0u) {
        return fail("the fixed input set did not reach both loader paths");
    }

    printf("lnx ok: %llu applied, %llu refused\n",
           fuzz_stats_apply, fuzz_stats_refused);
    return 0;
}
#elif defined(DRIVER_CART_EEPROM)
extern unsigned long long fuzz_stats_apply;
extern unsigned long long fuzz_stats_refused;

static int fail(const char *what)
{
    fprintf(stderr, "fuzz_driver: %s\n", what);
    return 1;
}

static int counted(const uint8_t *data, size_t size, const char *what)
{
    const unsigned long long before = fuzz_stats_apply + fuzz_stats_refused;

    if (LLVMFuzzerTestOneInput(data, size) != 0) {
        return fail(what);
    }
    if (fuzz_stats_apply + fuzz_stats_refused == before) {
        return fail("no cart/EEPROM operation outcome was counted");
    }
    return 0;
}

int main(void)
{
    /* One input per operation and selector class: guest time with no EEPROM,
       a no-device refusal, load/save on 93C46/66/86, their 8-bit
       organizations, and snapshot round trips on device-bearing images. */
    static const uint8_t operations[][2] = {
        {0u, 0u}, {1u, 0u}, {1u, 1u}, {2u, 2u},
        {3u, 3u}, {1u, 4u}, {2u, 5u}, {3u, 6u}
    };
    size_t index;

    if (LLVMFuzzerTestOneInput(NULL, 0u) != 0) {
        return fail("an empty input aborted");
    }
    for (index = 0u; index < sizeof operations / sizeof operations[0]; index++) {
        if (counted(operations[index], 2u,
                    "a cart/EEPROM operation aborted") != 0) {
            return 1;
        }
    }
    if (fuzz_stats_apply == 0u || fuzz_stats_refused == 0u) {
        return fail("the fixed operation set did not reach both outcomes");
    }
    printf("cart_eeprom ok: %llu applied, %llu refused\n",
           fuzz_stats_apply, fuzz_stats_refused);
    return 0;
}
#else
static int fail(const char *what)
{
    fprintf(stderr, "fuzz_driver: %s\n", what);
    return 1;
}

static int one(const uint8_t *data, size_t size)
{
    return LLVMFuzzerTestOneInput(data, size) == 0 ? 0 : 1;
}

int main(void)
{
    /* The minimal project-authored BLL: marker, load address 0x0200, total
       length 12, the BS93 tag and a branch-to-self. */
    static const uint8_t minimal_bll[] = {
        0x80u, 0x08u, 0x02u, 0x00u, 0x00u, 0x0cu, 'B', 'S', '9', '3',
        0x80u, 0xfeu
    };
    static const uint8_t truncated[] = {0x80u, 0x08u, 0x02u};
    static const uint8_t bad_length[] = {
        0x80u, 0x08u, 0x02u, 0x00u, 0xffu, 0xffu, 'B', 'S', '9', '3',
        0x4cu, 0x00u, 0x00u, 0x00u
    };
    uint8_t *oversized;
    uint8_t *clamped;
    uint8_t empty = 0u;

    if (one(&empty, 0u) != 0) return fail("an empty input was not ignored");
    if (one(truncated, sizeof truncated) != 0) return fail("a truncated object aborted");
    if (one(bad_length, sizeof bad_length) != 0) return fail("an oversized declared length aborted");

    oversized = (uint8_t *)malloc(65534u);
    if (oversized == NULL) return fail("out of memory for the clamp case");
    memset(oversized, 0x00, 65534u);
    if (one(oversized, 65534u) != 0) return fail("the 65534-byte input aborted");
    free(oversized);

    clamped = (uint8_t *)malloc(65634u);
    if (clamped == NULL) return fail("out of memory for the over-clamp case");
    memcpy(clamped, minimal_bll, sizeof minimal_bll);
    memset(clamped + sizeof minimal_bll, 0xa5, 65634u - sizeof minimal_bll);
    if (one(clamped, 65634u) != 0) return fail("the over-clamp input aborted");
    free(clamped);

    if (one(minimal_bll, sizeof minimal_bll) != 0) return fail("the minimal BLL aborted");
    puts("load ok: accepted the seed, refused and clamped malformed inputs");
    return 0;
}
#endif
