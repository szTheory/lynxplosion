/* Bounded raw-video capture and versioned software grant policy. The timer
   bank notifies this module only with the borrow mask from one application;
   sticky timer status is never used as a frame or line event source. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "internal.h"

enum {
    DISPCTL = 0xFD92u,
    PBKUP = 0xFD93u,
    DISPADDR_LO = 0xFD94u,
    DISPADDR_HI = 0xFD95u,
    VIDEO_DMA_TICKS = LYNX__VIDEO_DMA_TICKS,
    REFRESH_PERIOD = LYNX__VIDEO_REFRESH_PERIOD,
    POLICY2_GROUP_BYTES = LYNX__VIDEO_POLICY2_GROUP_BYTES,
    POLICY2_GROUP_PERIOD = LYNX__VIDEO_POLICY2_GROUP_PERIOD_TICKS,
    POLICY2_GROUP_OFFSET = LYNX__VIDEO_POLICY2_GROUP_OFFSET_TICKS,
    POLICY2_GROUP_HOLD = LYNX__VIDEO_POLICY2_GROUP_HOLD_TICKS,
    POLICY2_ACTIVE_TICKS = LYNX__VIDEO_POLICY2_ACTIVE_TICKS,
    VISIBLE_FIRST_ORDINAL = 3u,
    VISIBLE_LAST_ORDINAL = 104u
};

_Static_assert(LYNX_FRAME_ROW_BYTES ==
                   LYNX__VIDEO_POLICY2_GROUP_BYTES * LYNX__VIDEO_POLICY2_GROUPS_PER_LINE,
               "VIDEO_POLICY2 groups exactly cover one 80-byte row");
_Static_assert(LYNX__VIDEO_POLICY2_ACTIVE_TICKS == 1920u,
               "VIDEO_POLICY2 active transfer has ten 192-tick groups");
_Static_assert(LYNX__VIDEO_POLICY2_GROUP_OFFSET_TICKS >= 8u &&
                   LYNX__VIDEO_POLICY2_GROUP_OFFSET_TICKS <= 12u,
               "VIDEO_POLICY2 phase point stays within the observed range");
_Static_assert(LYNX__VIDEO_POLICY2_GROUP_HOLD_TICKS == 40u,
               "VIDEO_POLICY2 group hold is eight five-tick RAM cycles");

static void clear_capture(lynx__video_state *video)
{
    video->row_active = 0u;
    video->capture_rows = 0u;
    video->dma_cursor = 0u;
    video->capture_partial = 0u;
    video->dma_next_tick = 0u;
    video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_NONE;
    video->policy2_prefetch_ordinal = 0u;
    memset(video->pens, 0, sizeof video->pens);
    memset(video->palettes, 0, sizeof video->palettes);
    memset(video->line_ticks, 0, sizeof video->line_ticks);
}

/* Rows are published only after all 80 DMA bytes have arrived. A later row
   reuses this slot; clearing the dropped partial observation prevents stale
   bytes or metadata from leaking into an otherwise unused row. The bus grants
   and guest time already consumed are unaffected. */
static void discard_incomplete_row(lynx__video_state *video)
{
    const size_t row = (size_t)video->capture_rows;
    video->capture_partial = 1u;
    video->row_active = 0u;
    video->dma_cursor = 0u;
    video->dma_next_tick = 0u;
    if (row < LYNX_FRAME_MAX_ROWS) {
        memset(video->pens + row * LYNX_FRAME_ROW_BYTES, 0, LYNX_FRAME_ROW_BYTES);
        memset(video->palettes + row * 32u, 0, 32u);
        video->line_ticks[row] = 0u;
    }
}

void lynx__video_init(lynx__video_state *video, uint32_t timing_policy)
{
    if (video == NULL) {
        return;
    }
    memset(video, 0, sizeof *video);
    const uint32_t video_policy = timing_policy == LYNX_TIMING_POLICY_SUZY1 ?
                                      LYNX_TIMING_POLICY_VIDEO_POLICY2 : timing_policy;
    video->timing_policy = (uint8_t)video_policy;
    if (video_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1 ||
        video_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2) {
        video->refresh_next_tick = REFRESH_PERIOD;
    }
}

