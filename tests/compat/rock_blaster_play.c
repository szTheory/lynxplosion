/* Rock Blaster play, guest-symbol and per-pair audio evidence harness.

   This is a standalone compat-lane program, not a CTest. It loads the pinned
   .lnx through the same dispatch the libretro adapter uses (lynx_load_lnx, then
   lynx_load_lnx_shim on LYNX_ERR_LNX_NO_ENTRY), applies a committed
   frame-indexed input script, reads the game's own .lbl symbols at frame
   boundaries, and captures per-channel-pair audio events and PCM.

   The play claim rests on the guest's own symbols (gs_state, gs_score,
   gs_lives, gs_level, gs_rock_count, ship_angle, bl_active), never on a frame
   hash or an owner report. The frame and PCM SHA-256 values are diagnostics.

   Usage:
     rock_blaster_play --lnx PATH --lbl PATH --script PATH --profile lynx1|lynx2
     rock_blaster_play --self-test

   The play script format is bounded: the first line is exactly
   "# LYNX-PLAY 1", '#' lines are comments, and every other line is
   "<decimal frame> <0x hex mask>" with a mask in 0x000..0x1ff, strictly
   increasing frames no larger than MAX_SCRIPT_FRAME, at most 4096 records, a
   terminating LF and no trailing bytes. Any malformed script is refused by
   name before a machine is created or a mask is applied.

   Exit status: 0 on success, 1 on a finding, 2 on misuse. */
#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lynxplosion.h"
#include "sha256.h"

#define MAX_LNX_BYTES (1u << 20)
#define MAX_LBL_BYTES (1u << 20)
#define MAX_SCRIPT_BYTES (64u << 10)
#define MAX_SCRIPT_RECORDS 4096u
/* The run length is derived from the last frame plus FRAME_TAIL. A frame
   magnitude bound keeps one accepted script inside the compat job budget:
   the measured rate is ~9.9 ms per emulated frame, so 20,000 frames is about
   200 s against a 30-minute job timeout. */
#define MAX_SCRIPT_FRAME 20000u
#define FRAME_BUDGET 266667u
#define FRAME_TAIL 60u
#define PCM_CAPACITY 8192u
#define EVENT_CAPACITY 8192u
#define EXPECTED_LNX_BYTES 24801u
#define EXPECTED_CONTENT_SHA256 \
    "8a5357efc66bddf12f558145516341b77f69e95e8c9fd25c517f42b84281b541"
#define LBL_LINE_MAX 256u

