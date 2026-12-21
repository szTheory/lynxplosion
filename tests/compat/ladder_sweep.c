/* Content ladder sweep harness (Plan 20-03).

   Standalone compat-lane program, not a CTest. It reads the one shared ladder
   definition at run time, loads one content file within a 1 MiB bound into a
   bounded machine built the way the runner builds it for the selected format,
   and runs two passes in one process: a no-input control pass and an input
   pass driven by a bounded LYNX-PLAY 1 script. It maps the observations to the
   shared rungs and prints counts only: an alias, the rung values, one
   first-fault class and the rung counts. It never prints content bytes, frame
   hashes or an absolute path.

   Usage:
     ladder_sweep --ladder PATH --content PATH --format bll|lnx
                  --profile none|lynx1|lynx2 --alias NAME --script PATH
                  [--save-dir DIR] [--audio yes|no]
     ladder_sweep --ladder PATH --content PATH --format bll|lnx
                  --profile none|lynx1|lynx2 [--markers] [--max-ticks N]

   --markers keeps the Plan 20-02 boot check: it prints IDENTITY and MARKER and
   exits 0 only when both markers match. Both modes require and validate
   --ladder and fail closed on a missing, unknown or misordered rung.

   Exit status: 0 on a completed observation (a load refusal is an observation),
   1 on a ladder or harness finding, 2 on misuse. */
#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lynxplosion.h"
#include "save_file.h"
#include "sha256.h"

#define MAX_CONTENT_BYTES (1u << 20)
#define MAX_LADDER_BYTES (64u << 10)
#define MAX_SCRIPT_BYTES (64u << 10)
#define MAX_SCRIPT_RECORDS 4096u
#define MAX_SCRIPT_FRAME 20000u
#define DEFAULT_MAX_TICKS 200000u
#define ADVANCE_CHUNK 5000u
#define FRAME_BUDGET 266667u
#define FRAME_TAIL 60u
#define MIN_CALLS 200u
#define PCM_CAPACITY 8192u
#define EVENT_CAPACITY 8192u
#define MARKER_REACHED_ADDR 0x8000u
#define MARKER_REACHED 0x53u
#define MARKER_GUEST_ADDR 0x8001u
#define MARKER_GUEST 0xA5u
#define LADDER_RUNGS 8u
#define MAX_SAMPLES 512u
#define SAMPLE_INTERVAL 60u

static const char *const ladder_names[LADDER_RUNGS] = {
    "refused(reason)", "admitted", "video", "changing",
    "audio", "responds", "sustained", "playable"
};

typedef struct ladder_rung {
    int skip;
} ladder_rung;

/* The printed token for a rung's skip state, taken from the parsed ladder so
   the data path is the source of truth rather than a hardcoded constant. */
static const char *rung_skip_name(const ladder_rung *rung)
{
    return rung->skip != 0 ? "skip" : "no";
}

typedef struct play_record {
    uint32_t frame;
    uint32_t mask;
} play_record;

typedef struct play_script {
    play_record records[MAX_SCRIPT_RECORDS];
    size_t count;
} play_script;

typedef enum script_error {
    SCRIPT_OK = 0,
    SCRIPT_ERR_TOO_LARGE,
    SCRIPT_ERR_HEADER,
    SCRIPT_ERR_MASK,
    SCRIPT_ERR_FRAME,
    SCRIPT_ERR_FRAME_RANGE,
    SCRIPT_ERR_RECORDS,
    SCRIPT_ERR_FINAL_LF,
    SCRIPT_ERR_TRAILING,
    SCRIPT_ERR_FORMAT,
    SCRIPT_ERR_NO_RECORDS
} script_error;

typedef struct run_buffers {
    uint8_t *pens;
    uint8_t *palettes;
    uint64_t *line_ticks;
    lynx_pcm_frame *pcm;
    lynx_audio_event *events;
} run_buffers;