bool lynx__timing_policy_video2_compatible(uint32_t timing_policy)
{
    return timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2 ||
           timing_policy == LYNX_TIMING_POLICY_SUZY1;
}

bool lynx__video_dispctl_valid(uint32_t timing_policy, uint8_t value)
{
    return value <= 1u ||
           (lynx__timing_policy_video2_compatible(timing_policy) &&
            (value == 0x0Cu || value == 0x0Du));
}

uint64_t lynx__video_policy2_active_offset(uint64_t line_period_ticks)
{
    return line_period_ticks > POLICY2_ACTIVE_TICKS ?
               line_period_ticks - POLICY2_ACTIVE_TICKS : 0u;
}

bool lynx__video_available(uint16_t addr)
{
    return addr == DISPCTL || addr == PBKUP || addr == DISPADDR_LO || addr == DISPADDR_HI ||
           (addr >= 0xFDA0u && addr <= 0xFDAFu) ||
           (addr >= 0xFDB0u && addr <= 0xFDBFu);
}

uint8_t lynx__video_peek(const lynx__video_state *video, uint16_t addr)
{
    if (video == NULL) {
        return 0u;
    }
    if (addr == DISPCTL) return video->dispctl;
    if (addr == PBKUP) return video->pbkup;
    if (addr == DISPADDR_LO) return (uint8_t)video->backup_addr;
    if (addr == DISPADDR_HI) return (uint8_t)(video->backup_addr >> 8);
    if (addr >= 0xFDA0u && addr <= 0xFDAFu) return video->palette[addr - 0xFDA0u];
    if (addr >= 0xFDB0u && addr <= 0xFDBFu) return video->palette[16u + addr - 0xFDB0u];
    return 0u;
}

bool lynx__video_write(lynx__video_state *video, uint16_t addr, uint8_t value)
{
    if (video == NULL) {
        return false;
    }
    if (addr == DISPCTL) {
        if (!lynx__video_dispctl_valid(video->timing_policy, value)) return false;
        if ((value & 1u) == 0u &&
            (video->row_active != 0u ||
             video->policy2_prefetch_state != LYNX__VIDEO_POLICY2_PREFETCH_NONE)) {
            /* A disabled mid-row stream is abandoned. A later enable waits
               for the next Timer 0 row edge instead of replaying stale work. */
            if (video->row_active != 0u) {
                discard_incomplete_row(video);
            } else {
                video->capture_partial = 1u;
                if (video->capture_rows < LYNX_FRAME_MAX_ROWS) {
                    const size_t row = (size_t)video->capture_rows;
                    memset(video->pens + row * LYNX_FRAME_ROW_BYTES, 0,
                           POLICY2_GROUP_BYTES);
                    memset(video->palettes + row * 32u, 0, 32u);
                    video->line_ticks[row] = 0u;
                }
                video->dma_cursor = 0u;
                video->dma_next_tick = 0u;
            }
            video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_NONE;
            video->policy2_prefetch_ordinal = 0u;
        }
        video->dispctl = value;
        return true;
    }
    if (addr == PBKUP) {
        video->pbkup = value;
        return true;
    }
    if (addr == DISPADDR_LO) {
        video->backup_addr = (uint16_t)((video->backup_addr & 0xFF00u) | value);
        return true;
    }
    if (addr == DISPADDR_HI) {
        video->backup_addr = (uint16_t)((video->backup_addr & 0x00FFu) |
                                        ((uint32_t)value << 8));
        return true;
    }
    if (addr >= 0xFDA0u && addr <= 0xFDAFu) {
        /* Green carries only four color bits; keep the canonical device
           backing and every later row snapshot within that representation. */
        video->palette[addr - 0xFDA0u] = (uint8_t)(value & 0x0Fu);
        return true;
    }
    if (addr >= 0xFDB0u && addr <= 0xFDBFu) {
        video->palette[16u + addr - 0xFDB0u] = value;
        return true;
    }
    return false;
}

