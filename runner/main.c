/* lynx-run: the headless runner.

   lynx-run --content FILE --ticks N --out DIR
            [--format bll|lnx] [--ram-policy zero|splitmix64] [--ram-seed HEX]
            [--profile none|lynx1|lynx2] [--save-dir DIR]

   Builds one machine through the public API, loads one content object, advances
   it by N master ticks and writes an artifact bundle into DIR (see bundle.h).
   With --format bll (the default) the content is a binary BS93/BLL object
   loaded through lynx_load_bll; with --format lnx it is a binary .lnx
   cartridge image loaded through lynx_load_lnx_shim. Prints two lines on
   standard output:

     observation_digest <64 hex> (repeatability (R), not accuracy)
     bundle_digest <64 hex> (repeatability (R), not accuracy)

   Without --ram-policy and --ram-seed the RAM power-on policy is fixed 0x00
   and the seed is 0. Without --profile the profile is none (neither Lynx
   profile is ever a default). A run that stops at an opcode profile none does
   not define, or at an unavailable memory route, still writes its bundle and
   exits 0; the stop reason is recorded in the manifest and a note is printed
   on standard error. Undefined-opcode notes name the opcode and program
   counter. With --save-dir the runner opens the identity-and-config-keyed
   .lsv in that directory through host/save_file, loads it before the advance
   and stores it after; without the flag it writes no save at all. A content
   with no EEPROM, an unusable content identity, or a missing or unusable save
   directory logs one line on standard error and never changes the exit status.
   Exit status: 0 success,
   1 runtime refusal (message "lynx-run: <reason>" on standard error), 2 usage
   error. */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "bundle.h"
#include "lynxplosion.h"
#include "save_file.h"

#define EXIT_RUNTIME 1
#define EXIT_USAGE 2

static const char usage_line[] =
    "usage: lynx-run --content FILE --ticks N --out DIR "
    "[--format bll|lnx] [--ram-policy zero|splitmix64] [--ram-seed HEX] "
    "[--profile none|lynx1|lynx2] [--save-dir DIR]";

static int usage_error(const char *reason, const char *what)
{
    fprintf(stderr, "lynx-run: %s%s%s\n%s\n", reason, what != NULL ? ": " : "",
            what != NULL ? what : "", usage_line);
    return EXIT_USAGE;
}

static int runtime_error(const char *reason)
{
    fprintf(stderr, "lynx-run: %s\n", reason);
    return EXIT_RUNTIME;
}

/* Decimal digits only, the full uint64_t range, overflow refused. */
static int parse_dec(const char *s, uint64_t *out)
{
    uint64_t v = 0;
    if (*s == '\0') {
        return 1;
    }
    for (; *s != '\0'; s++) {
        unsigned digit;
        if (*s < '0' || *s > '9') {
            return 1;
        }
        digit = (unsigned)(*s - '0');
        if (v > (UINT64_MAX - digit) / 10u) {
            return 1;
        }
        v = v * 10u + digit;
    }
    *out = v;
    return 0;
}

/* 1 to max_digits hex digits, no prefix, no sign. */
static int parse_hex(const char *s, size_t max_digits, uint64_t *out)
{
    uint64_t v = 0;
    size_t n = 0;
    for (; *s != '\0'; s++, n++) {
        unsigned digit;
        if (*s >= '0' && *s <= '9') {
            digit = (unsigned)(*s - '0');
        } else if (*s >= 'a' && *s <= 'f') {
            digit = (unsigned)(*s - 'a') + 10u;
        } else if (*s >= 'A' && *s <= 'F') {
            digit = (unsigned)(*s - 'A') + 10u;
        } else {
            return 1;
        }
        if (n >= max_digits) {
            return 1;
        }
        v = (v << 4) | digit;
    }
    if (n == 0) {
        return 1;
    }
    *out = v;
    return 0;
}

