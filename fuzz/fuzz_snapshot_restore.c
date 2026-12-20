/* Structure-aware libFuzzer harness for lynx_snapshot_restore (HOST-06).

   A raw-byte fuzzer never reaches the apply path: restore validates the exact
   length, magic, format, build id, identity, payload length and payload SHA
   before it applies anything (core/snapshot.c). This harness therefore seeds
   from a real lynx_snapshot_save of the final v2 format-10 snapshot and offers
   two input-selected modes:

   Mode 0 (payload): copy the seed, mutate input-selected bytes inside the
   payload only, rebuild every header identity field from a fresh machine and
   recompute the payload SHA over the mutated payload with core/sha256.h. An
   input that still satisfies the field checks reaches apply.

   Mode 1 (header): copy the seed and mutate one selected header field (magic,
   format, header length, build id, profile, RAM policy, seed, content
   SHA/address/length/format, startup tier, entry address, object length,
   payload length, payload SHA or timing policy) to exercise the version and
   identity refusals.

   Every refusal must leave the whole machine byte-identical, padding
   included; the harness aborts on the first difference. Initialisation also
   self-checks that the untouched seed, with identity and SHA rebuilt, still
   restores and digests equal, and stops with a layout-drift message if the
   documented 256-byte header or 78472-byte format-10 payload moved.

   The harness reads no file, clock, environment or network. */
#include <stdio.h>

#include "fuzz_common.h"
#include "sha256.h"

#define FUZZ_HEADER_LEN 256u
#define FUZZ_PAYLOAD_LEN 78472u
#define FUZZ_PAYLOAD_SHA_OFFSET 220u
#define FUZZ_FORMAT_SUZY 10u
#define FUZZ_SNAPSHOT_MAX (FUZZ_HEADER_LEN + FUZZ_PAYLOAD_LEN)
#define FUZZ_PAYLOAD_MUTATION_LIMIT 32u

/* Header field offsets, mirrored from core/snapshot.c. */
enum {
    OFF_MAGIC = 0,
    OFF_FORMAT = 8,
    OFF_HEADER_LEN = 12,
    OFF_BUILD_ID = 16,
    OFF_PROFILE = 144,
    OFF_POLICY = 148,
    OFF_SEED = 152,
    OFF_CONTENT_SHA = 160,
    OFF_CONTENT_ADDR = 192,
    OFF_CONTENT_LEN = 196,
    OFF_CONTENT_FORMAT = 200,
    OFF_STARTUP_TIER = 204,
    OFF_ENTRY_ADDR = 208,
    OFF_OBJECT_LEN = 212,
    OFF_PAYLOAD_LEN = 216,
    OFF_PAYLOAD_SHA = 220,
    OFF_TIMING_POLICY = 252
};

typedef struct fuzz_field {
    uint32_t offset;
    uint32_t length;
} fuzz_field;

/* Every mutable header field, in input-field-id order. */
static const fuzz_field fuzz_fields[] = {
    {OFF_MAGIC, 8u},          {OFF_FORMAT, 4u},        {OFF_HEADER_LEN, 4u},
    {OFF_BUILD_ID, 128u},     {OFF_PROFILE, 4u},       {OFF_POLICY, 4u},
    {OFF_SEED, 8u},           {OFF_CONTENT_SHA, 32u},  {OFF_CONTENT_ADDR, 4u},
    {OFF_CONTENT_LEN, 4u},    {OFF_CONTENT_FORMAT, 4u}, {OFF_STARTUP_TIER, 4u},
    {OFF_ENTRY_ADDR, 4u},     {OFF_OBJECT_LEN, 4u},    {OFF_PAYLOAD_LEN, 4u},
    {OFF_PAYLOAD_SHA, 32u},   {OFF_TIMING_POLICY, 4u}
};

#ifdef FUZZ_HARNESS_STATS
/* Test-only counters, compiled in by tests/gates/fuzz_smoke.cmake. */
unsigned long long fuzz_stats_apply = 0u;
unsigned long long fuzz_stats_refused = 0u;
#define FUZZ_COUNT(apply, refused) \
    do { fuzz_stats_apply += (apply); fuzz_stats_refused += (refused); } while (0)
#else
#define FUZZ_COUNT(apply, refused) do { (void)(apply); (void)(refused); } while (0)
#endif

static uint8_t fuzz_reference[FUZZ_SNAPSHOT_MAX];
static size_t fuzz_seed_size = 0u;
static size_t fuzz_machine_bytes_count = 0u;

static uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void layout_drift(const char *what)
{
    fprintf(stderr, "fuzz_snapshot_restore: layout drift: %s\n", what);
    exit(1);
}

/* Rebuilds every header identity field from the fresh reference save and
   recomputes the payload SHA over the (possibly mutated) payload. */
static void rebuild_identity(uint8_t *blob)
{
    lynx__sha256 hash;
    uint8_t digest[32];

    memcpy(blob + OFF_MAGIC, fuzz_reference + OFF_MAGIC, 8u);
    memcpy(blob + OFF_FORMAT, fuzz_reference + OFF_FORMAT, 4u);
    memcpy(blob + OFF_HEADER_LEN, fuzz_reference + OFF_HEADER_LEN, 4u);
    memcpy(blob + OFF_BUILD_ID, fuzz_reference + OFF_BUILD_ID, 128u);
    memcpy(blob + OFF_PROFILE, fuzz_reference + OFF_PROFILE, 4u);
    memcpy(blob + OFF_POLICY, fuzz_reference + OFF_POLICY, 4u);
    memcpy(blob + OFF_SEED, fuzz_reference + OFF_SEED, 8u);
    memcpy(blob + OFF_CONTENT_SHA, fuzz_reference + OFF_CONTENT_SHA, 32u);
    memcpy(blob + OFF_CONTENT_ADDR, fuzz_reference + OFF_CONTENT_ADDR, 4u);
    memcpy(blob + OFF_CONTENT_LEN, fuzz_reference + OFF_CONTENT_LEN, 4u);
    memcpy(blob + OFF_CONTENT_FORMAT, fuzz_reference + OFF_CONTENT_FORMAT, 4u);
    memcpy(blob + OFF_STARTUP_TIER, fuzz_reference + OFF_STARTUP_TIER, 4u);
    memcpy(blob + OFF_ENTRY_ADDR, fuzz_reference + OFF_ENTRY_ADDR, 4u);
    memcpy(blob + OFF_OBJECT_LEN, fuzz_reference + OFF_OBJECT_LEN, 4u);
    memcpy(blob + OFF_PAYLOAD_LEN, fuzz_reference + OFF_PAYLOAD_LEN, 4u);
    memcpy(blob + OFF_TIMING_POLICY, fuzz_reference + OFF_TIMING_POLICY, 4u);

    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, blob + FUZZ_HEADER_LEN, FUZZ_PAYLOAD_LEN);
    lynx__sha256_final(&hash, digest);
    memcpy(blob + OFF_PAYLOAD_SHA, digest, sizeof digest);
}

/* Loads the seed BLL into a fresh machine, restores blob and accounts for the
   outcome. A refusal must leave every machine byte unchanged. */
static void restore_once(const uint8_t *blob)
{
    fuzz_machine target;
    lynx_config config;
    unsigned char *before;
    lynx_status status;

    fuzz_fixed_config(&config, LYNX_TIMING_POLICY_SUZY1);
    if (!fuzz_machine_open(&target, &config)) {
        return; /* allocation/init failure is a host condition, not a finding */
    }
    if (lynx_load_bll(target.machine, fuzz_minimal_bll,
                      sizeof fuzz_minimal_bll) != LYNX_OK) {
        fuzz_machine_close(&target);
        layout_drift("the seed BLL did not load into a restore target");
    }
    before = fuzz_machine_bytes(&target);
    status = lynx_snapshot_restore(target.machine, blob, fuzz_seed_size);
    if (status == LYNX_OK) {
        FUZZ_COUNT(1u, 0u);
        fuzz_run_bounded(target.machine, 2048u, 4u);
    } else {
        if (before == NULL ||
            memcmp(before, (const void *)target.machine, fuzz_machine_bytes_count) != 0) {
            fprintf(stderr,
                    "fuzz_snapshot_restore: a refused restore (status %u) changed machine bytes\n",
                    (unsigned)status);
            abort();
        }
        FUZZ_COUNT(0u, 1u);
    }
    free(before);
    fuzz_machine_close(&target);
}

static void payload_mode(const uint8_t *data, size_t size)
{
    uint8_t blob[FUZZ_SNAPSHOT_MAX];
    size_t index;
    size_t limit = size > FUZZ_PAYLOAD_MUTATION_LIMIT ? FUZZ_PAYLOAD_MUTATION_LIMIT : size;

    memcpy(blob, fuzz_reference, fuzz_seed_size);
    /* Pair adjacent bytes into a bounded payload offset, then flip that byte
       with a non-zero mask so every mutation changes the payload. */
    for (index = 1u; index < limit; index++) {
        const uint32_t offset =
            (((uint32_t)data[index] << 8) | (uint32_t)data[index - 1u]) % FUZZ_PAYLOAD_LEN;
        const uint8_t mask = (uint8_t)(data[index] | 1u);
        blob[FUZZ_HEADER_LEN + offset] ^= mask;
    }
    rebuild_identity(blob);
    restore_once(blob);
}