bool lynx__video_next_dma(const lynx__video_state *video, uint64_t now, uint64_t *tick)
{
    if (video == NULL || tick == NULL || (video->dispctl & 1u) == 0u) return false;
    if (video->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1) {
        if (video->row_active == 0u || video->dma_cursor >= LYNX_FRAME_ROW_BYTES) return false;
    } else if (video->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2) {
        const bool row_group = video->row_active != 0u && video->dma_cursor < LYNX_FRAME_ROW_BYTES;
        const bool prefetch_pending =
            video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_PENDING;
        const bool target_valid =
            video->policy2_prefetch_ordinal >= VISIBLE_FIRST_ORDINAL &&
            video->policy2_prefetch_ordinal <= VISIBLE_LAST_ORDINAL;
        if (video->policy2_prefetch_state > LYNX__VIDEO_POLICY2_PREFETCH_READY ||
            (video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_READY &&
             video->row_active != 0u) || (prefetch_pending && !target_valid) ||
            (!row_group && !prefetch_pending) || video->dma_next_tick == 0u ||
            video->dma_cursor % POLICY2_GROUP_BYTES != 0u ||
            (prefetch_pending && video->dma_cursor != 0u)) return false;
    } else {
        return false;
    }
    uint64_t grant = video->dma_next_tick;
    if (grant < video->dma_busy_until) grant = video->dma_busy_until;
    if (grant < video->refresh_busy_until) grant = video->refresh_busy_until;
    if (grant < now) grant = now;
    *tick = grant;
    return true;
}

bool lynx__video_next_refresh(const lynx__video_state *video, uint64_t now, uint64_t *tick)
{
    if (video == NULL || tick == NULL ||
        (video->timing_policy != LYNX_TIMING_POLICY_VIDEO_POLICY1 &&
         video->timing_policy != LYNX_TIMING_POLICY_VIDEO_POLICY2) ||
        video->refresh_next_tick == 0u) {
        return false;
    }
    uint64_t grant = video->refresh_next_tick;
    if (grant < video->dma_busy_until) grant = video->dma_busy_until;
    if (grant < video->refresh_busy_until) grant = video->refresh_busy_until;
    if (grant < now) grant = now;
    *tick = grant;
    return true;
}

static void policy2_schedule_group1(lynx__video_state *video, size_t row);

