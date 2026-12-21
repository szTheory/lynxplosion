/* Content ladder boot-check harness (Plan 20-02; expanded in Plan 20-03).

   Standalone compat-lane program, not a CTest. It reads one content file within
   a 1 MiB bound, builds a machine the way the runner does for the selected
   format, loads the content, and reports the immutable identity. In --markers
   mode it advances the machine in bounded chunks up to --max-ticks and checks
   the shim-cart known state: $53 at $8000 (the shim reached marker) and $A5 at
   $8001 (the guest main marker).

   Usage:
     ladder_sweep --content PATH --format bll|lnx --profile none|lynx1|lynx2
                  [--markers] [--max-ticks N]

   Output never includes content bytes or an absolute path:
     IDENTITY profile=<name> startup_tier=<name> entry_addr=0x<hex>
     MARKER 8000=<hex> 8001=<hex>

   Exit status: 0 when the load and (in --markers mode) both markers match,
   1 on a finding, 2 on misuse. */
#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lynxplosion.h"

#define MAX_CONTENT_BYTES (1u << 20)
#define DEFAULT_MAX_TICKS 200000u
#define ADVANCE_CHUNK 5000u
#define MARKER_REACHED_ADDR 0x8000u
#define MARKER_REACHED 0x53u
#define MARKER_GUEST_ADDR 0x8001u
#define MARKER_GUEST 0xA5u

static void usage(void)
{
    fprintf(stderr,
            "usage: ladder_sweep --content PATH --format bll|lnx "
            "--profile none|lynx1|lynx2 [--markers] [--max-ticks N]\n");
}

/* Reads a whole file, refusing anything over limit bytes. Returns 0 on
   success, -1 on an I/O or allocation error, -2 when the file is too large. */
static int read_bounded(const char *path, size_t limit, char **out, size_t *out_len)
{
    FILE *file = fopen(path, "rb");
    char *buf;
    size_t count;

    if (file == NULL) {
        return -1;
    }
    buf = (char *)malloc(limit + 1u);
    if (buf == NULL) {
        fclose(file);
        return -1;
    }
    count = fread(buf, 1u, limit + 1u, file);
    if (ferror(file) != 0) {
        free(buf);
        fclose(file);
        return -1;
    }
    fclose(file);
    if (count > limit) {
        free(buf);
        return -2;
    }
    buf[count] = '\0';
    *out = buf;
    *out_len = count;
    return 0;
}

static uint32_t profile_id(const char *name)
{
    if (strcmp(name, "none") == 0) {
        return LYNX_PROFILE_NONE;
    }
    if (strcmp(name, "lynx1") == 0) {
        return LYNX_PROFILE_LYNX1;
    }
    if (strcmp(name, "lynx2") == 0) {
        return LYNX_PROFILE_LYNX2;
    }
    return 0xFFFFFFFFu;
}

static const char *startup_tier_name(uint32_t tier)
{
    switch (tier) {
    case LYNX_STARTUP_NONE: return "none";
    case LYNX_STARTUP_A: return "a";
    case LYNX_STARTUP_CART: return "cart";
    case LYNX_STARTUP_SHIM: return "shim";
    default: return "unknown";
    }
}