/* Creates one directory level; an existing directory is reused. */
static int make_dir(const char *path)
{
    struct stat st;
    if (mkdir(path, 0777) == 0) {
        return 0;
    }
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        return 0;
    }
    return 1;
}

/* The core holds no message text: the note is built here from public reads
   only (the program counter and the byte at it, which is the opcode the stop
   is before). A failed read prints nothing; the stop itself is in the bundle. */
static void undefined_note(const lynx_machine *m)
{
    uint32_t pc = 0;
    uint8_t opcode = 0;
    const char *name = lynx_profile_name(LYNX_PROFILE_NONE);
    lynx_identity id;
    if (lynx_read_register(m, LYNX_REG_PC, &pc) != LYNX_OK ||
        lynx_read_memory(m, pc, &opcode, 1u) != LYNX_OK) {
        return;
    }
    if (lynx_get_identity(m, &id) == LYNX_OK && lynx_profile_name(id.profile) != NULL) {
        name = lynx_profile_name(id.profile);
    }
    fprintf(stderr,
            "lynx-run: stopped at undefined opcode $%02X at PC $%04X under profile %s; "
            "the two Lynx profiles disagree here; "
            "select one with --profile lynx1 or --profile lynx2\n",
            (unsigned)opcode, (unsigned)pc, name);
}

static void unavailable_note(void)
{
    fprintf(stderr,
            "lynx-run: stopped at an unavailable memory route; "
            "no target is implemented for this request\n");
}

/* The save module's static reason strings become one prefixed line each, so a
   refusal or a disabled directory is visible without parsing the module. */
static void save_log(void *ctx, const char *message)
{
    (void)ctx;
    fprintf(stderr, "lynx-run: save: %s\n", message);
}