typedef struct play_record {
    uint32_t frame; /* 1-based advance call index */
    uint32_t mask;  /* logical LYNX_INPUT_* bits */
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

static const char *script_error_name(script_error err)
{
    switch (err) {
    case SCRIPT_OK: return "ok";
    case SCRIPT_ERR_TOO_LARGE: return "too-large";
    case SCRIPT_ERR_HEADER: return "missing-header";
    case SCRIPT_ERR_MASK: return "mask-out-of-range";
    case SCRIPT_ERR_FRAME: return "frame-not-increasing";
    case SCRIPT_ERR_FRAME_RANGE: return "frame-out-of-range";
    case SCRIPT_ERR_RECORDS: return "too-many-records";
    case SCRIPT_ERR_FINAL_LF: return "missing-final-lf";
    case SCRIPT_ERR_TRAILING: return "trailing-bytes";
    case SCRIPT_ERR_FORMAT: return "malformed-row";
    case SCRIPT_ERR_NO_RECORDS: return "no-records";
    default: return "unknown";
    }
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

typedef struct symbols {
    uint32_t gs_state;
    uint32_t gs_score;
    uint32_t gs_lives;
    uint32_t gs_level;
    uint32_t gs_rock_count;
    uint32_t ship_angle;
    uint32_t rk_active;
    uint32_t bl_active;
} symbols;

static int parse_lbl(const char *buf, size_t len, symbols *out)
{
    int have_state = 0;
    int have_score = 0;
    int have_lives = 0;
    int have_level = 0;
    int have_rocks = 0;
    int have_angle = 0;
    int have_rk = 0;
    int have_bl = 0;
    size_t pos = 0;

    memset(out, 0, sizeof *out);
    while (pos < len) {
        size_t end = pos;
        size_t line_len;
        char line[LBL_LINE_MAX];
        unsigned addr = 0;
        char name[64];

        while (end < len && buf[end] != '\n') {
            end++;
        }
        line_len = end - pos;
        if (line_len >= LBL_LINE_MAX) {
            return -1;
        }
        memcpy(line, buf + pos, line_len);
        line[line_len] = '\0';
        pos = end + 1u;

        if (sscanf(line, "al %x ._%63s", &addr, name) != 2) {
            continue;
        }
        if (addr > 0xFFFFu) {
            return -1;
        }
        if (strcmp(name, "gs_state") == 0 && have_state == 0) {
            out->gs_state = addr;
            have_state = 1;
        } else if (strcmp(name, "gs_score") == 0 && have_score == 0) {
            out->gs_score = addr;
            have_score = 1;
        } else if (strcmp(name, "gs_lives") == 0 && have_lives == 0) {
            out->gs_lives = addr;
            have_lives = 1;
        } else if (strcmp(name, "gs_level") == 0 && have_level == 0) {
            out->gs_level = addr;
            have_level = 1;
        } else if (strcmp(name, "gs_rock_count") == 0 && have_rocks == 0) {
            out->gs_rock_count = addr;
            have_rocks = 1;
        } else if (strcmp(name, "ship_angle") == 0 && have_angle == 0) {
            out->ship_angle = addr;
            have_angle = 1;
        } else if (strcmp(name, "rk_active") == 0 && have_rk == 0) {
            out->rk_active = addr;
            have_rk = 1;
        } else if (strcmp(name, "bl_active") == 0 && have_bl == 0) {
            out->bl_active = addr;
            have_bl = 1;
        }
    }

    if (!have_state || !have_score || !have_lives || !have_level ||
        !have_rocks || !have_angle || !have_rk || !have_bl) {
        return -1;
    }
    return 0;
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

typedef struct guest_sample {
    uint32_t gs_state;
    uint32_t gs_score;
    int gs_lives;
    uint32_t gs_level;
    int gs_rock_count;
    uint32_t ship_angle;
    uint32_t bl_active0;
    uint32_t rk_active0;
} guest_sample;

static int read_guest(lynx_machine *m, const symbols *sym, guest_sample *out)
{
    uint8_t bytes[4];

    if (lynx_read_memory(m, sym->gs_state, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->gs_state = bytes[0];
    if (lynx_read_memory(m, sym->gs_score, bytes, 4u) != LYNX_OK) {
        return -1;
    }
    out->gs_score = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
                    ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    if (lynx_read_memory(m, sym->gs_lives, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->gs_lives = (int)(int8_t)bytes[0];
    if (lynx_read_memory(m, sym->gs_level, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->gs_level = bytes[0];
    if (lynx_read_memory(m, sym->gs_rock_count, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->gs_rock_count = (int)(int8_t)bytes[0];
    if (lynx_read_memory(m, sym->ship_angle, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->ship_angle = bytes[0];
    if (lynx_read_memory(m, sym->bl_active, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->bl_active0 = bytes[0];
    if (lynx_read_memory(m, sym->rk_active, bytes, 1u) != LYNX_OK) {
        return -1;
    }
    out->rk_active0 = bytes[0];
    return 0;
}

static void hash_pcm(lynx__sha256 *hash, const lynx_pcm_frame *pcm, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        uint16_t left = (uint16_t)pcm[i].left;
        uint16_t right = (uint16_t)pcm[i].right;
        uint8_t bytes[4];
        bytes[0] = (uint8_t)(left & 0xFFu);
        bytes[1] = (uint8_t)(left >> 8);
        bytes[2] = (uint8_t)(right & 0xFFu);
        bytes[3] = (uint8_t)(right >> 8);
        lynx__sha256_update(hash, bytes, sizeof bytes);
    }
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

static int evidence_differs(const guest_sample *a, const guest_sample *b)
{
    return a->gs_state != b->gs_state || a->gs_score != b->gs_score ||
           a->gs_lives != b->gs_lives || a->ship_angle != b->ship_angle;
}

static void fail(const char *reason)
{
    printf("PLAY-FAIL %s\n", reason);
}

static int run_self_test(void)
{
    static char big[MAX_SCRIPT_BYTES + 1u];
    struct {
        const char *name;
        script_error want;
        const char *text;
    } cases[10];
    size_t i;

    cases[0].name = "mask";
    cases[0].want = SCRIPT_ERR_MASK;
    cases[0].text = "# LYNX-PLAY 1\n50 0x200\n";
    cases[1].name = "frame-order";
    cases[1].want = SCRIPT_ERR_FRAME;
    cases[1].text = "# LYNX-PLAY 1\n50 0x010\n50 0x000\n";
    cases[2].name = "header";
    cases[2].want = SCRIPT_ERR_HEADER;
    cases[2].text = "# WRONG 1\n50 0x010\n";
    cases[3].name = "final-lf";
    cases[3].want = SCRIPT_ERR_FINAL_LF;
    cases[3].text = "# LYNX-PLAY 1\n50 0x010";
    cases[4].name = "trailing-bytes";
    cases[4].want = SCRIPT_ERR_TRAILING;
    cases[4].text = "# LYNX-PLAY 1\n50 0x010\n\n";
    /* A last frame near UINT32_MAX would wrap the run-length loop; a frame in
       the billions would run for hours. Both are refused at parse time. */
    cases[5].name = "frame-wrap";
    cases[5].want = SCRIPT_ERR_FRAME_RANGE;
    cases[5].text = "# LYNX-PLAY 1\n4294967295 0x000\n";
    cases[6].name = "frame-billions";
    cases[6].want = SCRIPT_ERR_FRAME_RANGE;
    cases[6].text = "# LYNX-PLAY 1\n2000000000 0x000\n";
    /* The cap itself is accepted; one frame past it is refused. */
    cases[8].name = "frame-at-cap";
    cases[8].want = SCRIPT_OK;
    cases[8].text = "# LYNX-PLAY 1\n20000 0x000\n";
    cases[9].name = "frame-over-cap";
    cases[9].want = SCRIPT_ERR_FRAME_RANGE;
    cases[9].text = "# LYNX-PLAY 1\n20001 0x000\n";

    /* The 4097-record case is built here rather than embedded as a literal. */
    {
        size_t used = 0;
        size_t frame;
        const char *header = "# LYNX-PLAY 1\n";
        used = strlen(header);
        memcpy(big, header, used);
        for (frame = 1; frame <= MAX_SCRIPT_RECORDS + 1u; frame++) {
            int wrote = snprintf(big + used, sizeof big - used, "%u 0x000\n",
                                 (unsigned)frame);
            if (wrote < 0 || (size_t)wrote >= sizeof big - used) {
                return 1;
            }
            used += (size_t)wrote;
        }
        cases[7].name = "record-count";
        cases[7].want = SCRIPT_ERR_RECORDS;
        cases[7].text = big;
    }

    for (i = 0; i < 10u; i++) {
        play_script script;
        script_error got = parse_script(cases[i].text, strlen(cases[i].text), &script);
        if (got != cases[i].want) {
            printf("PARSER-CONTROL %s FAILED (got %s, want %s)\n", cases[i].name,
                   script_error_name(got), script_error_name(cases[i].want));
            return 1;
        }
        printf("PARSER-CONTROL %s ok\n", cases[i].name);
    }
    return 0;
}

static uint32_t profile_id(const char *name)
{
    if (strcmp(name, "lynx1") == 0) {
        return LYNX_PROFILE_LYNX1;
    }
    if (strcmp(name, "lynx2") == 0) {
        return LYNX_PROFILE_LYNX2;
    }
    return LYNX_PROFILE_NONE;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: rock_blaster_play --lnx PATH --lbl PATH --script PATH "
            "--profile lynx1|lynx2\n"
            "       rock_blaster_play --self-test\n");
}

int main(int argc, char **argv)
{
    const char *lnx_path = NULL;
    const char *lbl_path = NULL;
    const char *script_path = NULL;
    const char *profile_name = NULL;
    char *lnx = NULL;
    char *lbl = NULL;
    char *script_text = NULL;
    size_t lnx_len = 0;
    size_t lbl_len = 0;
    size_t script_len = 0;
    symbols sym;
    play_script script;
    script_error parse_status;
    uint32_t profile;
    lynx_config cfg;
    lynx_machine_options options;
    lynx_machine *machine = NULL;
    void *machine_mem = NULL;
    size_t machine_size;
    size_t machine_align;
    lynx_status status;
    lynx_identity identity;
    char content_hex[65];
    uint8_t *pens = NULL;
    uint8_t *palettes = NULL;
    uint64_t *line_ticks = NULL;
    lynx_pcm_frame *pcm = NULL;
    lynx_audio_event *events = NULL;
    lynx_av_buffers buffers;
    lynx__sha256 frame_hash;
    lynx__sha256 pcm_hash;
    lynx__sha256 sequence_hash;
    uint8_t digest[32];
    char frame_hex[65];
    char pcm_hex[65];
    char sequence_hex[65];
    uint64_t pcm_total = 0;
    uint64_t pcm_nonzero = 0;
    uint64_t pair_events[2] = {0, 0};
    uint64_t pair_nonzero[2] = {0, 0};
    double pair_sumsq[2] = {0.0, 0.0};
    uint32_t script_index = 0;
    uint32_t mask = 0;
    uint64_t calls;
    uint32_t thrust_last_frame = 0;
    uint64_t call;
    int saw_title = 0;
    int saw_playing = 0;
    int saw_left_decrease = 0;
    int saw_bullet = 0;
    int saw_render_after_thrust = 0;
    int have_last = 0;
    int have_final = 0;
    guest_sample last;
    guest_sample final;
    int rc = 1;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--self-test") == 0) {
            return run_self_test();
        } else if (strcmp(argv[i], "--lnx") == 0 && i + 1 < argc) {
            lnx_path = argv[++i];
        } else if (strcmp(argv[i], "--lbl") == 0 && i + 1 < argc) {
            lbl_path = argv[++i];
        } else if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script_path = argv[++i];
        } else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            profile_name = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (lnx_path == NULL || lbl_path == NULL || script_path == NULL ||
        profile_name == NULL) {
        usage();
        return 2;
    }
    profile = profile_id(profile_name);
    if (profile == LYNX_PROFILE_NONE) {
        fprintf(stderr, "rock_blaster_play: unknown profile %s\n", profile_name);
        return 2;
    }

    if (read_bounded(lnx_path, MAX_LNX_BYTES, &lnx, &lnx_len) != 0) {
        fprintf(stderr, "rock_blaster_play: cannot read %s within %u bytes\n",
                lnx_path, (unsigned)MAX_LNX_BYTES);
        goto done;
    }
    if (read_bounded(lbl_path, MAX_LBL_BYTES, &lbl, &lbl_len) != 0) {
        fprintf(stderr, "rock_blaster_play: cannot read %s within %u bytes\n",
                lbl_path, (unsigned)MAX_LBL_BYTES);
        goto done;
    }
    if (read_bounded(script_path, MAX_SCRIPT_BYTES, &script_text, &script_len) != 0) {
        fprintf(stderr, "rock_blaster_play: cannot read %s within %u bytes\n",
                script_path, (unsigned)MAX_SCRIPT_BYTES);
        goto done;
    }
    if (parse_lbl(lbl, lbl_len, &sym) != 0) {
        fprintf(stderr, "rock_blaster_play: %s lacks a required symbol\n", lbl_path);
        goto done;
    }
    parse_status = parse_script(script_text, script_len, &script);
    if (parse_status != SCRIPT_OK) {
        fprintf(stderr, "rock_blaster_play: script refused: %s\n",
                script_error_name(parse_status));
        goto done;
    }

    machine_size = lynx_machine_size();
    machine_align = lynx_machine_align();
    if (posix_memalign(&machine_mem, machine_align, machine_size) != 0) {
        fprintf(stderr, "rock_blaster_play: cannot allocate the machine\n");
        goto done;
    }
    lynx_config_default(&cfg);
    cfg.profile = profile;
    cfg.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    cfg.ram_policy = LYNX_RAM_POLICY_ZERO;
    options.struct_size = sizeof options;
    options.flags = LYNX_MACHINE_UART;
    status = lynx_machine_init_ex(machine_mem, machine_size, &cfg, &options, &machine);
    if (status != LYNX_OK) {
        fprintf(stderr, "rock_blaster_play: machine init failed (%u)\n", (unsigned)status);
        goto done;
    }

    status = lynx_load_lnx(machine, (const uint8_t *)lnx, lnx_len);
    if (status == LYNX_ERR_LNX_NO_ENTRY) {
        status = lynx_load_lnx_shim(machine, (const uint8_t *)lnx, lnx_len);
    }
    if (status != LYNX_OK) {
        fprintf(stderr, "rock_blaster_play: load failed (%u)\n", (unsigned)status);
        goto done;
    }
    if (lynx_get_identity(machine, &identity) != LYNX_OK) {
        fprintf(stderr, "rock_blaster_play: identity read failed\n");
        goto done;
    }
    lynx__sha256_hex(identity.content_sha256, content_hex);
    if (identity.content_format != LYNX_CONTENT_LNX ||
        identity.startup_tier != LYNX_STARTUP_SHIM ||
        identity.entry_addr != 0xFE00u ||
        identity.object_len != EXPECTED_LNX_BYTES ||
        strcmp(content_hex, EXPECTED_CONTENT_SHA256) != 0) {
        fprintf(stderr, "rock_blaster_play: identity mismatch\n");
        goto done;
    }
    printf("IDENTITY profile=%s content_format=lnx startup_tier=shim "
           "entry_addr=0xfe00 object_len=%u content_sha256=%s\n",
           profile_name, (unsigned)identity.object_len, content_hex);

    pens = (uint8_t *)malloc(LYNX_FRAME_PENS_CAPACITY);
    palettes = (uint8_t *)malloc(LYNX_FRAME_PALETTE_CAPACITY);
    line_ticks = (uint64_t *)malloc(LYNX_FRAME_LINE_TICKS_CAPACITY * sizeof *line_ticks);
    pcm = (lynx_pcm_frame *)malloc(PCM_CAPACITY * sizeof *pcm);
    events = (lynx_audio_event *)malloc(EVENT_CAPACITY * sizeof *events);
    if (pens == NULL || palettes == NULL || line_ticks == NULL ||
        pcm == NULL || events == NULL) {
        fprintf(stderr, "rock_blaster_play: cannot allocate the capture buffers\n");
        goto done;
    }

    memset(&buffers, 0, sizeof buffers);
    buffers.struct_size = sizeof buffers;
    buffers.frame.struct_size = sizeof(lynx_frame_buffers);
    buffers.frame.pens = pens;
    buffers.frame.pens_capacity = LYNX_FRAME_PENS_CAPACITY;
    buffers.frame.palettes = palettes;
    buffers.frame.palettes_capacity = LYNX_FRAME_PALETTE_CAPACITY;
    buffers.frame.line_ticks = line_ticks;
    buffers.frame.line_ticks_capacity = LYNX_FRAME_LINE_TICKS_CAPACITY;
    buffers.pcm = pcm;
    buffers.pcm_capacity = PCM_CAPACITY;
    buffers.events = events;
    buffers.event_capacity = EVENT_CAPACITY;

    lynx__sha256_init(&frame_hash);
    lynx__sha256_init(&pcm_hash);
    lynx__sha256_init(&sequence_hash);

    calls = (uint64_t)script.records[script.count - 1u].frame + FRAME_TAIL;
    if (calls < 200u) {
        calls = 200u;
    }

    for (call = 1u; call <= calls; call++) {
        lynx_av_result result;
        uint32_t e;
        size_t p;

        while (script_index < script.count &&
               script.records[script_index].frame == call) {
            mask = script.records[script_index].mask;
            if ((mask & LYNX_INPUT_B) != 0u) {
                thrust_last_frame = (uint32_t)call;
            }
            script_index++;
        }
        if (lynx_set_input(machine, mask) != LYNX_OK) {
            fail("lynx_set_input refused");
            goto done;
        }
        memset(&result, 0, sizeof result);
        result.struct_size = sizeof result;
        status = lynx_advance_av(machine, FRAME_BUDGET, &buffers, &result);
        if (status != LYNX_OK) {
            fail("lynx_advance_av returned a status");
            goto done;
        }
        if (result.stop != LYNX_STOP_FRAME && result.stop != LYNX_STOP_BUDGET) {
            fail("unexpected advance stop");
            goto done;
        }

        pcm_total += result.pcm_count;
        for (p = 0; p < (size_t)result.pcm_count; p++) {
            if (pcm[p].left != 0 || pcm[p].right != 0) {
                pcm_nonzero++;
            }
        }
        hash_pcm(&pcm_hash, pcm, (size_t)result.pcm_count);

        for (e = 0; e < result.event_count; e++) {
            const lynx_audio_event *event = &events[e];
            unsigned pair;
            if (event->channel > 3u) {
                continue;
            }
            pair = event->channel < 2u ? 0u : 1u;
            pair_events[pair]++;
            if (event->after_output != 0) {
                pair_nonzero[pair]++;
            }
            pair_sumsq[pair] += (double)event->after_output *
                                (double)event->after_output;
        }

        if (result.stop == LYNX_STOP_FRAME && result.frame_sequence != 0u &&
            result.row_count != 0u) {
            guest_sample current;
            if (read_guest(machine, &sym, &current) != 0) {
                fail("guest symbol read failed");
                goto done;
            }
            hash_frame(&frame_hash, pens, palettes, line_ticks, result.row_count);

            if (current.gs_state == 0u) {
                saw_title = 1;
            }
            if (current.gs_state == 1u && current.gs_lives == 3 &&
                current.gs_level == 1u && current.gs_rock_count == 4) {
                saw_playing = 1;
            }
            if ((mask & LYNX_INPUT_LEFT) != 0u && have_last != 0 &&
                current.gs_state != 0u &&
                current.ship_angle < last.ship_angle) {
                saw_left_decrease = 1;
            }
            if (current.bl_active0 != 0u) {
                saw_bullet = 1;
            }
            if (thrust_last_frame != 0u && call > thrust_last_frame &&
                current.gs_state == 1u) {
                saw_render_after_thrust = 1;
            }

            if (have_last == 0 || evidence_differs(&last, &current) != 0) {
                char line[256];
                int wrote = snprintf(line, sizeof line,
                                     "PLAY-EVIDENCE frame=%u gs_state=%u "
                                     "gs_score=%u gs_lives=%d ship_angle=%u",
                                     (unsigned)call, (unsigned)current.gs_state,
                                     (unsigned)current.gs_score,
                                     current.gs_lives,
                                     (unsigned)current.ship_angle);
                if (wrote < 0 || (size_t)wrote >= sizeof line) {
                    fail("evidence line overflow");
                    goto done;
                }
                printf("%s\n", line);
                lynx__sha256_update(&sequence_hash, line, strlen(line));
                lynx__sha256_update(&sequence_hash, "\n", 1u);
            }
            last = current;
            have_last = 1;
            final = current;
            have_final = 1;
        }
    }

    if (saw_title == 0) {
        fail("title state 0 not observed");
        goto done;
    }
    if (saw_playing == 0) {
        fail("playing state lives=3 level=1 rocks=4 not observed");
        goto done;
    }
    if (saw_left_decrease == 0) {
        fail("holding LEFT did not decrease ship_angle");
        goto done;
    }
    if (saw_bullet == 0) {
        fail("firing did not set bl_active[0]");
        goto done;
    }
    if (saw_render_after_thrust == 0) {
        fail("guest stopped rendering after the B thrust hold");
        goto done;
    }
    if (have_final == 0) {
        fail("no renderable frame");
        goto done;
    }
    if (final.gs_score == 0u) {
        fail("final gs_score is 0");
        goto done;
    }
    if (final.gs_lives >= 3) {
        fail("final gs_lives is not below 3");
        goto done;
    }
    if (pcm_total == 0u || pcm_nonzero == 0u) {
        fail("no non-zero PCM sample");
        goto done;
    }
    for (i = 0; i < 2; i++) {
        if (pair_events[i] == 0u || pair_nonzero[i] == 0u ||
            pair_sumsq[i] <= 0.0) {
            fail("an audio channel pair is silent");
            goto done;
        }
    }

    lynx__sha256_final(&frame_hash, digest);
    lynx__sha256_hex(digest, frame_hex);
    lynx__sha256_final(&pcm_hash, digest);
    lynx__sha256_hex(digest, pcm_hex);
    lynx__sha256_final(&sequence_hash, digest);
    lynx__sha256_hex(digest, sequence_hex);

    printf("AUDIO-PAIR 0/1 events=%llu nonzero=%llu rms=%.6f\n",
           (unsigned long long)pair_events[0],
           (unsigned long long)pair_nonzero[0],
           sqrt(pair_sumsq[0] / (double)pair_events[0]));
    printf("AUDIO-PAIR 2/3 events=%llu nonzero=%llu rms=%.6f\n",
           (unsigned long long)pair_events[1],
           (unsigned long long)pair_nonzero[1],
           sqrt(pair_sumsq[1] / (double)pair_events[1]));
    printf("PCM-SAMPLES total=%llu nonzero=%llu\n",
           (unsigned long long)pcm_total, (unsigned long long)pcm_nonzero);
    printf("FRAME-SHA256 %s\n", frame_hex);
    printf("PCM-SHA256 %s\n", pcm_hex);
    printf("PLAY-SEQUENCE-SHA256 %s\n", sequence_hex);
    rc = 0;

done:
    if (machine != NULL) {
        lynx_machine_deinit(machine);
    }
    free(machine_mem);
    free(pens);
    free(palettes);
    free(line_ticks);
    free(pcm);
    free(events);
    free(lnx);
    free(lbl);
    free(script_text);
    return rc;
}