int main(int argc, char **argv)
{
    const char *content_path = NULL;
    const char *format_name = NULL;
    const char *profile_name = NULL;
    uint64_t max_ticks = DEFAULT_MAX_TICKS;
    int markers_mode = 0;
    char *content = NULL;
    size_t content_len = 0;
    uint32_t profile;
    int is_lnx;
    lynx_config cfg;
    lynx_machine_options options;
    lynx_machine *machine = NULL;
    void *machine_mem = NULL;
    size_t machine_size;
    size_t machine_align;
    lynx_status status;
    lynx_identity identity;
    const char *reported_profile;
    uint8_t marker_8000 = 0u;
    uint8_t marker_8001 = 0u;
    uint64_t total_ticks = 0u;
    int rc = 1;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--content") == 0 && i + 1 < argc) {
            content_path = argv[++i];
        } else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            format_name = argv[++i];
        } else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            profile_name = argv[++i];
        } else if (strcmp(argv[i], "--max-ticks") == 0 && i + 1 < argc) {
            char *end = NULL;
            unsigned long long value;

            i++;
            value = strtoull(argv[i], &end, 10);
            if (end == argv[i] || *end != '\0' || value == 0u) {
                fprintf(stderr, "ladder_sweep: invalid --max-ticks\n");
                return 2;
            }
            max_ticks = (uint64_t)value;
        } else if (strcmp(argv[i], "--markers") == 0) {
            markers_mode = 1;
        } else {
            usage();
            return 2;
        }
    }
    if (content_path == NULL || format_name == NULL || profile_name == NULL) {
        usage();
        return 2;
    }
    if (strcmp(format_name, "lnx") == 0) {
        is_lnx = 1;
    } else if (strcmp(format_name, "bll") == 0) {
        is_lnx = 0;
    } else {
        fprintf(stderr, "ladder_sweep: unknown format\n");
        return 2;
    }
    profile = profile_id(profile_name);
    if (profile == 0xFFFFFFFFu) {
        fprintf(stderr, "ladder_sweep: unknown profile\n");
        return 2;
    }

    if (read_bounded(content_path, MAX_CONTENT_BYTES, &content, &content_len) != 0) {
        fprintf(stderr, "ladder_sweep: cannot read the content within %u bytes\n",
                (unsigned)MAX_CONTENT_BYTES);
        goto done;
    }
    if (content_len == 0u) {
        fprintf(stderr, "ladder_sweep: the content is empty\n");
        goto done;
    }

    machine_size = lynx_machine_size();
    machine_align = lynx_machine_align();
    if (posix_memalign(&machine_mem, machine_align, machine_size) != 0) {
        fprintf(stderr, "ladder_sweep: cannot allocate the machine\n");
        goto done;
    }
    lynx_config_default(&cfg);
    cfg.profile = profile;
    cfg.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    options.struct_size = (uint32_t)sizeof options;
    options.flags = is_lnx ? (uint32_t)LYNX_MACHINE_UART : 0u;
    status = lynx_machine_init_ex(machine_mem, machine_size, &cfg, &options, &machine);
    if (status != LYNX_OK) {
        fprintf(stderr, "ladder_sweep: machine init failed (%u)\n", (unsigned)status);
        goto done;
    }

    if (is_lnx) {
        status = lynx_load_lnx(machine, (const uint8_t *)content, content_len);
        if (status == LYNX_ERR_LNX_NO_ENTRY) {
            status = lynx_load_lnx_shim(machine, (const uint8_t *)content, content_len);
        }
    } else {
        status = lynx_load_bll(machine, (const uint8_t *)content, content_len);
    }
    if (status != LYNX_OK) {
        fprintf(stderr, "ladder_sweep: load failed (%u)\n", (unsigned)status);
        goto done;
    }
    if (lynx_get_identity(machine, &identity) != LYNX_OK) {
        fprintf(stderr, "ladder_sweep: identity read failed\n");
        goto done;
    }
    reported_profile = lynx_profile_name(identity.profile);
    if (reported_profile == NULL) {
        reported_profile = "unknown";
    }
    printf("IDENTITY profile=%s startup_tier=%s entry_addr=0x%x\n",
           reported_profile, startup_tier_name(identity.startup_tier),
           (unsigned)identity.entry_addr);

    if (!markers_mode) {
        rc = 0;
        goto done;
    }

    while (total_ticks < max_ticks) {
        uint64_t budget = max_ticks - total_ticks;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_BUDGET;

        if (budget > ADVANCE_CHUNK) {
            budget = ADVANCE_CHUNK;
        }
        if (lynx_advance(machine, budget, &consumed, &stop) != LYNX_OK) {
            fprintf(stderr, "ladder_sweep: advance failed\n");
            goto done;
        }
        if (lynx_read_memory(machine, MARKER_REACHED_ADDR, &marker_8000, 1u) != LYNX_OK ||
            lynx_read_memory(machine, MARKER_GUEST_ADDR, &marker_8001, 1u) != LYNX_OK) {
            fprintf(stderr, "ladder_sweep: marker read failed\n");
            goto done;
        }
        if (marker_8000 == MARKER_REACHED && marker_8001 == MARKER_GUEST) {
            break;
        }
        total_ticks += consumed;
        if (consumed == 0u) {
            break;
        }
    }

    printf("MARKER 8000=%02x 8001=%02x\n", (unsigned)marker_8000,
           (unsigned)marker_8001);
    rc = (marker_8000 == MARKER_REACHED && marker_8001 == MARKER_GUEST) ? 0 : 1;

done:
    if (machine != NULL) {
        lynx_machine_deinit(machine);
    }
    free(machine_mem);
    free(content);
    return rc;
}