void lynx__video_dma_apply(lynx__video_state *video, const uint8_t *ram, uint64_t tick)
{
    if (video != NULL && video->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2) {
        if (ram == NULL || (video->dispctl & 1u) == 0u ||
            video->capture_rows >= LYNX_FRAME_MAX_ROWS ||
            video->policy2_prefetch_state > LYNX__VIDEO_POLICY2_PREFETCH_READY ||
            (video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_READY &&
             video->row_active != 0u) ||
            (video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_PENDING &&
             (video->policy2_prefetch_ordinal < VISIBLE_FIRST_ORDINAL ||
              video->policy2_prefetch_ordinal > VISIBLE_LAST_ORDINAL)) ||
            (video->row_active == 0u &&
             video->policy2_prefetch_state != LYNX__VIDEO_POLICY2_PREFETCH_PENDING) ||
            (video->row_active != 0u && video->dma_cursor >= LYNX_FRAME_ROW_BYTES) ||
            video->dma_cursor % POLICY2_GROUP_BYTES != 0u ||
            (video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_PENDING &&
             video->dma_cursor != 0u) ||
            tick < video->dma_next_tick || tick < video->dma_busy_until ||
            tick < video->refresh_busy_until || tick > UINT64_MAX - POLICY2_GROUP_HOLD) {
            return;
        }
        const size_t row = (size_t)video->capture_rows;
        const uint8_t cursor = video->dma_cursor;
        for (uint32_t byte = 0u; byte < POLICY2_GROUP_BYTES; byte++) {
            video->pens[row * LYNX_FRAME_ROW_BYTES + cursor + byte] = ram[video->dispaddr];
            video->dispaddr++;
        }
        const uint64_t scheduled_tick = video->dma_next_tick;
        video->dma_busy_until = tick + POLICY2_GROUP_HOLD;

        if (video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_PENDING) {
            if (video->row_active == 0u) {
                /* A next-line G0 may be in Mikey before its line metadata is
                   known. The frame slot remains private until Timer 0 starts
                   that line. */
                video->dma_cursor = (uint8_t)POLICY2_GROUP_BYTES;
                video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_READY;
                video->dma_next_tick = 0u;
                return;
            }
            video->dma_cursor = (uint8_t)POLICY2_GROUP_BYTES;
            video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_NONE;
            video->policy2_prefetch_ordinal = 0u;
            policy2_schedule_group1(video, row);
            return;
        }

        if (video->dma_cursor == 0u) {
            /* The first visible line has one special G0 at the Timer 0 borrow. */
            video->dma_cursor = (uint8_t)POLICY2_GROUP_BYTES;
            policy2_schedule_group1(video, row);
            return;
        }

        video->dma_cursor = (uint8_t)(video->dma_cursor + POLICY2_GROUP_BYTES);
        if (video->dma_cursor == LYNX_FRAME_ROW_BYTES) {
            video->row_active = 0u;
            video->dma_cursor = 0u;
            video->dma_next_tick = 0u;
            video->capture_rows++;
            if (video->line_ordinal < VISIBLE_LAST_ORDINAL &&
                video->capture_rows < LYNX_FRAME_MAX_ROWS &&
                scheduled_tick <= UINT64_MAX - POLICY2_GROUP_PERIOD) {
                video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_PENDING;
                video->policy2_prefetch_ordinal = (uint8_t)(video->line_ordinal + 1u);
                video->dma_next_tick = scheduled_tick + POLICY2_GROUP_PERIOD;
            }
        } else if (scheduled_tick <= UINT64_MAX - POLICY2_GROUP_PERIOD) {
            video->dma_next_tick = scheduled_tick + POLICY2_GROUP_PERIOD;
        } else {
            video->dma_next_tick = 0u;
            video->capture_partial = 1u;
        }
        return;
    }
    if (video == NULL || ram == NULL ||
        video->timing_policy != LYNX_TIMING_POLICY_VIDEO_POLICY1 || video->row_active == 0u ||
        (video->dispctl & 1u) == 0u || video->capture_rows >= LYNX_FRAME_MAX_ROWS ||
        video->dma_cursor >= LYNX_FRAME_ROW_BYTES || tick < video->dma_next_tick ||
        tick < video->dma_busy_until || tick < video->refresh_busy_until ||
        tick > UINT64_MAX - VIDEO_DMA_TICKS) {
        return;
    }
    const size_t row = (size_t)video->capture_rows;
    video->pens[row * LYNX_FRAME_ROW_BYTES + video->dma_cursor] = ram[video->dispaddr];
    video->dispaddr++;
    video->dma_cursor++;
    video->dma_busy_until = tick + VIDEO_DMA_TICKS;
    if (video->dma_cursor == LYNX_FRAME_ROW_BYTES) {
        video->row_active = 0u;
        video->dma_cursor = 0u;
        video->dma_next_tick = 0u;
        video->capture_rows++;
    } else {
        video->dma_next_tick = tick + VIDEO_DMA_TICKS;
    }
}

void lynx__video_refresh_apply(lynx__video_state *video, uint64_t tick)
{
    if (video == NULL || video->refresh_next_tick == 0u ||
        tick < video->refresh_next_tick || tick < video->dma_busy_until ||
        tick < video->refresh_busy_until || tick > UINT64_MAX - VIDEO_DMA_TICKS) {
        return;
    }
    const uint64_t previous_deadline = video->refresh_next_tick;
    video->refresh_busy_until = tick + VIDEO_DMA_TICKS;
    const uint64_t elapsed = tick - previous_deadline;
    const uint64_t periods = elapsed / REFRESH_PERIOD + 1u;
    video->refresh_next_tick = periods <= (UINT64_MAX - previous_deadline) / REFRESH_PERIOD ?
                                   previous_deadline + periods * REFRESH_PERIOD : 0u;
}