static void header_mode(const uint8_t *data, size_t size)
{
    uint8_t blob[FUZZ_SNAPSHOT_MAX];
    const size_t field_count = sizeof fuzz_fields / sizeof fuzz_fields[0];
    const fuzz_field *field;
    size_t field_index;
    size_t byte_index;
    uint8_t mask;

    memcpy(blob, fuzz_reference, fuzz_seed_size);
    field_index = size > 1u ? (size_t)data[1] % field_count : 0u;
    field = &fuzz_fields[field_index];
    byte_index = size > 2u ? (size_t)data[2] % field->length : 0u;
    mask = size > 3u ? data[3] : 0xffu;
    if (mask == 0u) {
        mask = 0xffu;
    }
    blob[field->offset + byte_index] ^= mask;
    restore_once(blob);
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    fuzz_machine source;
    fuzz_machine target;
    lynx_config config;
    uint8_t want[32];
    uint8_t got[32];
    uint8_t blob[FUZZ_SNAPSHOT_MAX];
    size_t written = 0u;

    (void)argc;
    (void)argv;

    fuzz_machine_bytes_count = lynx_machine_size();
    if (fuzz_machine_bytes_count == 0u) {
        layout_drift("lynx_machine_size returned zero");
    }

    fuzz_fixed_config(&config, LYNX_TIMING_POLICY_SUZY1);
    if (!fuzz_machine_open(&source, &config) ||
        lynx_load_bll(source.machine, fuzz_minimal_bll,
                      sizeof fuzz_minimal_bll) != LYNX_OK) {
        return 1;
    }
    if (lynx_snapshot_size(source.machine, &fuzz_seed_size) != LYNX_OK ||
        fuzz_seed_size != FUZZ_SNAPSHOT_MAX) {
        fuzz_machine_close(&source);
        layout_drift("the format-10 snapshot is not 256 + 78472 bytes");
    }
    if (lynx_snapshot_save(source.machine, fuzz_reference, sizeof fuzz_reference,
                           &written) != LYNX_OK ||
        written != fuzz_seed_size) {
        fuzz_machine_close(&source);
        layout_drift("the seed snapshot did not save to its declared size");
    }
    if (read_u32(fuzz_reference + OFF_FORMAT) != FUZZ_FORMAT_SUZY ||
        read_u32(fuzz_reference + OFF_HEADER_LEN) != FUZZ_HEADER_LEN ||
        read_u32(fuzz_reference + OFF_PAYLOAD_LEN) != FUZZ_PAYLOAD_LEN ||
        memcmp(fuzz_reference + OFF_MAGIC, "LYNXSNAP", 8u) != 0) {
        fuzz_machine_close(&source);
        layout_drift("the seed header does not match the documented format 10");
    }
    if (lynx_state_digest(source.machine, want) != LYNX_OK) {
        fuzz_machine_close(&source);
        layout_drift("the seed machine digest was refused");
    }

    /* Self-check: the untouched seed, with identity and SHA rebuilt from a
       second fresh machine, must restore and reach the same digest. */
    memcpy(blob, fuzz_reference, fuzz_seed_size);
    rebuild_identity(blob);
    if (!fuzz_machine_open(&target, &config) ||
        lynx_load_bll(target.machine, fuzz_minimal_bll,
                      sizeof fuzz_minimal_bll) != LYNX_OK) {
        fuzz_machine_close(&source);
        return 1;
    }
    if (lynx_snapshot_restore(target.machine, blob, fuzz_seed_size) != LYNX_OK ||
        lynx_state_digest(target.machine, got) != LYNX_OK ||
        memcmp(want, got, sizeof want) != 0) {
        fuzz_machine_close(&target);
        fuzz_machine_close(&source);
        layout_drift("the rebuilt seed did not restore to the source digest");
    }
    fuzz_machine_close(&target);
    fuzz_machine_close(&source);
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (data == NULL || size == 0u) {
        return 0;
    }
    if ((data[0] & 1u) != 0u) {
        header_mode(data, size);
    } else {
        payload_mode(data, size);
    }
    return 0;
}