typedef struct pass_obs {
    int any_frame;
    int changing;
    int have_first;
    uint8_t first[32];
    int audio_nonzero;
    uint8_t af_hash[32];
    uint8_t samples[MAX_SAMPLES][32];
    uint8_t sample_valid[MAX_SAMPLES];
    size_t sample_count;
} pass_obs;

typedef struct sweep_ctx {
    const uint8_t *content;
    size_t content_len;
    int is_lnx;
    uint32_t profile;
    const play_script *script;
    uint64_t calls;
    const char *save_dir;
    run_buffers *rb;
} sweep_ctx;

static void usage(void)
{
    fprintf(stderr,
            "usage: ladder_sweep --ladder PATH --content PATH --format bll|lnx "
            "--profile none|lynx1|lynx2 --alias NAME --script PATH "
            "[--save-dir DIR] [--audio yes|no]\n"
            "       ladder_sweep --ladder PATH --content PATH --format bll|lnx "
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

static const char *status_name(lynx_status status)
{
    switch (status) {
    case LYNX_OK: return "ok";
    case LYNX_ERR_ARGUMENT: return "argument";
    case LYNX_ERR_SIZE: return "size";
    case LYNX_ERR_ALIGNMENT: return "alignment";
    case LYNX_ERR_RANGE: return "range";
    case LYNX_ERR_STATE: return "state";
    case LYNX_ERR_SNAPSHOT_INVALID: return "snapshot-invalid";
    case LYNX_ERR_SNAPSHOT_VERSION: return "snapshot-version";
    case LYNX_ERR_SNAPSHOT_MISMATCH: return "snapshot-mismatch";
    case LYNX_ERR_CAPACITY: return "capacity";
    case LYNX_ERR_UNAVAILABLE: return "unavailable";
    case LYNX_ERR_LNX_MAGIC: return "lnx-magic";
    case LYNX_ERR_LNX_VERSION: return "lnx-version";
    case LYNX_ERR_LNX_PAGE: return "lnx-page";
    case LYNX_ERR_LNX_SIZE: return "lnx-size";
    case LYNX_ERR_LNX_NO_ENTRY: return "lnx-no-entry";
    case LYNX_ERR_LNX_STAGE1: return "lnx-stage1";
    case LYNX_ERR_LNX_WINDOW: return "lnx-window";
    case LYNX_ERR_LNX_1MB: return "lnx-1mb";
    case LYNX_ERR_LNX_EEPROM: return "lnx-eeprom";
    case LYNX_ERR_SAVE_KEY: return "save-key";
    default: return "unknown";
    }
}

/* Parse the one shared ladder. Returns 0 when the file holds exactly the eight
   expected rungs in order with the skip markers only where they belong, and -1
   otherwise. A missing or unreadable file is -1, never "no rungs". */
static int parse_ladder(const char *path, ladder_rung out[LADDER_RUNGS])
{
    char *text = NULL;
    size_t len = 0;
    size_t pos = 0;
    size_t count = 0;
    int rc = -1;
    const size_t skip_len = sizeof "skip automated" - 1u;

    if (read_bounded(path, MAX_LADDER_BYTES, &text, &len) != 0) {
        return -1;
    }
    while (pos < len) {
        size_t end = pos;
        size_t cursor;
        size_t line_len;
        const char *line;
        char name[64];
        size_t name_len = 0;
        size_t rest_start;
        size_t rest_len;
        int skip;

        while (end < len && text[end] != '\n') {
            end++;
        }
        line_len = end - pos;
        line = text + pos;
        pos = end + 1u;

        cursor = 0;
        while (cursor < line_len && (line[cursor] == ' ' || line[cursor] == '\t')) {
            cursor++;
        }
        if (cursor == line_len || line[cursor] == '#') {
            continue;
        }
        while (cursor < line_len && line[cursor] != ' ' && line[cursor] != '\t') {
            if (name_len + 1u >= sizeof name) {
                goto done;
            }
            name[name_len++] = line[cursor++];
        }
        name[name_len] = '\0';
        while (cursor < line_len && (line[cursor] == ' ' || line[cursor] == '\t')) {
            cursor++;
        }
        rest_start = cursor;
        while (cursor < line_len) {
            cursor++;
        }
        rest_len = cursor - rest_start;
        while (rest_len > 0u &&
               (line[rest_start + rest_len - 1u] == ' ' ||
                line[rest_start + rest_len - 1u] == '\t')) {
            rest_len--;
        }
        if (rest_len == 0u) {
            skip = 0;
        } else if (rest_len == skip_len &&
                   memcmp(line + rest_start, "skip automated", skip_len) == 0) {
            skip = 1;
        } else {
            goto done;
        }
        if (count >= LADDER_RUNGS || strcmp(name, ladder_names[count]) != 0) {
            goto done;
        }
        out[count].skip = skip;
        count++;
    }
    if (count != LADDER_RUNGS) {
        goto done;
    }
    if (out[6].skip != 1 || out[7].skip != 1) {
        goto done;
    }
    {
        size_t i;
        for (i = 0; i < 6u; i++) {
            if (out[i].skip != 0) {
                goto done;
            }
        }
    }
    rc = 0;

done:
    free(text);
    return rc;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Parse the bounded LYNX-PLAY 1 script. Refuses every malformed input with a
   named error; never writes a partial record. */
static script_error parse_script(const char *buf, size_t len, play_script *out)
{
    static const char header[] = "# LYNX-PLAY 1";
    size_t pos = 0;
    size_t first = 1;
    uint32_t previous = 0;

    out->count = 0;
    if (len == 0u) {
        return SCRIPT_ERR_HEADER;
    }
    if (len > MAX_SCRIPT_BYTES) {
        return SCRIPT_ERR_TOO_LARGE;
    }
    if (buf[len - 1u] != '\n') {
        return SCRIPT_ERR_FINAL_LF;
    }

    while (pos < len) {
        size_t end = pos;
        size_t cursor;
        size_t line_len;
        const char *line;

        while (end < len && buf[end] != '\n') {
            end++;
        }
        line_len = end - pos;
        line = buf + pos;
        pos = end + 1u;

        if (first != 0u) {
            if (line_len != sizeof header - 1u ||
                memcmp(line, header, sizeof header - 1u) != 0) {
                return SCRIPT_ERR_HEADER;
            }
            first = 0;
            continue;
        }

        cursor = 0;
        while (cursor < line_len && (line[cursor] == ' ' || line[cursor] == '\t')) {
            cursor++;
        }
        if (cursor == line_len) {
            return SCRIPT_ERR_TRAILING;
        }
        if (line[cursor] == '#') {
            continue;
        }

        {
            uint64_t frame = 0;
            uint64_t mask = 0;
            size_t digits = 0;

            if (line[cursor] < '0' || line[cursor] > '9') {
                return SCRIPT_ERR_FORMAT;
            }
            while (cursor < line_len && line[cursor] >= '0' && line[cursor] <= '9') {
                frame = frame * 10u + (uint64_t)(line[cursor] - '0');
                if (frame > 0xFFFFFFFFu) {
                    return SCRIPT_ERR_FORMAT;
                }
                cursor++;
                digits++;
            }
            if (digits == 0u || frame < 1u || frame <= (uint64_t)previous) {
                return SCRIPT_ERR_FRAME;
            }
            if (frame > (uint64_t)MAX_SCRIPT_FRAME) {
                return SCRIPT_ERR_FRAME_RANGE;
            }
            if (cursor >= line_len || (line[cursor] != ' ' && line[cursor] != '\t')) {
                return SCRIPT_ERR_FORMAT;
            }
            while (cursor < line_len && (line[cursor] == ' ' || line[cursor] == '\t')) {
                cursor++;
            }
            if (cursor + 2u > line_len || line[cursor] != '0' || line[cursor + 1u] != 'x') {
                return SCRIPT_ERR_FORMAT;
            }
            cursor += 2u;
            digits = 0;
            while (cursor < line_len) {
                int value = hex_value(line[cursor]);
                if (value < 0) {
                    break;
                }
                mask = mask * 16u + (uint64_t)value;
                if (mask > 0xFFFFFFFFu) {
                    return SCRIPT_ERR_MASK;
                }
                cursor++;
                digits++;
            }
            if (digits == 0u) {
                return SCRIPT_ERR_FORMAT;
            }
            if (mask > LYNX_INPUT_MASK) {
                return SCRIPT_ERR_MASK;
            }
            while (cursor < line_len && (line[cursor] == ' ' || line[cursor] == '\t')) {
                cursor++;
            }
            if (cursor != line_len) {
                return SCRIPT_ERR_FORMAT;
            }
            if (out->count >= MAX_SCRIPT_RECORDS) {
                return SCRIPT_ERR_RECORDS;
            }
            out->records[out->count].frame = (uint32_t)frame;
            out->records[out->count].mask = (uint32_t)mask;
            out->count++;
            previous = (uint32_t)frame;
        }
    }

    if (first != 0u) {
        return SCRIPT_ERR_HEADER;
    }
    if (out->count == 0u) {
        return SCRIPT_ERR_NO_RECORDS;
    }
    return SCRIPT_OK;
}

static void hash_frame(lynx__sha256 *hash, const uint8_t *pens,
                       const uint8_t *palettes, const uint64_t *line_ticks,
                       uint32_t rows)
{
    uint32_t row;

    lynx__sha256_update(hash, pens, (size_t)rows * 80u);
    lynx__sha256_update(hash, palettes, (size_t)rows * 32u);
    for (row = 0; row < rows; row++) {
        uint64_t ticks = line_ticks[row];
        uint8_t bytes[8];
        int shift;
        for (shift = 0; shift < 8; shift++) {
            bytes[shift] = (uint8_t)(ticks >> (8 * shift));
        }
        lynx__sha256_update(hash, bytes, sizeof bytes);
    }
}

/* Open the shared host save module once in the temporary save directory when
   the loaded content carries an EEPROM key. Log one line either way; never
   print a path. */
static void save_probe(lynx_machine *machine, const uint8_t *content,
                       size_t content_len, int is_lnx, const char *save_dir)
{
    uint8_t key[LYNX_SAVE_KEY_BYTES];
    uint8_t scratch[LYNX_SAVE_DATA_MAX];
    uint32_t data_len = 0u;
    uint8_t config = 0u;
    lynx_save save;
    lynx_save_status status;
    static const uint32_t sizes[3] = {128u, 512u, 2048u};
    size_t i;

    if (lynx_eeprom_key(machine, key) != LYNX_OK) {
        printf("SAVE no-eeprom\n");
        return;
    }
    for (i = 0u; i < 3u; i++) {
        if (lynx_eeprom_save(machine, key, scratch, sizes[i]) == LYNX_OK) {
            data_len = sizes[i];
            break;
        }
    }
    if (data_len == 0u) {
        printf("SAVE no-eeprom\n");
        return;
    }
    if (save_dir == NULL) {
        printf("SAVE eeprom-present no-save-dir\n");
        return;
    }
    if (is_lnx && content_len > 60u) {
        config = content[60];
    }
    status = lynx_save_open(&save, save_dir, key, config, data_len, NULL, NULL);
    if (status == LYNX_SAVE_OK) {
        printf("SAVE opened\n");
    } else {
        printf("SAVE unavailable\n");
    }
    lynx_save_close(&save);
}

/* Run one pass. Returns 0 when the content loaded, 1 when the load refused
   (with *fail_status set) and 2 on a harness error. */
static int run_pass(const sweep_ctx *ctx, int use_input, int open_save,
                    pass_obs *obs, const char **tier_out, lynx_status *fail_status)
{
    lynx_config cfg;
    lynx_machine_options options;
    lynx_machine *machine = NULL;
    void *machine_mem = NULL;
    size_t machine_size;
    size_t machine_align;
    lynx_status status;
    lynx_identity identity;
    lynx_av_buffers buffers;
    lynx__sha256 af;
    uint32_t script_index = 0;
    uint64_t call;
    int rc = 2;

    memset(obs, 0, sizeof *obs);
    *tier_out = "none";

    machine_size = lynx_machine_size();
    machine_align = lynx_machine_align();
    if (posix_memalign(&machine_mem, machine_align, machine_size) != 0) {
        fprintf(stderr, "ladder_sweep: cannot allocate the machine\n");
        return 2;
    }
    lynx_config_default(&cfg);
    cfg.profile = ctx->profile;
    cfg.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    cfg.ram_policy = LYNX_RAM_POLICY_ZERO;
    options.struct_size = (uint32_t)sizeof options;
    options.flags = (uint32_t)LYNX_MACHINE_UART;
    status = lynx_machine_init_ex(machine_mem, machine_size, &cfg, &options, &machine);
    if (status != LYNX_OK) {
        fprintf(stderr, "ladder_sweep: machine init failed\n");
        free(machine_mem);
        return 2;
    }

    if (ctx->is_lnx) {
        status = lynx_load_lnx(machine, ctx->content, ctx->content_len);
        if (status == LYNX_ERR_LNX_NO_ENTRY) {
            status = lynx_load_lnx_shim(machine, ctx->content, ctx->content_len);
        }
    } else {
        /* A BLL control uses the same bounded builder, the same two-pass
           shape and the same ladder mapping as an .lnx title; only the load
           call differs. */
        status = lynx_load_bll(machine, ctx->content, ctx->content_len);
    }
    if (status != LYNX_OK) {
        *fail_status = status;
        lynx_machine_deinit(machine);
        free(machine_mem);
        return 1;
    }
    if (lynx_get_identity(machine, &identity) != LYNX_OK) {
        fprintf(stderr, "ladder_sweep: identity read failed\n");
        lynx_machine_deinit(machine);
        free(machine_mem);
        return 2;
    }
    *tier_out = startup_tier_name(identity.startup_tier);

    if (open_save != 0) {
        save_probe(machine, ctx->content, ctx->content_len, ctx->is_lnx, ctx->save_dir);
    }

    memset(&buffers, 0, sizeof buffers);
    buffers.struct_size = sizeof buffers;
    buffers.frame.struct_size = sizeof(lynx_frame_buffers);
    buffers.frame.pens = ctx->rb->pens;
    buffers.frame.pens_capacity = LYNX_FRAME_PENS_CAPACITY;
    buffers.frame.palettes = ctx->rb->palettes;
    buffers.frame.palettes_capacity = LYNX_FRAME_PALETTE_CAPACITY;
    buffers.frame.line_ticks = ctx->rb->line_ticks;
    buffers.frame.line_ticks_capacity = LYNX_FRAME_LINE_TICKS_CAPACITY;
    buffers.pcm = ctx->rb->pcm;
    buffers.pcm_capacity = PCM_CAPACITY;
    buffers.events = ctx->rb->events;
    buffers.event_capacity = EVENT_CAPACITY;

    lynx__sha256_init(&af);
    for (call = 1u; call <= ctx->calls; call++) {
        lynx_av_result result;
        uint32_t mask = 0u;
        uint32_t e;
        size_t p;

        if (use_input != 0) {
            while (script_index < ctx->script->count &&
                   ctx->script->records[script_index].frame == call) {
                mask = ctx->script->records[script_index].mask;
                script_index++;
            }
        }
        if (lynx_set_input(machine, mask) != LYNX_OK) {
            fprintf(stderr, "ladder_sweep: input refused\n");
            goto done;
        }
        memset(&result, 0, sizeof result);
        result.struct_size = sizeof result;
        if (lynx_advance_av(machine, FRAME_BUDGET, &buffers, &result) != LYNX_OK) {
            fprintf(stderr, "ladder_sweep: advance failed\n");
            goto done;
        }

        for (p = 0; p < (size_t)result.pcm_count; p++) {
            uint8_t bytes[4];
            uint16_t left = (uint16_t)ctx->rb->pcm[p].left;
            uint16_t right = (uint16_t)ctx->rb->pcm[p].right;
            bytes[0] = (uint8_t)(left & 0xFFu);
            bytes[1] = (uint8_t)(left >> 8);
            bytes[2] = (uint8_t)(right & 0xFFu);
            bytes[3] = (uint8_t)(right >> 8);
            lynx__sha256_update(&af, bytes, sizeof bytes);
            if (ctx->rb->pcm[p].left != 0 || ctx->rb->pcm[p].right != 0) {
                obs->audio_nonzero = 1;
            }
        }
        for (e = 0; e < result.event_count; e++) {
            uint8_t bytes[3];
            bytes[0] = ctx->rb->events[e].channel;
            bytes[1] = ctx->rb->events[e].cause;
            bytes[2] = (uint8_t)ctx->rb->events[e].after_output;
            lynx__sha256_update(&af, bytes, sizeof bytes);
            if (ctx->rb->events[e].after_output != 0) {
                obs->audio_nonzero = 1;
            }
        }

        if (result.stop == LYNX_STOP_FRAME && result.frame_sequence != 0u &&
            result.row_count != 0u) {
            uint8_t digest[32];
            lynx__sha256 frame_hash;
            lynx__sha256_init(&frame_hash);
            hash_frame(&frame_hash, ctx->rb->pens, ctx->rb->palettes,
                       ctx->rb->line_ticks, result.row_count);
            lynx__sha256_final(&frame_hash, digest);
            obs->any_frame = 1;
            if (obs->have_first == 0) {
                memcpy(obs->first, digest, sizeof obs->first);
                obs->have_first = 1;
            } else if (memcmp(obs->first, digest, sizeof obs->first) != 0) {
                obs->changing = 1;
            }
            lynx__sha256_update(&af, digest, sizeof digest);
        }

        if (result.stop != LYNX_STOP_FRAME && result.stop != LYNX_STOP_BUDGET) {
            break;
        }
        if ((call % SAMPLE_INTERVAL) == 0u && mask == 0u) {
            size_t idx = (size_t)(call / SAMPLE_INTERVAL);
            if (idx < MAX_SAMPLES &&
                lynx_state_digest(machine, obs->samples[idx]) == LYNX_OK) {
                obs->sample_valid[idx] = 1;
                if (idx + 1u > obs->sample_count) {
                    obs->sample_count = idx + 1u;
                }
            }
        }
    }
    lynx__sha256_final(&af, obs->af_hash);
    rc = 0;

done:
    lynx_machine_deinit(machine);
    free(machine_mem);
    return rc;
}

static int common_sample_differs(const pass_obs *a, const pass_obs *b)
{
    size_t limit = a->sample_count < b->sample_count ? a->sample_count : b->sample_count;
    size_t i;

    for (i = 0; i < limit; i++) {
        if (a->sample_valid[i] != 0 && b->sample_valid[i] != 0 &&
            memcmp(a->samples[i], b->samples[i], 32u) != 0) {
            return 1;
        }
    }
    return 0;
}

/* Plan 20-02 boot check: reach the shim-cart known state within --max-ticks.
   The ladder was already validated by the caller. */
static int run_markers(const char *content_path, const char *format_name,
                       const char *profile_name, uint64_t max_ticks)
{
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
        fprintf(stderr, "ladder_sweep: machine init failed\n");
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
        fprintf(stderr, "ladder_sweep: load failed\n");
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

int main(int argc, char **argv)
{
    const char *content_path = NULL;
    const char *format_name = NULL;
    const char *profile_name = NULL;
    const char *ladder_path = NULL;
    const char *alias = NULL;
    const char *script_path = NULL;
    const char *save_dir = NULL;
    uint64_t max_ticks = DEFAULT_MAX_TICKS;
    int markers_mode = 0;
    int audio_declared = 1;
    ladder_rung ladder[LADDER_RUNGS];
    char *content = NULL;
    size_t content_len = 0;
    char *script_text = NULL;
    size_t script_len = 0;
    play_script script;
    script_error parse_status;
    uint32_t profile;
    int is_lnx;
    run_buffers rb;
    sweep_ctx ctx;
    pass_obs control;
    pass_obs input;
    const char *control_tier = "none";
    const char *input_tier = "none";
    lynx_status fail_status = LYNX_OK;
    uint64_t calls;
    const char *v_video;
    const char *v_changing;
    const char *v_audio;
    const char *v_responds;
    const char *fault;
    int video;
    int changing;
    int audio_yes;
    int responds;
    int rc = 1;
    int i;

    memset(&rb, 0, sizeof rb);
    memset(&ctx, 0, sizeof ctx);

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--content") == 0 && i + 1 < argc) {
            content_path = argv[++i];
        } else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            format_name = argv[++i];
        } else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            profile_name = argv[++i];
        } else if (strcmp(argv[i], "--ladder") == 0 && i + 1 < argc) {
            ladder_path = argv[++i];
        } else if (strcmp(argv[i], "--alias") == 0 && i + 1 < argc) {
            alias = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script_path = argv[++i];
        } else if (strcmp(argv[i], "--save-dir") == 0 && i + 1 < argc) {
            save_dir = argv[++i];
        } else if (strcmp(argv[i], "--audio") == 0 && i + 1 < argc) {
            i++;
            if (strcmp(argv[i], "yes") == 0) {
                audio_declared = 1;
            } else if (strcmp(argv[i], "no") == 0) {
                audio_declared = 0;
            } else {
                usage();
                return 2;
            }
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
    if (ladder_path == NULL) {
        usage();
        return 2;
    }
    if (parse_ladder(ladder_path, ladder) != 0) {
        printf("LADDER first_fault=ladder-invalid\n");
        return 1;
    }

    if (content_path == NULL || format_name == NULL || profile_name == NULL) {
        usage();
        return 2;
    }
    if (markers_mode != 0) {
        return run_markers(content_path, format_name, profile_name, max_ticks);
    }
    if (alias == NULL || script_path == NULL) {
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

    if (read_bounded(content_path, MAX_CONTENT_BYTES, &content, &content_len) != 0 ||
        content_len == 0u) {
        fprintf(stderr, "ladder_sweep: cannot read the content\n");
        goto done;
    }
    if (read_bounded(script_path, MAX_SCRIPT_BYTES, &script_text, &script_len) != 0) {
        fprintf(stderr, "ladder_sweep: cannot read the script\n");
        goto done;
    }
    parse_status = parse_script(script_text, script_len, &script);
    if (parse_status != SCRIPT_OK) {
        fprintf(stderr, "ladder_sweep: script refused\n");
        goto done;
    }

    rb.pens = (uint8_t *)malloc(LYNX_FRAME_PENS_CAPACITY);
    rb.palettes = (uint8_t *)malloc(LYNX_FRAME_PALETTE_CAPACITY);
    rb.line_ticks = (uint64_t *)malloc(LYNX_FRAME_LINE_TICKS_CAPACITY * sizeof *rb.line_ticks);
    rb.pcm = (lynx_pcm_frame *)malloc(PCM_CAPACITY * sizeof *rb.pcm);
    rb.events = (lynx_audio_event *)malloc(EVENT_CAPACITY * sizeof *rb.events);
    if (rb.pens == NULL || rb.palettes == NULL || rb.line_ticks == NULL ||
        rb.pcm == NULL || rb.events == NULL) {
        fprintf(stderr, "ladder_sweep: cannot allocate the capture buffers\n");
        goto done;
    }

    calls = (uint64_t)script.records[script.count - 1u].frame + FRAME_TAIL;
    if (calls < MIN_CALLS) {
        calls = MIN_CALLS;
    }
    ctx.content = (const uint8_t *)content;
    ctx.content_len = content_len;
    ctx.is_lnx = is_lnx;
    ctx.profile = profile;
    ctx.script = &script;
    ctx.calls = calls;
    ctx.save_dir = save_dir;
    ctx.rb = &rb;

    {
        int control_rc = run_pass(&ctx, 0, 1, &control, &control_tier, &fail_status);
        if (control_rc == 1) {
            printf("LADDER alias=%s startup_tier=none first_fault=refused-%s "
                   "rungs=refused:yes,admitted:no,video:no,changing:no,audio:%s,"
                   "responds:no,sustained:%s,playable:%s\n",
                   alias, status_name(fail_status), audio_declared ? "no" : "skip",
                   rung_skip_name(&ladder[6]), rung_skip_name(&ladder[7]));
            printf("LADDER-COUNTS refused=1 admitted=0 video=0 changing=0 audio=0 "
                   "responds=0 sustained=%s playable=%s\n",
                   rung_skip_name(&ladder[6]), rung_skip_name(&ladder[7]));
            rc = 0;
            goto done;
        }
        if (control_rc != 0) {
            goto done;
        }
    }
    if (run_pass(&ctx, 1, 0, &input, &input_tier, &fail_status) != 0) {
        fprintf(stderr, "ladder_sweep: the input pass failed\n");
        goto done;
    }

    video = (control.any_frame != 0 || input.any_frame != 0) ? 1 : 0;
    changing = 0;
    if (control.changing != 0 || input.changing != 0) {
        changing = 1;
    } else if (control.have_first != 0 && input.have_first != 0 &&
               memcmp(control.first, input.first, sizeof control.first) != 0) {
        changing = 1;
    }
    audio_yes = (control.audio_nonzero != 0 || input.audio_nonzero != 0) ? 1 : 0;
    responds = 0;
    if (memcmp(control.af_hash, input.af_hash, sizeof control.af_hash) != 0 ||
        common_sample_differs(&control, &input) != 0) {
        responds = 1;
    }

    v_video = video != 0 ? "yes" : "no";
    v_changing = changing != 0 ? "yes" : "no";
    v_audio = audio_declared == 0 ? "skip" : (audio_yes != 0 ? "yes" : "no");
    v_responds = responds != 0 ? "yes" : "no";

    if (video == 0) {
        fault = "video";
    } else if (changing == 0) {
        fault = "changing";
    } else if (audio_declared != 0 && audio_yes == 0) {
        fault = "audio";
    } else if (responds == 0) {
        fault = "responds";
    } else {
        fault = "none";
    }

    printf("LADDER alias=%s startup_tier=%s first_fault=%s "
           "rungs=refused:no,admitted:yes,video:%s,changing:%s,audio:%s,"
           "responds:%s,sustained:%s,playable:%s\n",
           alias, control_tier, fault, v_video, v_changing, v_audio, v_responds,
           rung_skip_name(&ladder[6]), rung_skip_name(&ladder[7]));
    printf("LADDER-COUNTS refused=0 admitted=1 video=%d changing=%d audio=%d "
           "responds=%d sustained=%s playable=%s\n",
           video, changing, audio_yes, responds,
           rung_skip_name(&ladder[6]), rung_skip_name(&ladder[7]));
    rc = 0;

done:
    free(rb.pens);
    free(rb.palettes);
    free(rb.line_ticks);
    free(rb.pcm);
    free(rb.events);
    free(content);
    free(script_text);
    return rc;
}
