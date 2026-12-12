#include "internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static int set_display(lynx_machine *m)
{
    if (!lynx__timer_write(&m->timer_bank, 0xFD00u, 0x9Eu) ||
        !lynx__timer_write(&m->timer_bank, 0xFD01u, 0x18u) ||
        !lynx__timer_write(&m->timer_bank, 0xFD08u, 0x68u) ||
        !lynx__timer_write(&m->timer_bank, 0xFD09u, 0x1Fu) ||
        !lynx__video_write(&m->video, 0xFD93u, 0x29u) ||
        !lynx__video_write(&m->video, 0xFD94u, 0x00u) ||
        !lynx__video_write(&m->video, 0xFD95u, 0x20u) ||
        !lynx__video_write(&m->video, 0xFD92u, 0x01u)) return 1;
    m->mapctl = 0x0Cu;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 10) return 1;
    FILE *file = fopen(argv[1], "rb");
    if (file == NULL) return 1;
    uint8_t bll[65536];
    const size_t length = fread(bll, 1, sizeof bll, file);
    if (fclose(file) != 0 || length <= 10 || length == sizeof bll) return 1;

    lynx_config cfg;
    lynx_config_default(&cfg);
    cfg.profile = (uint32_t)strtoul(argv[2], NULL, 10);
    cfg.timing_policy = (uint32_t)strtoul(argv[3], NULL, 10);
    const uint32_t hold = (uint32_t)strtoul(argv[4], NULL, 10);
    const uint32_t done = (uint32_t)strtoul(argv[5], NULL, 16);
    const uint32_t result_start = (uint32_t)strtoul(argv[6], NULL, 16);
    const uint32_t probe = (uint32_t)strtoul(argv[7], NULL, 16);
    const uint32_t model = (uint32_t)strtoul(argv[8], NULL, 16);
    const uint32_t caller = (uint32_t)strtoul(argv[9], NULL, 16);
    if (cfg.profile < LYNX_PROFILE_LYNX1 || cfg.profile > LYNX_PROFILE_LYNX2 ||
        cfg.timing_policy > LYNX_TIMING_POLICY_VIDEO_POLICY2 ||
        (cfg.timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2 && (hold == 0u || hold > 48u)) ||
        (cfg.timing_policy == LYNX_TIMING_POLICY_LEGACY_FLAT5 && hold != 0u) ||
        (cfg.timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1 && hold != 5u) ||
        done > 65535u || result_start > 65536u - 18u || probe > 65535u || model > 65535u ||
        caller < 0x01F9u || caller - 0x01F6u >= length) return 1;
    void *storage = malloc(lynx_machine_size());
    lynx_machine *m = NULL;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    lynx_identity identity;
    uint64_t tick = 0u, used = 0u, grant_count = 0u, first_grant = 0u, last_release = 0u;
    int initial_clear_seen = 0, requested_done = 0;
    int result = 1;
    if (storage == NULL ||
        lynx_machine_init(storage, lynx_machine_size(), &cfg, &m) != LYNX_OK ||
        lynx_load_bll(m, bll, length) != LYNX_OK ||
        lynx_get_identity(m, &identity) != LYNX_OK ||
        identity.startup_tier != LYNX_STARTUP_A ||
        (cfg.timing_policy != LYNX_TIMING_POLICY_LEGACY_FLAT5 && set_display(m) != 0) ||
        lynx_watch_configure(m, done, 1u) != LYNX_OK) goto out;
    while (tick < 1000000u) {
        if (lynx_advance(m, 1u, &used, &stop) != LYNX_OK || used != 1u) goto out;
        tick++;
        if (last_release != m->video.dma_busy_until) {
            const uint64_t release = m->video.dma_busy_until;
            if (hold == 0u || release < hold || release - hold + 1u != tick) goto out;
            if (grant_count == 0u) first_grant = release - hold;
            grant_count++;
            last_release = release;
        }
        if (stop == LYNX_STOP_WATCH) {
            lynx_watch_event event;
            if (lynx_watch_get(m, &event) != LYNX_OK || event.address != done || event.return_tick != tick) goto out;
            if (event.value == 0u && initial_clear_seen == 0) {
                initial_clear_seen = 1;
                if (lynx_watch_configure(m, done, 1u) != LYNX_OK) goto out;
                continue;
            }
            if (event.value == 0xA5u && initial_clear_seen != 0) {
                requested_done = 1;
                break;
            }
            goto out;
        }
        if (stop != LYNX_STOP_BUDGET) goto out;
    }
    if (!requested_done || m->ram[probe] != 2u - cfg.profile ||
        m->ram[model] != 0xA0u + cfg.profile || m->cpu.req_addr != caller + 10u ||
        m->cpu.s != 0xFFu || (cfg.timing_policy != LYNX_TIMING_POLICY_LEGACY_FLAT5 && grant_count == 0u)) goto out;
    printf("%u\t%u\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64,
           cfg.timing_policy, cfg.profile, hold, tick, grant_count, first_grant, last_release);
    for (unsigned i = 0u; i < 18u; i++) printf("\t%02x", m->ram[result_start + i]);
    putchar('\n');
    result = 0;
out:
    if (result != 0 && m != NULL) {
        fprintf(stderr, "timer sweep transport failure: policy=%u profile=%u hold=%u tick=%" PRIu64
                " stop=%u addr=$%04x pc=$%04x s=$%02x\n",
                cfg.timing_policy, cfg.profile, hold, tick, stop, m->cpu.req_addr, m->cpu.pc, m->cpu.s);
    }
    free(storage);
    return result;
}
