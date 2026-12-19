/* Structure-aware libFuzzer harness for the cartridge port and the EEPROM.

   A raw-byte fuzzer would almost never build a valid `.lnx`, so this harness
   seeds a full 128 KiB cartridge image with a cart-read guest and one of the
   accepted byte-60 EEPROM selectors. From the input it selects one fixed
   operation: bounded guest time, an EEPROM key/load, an EEPROM key/save, or a
   snapshot save/restore round trip. Every path frees and closes its machine
   and never aborts on malformed input. The image bytes are project-authored;
   the harness reads no file, clock, environment or network. */
#include "fuzz_common.h"

/* page0 512 -> 128 KiB of cartridge data. */
#define FUZZ_CART_CAPACITY (512u * 256u)
#define FUZZ_CART_ROM_WINDOW 512u
#define FUZZ_EEPROM_BUFFER_MAX 2048u
#define FUZZ_OPERATION_COUNT 4u
#define FUZZ_SELECTOR_COUNT 7u

/* The accepted byte-60 selectors: no device, then 93C46/66/86 in the 16-bit
   and 8-bit organizations. */
static const uint8_t fuzz_selectors[FUZZ_SELECTOR_COUNT] = {
    0u, 1u, 3u, 5u, 0x81u, 0x83u, 0x85u
};

enum {
    FUZZ_OP_GUEST = 0,
    FUZZ_OP_EEPROM_LOAD = 1,
    FUZZ_OP_EEPROM_SAVE = 2,
    FUZZ_OP_SNAPSHOT = 3
};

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

/* The selected device's byte size, or zero for no device. */
static size_t fuzz_device_size(uint8_t config)
{
    switch (config & 0x07u) {
    case 1u:
        return 128u;
    case 3u:
        return 512u;
    case 5u:
        return 2048u;
    default:
        return 0u;
    }
}

/* A full-capacity `.lnx`: header, a distinguishable first cart byte, a
   cart-read guest in the top-512 window and the 0xFE00 reset vector. */
static void fuzz_build_image(uint8_t *image, uint8_t selector)
{
    static const uint8_t program[] = {
        0xADu, 0xB2u, 0xFCu, /* LDA $FCB2: RCART0 */
        0x8Du, 0x00u, 0x04u, /* STA $0400 */
        0x4Cu, 0x00u, 0xFEu  /* JMP $FE00 */
    };

    memset(image, 0, 64u + FUZZ_CART_CAPACITY);
    image[0] = 'L';
    image[1] = 'Y';
    image[2] = 'N';
    image[3] = 'X';
    image[4] = 0x00u; /* page0 = 512, little-endian */
    image[5] = 0x02u;
    image[6] = 0x00u; /* page1 = 0 */
    image[7] = 0x00u;
    image[8] = 0x01u; /* version = 1 */
    image[9] = 0x00u;
    image[60] = selector;
    image[64u] = 0x11u;
    memcpy(image + 64u + FUZZ_CART_CAPACITY - FUZZ_CART_ROM_WINDOW, program,
           sizeof program);
    image[64u + FUZZ_CART_CAPACITY - 4u] = 0x00u;
    image[64u + FUZZ_CART_CAPACITY - 3u] = 0xFEu;
}

static void fuzz_drive_guest(fuzz_machine *slot)
{
    fuzz_run_bounded(slot->machine, 4096u, 8u);
    FUZZ_COUNT(1u, 0u);
}

/* One EEPROM key/load or key/save with the device's exact length, clamped to
   the fixed buffer. A no-device machine refuses the key and the copy. */
static void fuzz_drive_eeprom(fuzz_machine *slot, uint8_t selector, bool save)
{
    uint8_t key[32];
    uint8_t buffer[FUZZ_EEPROM_BUFFER_MAX];
    size_t size = fuzz_device_size(selector);
    lynx_status status;

    memset(buffer, 0x5Au, sizeof buffer);
    memset(key, 0, sizeof key);
    if (lynx_eeprom_key(slot->machine, key) != LYNX_OK) {
        memset(key, 0, sizeof key);
    }
    if (size == 0u) {
        size = 128u; /* the no-device path: a length that is otherwise valid */
    }
    if (size > sizeof buffer) {
        size = sizeof buffer;
    }
    status = save ? lynx_eeprom_save(slot->machine, key, buffer, size)
                  : lynx_eeprom_load(slot->machine, key, buffer, size);
    if (status == LYNX_OK) {
        FUZZ_COUNT(1u, 0u);
    } else {
        FUZZ_COUNT(0u, 1u);
    }
}

static void fuzz_drive_snapshot(fuzz_machine *slot)
{
    size_t size = 0u;
    size_t written = 0u;
    uint8_t *blob;

    if (lynx_snapshot_size(slot->machine, &size) != LYNX_OK || size == 0u) {
        FUZZ_COUNT(0u, 1u);
        return;
    }
    blob = (uint8_t *)malloc(size);
    if (blob == NULL) {
        return; /* a host allocation failure is not a finding */
    }
    if (lynx_snapshot_save(slot->machine, blob, size, &written) != LYNX_OK ||
        lynx_snapshot_restore(slot->machine, blob, written) != LYNX_OK) {
        FUZZ_COUNT(0u, 1u);
    } else {
        FUZZ_COUNT(1u, 0u);
    }
    free(blob);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const size_t image_len = 64u + FUZZ_CART_CAPACITY;
    uint8_t selector;
    unsigned operation;
    fuzz_machine slot;
    lynx_config config;
    uint8_t *image;

    if (data == NULL || size == 0u) {
        return 0;
    }
    operation = (unsigned)((size_t)data[0] % FUZZ_OPERATION_COUNT);
    selector =
        fuzz_selectors[(size > 1u ? (size_t)data[1] : 0u) % FUZZ_SELECTOR_COUNT];

    image = (uint8_t *)malloc(image_len);
    if (image == NULL) {
        return 0;
    }
    fuzz_build_image(image, selector);

    fuzz_fixed_config(&config, LYNX_TIMING_POLICY_LEGACY_FLAT5);
    if (fuzz_machine_open(&slot, &config)) {
        if (lynx_load_lnx(slot.machine, image, image_len) == LYNX_OK) {
            switch (operation) {
            case FUZZ_OP_EEPROM_LOAD:
                fuzz_drive_eeprom(&slot, selector, false);
                break;
            case FUZZ_OP_EEPROM_SAVE:
                fuzz_drive_eeprom(&slot, selector, true);
                break;
            case FUZZ_OP_SNAPSHOT:
                fuzz_drive_snapshot(&slot);
                break;
            case FUZZ_OP_GUEST:
            default:
                fuzz_drive_guest(&slot);
                break;
            }
        } else {
            FUZZ_COUNT(0u, 1u);
        }
        fuzz_machine_close(&slot);
    }

    free(image);
    return 0;
}