static void begin_visible_row(lynx__video_state *video, uint64_t tick)
{
    if ((video->dispctl & 1u) == 0u || video->capture_rows >= LYNX_FRAME_MAX_ROWS) {
        return;
    }
    if (video->row_active != 0u) {
        discard_incomplete_row(video);
    }
    const size_t row = (size_t)video->capture_rows;
    /* MUTATION_ANCHOR: video.palette-row-snapshot */
    memcpy(video->palettes + row * 32u, video->palette, 32u);
    video->line_ticks[row] = tick;
    video->row_active = 1u;
    video->dma_cursor = 0u;
    video->dma_next_tick = tick <= UINT64_MAX - VIDEO_DMA_TICKS ?
                               tick + VIDEO_DMA_TICKS : UINT64_MAX;
}

static void policy2_clear_prefetch(lynx__video_state *video, bool clear_ready_bytes)
{
    if (clear_ready_bytes &&
        video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_READY &&
        video->capture_rows < LYNX_FRAME_MAX_ROWS) {
        const size_t row = (size_t)video->capture_rows;
        memset(video->pens + row * LYNX_FRAME_ROW_BYTES, 0, POLICY2_GROUP_BYTES);
    }
    video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_NONE;
    video->policy2_prefetch_ordinal = 0u;
}

static void policy2_schedule_group1(lynx__video_state *video, size_t row)
{
    if (video->policy2_line_period_ticks == 0u) {
        discard_incomplete_row(video);
        return;
    }
    const uint64_t active_offset =
        lynx__video_policy2_active_offset(video->policy2_line_period_ticks);
    const uint64_t line_start = video->line_ticks[row];
    if (active_offset <= UINT64_MAX - POLICY2_GROUP_OFFSET &&
        line_start <= UINT64_MAX - active_offset - POLICY2_GROUP_OFFSET) {
        video->dma_next_tick = line_start + active_offset + POLICY2_GROUP_OFFSET;
    } else {
        discard_incomplete_row(video);
    }
}

static void policy2_start_row_metadata(lynx__video_state *video, uint64_t tick)
{
    const size_t row = (size_t)video->capture_rows;
    memcpy(video->palettes + row * 32u, video->palette, 32u);
    video->line_ticks[row] = tick;
    video->row_active = 1u;
}

static void begin_visible_row_policy2(lynx__video_state *video, uint64_t tick)
{
    if ((video->dispctl & 1u) == 0u || video->capture_rows >= LYNX_FRAME_MAX_ROWS) return;

    if (video->policy2_prefetch_state != LYNX__VIDEO_POLICY2_PREFETCH_NONE &&
        video->policy2_prefetch_ordinal == video->line_ordinal) {
        /* A restored late-G0 row already owns its line timestamp and original
           grant deadline. Keep that canonical shape when the line edge is
           replayed instead of replacing the older pending G0 event. */
        if (video->row_active != 0u &&
            video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_PENDING) {
            return;
        }
        const size_t row = (size_t)video->capture_rows;
        if (video->row_active != 0u) discard_incomplete_row(video);
        policy2_start_row_metadata(video, tick);
        if (video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_READY) {
            video->dma_cursor = (uint8_t)POLICY2_GROUP_BYTES;
            video->policy2_prefetch_state = LYNX__VIDEO_POLICY2_PREFETCH_NONE;
            video->policy2_prefetch_ordinal = 0u;
            policy2_schedule_group1(video, row);
        } else {
            /* The scheduled G0 can arrive late, but its original deadline and
               the G1 phase remain anchored to this line's Timer 0 borrow. */
            video->dma_cursor = 0u;
        }
        return;
    }

    if (video->row_active != 0u) discard_incomplete_row(video);
    if (video->policy2_prefetch_state != LYNX__VIDEO_POLICY2_PREFETCH_NONE) {
        policy2_clear_prefetch(video, true);
        video->capture_partial = 1u;
        video->dma_cursor = 0u;
        video->dma_next_tick = 0u;
    }

    const size_t row = (size_t)video->capture_rows;
    policy2_start_row_metadata(video, tick);
    if (video->line_ordinal == VISIBLE_FIRST_ORDINAL) {
        /* This one-off first-visible-line G0 starts on the Timer 0 borrow. */
        video->dma_cursor = 0u;
        video->dma_next_tick = tick;
    } else {
        /* If the prior line did not prefetch G0, keep its pixels zero and
           continue at G1. The incomplete observation remains visible. */
        video->capture_partial = 1u;
        video->dma_cursor = (uint8_t)POLICY2_GROUP_BYTES;
        policy2_schedule_group1(video, row);
    }
}