int main(int argc, char **argv)
{
    static const char *const flags[] = {"--content", "--ticks", "--out", "--format",
                                        "--ram-policy", "--ram-seed", "--profile",
                                        "--save-dir"};
    enum { F_CONTENT, F_TICKS, F_OUT, F_FORMAT, F_POLICY, F_SEED, F_PROFILE,
           F_SAVE_DIR, F_COUNT };
    const char *value[F_COUNT] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};
    uint64_t ticks = 0;
    uint64_t seed = 0;
    int use_lnx = 0;
    lynx_config cfg;
    lynx_machine_options options;
    bundle_run run;
    uint8_t *content = NULL;
    size_t content_len = 0;
    void *mem = NULL;
    lynx_machine *m = NULL;
    lynx_save save_state = {0};
    uint8_t save_key[LYNX_SAVE_KEY_BYTES];
    size_t save_len = 0u;
    lynx_save_status save_open_status = LYNX_SAVE_DISABLED;
    bool save_suspended = false;
    char obs_hex[65];
    char bundle_hex[65];
    int rc;
    int i;

    for (i = 1; i < argc; i += 2) {
        int f;
        for (f = 0; f < F_COUNT; f++) {
            if (strcmp(argv[i], flags[f]) == 0) {
                break;
            }
        }
        if (f == F_COUNT) {
            return usage_error("unknown argument", argv[i]);
        }
        if (i + 1 >= argc) {
            return usage_error("missing value for", argv[i]);
        }
        if (value[f] != NULL) {
            return usage_error("repeated flag", argv[i]);
        }
        value[f] = argv[i + 1];
    }
    if (value[F_CONTENT] == NULL || value[F_TICKS] == NULL || value[F_OUT] == NULL) {
        return usage_error("--content, --ticks and --out are required", NULL);
    }
    if (parse_dec(value[F_TICKS], &ticks) != 0) {
        return usage_error("--ticks must be a decimal number from 0 to 18446744073709551615",
                           value[F_TICKS]);
    }
    lynx_config_default(&cfg);
    if (value[F_POLICY] != NULL) {
        if (strcmp(value[F_POLICY], "zero") == 0) {
            cfg.ram_policy = LYNX_RAM_POLICY_ZERO;
        } else if (strcmp(value[F_POLICY], "splitmix64") == 0) {
            cfg.ram_policy = LYNX_RAM_POLICY_SPLITMIX64;
        } else {
            return usage_error("--ram-policy must be zero or splitmix64", value[F_POLICY]);
        }
    }
    if (value[F_PROFILE] != NULL) {
        /* A closed set: anything else is a usage error and the default stays none. */
        if (strcmp(value[F_PROFILE], "none") == 0) {
            cfg.profile = LYNX_PROFILE_NONE;
        } else if (strcmp(value[F_PROFILE], "lynx1") == 0) {
            cfg.profile = LYNX_PROFILE_LYNX1;
        } else if (strcmp(value[F_PROFILE], "lynx2") == 0) {
            cfg.profile = LYNX_PROFILE_LYNX2;
        } else {
            return usage_error("--profile must be none, lynx1 or lynx2", value[F_PROFILE]);
        }
    }
    if (value[F_SEED] != NULL) {
        if (parse_hex(value[F_SEED], 16, &seed) != 0) {
            return usage_error("--ram-seed must be 1 to 16 hex digits", value[F_SEED]);
        }
        cfg.ram_seed = seed;
    }
    if (value[F_FORMAT] != NULL) {
        if (strcmp(value[F_FORMAT], "bll") == 0) {
            use_lnx = 0;
        } else if (strcmp(value[F_FORMAT], "lnx") == 0) {
            use_lnx = 1;
        } else {
            return usage_error("--format must be bll or lnx", value[F_FORMAT]);
        }
    }
    /* The pinned cc65 Lynx runtime writes the Suzy control registers and
       DISPCTL 0x0D during startup, and the UART SERCTL register; a real
       cartridge boot needs those targets. The BLL path keeps the legacy
       feature set and timing policy. */
    if (use_lnx) {
        cfg.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    }
    options.struct_size = (uint32_t)sizeof options;
    options.flags = use_lnx ? (uint32_t)LYNX_MACHINE_UART : 0u;

    /* Everything below is a runtime outcome: one exit path frees what is held. */
    rc = EXIT_RUNTIME;
    if (use_lnx) {
        if (bundle_read_lnx(value[F_CONTENT], &content, &content_len) != 0) {
            runtime_error("cannot read content as a bounded binary lnx object");
            goto done;
        }
    } else if (bundle_read_bll(value[F_CONTENT], &content, &content_len) != 0) {
        runtime_error("cannot read content as a bounded binary BLL object");
        goto done;
    }
    mem = malloc(lynx_machine_size());
    if (mem == NULL || (size_t)((uintptr_t)mem % lynx_machine_align()) != 0) {
        runtime_error("cannot allocate a machine instance");
        goto done;
    }
    if (lynx_machine_init_ex(mem, lynx_machine_size(), &cfg, &options, &m) != LYNX_OK) {
        runtime_error("the core refused the configuration");
        goto done;
    }
    if (use_lnx) {
        if (lynx_load_lnx_shim(m, content, content_len) != LYNX_OK) {
            runtime_error("the core refused the lnx content load");
            goto done;
        }
    } else if (lynx_load_bll(m, content, content_len) != LYNX_OK) {
        runtime_error("the core refused the BLL content load");
        goto done;
    }

    /* The save is opt-in: with --save-dir the same host module the adapter
       uses resolves the identity-and-config-keyed file, and the device is
       still idle here, which is the only point where lynx_eeprom_load is
       accepted. Every failure below is non-fatal and logs at most one line. */
    if (value[F_SAVE_DIR] != NULL) {
        uint8_t key[LYNX_SAVE_KEY_BYTES];
        uint8_t image[LYNX_SAVE_DATA_MAX];
        lynx_identity id;
        lynx_status key_status;
        /* The same key policy as the adapter: an unusable identity never
           derives a save key. */
        if (lynx_get_identity(m, &id) != LYNX_OK ||
            !lynx_save_payload_digest_usable(id.payload_sha256)) {
            fprintf(stderr, "lynx-run: content identity is unusable; no save written\n");
        } else if ((key_status = lynx_eeprom_key(m, key)) == LYNX_ERR_UNAVAILABLE) {
            fprintf(stderr, "lynx-run: content has no EEPROM; no save written\n");
        } else if (key_status != LYNX_OK) {
            fprintf(stderr, "lynx-run: cannot derive the save key; no save written\n");
        } else if (content_len <= 60u) {
            fprintf(stderr, "lynx-run: content is too short to select an EEPROM; "
                            "no save written\n");
        } else {
            if (lynx_eeprom_save(m, key, image, 128u) == LYNX_OK) {
                save_len = 128u;
            } else if (lynx_eeprom_save(m, key, image, 512u) == LYNX_OK) {
                save_len = 512u;
            } else if (lynx_eeprom_save(m, key, image, 2048u) == LYNX_OK) {
                save_len = 2048u;
            }
            if (save_len == 0u) {
                fprintf(stderr, "lynx-run: cannot read the EEPROM; no save written\n");
            } else {
                memcpy(save_key, key, sizeof save_key);
                save_open_status = lynx_save_open(&save_state, value[F_SAVE_DIR],
                                                  key, content[60],
                                                  (uint32_t)save_len, save_log,
                                                  NULL);
                if (save_open_status != LYNX_SAVE_DISABLED &&
                    lynx_save_load(&save_state, image, save_len) == LYNX_SAVE_OK) {
                    /* A failed re-apply leaves the device zeroed; suspend the
                       final store so those zeros cannot overwrite the good
                       file just read. */
                    if (lynx_eeprom_load(m, key, image, save_len) != LYNX_OK) {
                        fprintf(stderr,
                                "lynx-run: save: loaded save could not be applied\n");
                        lynx_save_close(&save_state);
                        save_suspended = true;
                    }
                }
            }
        }
    }

    run.content_name = value[F_CONTENT];
    run.tick_budget = ticks;
    run.ticks_consumed = 0;
    run.stop = LYNX_STOP_BUDGET;
    if (lynx_advance(m, ticks, &run.ticks_consumed, &run.stop) != LYNX_OK) {
        runtime_error("the core refused to advance");
        goto done;
    }
    /* A disabled open built no path, and a suspended run refused the loaded
       image, so skipping the store keeps the single explanatory line and never
       publishes a zeroed device over a good file. The module also no-ops a
       store while enabled is false. */
    if (!save_suspended && save_open_status != LYNX_SAVE_DISABLED && save_len != 0u) {
        uint8_t image[LYNX_SAVE_DATA_MAX];
        if (lynx_eeprom_save(m, save_key, image, save_len) == LYNX_OK) {
            (void)lynx_save_store(&save_state, image, save_len);
        }
    }
    if (run.stop == LYNX_STOP_UNDEFINED) {
        undefined_note(m);
    } else if (run.stop == LYNX_STOP_UNAVAILABLE) {
        unavailable_note();
    }
    if (make_dir(value[F_OUT]) != 0) {
        runtime_error("cannot create the output directory");
        goto done;
    }
    if (bundle_write(value[F_OUT], m, &run, obs_hex, bundle_hex) != 0) {
        runtime_error("cannot write the artifact bundle");
        goto done;
    }
    if (printf("observation_digest %s (repeatability (R), not accuracy)\n"
               "bundle_digest %s (repeatability (R), not accuracy)\n",
               obs_hex, bundle_hex) < 0 ||
        fflush(stdout) != 0) {
        runtime_error("cannot write to standard output");
        goto done;
    }
    rc = 0;
done:
    lynx_save_close(&save_state);
    if (m != NULL) {
        lynx_machine_deinit(m);
    }
    free(mem);
    free(content);
    return rc;
}