static void policy2_note_timer0(lynx__video_state *video, uint64_t tick)
{
    if (video->policy2_timer0_seen == 0u) {
        video->policy2_timer0_seen = 1u;
        video->policy2_last_timer0_tick = tick;
        return;
    }
    if (tick > video->policy2_last_timer0_tick) {
        video->policy2_line_period_ticks = tick - video->policy2_last_timer0_tick;
        video->policy2_last_timer0_tick = tick;
    } else if (tick < video->policy2_last_timer0_tick) {
        video->policy2_line_period_ticks = 0u;
        video->policy2_last_timer0_tick = tick;
    }
}

bool lynx__video_timer_apply(lynx__video_state *video, uint8_t borrow_mask, uint64_t tick)
{
    if (video == NULL ||
        (video->timing_policy != LYNX_TIMING_POLICY_VIDEO_POLICY1 &&
         video->timing_policy != LYNX_TIMING_POLICY_VIDEO_POLICY2)) {
        return false;
    }
    const bool timer2_underflow = (borrow_mask & (1u << 2)) != 0u;
    const bool timer0_underflow = (borrow_mask & (1u << 0)) != 0u;
    if (timer0_underflow && video->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2) {
        policy2_note_timer0(video, tick);
    }
    if (timer2_underflow) {
        if (video->row_active != 0u) {
            discard_incomplete_row(video);
        }
        if (video->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2) {
            policy2_clear_prefetch(video, true);
        }
        video->frame_end_tick = tick;
        if (video->frame_synced != 0u) {
            video->frame_sequence++;
        } else {
            video->frame_synced = 1u;
            video->frame_sequence = 0u;
        }
        if (timer0_underflow) {
            video->line_ordinal = 0u;
        }
    }
    if (timer0_underflow && video->frame_synced != 0u) {
        if (!timer2_underflow && video->line_ordinal < VISIBLE_LAST_ORDINAL) {
            video->line_ordinal++;
        }
        if (video->line_ordinal == 2u) {
            /* MUTATION_ANCHOR: video.display-address-select */
            video->dispaddr = (uint16_t)(video->backup_addr & 0xFFFCu);
        }
        if (video->line_ordinal >= VISIBLE_FIRST_ORDINAL &&
            video->line_ordinal <= VISIBLE_LAST_ORDINAL) {
            if (video->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2) {
                begin_visible_row_policy2(video, tick);
            } else {
                begin_visible_row(video, tick);
            }
        }
    }
    return timer2_underflow;
}

void lynx__video_copy_frame(const lynx__video_state *video,
                            const lynx_frame_buffers *buffers)
{
    if (video == NULL || buffers == NULL) {
        return;
    }
    memcpy(buffers->pens, video->pens, sizeof video->pens);
    memcpy(buffers->palettes, video->palettes, sizeof video->palettes);
    memcpy(buffers->line_ticks, video->line_ticks, sizeof video->line_ticks);
}

void lynx__video_discard_frame(lynx__video_state *video, uint64_t next_start_tick)
{
    if (video == NULL) {
        return;
    }
    clear_capture(video);
    video->frame_start_tick = next_start_tick;
    video->frame_end_tick = 0u;
}
