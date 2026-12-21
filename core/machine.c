/* The machine: instance setup in caller memory, the bus loop that runs the
   CPU one granted, priced and tick-stamped bus cycle at a time within a
   budget, and side-effect-free inspection.

   Boundary rules for everything under core/: no allocation, no file-scope
   writable data, no host clock, file, thread or network access, and integer
   arithmetic only. The only libc calls are memcpy and memset. */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "internal.h"
#include "sha256.h"

/* Reserved for the private CPU-vector machine-loop seam. This value is not a
   public content format and can only be selected by the test adapter below. */
#define LYNX__CONTENT_TEST_FLAT 1u
enum {
    SUZY_SPRINIT = 0xFC83u,
    SUZY_BUS_ENABLE = 0xFC90u,
    SUZY_SPRGO = 0xFC91u,
    SUZY_SPRSYS = 0xFC92u,
    SUZY_SPRSYS_NO_COLLIDE = 0x20u,
    SUZY_SPRSYS_VSTRETCH = 0x10u,
    SUZY_SPRSYS_STOP = 0x02u,
    SUZY_SPRSYS_BUSY = 0x01u,
    SUZY_SPRITE_COLUMN_TICKS = 1u,
    SUZY_SPRITE_SCB_PREFIX_BYTES = LYNX__SUZY_SPRITE_SCB_PREFIX_BYTES,
    SUZY_SPRITE_PHASE_IDLE = 0u,
    SUZY_SPRITE_PHASE_SCB = 1u,
    SUZY_SPRITE_PHASE_ROW_OFFSET = 2u,
    SUZY_SPRITE_PHASE_ROW_DATA = 3u,
    SUZY_SPRITE_PHASE_ROW_WORK = 4u,
    SUZY_SPRITE_PHASE_DEPOSITORY = 5u,
    SUZY_SPRITE_GRANT_NONE = 0u,
    SUZY_SPRITE_GRANT_READ = 1u,
    SUZY_SPRITE_GRANT_COLUMN = 2u
};

static void sprite_load_palette(lynx__sprite_state *sprite);
static void sprite_clear_painter_state(lynx__sprite_state *sprite);
static void sprite_step_geometry(lynx__sprite_state *sprite);
static void sprite_finish(struct lynx_machine *m, bool completed);
static int ranges_overlap(const void *a, size_t alen, const void *b, size_t blen);

static bool suzy_policy_enabled(const struct lynx_machine *m)
{
    return m->cfg.timing_policy == LYNX_TIMING_POLICY_SUZY1;
}

/* SplitMix64, written in 2015 by S. Vigna, public domain. The state is held
   by the caller (here: a local of the power-on function) so there is no
   writable global. */
static uint64_t splitmix64_next(uint64_t *x)
{
    *x += 0x9e3779b97f4a7c15u;
    uint64_t z = *x;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return z ^ (z >> 31);
}

void lynx_config_default(lynx_config *cfg)
{
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof *cfg);
    cfg->struct_size = (uint32_t)sizeof *cfg;
    cfg->profile = LYNX_PROFILE_NONE;
    cfg->ram_policy = LYNX_RAM_POLICY_ZERO;
    cfg->reserved = 0u;
    cfg->ram_seed = 0u;
    cfg->timing_policy = LYNX_TIMING_POLICY_LEGACY_FLAT5;
}

/* A switch over string literals: a table of pointers would land in
   relocated read-only data, which the nm gate reports as writable on Linux. */
const char *lynx_profile_name(uint32_t profile)
{
    switch (profile) {
    case LYNX_PROFILE_NONE:
        return "none";
    case LYNX_PROFILE_LYNX1:
        return "lynx1";
    case LYNX_PROFILE_LYNX2:
        return "lynx2";
    default:
        return NULL;
    }
}

static bool profile_valid(uint32_t profile)
{
    return profile == LYNX_PROFILE_NONE || profile == LYNX_PROFILE_LYNX1 ||
           profile == LYNX_PROFILE_LYNX2;
}

size_t lynx_machine_size(void)
{
    return sizeof(struct lynx_machine);
}

size_t lynx_machine_align(void)
{
    return _Alignof(struct lynx_machine);
}

static bool machine_valid(const lynx_machine *m)
{
    return m->magic == LYNX__MAGIC;
}

/* Guest time is monotonic. Once it passes the end of a priced bus cycle,
   readiness becomes the current tick; ownership hold remains a separate gate. */
static void machine_set_guest_tick(struct lynx_machine *m, uint64_t tick)
{
    if (tick > m->guest_ticks && m->timer_bank.last_event_valid != 0u &&
        tick > m->timer_bank.last_event_tick) {
        m->timer_bank.last_event_valid = 0u;
        m->timer_bank.last_event_tick = 0u;
    }
    if (tick > m->guest_ticks) {
        lynx__timer_audio_expire_status(&m->timer_bank, &m->audio);
        m->audio.same_tick_device_cursor = 0u;
        m->audio.same_tick_sample_cursor = 0u;
        if (m->audio.event_cursor_valid != 0u && tick > m->audio.event_tick) {
            m->audio.event_cursor_valid = 0u;
            m->audio.event_sequence = 0u;
            m->audio.event_tick = 0u;
        }
    }
    lynx__uart_tick_advanced(m, tick);
    m->guest_ticks = tick;
    if (m->cpu_ready_at < tick) {
        m->cpu_ready_at = tick;
    }
}

/* timer_audio_apply stages and normalizes the complete device state before it
   commits. This companion advances only the clock after that transaction. */
static void machine_set_guest_tick_after_device(struct lynx_machine *m, uint64_t tick)
{
    lynx__uart_tick_advanced(m, tick);
    m->guest_ticks = tick;
    if (m->cpu_ready_at < tick) m->cpu_ready_at = tick;
}

static void machine_update_wake_request(struct lynx_machine *m)
{
    const bool was_sleeping = m->sprite.cpu_sleeping != 0u;
    m->wake_pending = m->timer_bank.pending != 0u ||
                       lynx__uart_irq_pending(m) != 0u ? 1u : 0u;
    if (m->wake_pending != 0u) {
        m->sprite.cpu_sleeping = 0u;
        if (was_sleeping) {
            lynx__cpu_poll_irq_wake(&m->cpu, lynx__cpu_table(m->cpu.profile),
                                    (uint8_t)LYNX__LINE_IRQ);
        }
    }
}

void lynx__power_on(lynx_machine *m)
{
    if (m->cfg.ram_policy == LYNX_RAM_POLICY_SPLITMIX64) {
        uint64_t state = m->cfg.ram_seed;
        for (uint32_t i = 0u; i < LYNX_ADDRESS_SPACE; i += 8u) {
            uint64_t v = splitmix64_next(&state);
            for (uint32_t k = 0u; k < 8u; k++) {
                m->ram[i + k] = (uint8_t)(v >> (8u * k));
            }
        }
    } else {
        memset(m->ram, 0, sizeof m->ram);
    }
    lynx__cpu_init(&m->cpu, m->cfg.profile);
    m->cost_model = (uint8_t)LYNX__COST_FLAT5;
    m->cpu_page_latch = 0u;
    m->cpu_page_stream_open = 0u;
    m->has_content = 0u;
    m->content_addr = 0u;
    m->content_len = 0u;
    m->content_format = LYNX_CONTENT_NONE;
    m->startup_tier = LYNX_STARTUP_NONE;
    m->entry_addr = 0u;
    m->object_len = 0u;
    m->shim_signature_profile = LYNX_SHIM_SIGNATURE_NONE;
    memset(m->content_sha256, 0, sizeof m->content_sha256);
    memset(m->payload_sha256, 0, sizeof m->payload_sha256);
    lynx__cart_reset(m);
    m->mapctl = 0u;
    m->bus_hold = 0u;
    m->wake_pending = 0u;
    memset(&m->sprite, 0, sizeof m->sprite);
    m->guest_ticks = 0u;
    m->cpu_ready_at = m->guest_ticks;
    lynx__timer_init(&m->timer_bank);
    lynx__audio_init(&m->audio);
    lynx__video_init(&m->video, m->cfg.timing_policy);
    lynx__suzy_init(&m->suzy);
    memset(&m->uart, 0, sizeof m->uart);
    memset(&m->host_observation, 0, sizeof m->host_observation);
}

/* The one power-on path, used by init and by reset. cfg may point into m, so
   it is copied before the struct is cleared. Clearing the whole struct first
   means no padding byte or stale field survives. */
static void machine_setup(struct lynx_machine *m, const lynx_config *cfg,
                          uint32_t feature_flags)
{
    lynx_config keep;
    memset(&keep, 0, sizeof keep);
    keep.struct_size = cfg->struct_size;
    keep.profile = cfg->profile;
    keep.ram_policy = cfg->ram_policy;
    keep.reserved = cfg->reserved;
    keep.ram_seed = cfg->ram_seed;
    keep.timing_policy = cfg->timing_policy;
    memset(m, 0, sizeof *m);
    m->cfg = keep;
    m->feature_flags = feature_flags;
    m->magic = LYNX__MAGIC;
    lynx__power_on(m);
}

static bool config_valid(const lynx_config *cfg)
{
    return cfg->struct_size == (uint32_t)sizeof(lynx_config) &&
        profile_valid(cfg->profile) &&
        (cfg->ram_policy == LYNX_RAM_POLICY_ZERO ||
         cfg->ram_policy == LYNX_RAM_POLICY_SPLITMIX64) &&
        (cfg->timing_policy == LYNX_TIMING_POLICY_LEGACY_FLAT5 ||
         cfg->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1 ||
         cfg->timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY2 ||
         cfg->timing_policy == LYNX_TIMING_POLICY_SUZY1) && cfg->reserved == 0u;
}

static lynx_status machine_init_common(void *mem, size_t size, const lynx_config *cfg,
                                       uint32_t feature_flags, lynx_machine **out)
{
    if (mem == NULL || cfg == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (size < sizeof(struct lynx_machine)) return LYNX_ERR_SIZE;
    if (((uintptr_t)mem % _Alignof(struct lynx_machine)) != 0u) return LYNX_ERR_ALIGNMENT;
    if (!config_valid(cfg) || (feature_flags & ~((uint32_t)LYNX_MACHINE_UART)) != 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (ranges_overlap(out, sizeof *out, mem, sizeof(struct lynx_machine))) {
        return LYNX_ERR_ARGUMENT;
    }

    struct lynx_machine *m = (struct lynx_machine *)mem;
    machine_setup(m, cfg, feature_flags);
    *out = m;
    return LYNX_OK;
}

lynx_status lynx_machine_init(void *mem, size_t size, const lynx_config *cfg, lynx_machine **out)
{
    return machine_init_common(mem, size, cfg, 0u, out);
}

lynx_status lynx_machine_init_ex(void *mem, size_t size, const lynx_config *cfg,
                                  const lynx_machine_options *options,
                                  lynx_machine **out)
{
    if (options == NULL) return LYNX_ERR_ARGUMENT;
    if (options->struct_size != (uint32_t)sizeof *options ||
        (options->flags & ~((uint32_t)LYNX_MACHINE_UART)) != 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    const uint32_t feature_flags = options->flags;
    return machine_init_common(mem, size, cfg, feature_flags, out);
}

lynx_status lynx_reset(lynx_machine *m)
{
    if (m == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    machine_setup(m, &m->cfg, m->feature_flags);
    return LYNX_OK;
}

void lynx_machine_deinit(lynx_machine *m)
{
    if (m != NULL && machine_valid(m)) {
        m->magic = 0u;
    }
}

/* Range test by subtraction: neither pointer plus length can wrap. */
static int ranges_overlap(const void *a, size_t alen, const void *b, size_t blen)
{
    const uintptr_t ua = (uintptr_t)a;
    const uintptr_t ub = (uintptr_t)b;
    if (ua >= ub) {
        return (ua - ub) < blen;
    }
    return (ub - ua) < alen;
}

lynx_status lynx_watch_configure(lynx_machine *m, uint32_t addr, size_t len)
{
    if (m == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (addr >= LYNX_ADDRESS_SPACE || len > (size_t)LYNX_ADDRESS_SPACE - (size_t)addr) {
        return LYNX_ERR_RANGE;
    }
    m->host_observation.watch_armed = 0u;
    m->host_observation.watch_addr = 0u;
    m->host_observation.watch_len = 0u;
    memset(&m->host_observation.watch_event, 0, sizeof m->host_observation.watch_event);
    m->host_observation.watch_armed = 1u;
    m->host_observation.watch_addr = addr;
    m->host_observation.watch_len = (uint32_t)len;
    return LYNX_OK;
}

lynx_status lynx_watch_clear(lynx_machine *m)
{
    if (m == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    m->host_observation.watch_armed = 0u;
    m->host_observation.watch_addr = 0u;
    m->host_observation.watch_len = 0u;
    memset(&m->host_observation.watch_event, 0, sizeof m->host_observation.watch_event);
    return LYNX_OK;
}

lynx_status lynx_watch_get(const lynx_machine *m, lynx_watch_event *out)
{
    if (m == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (ranges_overlap(out, sizeof *out, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    *out = m->host_observation.watch_event;
    return LYNX_OK;
}

/* The trace ring is caller-owned host observation. Every refusal validates the
   whole request before it touches the instance or any output byte. */
lynx_status lynx_trace_configure(lynx_machine *m, lynx_trace_record *buffer,
                                 size_t capacity)
{
    if (m == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (buffer == NULL || capacity == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (capacity > (size_t)UINT32_MAX ||
        capacity > SIZE_MAX / sizeof(lynx_trace_record)) {
        return LYNX_ERR_RANGE;
    }
    const size_t span = capacity * sizeof(lynx_trace_record);
    if ((uintptr_t)buffer > UINTPTR_MAX - span) {
        return LYNX_ERR_RANGE;
    }
    if (ranges_overlap(buffer, span, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    lynx__host_observation *ho = &m->host_observation;
    ho->trace_buffer = buffer;
    ho->trace_capacity = (uint32_t)capacity;
    ho->trace_head = 0u;
    ho->trace_queued = 0u;
    ho->trace_armed = 1u;
    ho->trace_total_written = 0u;
    ho->trace_total_drained = 0u;
    ho->trace_overwritten = 0u;
    return LYNX_OK;
}

lynx_status lynx_trace_disarm(lynx_machine *m)
{
    if (m == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    m->host_observation.trace_armed = 0u;
    return LYNX_OK;
}

lynx_status lynx_trace_drain(lynx_machine *m, lynx_trace_record *out,
                             size_t capacity, size_t *count)
{
    if (m == NULL || count == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    lynx__host_observation *ho = &m->host_observation;
    if (ho->trace_capacity == 0u) {
        return LYNX_ERR_STATE; /* nothing is configured, so nothing can drain */
    }
    if (out == NULL && capacity != 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    const size_t copy = capacity < (size_t)ho->trace_queued ? capacity :
                        (size_t)ho->trace_queued;
    if (copy > 0u) {
        if (copy > SIZE_MAX / sizeof(lynx_trace_record)) return LYNX_ERR_RANGE;
        const size_t span = copy * sizeof(lynx_trace_record);
        if ((uintptr_t)out > UINTPTR_MAX - span) return LYNX_ERR_ARGUMENT;
        if (ranges_overlap(out, span, m, sizeof *m)) return LYNX_ERR_ARGUMENT;
        if (ranges_overlap(out, span, count, sizeof *count)) return LYNX_ERR_ARGUMENT;
        /* The output must not alias the ring the core will read and zero. */
        if (ranges_overlap(out, span, ho->trace_buffer,
                           (size_t)ho->trace_capacity * sizeof(lynx_trace_record))) {
            return LYNX_ERR_ARGUMENT;
        }
    }
    if (ranges_overlap(count, sizeof *count, m, sizeof *m)) return LYNX_ERR_ARGUMENT;
    for (size_t i = 0u; i < copy; i++) {
        const uint32_t slot = (ho->trace_head + (uint32_t)i) % ho->trace_capacity;
        out[i] = ho->trace_buffer[slot];
        memset(&ho->trace_buffer[slot], 0, sizeof(lynx_trace_record));
    }
    ho->trace_head = (ho->trace_head + (uint32_t)copy) % ho->trace_capacity;
    ho->trace_queued -= (uint32_t)copy;
    ho->trace_total_drained += (uint64_t)copy;
    *count = copy;
    return LYNX_OK;
}

lynx_status lynx_trace_status(const lynx_machine *m, lynx_trace_state *out)
{
    if (m == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (ranges_overlap(out, sizeof *out, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    const lynx__host_observation *ho = &m->host_observation;
    memset(out, 0, sizeof *out);
    out->armed = ho->trace_armed;
    out->capacity = ho->trace_capacity;
    out->queued = ho->trace_queued;
    out->total_written = ho->trace_total_written;
    out->total_drained = ho->trace_total_drained;
    out->overwritten = ho->trace_overwritten;
    return LYNX_OK;
}

lynx_status lynx_load_bll(lynx_machine *m, const uint8_t *bytes, size_t len)
{
    if (m == NULL || bytes == NULL || len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    /* Reject aliasing before inspecting the input or resetting the instance.
       Include padding and every other instance-owned field in this range. */
    if (ranges_overlap(bytes, len, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    if (len > UINT16_MAX) {
        return LYNX_ERR_RANGE;
    }
    if (len < 11u) {
        return LYNX_ERR_SIZE;
    }

    /* Complete container validation precedes hashing and all state changes. */
    if (bytes[0] != 0x80u || bytes[1] != 0x08u || bytes[6] != 'B' ||
        bytes[7] != 'S' || bytes[8] != '9' || bytes[9] != '3') {
        return LYNX_ERR_ARGUMENT;
    }
    const uint32_t load_addr = ((uint32_t)bytes[2] << 8) | bytes[3];
    const uint32_t object_len = ((uint32_t)bytes[4] << 8) | bytes[5];
    if ((size_t)object_len != len) {
        return LYNX_ERR_SIZE;
    }
    const size_t payload_len = len - 10u;
    if (payload_len > (size_t)LYNX_ADDRESS_SPACE - load_addr) {
        return LYNX_ERR_RANGE;
    }

    uint8_t object_sha256[32];
    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, bytes, len);
    lynx__sha256_final(&hash, object_sha256);

    lynx__power_on(m);
    memcpy(&m->ram[load_addr], bytes + 10u, payload_len);
    lynx__cpu_start_at(&m->cpu, lynx__cpu_table(m->cpu.profile), (uint16_t)load_addr);
    m->has_content = 1u;
    m->content_addr = load_addr;
    m->content_len = (uint32_t)payload_len;
    m->content_format = LYNX_CONTENT_BS93;
    m->startup_tier = LYNX_STARTUP_A;
    m->entry_addr = load_addr;
    m->object_len = object_len;
    memcpy(m->content_sha256, object_sha256, sizeof m->content_sha256);
    return LYNX_OK;
}

/* Private adapter for CPU vectors. Unlike lynx_load_bll, this deliberately
   marks the instance as using an all-RAM flat bus so high-address vectors
   still exercise the actual machine loop without claiming to model MAPCTL.
   The snapshot identity keeps this lane distinct from normal BLL startup. */
lynx_status lynx__load_flat_test_image(lynx_machine *m, const uint8_t *bytes, size_t len,
                                       uint32_t load_addr)
{
    if (m == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (bytes == NULL || len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (len > LYNX_ADDRESS_SPACE || load_addr >= LYNX_ADDRESS_SPACE ||
        len > LYNX_ADDRESS_SPACE - load_addr) {
        return LYNX_ERR_RANGE;
    }
    lynx__power_on(m);
    memcpy(&m->ram[load_addr], bytes, len);
    lynx__cpu_start_at(&m->cpu, lynx__cpu_table(m->cpu.profile), (uint16_t)load_addr);
    m->has_content = 1u;
    m->content_addr = load_addr;
    m->content_len = (uint32_t)len;
    m->content_format = LYNX__CONTENT_TEST_FLAT;
    m->startup_tier = LYNX_STARTUP_A;
    m->entry_addr = load_addr;
    m->object_len = (uint32_t)len;
    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, bytes, len);
    lynx__sha256_final(&hash, m->content_sha256);
    return LYNX_OK;
}

lynx_status lynx__machine_set_cost_model(struct lynx_machine *m, uint32_t model)
{
    if (m == NULL || !machine_valid(m) || !lynx__bus_cost_model_valid(model)) {
        return LYNX_ERR_ARGUMENT;
    }
    m->cost_model = (uint8_t)model;
    return LYNX_OK;
}

lynx_status lynx__machine_set_bus_hold(struct lynx_machine *m, uint32_t hold)
{
    if (m == NULL || !machine_valid(m) || hold > 1u) {
        return LYNX_ERR_ARGUMENT;
    }
    m->bus_hold = (uint8_t)hold;
    machine_update_wake_request(m);
    return LYNX_OK;
}

/* Private test seam: the price of one cart data access, in [1, UINT8_MAX].
   Reset and load return the cost to LYNX__CART_COST_DEFAULT. */
lynx_status lynx__machine_set_cart_cost(struct lynx_machine *m, uint32_t ticks)
{
    if (m == NULL || !machine_valid(m) || ticks == 0u || ticks > UINT8_MAX) {
        return LYNX_ERR_ARGUMENT;
    }
    m->cart.cost_ticks = (uint8_t)ticks;
    return LYNX_OK;
}

static uint16_t sprite_read_word(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
}

static int16_t sprite_signed_word(uint16_t raw)
{
    return (int16_t)lynx__sprite_signed_word(raw);
}

static uint16_t suzy_register_word(const lynx__suzy_state *suzy, uint8_t index)
{
    return (uint16_t)((uint16_t)suzy->registers[index] |
                      ((uint16_t)suzy->registers[(uint8_t)(index + 1u)] << 8));
}

static uint8_t sprite_scb_length(uint8_t control1)
{
    if ((control1 & 0x04u) != 0u) return 5u;
    const uint8_t reload = (uint8_t)((control1 >> 4) & 0x03u);
    uint8_t length = SUZY_SPRITE_SCB_PREFIX_BYTES;
    if (reload >= 1u) length = (uint8_t)(length + 4u);
    if (reload >= 2u) length = (uint8_t)(length + 2u);
    if (reload >= 3u) length = (uint8_t)(length + 2u);
    if ((control1 & 0x08u) == 0u) length = (uint8_t)(length + 8u);
    return length;
}

static void sprite_add_source_pixels(lynx__sprite_state *sprite, uint8_t count)
{
    for (uint8_t i = 0u; i < count; i++) {
        const uint32_t sum = (uint32_t)sprite->horizontal_scale +
                             (uint32_t)sprite->horizontal_accumulator;
        const uint32_t scaled_columns = sum >> 8;
        sprite->horizontal_accumulator = (int32_t)(sum & 0xFFu);
        if (sprite->column != UINT16_MAX) sprite->column++;
        if (sprite->row_repeat_count != 0u && scaled_columns != 0u) {
            const uint32_t add = scaled_columns;
            const uint32_t current = (uint32_t)sprite->stretch_accumulator;
            sprite->stretch_accumulator = add > (uint32_t)INT32_MAX - current ?
                INT32_MAX : (int32_t)(current + add);
        }
    }
}

static void sprite_consume_top_bits(lynx__sprite_state *sprite, uint8_t count)
{
    const uint8_t remaining = (uint8_t)(sprite->bit_count - count);
    if (remaining == 0u) {
        sprite->decoder_shift = 0u;
    } else {
        sprite->decoder_shift &= (UINT32_C(1) << remaining) - 1u;
    }
    sprite->bit_count = remaining;
}

static void sprite_output_clear(lynx__sprite_state *sprite)
{
    memset(sprite->output_latch, 0, sizeof sprite->output_latch);
    sprite->output_cursor = 0u;
}

static void sprite_output_append(lynx__sprite_state *sprite, uint8_t pen)
{
    const uint8_t index = sprite->output_cursor;
    const uint8_t offset = (uint8_t)(index / 2u);
    if ((index & 1u) == 0u) {
        sprite->output_latch[offset] = (uint8_t)(pen << 4);
    } else {
        sprite->output_latch[offset] |= (uint8_t)(pen & 0x0Fu);
    }
    sprite->output_cursor++;
}

static void sprite_output_repeat(lynx__sprite_state *sprite, uint8_t pen,
                                 uint8_t count)
{
    sprite_output_clear(sprite);
    for (uint8_t index = 0u; index < count; index++)
        sprite_output_append(sprite, pen);
}

static void sprite_decode_packed_buffer(lynx__sprite_state *sprite)
{
    for (uint8_t packets = 0u; packets < 8u &&
         sprite->stretch_accumulator == 0u &&
         (sprite->row_end_seen & LYNX__SPRITE_DECODER_ROW_END) == 0u; packets++) {
        if (sprite->output_cursor != 0u &&
            ((sprite->row_end_seen & LYNX__SPRITE_DECODER_REPEAT_PACKET) == 0u ||
             sprite->output_length == 0u)) {
            /* The queue's geometry was fully consumed, or all of its source
               pens clipped to zero width. */
            sprite_output_clear(sprite);
            if (sprite->output_length == 0u) {
                sprite->row_end_seen &= (uint8_t)~(
                    LYNX__SPRITE_DECODER_LITERAL_PACKET |
                    LYNX__SPRITE_DECODER_REPEAT_PACKET);
            }
        }

        const uint8_t bpp = lynx__sprite_bits_per_pixel(sprite);
        if ((sprite->row_end_seen & LYNX__SPRITE_DECODER_REPEAT_PACKET) != 0u) {
            if (sprite->bit_count < bpp) return;
            const uint8_t mask = (uint8_t)((1u << bpp) - 1u);
            const uint8_t pen = (uint8_t)((sprite->decoder_shift >>
                (sprite->bit_count - bpp)) & mask);
            sprite_consume_top_bits(sprite, bpp);
            sprite->output_length = 0u;
            const uint8_t count = sprite->output_cursor;
            sprite_output_repeat(sprite, pen, count);
            sprite_add_source_pixels(sprite, count);
            if (sprite->stretch_accumulator != 0) return;
            continue;
        }

        if ((sprite->row_end_seen & LYNX__SPRITE_DECODER_LITERAL_PACKET) != 0u) {
            while (sprite->output_length >= bpp && sprite->bit_count >= bpp) {
                const uint8_t mask = (uint8_t)((1u << bpp) - 1u);
                const uint8_t pen = (uint8_t)((sprite->decoder_shift >>
                    (sprite->bit_count - bpp)) & mask);
                sprite_consume_top_bits(sprite, bpp);
                sprite->output_length = (uint8_t)(sprite->output_length - bpp);
                sprite_output_append(sprite, pen);
                sprite_add_source_pixels(sprite, 1u);
                if (sprite->stretch_accumulator != 0) return;
                /* A subpixel source pen may scale to zero destination pixels. */
                sprite_output_clear(sprite);
            }
            if (sprite->output_length != 0u) return;
            sprite->row_end_seen &= (uint8_t)~LYNX__SPRITE_DECODER_LITERAL_PACKET;
            continue;
        }

        if (sprite->bit_count < 5u) return;
        const uint8_t header = (uint8_t)((sprite->decoder_shift >>
            (sprite->bit_count - 5u)) & 0x1Fu);
        if (header == 0u) {
            sprite->row_end_seen |= LYNX__SPRITE_DECODER_ROW_END;
            sprite->decoder_shift = 0u;
            sprite->bit_count = 0u;
            return;
        }
        const uint8_t count = (uint8_t)((header & 0x0Fu) + 1u);
        const bool literal = (header >> 4) != 0u;
        sprite_consume_top_bits(sprite, 5u);
        sprite->output_cursor = literal ? 0u : count;
        sprite->output_length = literal ? (uint8_t)(count * bpp) : bpp;
        sprite->row_end_seen |= literal ? LYNX__SPRITE_DECODER_LITERAL_PACKET :
                                          LYNX__SPRITE_DECODER_REPEAT_PACKET;
    }
}

static void sprite_finish_row(lynx__sprite_state *sprite)
{
    const uint16_t next_source = sprite->row_end;
    const bool emit_line = sprite->row_repeat_count != 0u;
    const bool replay_line = sprite->row_repeat_count > 1u;
    if (replay_line) {
        sprite->row_repeat_count--;
        sprite_step_geometry(sprite);
        sprite->source = sprite->row_source_start;
        sprite->input_cursor = 0u;
        sprite->input_length = (uint8_t)sprite->row_source_length;
        sprite->stretch_accumulator = 0;
        sprite->column = 0u;
        sprite->horizontal_accumulator = 0;
        sprite->bit_count = 0u;
        sprite->decoder_shift = 0u;
        sprite->output_cursor = 0u;
        sprite->output_length = 0u;
        sprite->row_end_seen = 0u;
        sprite->phase = SUZY_SPRITE_PHASE_ROW_DATA;
        return;
    }
    if (emit_line) sprite_step_geometry(sprite);
    sprite->source = next_source;
    sprite->input_cursor = 0u;
    sprite->input_length = 0u;
    sprite->row_source_length = 0u;
    sprite->row_repeat_count = 0u;
    sprite->stretch_accumulator = 0;
    sprite->column = 0u;
    sprite->bit_count = 0u;
    sprite->decoder_shift = 0u;
    sprite->output_cursor = 0u;
    sprite->output_length = 0u;
    sprite->row_end_seen = 0u;
    sprite->phase = SUZY_SPRITE_PHASE_ROW_OFFSET;
}

static void sprite_resume_after_column_work(lynx__sprite_state *sprite)
{
    if (sprite->stretch_accumulator != 0) return;
    if ((sprite->scb_staging[1] & 0x80u) == 0u) {
        sprite_decode_packed_buffer(sprite);
        if (sprite->stretch_accumulator != 0) return;
    }
    if (sprite->input_cursor < sprite->input_length) {
        sprite->phase = SUZY_SPRITE_PHASE_ROW_DATA;
    } else {
        sprite_finish_row(sprite);
    }
}

static void sprite_release_grant(lynx__sprite_state *sprite)
{
    if (sprite->grant_kind == LYNX__SPRITE_GRANT_COLLISION_RMW ||
        sprite->grant_kind == LYNX__SPRITE_GRANT_COLLISION_WRITE) {
        sprite->destination = 0u;
        sprite->pending_pixel_value = 0u;
        sprite->pending_pixel_address = 0u;
        sprite->collision_data = 0u;
        sprite->collision_mask = 0u;
        sprite->pending_collision_address = 0u;
    } else if ((sprite->grant_kind == LYNX__SPRITE_GRANT_WRITE ||
                sprite->grant_kind == LYNX__SPRITE_GRANT_RMW) &&
               sprite->collision_mask == 0u) {
        sprite->destination = 0u;
        sprite->pending_pixel_value = 0u;
        sprite->pending_pixel_address = 0u;
    }
    sprite->grant_kind = SUZY_SPRITE_GRANT_NONE;
    sprite->grant_addr = 0u;
    sprite->grant_data = 0u;
    sprite->read_latch = 0u;
    sprite->grant_start_tick = 0u;
    sprite->grant_release_tick = 0u;
    sprite->pending_operation = 0u;
}

static void sprite_finish(struct lynx_machine *m, bool completed)
{
    lynx__sprite_state *sprite = &m->sprite;
    /* A same-tick control write can stop or restart the engine while a
       paint/column grant still names the current operation. Releasing the
       grant here keeps the recorded state loadable by the format-10
       validator, which rejects a grant with busy == 0 or phase != 4. */
    sprite_release_grant(sprite);
    sprite_clear_painter_state(sprite);
    sprite->busy = 0u;
    sprite->stop_requested = 0u;
    sprite->phase = SUZY_SPRITE_PHASE_IDLE;
    sprite->cpu_sleeping = 0u;
    sprite->input_cursor = 0u;
    sprite->input_length = 0u;
    sprite->row_source_length = 0u;
    sprite->row_repeat_count = 0u;
    sprite->stretch_accumulator = 0;
    sprite->column = 0u;
    sprite->bit_count = 0u;
    sprite->decoder_shift = 0u;
    sprite->output_cursor = 0u;
    sprite->output_length = 0u;
    sprite->row_end_seen = 0u;
    if (completed) sprite->done_pending = 1u;
}

static void sprite_begin(struct lynx_machine *m, uint8_t mode)
{
    lynx__sprite_state *sprite = &m->sprite;
    const uint16_t start = suzy_register_word(&m->suzy, 0x10u);
    /* Discard any grant left by the previous run before the new launch
       reinitialises engine state (see sprite_finish). */
    sprite_release_grant(sprite);
    sprite->busy = 1u;
    sprite->stop_requested = 0u;
    sprite->phase = SUZY_SPRITE_PHASE_SCB;
    sprite->scb = start;
    sprite->next_scb = 0u;
    sprite->source = 0u;
    sprite->scb_cursor = 0u;
    sprite->scb_length = SUZY_SPRITE_SCB_PREFIX_BYTES;
    sprite->quadrant = 0u;
    sprite->bit_count = 0u;
    sprite->row = 0u;
    sprite->column = 0u;
    sprite->row_end = 0u;
    sprite->row_source_start = 0u;
    sprite->row_source_length = 0u;
    sprite->input_cursor = 0u;
    sprite->input_length = 0u;
    sprite->row_repeat_count = 0u;
    sprite->row_end_seen = 0u;
    sprite->decoder_shift = 0u;
    sprite->horizontal_accumulator = 0;
    sprite->vertical_accumulator = 0;
    sprite->stretch_accumulator = 0;
    sprite->output_cursor = 0u;
    sprite->output_length = 0u;
    sprite->chain_counter = 0u;
    sprite->latched_mode_bits = (uint8_t)((sprite->latched_mode_bits &
                                            SUZY_SPRSYS_VSTRETCH) | (mode & 0x04u));
    memset(sprite->scb_staging, 0, sizeof sprite->scb_staging);
    memset(sprite->packed_source_latch, 0, sizeof sprite->packed_source_latch);
    sprite_clear_painter_state(sprite);
    if (start == 0u) sprite_finish(m, true);
}

static bool suzy_sprite_control_write_available(const lynx_machine *m, uint16_t addr)
{
    return suzy_policy_enabled(m) &&
           (addr == SUZY_SPRINIT || addr == SUZY_BUS_ENABLE || addr == SUZY_SPRGO);
}

static bool suzy_sprite_control_write(struct lynx_machine *m, uint16_t addr,
                                      uint8_t value)
{
    if (!suzy_sprite_control_write_available(m, addr)) return false;
    if (addr == SUZY_SPRINIT) {
        m->sprite.sprinit = value;
        return true;
    }
    if (addr == SUZY_BUS_ENABLE) {
        if (value > 1u) return false;
        m->sprite.bus_enabled = value;
        return true;
    }
    if ((value & (uint8_t)~0x05u) != 0u) return false;
    /* Either state of SPRGO bit zero clears a queued stop request. A zero
       value also forces off the currently running sprite engine without
       latching completion, matching the hardware register contract. */
    m->sprite.stop_requested = 0u;
    if ((value & 0x01u) != 0u) {
        sprite_begin(m, value);
    } else {
        m->sprite.latched_mode_bits = (uint8_t)((m->sprite.latched_mode_bits &
                                                  SUZY_SPRSYS_VSTRETCH) |
                                                 (value & 0x04u));
        if (m->sprite.busy != 0u) sprite_finish(m, false);
    }
    return true;
}

static bool mikey_control_write_available(const lynx_machine *m, uint16_t addr)
{
    return suzy_policy_enabled(m) && (addr == 0xFD90u || addr == 0xFD91u);
}

static bool mikey_control_write(struct lynx_machine *m, uint16_t addr,
                                uint8_t value)
{
    if (!mikey_control_write_available(m, addr)) return false;
    if (addr == 0xFD90u) {
        /* SDONEACK ignores its data and only clears the sticky completion. */
        m->sprite.done_pending = 0u;
        return true;
    }
    /* CPUSLEEP is a zero-write request. Sleep only while Suzy can actually
       make progress; pending IRQ and unacknowledged completion wake the CPU
       independently of the CPU I flag. */
    if (value == 0u) {
        m->sprite.cpu_sleeping =
            (m->sprite.busy != 0u && m->sprite.bus_enabled != 0u &&
             m->wake_pending == 0u && m->sprite.done_pending == 0u) ? 1u : 0u;
    }
    return true;
}

static uint16_t sprite_next_address(const lynx__sprite_state *sprite)
{
    if (sprite->phase == SUZY_SPRITE_PHASE_SCB) {
        return (uint16_t)(sprite->scb + sprite->scb_cursor);
    }
    return sprite->source;
}

static void sprite_continue_chain(struct lynx_machine *m)
{
    lynx__sprite_state *sprite = &m->sprite;
    if (sprite->phase != SUZY_SPRITE_PHASE_DEPOSITORY &&
        lynx__sprite_can_deposit(sprite)) {
        sprite->phase = SUZY_SPRITE_PHASE_DEPOSITORY;
        return;
    }
    if (sprite->stop_requested != 0u || (sprite->next_scb & 0xFF00u) == 0u) {
        sprite_finish(m, true);
        return;
    }
    uint8_t previous_pens[16];
    memcpy(previous_pens, sprite->pens, sizeof previous_pens);
    sprite_clear_painter_state(sprite);
    memcpy(sprite->pens, previous_pens, sizeof previous_pens);
    sprite->scb = sprite->next_scb;
    sprite->next_scb = 0u;
    sprite->scb_cursor = 0u;
    sprite->scb_length = SUZY_SPRITE_SCB_PREFIX_BYTES;
    memset(sprite->scb_staging, 0, sizeof sprite->scb_staging);
    sprite->phase = SUZY_SPRITE_PHASE_SCB;
}

static void sprite_consume_read(struct lynx_machine *m, uint8_t value)
{
    lynx__sprite_state *sprite = &m->sprite;
    if (sprite->phase == SUZY_SPRITE_PHASE_SCB) {
        if (sprite->scb_cursor >= LYNX__SUZY_SPRITE_SCB_BYTES) {
            sprite_finish(m, false);
            return;
        }
        sprite->scb_staging[sprite->scb_cursor] = value;
        sprite->scb_cursor++;
        if (sprite->scb_cursor == 2u) {
            sprite->scb_length = sprite_scb_length(value);
        }
        if (sprite->scb_cursor == sprite->scb_length) {
            sprite->next_scb = sprite_read_word(sprite->scb_staging + 3u);
            sprite->collision = 0u;
            const int32_t collision_offset = lynx__sprite_signed_word(
                lynx__sprite_suzy_word(&m->suzy, 0x24u));
            sprite->depository = lynx__sprite_can_deposit(sprite) ?
                (uint16_t)((uint32_t)sprite->scb + (uint32_t)collision_offset) : 0u;
            if ((sprite->scb_staging[1] & 0x04u) != 0u) {
                sprite_continue_chain(m);
                return;
            }
            sprite->source = sprite_read_word(sprite->scb_staging + 5u);
            sprite->x = sprite_signed_word(sprite_read_word(sprite->scb_staging + 7u));
            sprite->y = sprite_signed_word(sprite_read_word(sprite->scb_staging + 9u));
            sprite->quadrant = 0u;
            sprite->row = 1u;
            sprite->vertical_accumulator = 0;
            sprite->tilt_accumulator = 0;
            sprite->quadrant_origin_x = (uint16_t)sprite->x;
            sprite->quadrant_origin_y = (uint16_t)sprite->y;
            if ((sprite->scb_staging[1] & 0x08u) == 0u)
                sprite_load_palette(sprite);
            uint8_t scb_offset = SUZY_SPRITE_SCB_PREFIX_BYTES;
            const uint8_t reload = (uint8_t)((sprite->scb_staging[1] >> 4) & 0x03u);
            if (reload >= 1u) {
                sprite->horizontal_scale = sprite_read_word(sprite->scb_staging + scb_offset);
                sprite->vertical_scale =
                    sprite_read_word(sprite->scb_staging + scb_offset + 2u);
                scb_offset = (uint8_t)(scb_offset + 4u);
            }
            if (reload >= 2u) {
                sprite->stretch = sprite_read_word(sprite->scb_staging + scb_offset);
                scb_offset = (uint8_t)(scb_offset + 2u);
            }
            if (reload >= 3u) {
                sprite->tilt = sprite_read_word(sprite->scb_staging + scb_offset);
            }
            sprite->row_source_start = sprite->source;
            sprite->scb_cursor = 0u;
            sprite->phase = SUZY_SPRITE_PHASE_ROW_OFFSET;
        }
        return;
    }
    if (sprite->phase == SUZY_SPRITE_PHASE_ROW_OFFSET) {
        if (value == 0u) {
            sprite_continue_chain(m);
            return;
        }
        if (value == 1u) {
            sprite->quadrant++;
            sprite->source = (uint16_t)(sprite->source + 1u);
            sprite->row = 1u;
            sprite->horizontal_accumulator = 0;
            sprite->vertical_accumulator = 0;
            sprite->column = 0u;
            if (sprite->quadrant >= 4u) sprite_finish(m, true);
            return;
        }
        sprite->row_source_start = (uint16_t)(sprite->source + 1u);
        sprite->row_source_length = (uint16_t)(value - 1u);
        sprite->row_end = (uint16_t)(sprite->source + value);
        sprite->source = sprite->row_source_start;
        sprite->input_cursor = 0u;
        sprite->input_length = (uint8_t)(value - 1u);
        const uint32_t vertical_sum = (uint32_t)sprite->vertical_scale +
                                      (uint32_t)sprite->vertical_accumulator;
        sprite->row_repeat_count = (uint16_t)(vertical_sum >> 8);
        sprite->vertical_accumulator = (int32_t)(vertical_sum & 0xFFu);
        sprite->horizontal_accumulator = 0;
        sprite->stretch_accumulator = 0;
        sprite->column = 0u;
        sprite->bit_count = 0u;
        sprite->decoder_shift = 0u;
        sprite->output_cursor = 0u;
        sprite->output_length = 0u;
        sprite->row_end_seen = 0u;
        sprite->phase = SUZY_SPRITE_PHASE_ROW_DATA;
        return;
    }
    if (sprite->phase == SUZY_SPRITE_PHASE_ROW_DATA) {
        sprite->packed_source_latch[sprite->input_cursor & 7u] = value;
        sprite->source = (uint16_t)(sprite->source + 1u);
        sprite->input_cursor++;
        if ((sprite->scb_staging[1] & 0x80u) != 0u) {
            if (sprite->row_end_seen == 0u) {
                /* Literal pens are packed MSB-first at the source depth and a
                   single stop bit closes the declared row, so only complete
                   pens before that bit are painted. */
                const uint8_t bpp = lynx__sprite_bits_per_pixel(sprite);
                const uint32_t total = lynx__sprite_literal_pen_count(
                    sprite->input_length, bpp);
                uint32_t target = (8u * (uint32_t)sprite->input_cursor) / bpp;
                if (target > total) target = total;
                if (target > sprite->column) {
                    sprite_add_source_pixels(
                        sprite, (uint8_t)(target - sprite->column));
                }
                sprite->bit_count = (uint8_t)((8u * (uint32_t)sprite->input_cursor) % bpp);
            }
        } else if ((sprite->row_end_seen & LYNX__SPRITE_DECODER_ROW_END) == 0u) {
            sprite->decoder_shift = (sprite->decoder_shift << 8) | value;
            sprite->bit_count = (uint8_t)(sprite->bit_count + 8u);
            sprite_decode_packed_buffer(sprite);
        }
        if (sprite->stretch_accumulator != 0) {
            sprite->phase = SUZY_SPRITE_PHASE_ROW_WORK;
        } else if (sprite->input_cursor >= sprite->input_length) {
            sprite_finish_row(sprite);
        }
        return;
    }
    sprite_finish(m, false);
}

static void sprite_load_palette(lynx__sprite_state *sprite)
{
    const uint8_t offset = lynx__sprite_palette_offset(sprite->scb_staging[1]);
    for (uint8_t index = 0u; index < 16u; index++) {
        const uint8_t pair = sprite->scb_staging[offset + index / 2u];
        sprite->pens[index] = (index & 1u) != 0u ?
            (uint8_t)(pair & 0x0Fu) : (uint8_t)(pair >> 4);
    }
}

static void sprite_step_geometry(lynx__sprite_state *sprite)
{
    sprite->horizontal_scale = (uint16_t)(sprite->horizontal_scale + sprite->stretch);
    if ((sprite->latched_mode_bits & SUZY_SPRSYS_VSTRETCH) != 0u)
        sprite->vertical_scale = (uint16_t)(sprite->vertical_scale + sprite->stretch);
    sprite->tilt_accumulator = (uint16_t)((uint16_t)sprite->tilt_accumulator +
                                           sprite->tilt);
    if (sprite->row != UINT16_MAX) sprite->row++;
}

static void sprite_clear_painter_state(lynx__sprite_state *sprite)
{
    sprite->destination = 0u;
    sprite->collision = 0u;
    sprite->depository = 0u;
    sprite->tilt_accumulator = 0;
    memset(sprite->pens, 0, sizeof sprite->pens);
    memset(sprite->output_latch, 0, sizeof sprite->output_latch);
    sprite->pending_pixel_value = 0u;
    sprite->pending_pixel_address = 0u;
    sprite->collision_data = 0u;
    sprite->collision_mask = 0u;
    sprite->pending_collision_address = 0u;
    sprite->quadrant_origin_x = 0u;
    sprite->quadrant_origin_y = 0u;
}

static uint8_t sprite_collision_byte_mask(uint8_t mask)
{
    return (uint8_t)(((mask & 0x01u) != 0u ? 0xF0u : 0u) |
                     ((mask & 0x02u) != 0u ? 0x0Fu : 0u));
}

static void sprite_set_pending_collision(lynx__sprite_state *sprite,
                                         const lynx__sprite_paint_operation *operation)
{
    sprite->collision_mask = operation->collision_mask;
    sprite->collision_data = operation->collision_data;
    sprite->pending_collision_address = operation->collision_address;
}

static void sprite_begin_collision_grant(struct lynx_machine *m, uint64_t tick,
                                         uint8_t columns)
{
    lynx__sprite_state *sprite = &m->sprite;
    const uint8_t type = (uint8_t)(sprite->scb_staging[0] & 0x07u);
    const uint8_t mask = sprite->collision_mask;
    const uint8_t byte_mask = sprite_collision_byte_mask(mask);
    const uint16_t address = sprite->pending_collision_address;
    const uint8_t old = m->ram[address];
    const bool detect = lynx__sprite_collision_type(type) &&
                        !lynx__sprite_collision_disabled(sprite);
    const uint8_t kind = !detect && byte_mask == 0xFFu ?
        LYNX__SPRITE_GRANT_COLLISION_WRITE : LYNX__SPRITE_GRANT_COLLISION_RMW;
    const uint8_t data = (uint8_t)((old & (uint8_t)~byte_mask) |
                                    (sprite->collision_data & byte_mask));
    const uint64_t duration = kind == LYNX__SPRITE_GRANT_COLLISION_RMW ?
        2u * LYNX__SPRITE_RAM_TICKS : LYNX__SPRITE_RAM_TICKS;
    if (tick > UINT64_MAX - duration) {
        sprite_finish(m, false);
        return;
    }
    if (detect) {
        if ((mask & 0x01u) != 0u && (old >> 4) > sprite->collision)
            sprite->collision = (uint16_t)(old >> 4);
        if ((mask & 0x02u) != 0u && (old & 0x0Fu) > sprite->collision)
            sprite->collision = (uint16_t)(old & 0x0Fu);
    }
    sprite->destination = 0u;
    sprite->pending_pixel_value = 0u;
    sprite->pending_pixel_address = 0u;
    sprite->grant_kind = kind;
    sprite->grant_addr = address;
    sprite->grant_data = data;
    sprite->read_latch = kind == LYNX__SPRITE_GRANT_COLLISION_RMW ? old : 0u;
    sprite->grant_start_tick = tick;
    sprite->grant_release_tick = tick + duration;
    sprite->pending_operation = kind;
    if (columns != 0u) sprite->stretch_accumulator -= columns;
    sprite->chain_counter++;
    m->ram[address] = data;
    m->cpu_page_latch = 0u;
    m->cpu_page_stream_open = 0u;
}

static void sprite_begin_row_grant(struct lynx_machine *m, uint64_t tick)
{
    lynx__sprite_state *sprite = &m->sprite;
    if (sprite->collision_mask != 0u) {
        sprite_begin_collision_grant(m, tick, 0u);
        return;
    }
    uint8_t kind = SUZY_SPRITE_GRANT_COLUMN;
    uint8_t columns = 1u;
    uint16_t address = 0u;
    uint8_t data = 0u;
    uint8_t old = 0u;
    uint64_t duration = SUZY_SPRITE_COLUMN_TICKS;
    if (sprite->phase == SUZY_SPRITE_PHASE_ROW_WORK) {
        lynx__sprite_paint_operation operation = {
            SUZY_SPRITE_GRANT_COLUMN, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
        };
        bool calculated = false;
        if (sprite->input_cursor != 0u && sprite->row != 0u) {
            calculated = lynx__sprite_pixel_operation(
                sprite, &m->suzy, (uint32_t)sprite->stretch_accumulator,
                0u, &operation);
            if (calculated && operation.kind == LYNX__SPRITE_GRANT_RMW) {
                old = m->ram[operation.address];
                (void)lynx__sprite_pixel_operation(
                    sprite, &m->suzy, (uint32_t)sprite->stretch_accumulator,
                    old, &operation);
            }
            if (calculated) columns = operation.columns;
            if (calculated && operation.collision_mask != 0u)
                sprite_set_pending_collision(sprite, &operation);
            if (calculated && operation.kind == LYNX__SPRITE_GRANT_COLUMN &&
                operation.collision_mask != 0u) {
                sprite_begin_collision_grant(m, tick, columns);
                return;
            }
            if (calculated && (operation.kind == LYNX__SPRITE_GRANT_WRITE ||
                               operation.kind == LYNX__SPRITE_GRANT_RMW)) {
                kind = operation.kind;
                address = operation.address;
                data = operation.value;
                old = operation.old_value;
                duration = LYNX__SPRITE_RAM_TICKS;
                if (kind == LYNX__SPRITE_GRANT_RMW)
                    duration += LYNX__SPRITE_RAM_TICKS;
            }
        }
    }
    if (tick > UINT64_MAX - duration) {
        sprite_finish(m, false);
        return;
    }
    sprite->grant_kind = kind;
    sprite->grant_addr = address;
    sprite->grant_data = data;
    sprite->read_latch = old;
    sprite->grant_start_tick = tick;
    sprite->grant_release_tick = tick + duration;
    sprite->pending_operation = kind;
    sprite->stretch_accumulator -= columns;
    sprite->chain_counter++;
    if (kind != SUZY_SPRITE_GRANT_COLUMN) {
        sprite->destination = address;
        sprite->pending_pixel_address = address;
        sprite->pending_pixel_value = data;
        m->ram[address] = data;
        m->cpu_page_latch = 0u;
        m->cpu_page_stream_open = 0u;
    }
}

static void sprite_begin_grant(struct lynx_machine *m, uint64_t tick)
{
    lynx__sprite_state *sprite = &m->sprite;
    if (sprite->busy == 0u || sprite->bus_enabled == 0u ||
        sprite->grant_kind != SUZY_SPRITE_GRANT_NONE ||
        sprite->phase == SUZY_SPRITE_PHASE_IDLE) return;
    if (sprite->chain_counter >= LYNX__SUZY_SPRITE_STEP_LIMIT) {
        /* The software policy places a finite cap on hostile cyclic chains
           and maximal-scale rows. Completion wakes a sleeping guest. */
        sprite_finish(m, true);
        return;
    }
    if (sprite->phase == SUZY_SPRITE_PHASE_DEPOSITORY) {
        const uint64_t duration = LYNX__SPRITE_RAM_TICKS;
        if (tick > UINT64_MAX - duration) {
            sprite_finish(m, false);
            return;
        }
        sprite->grant_kind = LYNX__SPRITE_GRANT_DEPOSITORY;
        sprite->grant_addr = sprite->depository;
        sprite->grant_data = (uint8_t)sprite->collision;
        sprite->read_latch = 0u;
        sprite->grant_start_tick = tick;
        sprite->grant_release_tick = tick + duration;
        sprite->pending_operation = LYNX__SPRITE_GRANT_DEPOSITORY;
        sprite->chain_counter++;
        m->ram[sprite->depository] = (uint8_t)sprite->collision;
        m->cpu_page_latch = 0u;
        m->cpu_page_stream_open = 0u;
        return;
    }
    if (sprite->phase == SUZY_SPRITE_PHASE_ROW_WORK) {
        if (sprite->collision_mask == 0u && sprite->stretch_accumulator <= 0) {
            sprite_resume_after_column_work(sprite);
            return;
        }
        sprite_begin_row_grant(m, tick);
        return;
    }
    const uint16_t address = sprite_next_address(sprite);
    uint64_t duration = LYNX__SPRITE_RAM_TICKS;
    if (sprite->phase == SUZY_SPRITE_PHASE_ROW_DATA &&
        sprite->input_cursor == 0u && sprite->row_repeat_count != 0u) {
        /* The first fetch of each emitted destination row also carries the
           measured exposed row-start frontier. Vertical repeats re-process
           the same source record, so each generated line pays it again. */
        duration += LYNX__SPRITE_ROW_TICKS;
    }
    /* Reserve the full positive RAM-cycle interval before committing a read
       into the continuation. The data latch makes the operation resumable. */
    if (tick > UINT64_MAX - duration) {
        sprite_finish(m, false);
        return;
    }
    sprite->chain_counter++;
    sprite->grant_kind = SUZY_SPRITE_GRANT_READ;
    sprite->grant_addr = address;
    sprite->grant_start_tick = tick;
    sprite->grant_release_tick = tick + duration;
    sprite->pending_operation = SUZY_SPRITE_GRANT_READ;
    sprite->grant_data = m->ram[address];
    sprite->read_latch = sprite->grant_data;
    m->cpu_page_latch = 0u;
    m->cpu_page_stream_open = 0u;
    sprite_consume_read(m, sprite->read_latch);
}

static bool sprite_next_tick(const lynx_machine *m, uint64_t now, uint64_t *tick)
{
    const lynx__sprite_state *sprite = &m->sprite;
    if (sprite->grant_kind != SUZY_SPRITE_GRANT_NONE) {
        *tick = sprite->grant_release_tick;
        return true;
    }
    if (sprite->busy == 0u || sprite->bus_enabled == 0u) return false;
    uint64_t at = now;
    if (at < m->cpu_ready_at) at = m->cpu_ready_at;
    if (at < m->video.dma_busy_until) at = m->video.dma_busy_until;
    if (at < m->video.refresh_busy_until) at = m->video.refresh_busy_until;
    if (at < lynx__cart_hold_until(m)) at = lynx__cart_hold_until(m);
    *tick = at;
    return true;
}

static void sprite_release_event(struct lynx_machine *m)
{
    lynx__sprite_state *sprite = &m->sprite;
    const uint8_t kind = sprite->grant_kind;
    if ((kind == LYNX__SPRITE_GRANT_WRITE || kind == LYNX__SPRITE_GRANT_RMW) &&
        sprite->collision_mask != 0u)
        sprite->collision_mask |= 0x40u;
    sprite_release_grant(sprite);
    if (kind == LYNX__SPRITE_GRANT_DEPOSITORY) {
        sprite_continue_chain(m);
        return;
    }
    if (kind != SUZY_SPRITE_GRANT_READ && sprite->busy != 0u &&
        sprite->phase == SUZY_SPRITE_PHASE_ROW_WORK && sprite->collision_mask == 0u) {
        sprite_resume_after_column_work(sprite);
    }
}

static uint8_t suzy_system_peek(const struct lynx_machine *m)
{
    return (uint8_t)((m->suzy.operation != 0u ? 0x80u : 0u) |
                     (m->suzy.warning != 0u ? 0x40u : 0u) |
                     (m->suzy.carry != 0u ? 0x20u : 0u) |
                     (m->video.lefthand != 0u ? 0x08u : 0u) |
                     (m->suzy.unsafe != 0u ? 0x04u : 0u) |
                     (suzy_policy_enabled(m) && m->sprite.stop_requested != 0u ?
                          SUZY_SPRSYS_STOP : 0u) |
                     (suzy_policy_enabled(m) && m->sprite.busy != 0u ?
                          SUZY_SPRSYS_BUSY : 0u));
}

static bool suzy_system_write(struct lynx_machine *m, uint8_t value)
{
    const uint8_t supported = suzy_policy_enabled(m) ? 0xFFu : 0xCDu;
    if ((value & (uint8_t)~supported) != 0u) {
        return false;
    }
    if (!lynx__input_write(&m->video, SUZY_SPRSYS, (uint8_t)(value & 0x08u))) {
        return false;
    }
    m->suzy.mode = (uint8_t)(value & 0xC0u);
    if (suzy_policy_enabled(m)) {
        m->sprite.collision_inhibit =
            (value & SUZY_SPRSYS_NO_COLLIDE) != 0u ? 1u : 0u;
        m->sprite.latched_mode_bits = (uint8_t)((m->sprite.latched_mode_bits & 0x04u) |
                                                 (value & SUZY_SPRSYS_VSTRETCH));
        if ((value & SUZY_SPRSYS_STOP) != 0u) m->sprite.stop_requested = 1u;
    }
    if ((value & 0x04u) != 0u) {
        m->suzy.unsafe = 0u;
    }
    return true;
}

/* MAPCTL readback differs between the two named profiles. The earlier
   timing policies retain their write-only bus route. */
static bool mapctl_read_available(const lynx_machine *m)
{
    return lynx__timing_policy_video2_compatible(m->cfg.timing_policy) &&
           m->cfg.profile != LYNX_PROFILE_NONE;
}

static uint8_t mapctl_peek(const lynx_machine *m)
{
    return m->cfg.profile == LYNX_PROFILE_LYNX2 ?
           (uint8_t)((m->mapctl | 0x70u) ^ 0x80u) : m->mapctl;
}

/* Side-effect-free CPU-visible byte for the opcode gate and page candidate.
   It follows the same mapping as bus_access but does not complete a request.
   Private vector tests intentionally keep their separate flat RAM bus. */
static bool bus_opcode_peek(const struct lynx_machine *m, uint16_t addr,
                            uint8_t *result)
{
    if (result == NULL) return false;
    if (m->content_format == LYNX__CONTENT_TEST_FLAT) {
        *result = m->ram[addr];
        return true;
    }

    switch (lynx__bus_decode(m->mapctl, addr)) {
    case LYNX__BUS_ROUTE_RAM:
        *result = m->ram[addr];
        return true;
    case LYNX__BUS_ROUTE_MIKEY:
        if (lynx__video_available(addr)) {
            *result = lynx__video_peek(&m->video, addr);
            return true;
        }
        if (lynx__cart_io_available(m, addr)) {
            *result = lynx__cart_io_peek(m, addr);
            return true;
        }
        if (lynx__uart_available(m, addr)) {
            *result = lynx__uart_peek(m, addr);
            return true;
        }
        if (lynx__timer_available(addr)) {
            *result = lynx__timer_peek(&m->timer_bank, addr);
            if (addr == 0xFD80u || addr == 0xFD81u) {
                *result = (uint8_t)(*result | lynx__uart_irq_pending(m));
            }
            return true;
        }
        if (lynx__audio_available(addr)) {
            *result = lynx__audio_peek(&m->audio, addr);
            return true;
        }
        return false;
    case LYNX__BUS_ROUTE_SUZY:
        if (lynx__cart_data_available(m, addr)) {
            return lynx__cart_peek(m, addr, result);
        }
        if (addr == SUZY_SPRSYS) {
            *result = suzy_system_peek(m);
            return true;
        }
        if (lynx__input_available(addr)) {
            *result = lynx__input_peek(&m->video, addr);
            return true;
        }
        if (lynx__suzy_available(addr)) {
            *result = lynx__suzy_peek(&m->suzy, addr);
            return true;
        }
        return false;
    case LYNX__BUS_ROUTE_MAPCTL:
        if (!mapctl_read_available(m)) return false;
        *result = mapctl_peek(m);
        return true;
    case LYNX__BUS_ROUTE_ROM:
    case LYNX__BUS_ROUTE_VECTOR:
        if (lynx__cart_overlay_available(m, addr)) {
            return lynx__cart_overlay_peek(m, addr, result);
        }
        return false;
    }
    return false;
}

/* Whether the pending CPU request has an implemented target. The private
   vector identity intentionally retains its separate flat RAM bus. */
static bool bus_request_available(const struct lynx_machine *m, uint16_t addr, uint8_t flags)
{
    if (m->content_format == LYNX__CONTENT_TEST_FLAT) {
        return true;
    }
    const lynx__bus_route route = lynx__bus_decode(m->mapctl, addr);
    if (route == LYNX__BUS_ROUTE_RAM) {
        return true;
    }
    if (route == LYNX__BUS_ROUTE_MIKEY) {
        return (((flags & LYNX__CF_WRITE) != 0u) &&
                mikey_control_write_available(m, addr)) ||
               lynx__cart_io_available(m, addr) || lynx__timer_available(addr) ||
               lynx__video_available(addr) ||
               lynx__audio_available(addr) || lynx__uart_available(m, addr);
    }
    if (route == LYNX__BUS_ROUTE_SUZY) {
        return addr == SUZY_SPRSYS || lynx__cart_data_available(m, addr) ||
               (((flags & LYNX__CF_WRITE) != 0u) &&
                suzy_sprite_control_write_available(m, addr)) ||
               lynx__input_available(addr) || lynx__suzy_available(addr);
    }
    if (route == LYNX__BUS_ROUTE_ROM || route == LYNX__BUS_ROUTE_VECTOR) {
        return ((flags & LYNX__CF_WRITE) == 0u) &&
               lynx__cart_overlay_available(m, addr);
    }
    return route == LYNX__BUS_ROUTE_MAPCTL &&
           ((flags & LYNX__CF_WRITE) != 0u || mapctl_read_available(m));
}

/* Performs one granted CPU bus cycle through the same MAPCTL decoder used by
   the opcode precheck. Unsupported targets never read or write hidden RAM. */
static bool bus_access(struct lynx_machine *m, uint16_t addr, uint8_t data, uint8_t flags,
                       uint64_t stamp, uint64_t end_tick, uint8_t *result,
                       lynx__audio_event_sink *audio_events,
                       bool *output_full)
{
    if (output_full != NULL) *output_full = false;
    const bool write = (flags & LYNX__CF_WRITE) != 0u;
    if (m->content_format == LYNX__CONTENT_TEST_FLAT) {
        if (write) {
            m->ram[addr] = data;
            *result = data;
        } else {
            *result = m->ram[addr];
        }
        return true;
    }

    switch (lynx__bus_decode(m->mapctl, addr)) {
    case LYNX__BUS_ROUTE_RAM:
        if (write) {
            m->ram[addr] = data;
            *result = data;
        } else {
            *result = m->ram[addr];
        }
        return true;
    case LYNX__BUS_ROUTE_MAPCTL:
        if (!write) {
            if (!mapctl_read_available(m)) return false;
            *result = mapctl_peek(m);
            return true;
        }
        /* Provisional policy: retain all eight written bits. */
        m->mapctl = data;
        *result = data;
        return true;
    case LYNX__BUS_ROUTE_MIKEY:
        if (!(write && mikey_control_write_available(m, addr)) &&
            !lynx__cart_io_available(m, addr) &&
            !lynx__timer_available(addr) &&
            !lynx__video_available(addr) &&
            !lynx__audio_available(addr) && !lynx__uart_available(m, addr)) {
            return false;
        }
        if (lynx__video_available(addr)) {
            if (write) {
                if (!lynx__video_write(&m->video, addr, data)) return false;
                *result = data;
            } else {
                *result = lynx__video_peek(&m->video, addr);
            }
            return true;
        }
        if (lynx__cart_io_available(m, addr)) {
            if (write) {
                if (!lynx__cart_io_write(m, addr, data)) return false;
                *result = data;
            } else {
                *result = lynx__cart_io_peek(m, addr);
            }
            return true;
        }
        if (lynx__uart_available(m, addr)) {
            if (write) {
                lynx__uart_write(m, addr, data);
                *result = data;
            } else {
                *result = lynx__uart_read(m, addr);
            }
            return true;
        }
        if (lynx__audio_available(addr)) {
            if (write) {
                const lynx__work_status work = lynx__timer_audio_write(
                    &m->timer_bank, &m->audio, addr, data, stamp, audio_events);
                if (work == LYNX__WORK_OUTPUT) {
                    if (output_full != NULL) *output_full = true;
                    return false;
                }
                if (work != LYNX__WORK_OK) return false;
                *result = data;
            } else {
                *result = lynx__audio_peek(&m->audio, addr);
            }
            return true;
        }
        if (write && mikey_control_write_available(m, addr)) {
            if (!mikey_control_write(m, addr, data)) return false;
            *result = data;
            return true;
        }
        if (write) {
            const lynx__work_status work = lynx__timer_audio_write(
                &m->timer_bank, &m->audio, addr, data, stamp, audio_events);
            if (work == LYNX__WORK_OUTPUT) {
                if (output_full != NULL) *output_full = true;
                return false;
            }
            if (work != LYNX__WORK_OK) {
                return false;
            }
            *result = data;
        } else {
            *result = lynx__timer_peek(&m->timer_bank, addr);
            if (addr == 0xFD80u || addr == 0xFD81u) {
                *result = (uint8_t)(*result | lynx__uart_irq_pending(m));
            }
        }
        if (write && addr == 0xFD80u) lynx__uart_ack_irq(m, data);
        return true;
    case LYNX__BUS_ROUTE_SUZY:
        if (lynx__cart_data_available(m, addr)) {
            return lynx__cart_access(m, addr, data, write, end_tick, result);
        }
        if (addr == SUZY_SPRSYS) {
            if (write) {
                if (!suzy_system_write(m, data)) return false;
                *result = data;
            } else {
                *result = suzy_system_peek(m);
            }
            return true;
        }
        if (write && suzy_sprite_control_write_available(m, addr)) {
            if (!suzy_sprite_control_write(m, addr, data)) return false;
            *result = data;
            return true;
        }
        if (lynx__input_available(addr)) {
            if (write) {
                if (!lynx__input_write(&m->video, addr, data)) return false;
                *result = data;
            } else {
                /* MUTATION_ANCHOR_INPUT_SAMPLE_EDGE: input is sampled only when
                   this CPU read receives its actual bus grant (price.sample is 0). */
                *result = lynx__input_peek(&m->video, addr);
            }
            return true;
        }
        if (!lynx__suzy_available(addr)) return false;
        if (write) {
            if (!lynx__suzy_write(&m->suzy, addr, data, stamp)) return false;
            *result = data;
        } else {
            *result = lynx__suzy_peek(&m->suzy, addr);
        }
        return true;
    case LYNX__BUS_ROUTE_ROM:
    case LYNX__BUS_ROUTE_VECTOR:
        if (write) return false;
        if (!lynx__cart_overlay_available(m, addr)) return false;
        if (!lynx__cart_overlay_peek(m, addr, result)) return false;
        return true;
    }
    return false;
}

bool lynx__machine_event_before(lynx__machine_event a, lynx__machine_event b)
{
    if (a.tick != b.tick) {
        return a.tick < b.tick;
    }
    if (a.priority != b.priority) {
        return a.priority < b.priority;
    }
    return a.sequence < b.sequence;
}

/* Half-open budget: every bus cycle that can be granted before target is
   granted, priced, performed and stamped; one that would be granted at or
   after target is not. A cycle granted before target is performed even when
   its duration ends past target; cpu_ready_at records when the next one may
   start, and the clock stops at target. */
typedef struct machine_av_capture {
    lynx_pcm_frame *pcm;
    size_t pcm_capacity;
    size_t pcm_count;
    lynx__audio_event_sink events;
} machine_av_capture;

/* Mirrors the bus_access Suzy route for the pending CPU request. */
static bool cpu_math_write_blocked(const struct lynx_machine *m)
{
    return (m->cpu.req_flags & LYNX__CF_WRITE) != 0u &&
           m->content_format != LYNX__CONTENT_TEST_FLAT &&
           lynx__bus_decode(m->mapctl, m->cpu.req_addr) == LYNX__BUS_ROUTE_SUZY &&
           lynx__suzy_math_write_blocked(&m->suzy, m->cpu.req_addr);
}

/* Appends one completed CPU bus access to the caller-owned ring. This writes
   only host observation and the caller buffer: no guest field, tick, snapshot
   or digest is touched. Overwrite-oldest keeps total_written monotonic. */
static void trace_append(struct lynx_machine *m, uint64_t tick, uint16_t addr,
                         uint8_t value, uint8_t kind)
{
    lynx__host_observation *ho = &m->host_observation;
    if (ho->trace_armed == 0u || ho->trace_buffer == NULL || ho->trace_capacity == 0u) {
        return;
    }
    /* MUTATION_ANCHOR: api.trace_neutrality */
    lynx_trace_record record;
    memset(&record, 0, sizeof record);
    record.tick = tick;
    record.addr = addr;
    record.value = value;
    record.kind = kind;
    if (ho->trace_queued == ho->trace_capacity) {
        ho->trace_buffer[ho->trace_head] = record;
        ho->trace_head = (ho->trace_head + 1u) % ho->trace_capacity;
        ho->trace_overwritten++;
    } else {
        const uint32_t slot = (ho->trace_head + ho->trace_queued) % ho->trace_capacity;
        ho->trace_buffer[slot] = record;
        ho->trace_queued++;
    }
    ho->trace_total_written++;
}

static lynx_status machine_advance(lynx_machine *m, uint64_t budget, uint64_t *consumed,
                                   lynx_stop_reason *stop, bool stop_on_frame,
                                   machine_av_capture *capture)
{
    if (m == NULL || consumed == NULL || stop == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    *consumed = 0u;
    *stop = LYNX_STOP_BUDGET;
    if (!machine_valid(m) || m->has_content == 0u) {
        return LYNX_ERR_STATE;
    }
    const lynx__cpu_decode *table = lynx__cpu_table(m->cpu.profile);
    const uint64_t limit = UINT64_MAX - (uint64_t)LYNX__TICK_HEADROOM;
    const uint64_t start = m->guest_ticks;
    const uint64_t room = start < limit ? limit - start : 0u;
    const uint64_t target = start + (budget < room ? budget : room);

    while (m->guest_ticks < target) {
        lynx__machine_event next = {target, UINT8_MAX, UINT8_MAX};
        bool has_event = false;
        uint64_t timer_tick = 0u;
        if (lynx__timer_next(&m->timer_bank, m->guest_ticks, &timer_tick) &&
            timer_tick < target) {
            next.tick = timer_tick;
            next.priority = (uint8_t)LYNX__MACHINE_EVENT_TIMER_PRIORITY;
            next.sequence = (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE;
            has_event = true;
        }
        uint64_t audio_tick = 0u;
        if (lynx__audio_next(&m->audio, m->guest_ticks, &audio_tick) &&
            audio_tick < target) {
            const lynx__machine_event audio_event = {
                audio_tick, (uint8_t)LYNX__MACHINE_EVENT_AUDIO_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(audio_event, next)) {
                next = audio_event;
                has_event = true;
            }
        }
        uint64_t ring_tick = 0u;
        if (lynx__timer_audio_next(&m->audio, m->guest_ticks, &ring_tick) &&
            ring_tick < target) {
            const lynx__machine_event ring_event = {
                ring_tick, (uint8_t)LYNX__MACHINE_EVENT_AUDIO_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(ring_event, next)) {
                next = ring_event;
                has_event = true;
            }
        }
        uint64_t video_tick = 0u;
        const bool video_pending = lynx__video_next_dma(&m->video, m->guest_ticks, &video_tick);
        /* Priority chooses the next owner; it cannot preempt the interval of
           an already granted CPU cycle. cpu_ready_at is its release tick. */
        if (video_pending && video_tick < m->cpu_ready_at) video_tick = m->cpu_ready_at;
        if (video_pending && m->sprite.grant_kind != SUZY_SPRITE_GRANT_NONE &&
            video_tick < m->sprite.grant_release_tick) {
            video_tick = m->sprite.grant_release_tick;
        }
        if (video_pending && video_tick < target) {
            const lynx__machine_event video_event = {
                video_tick, (uint8_t)LYNX__MACHINE_EVENT_VIDEO_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(video_event, next)) {
                next = video_event;
                has_event = true;
            }
        }
        uint64_t refresh_tick = 0u;
        const bool refresh_pending = lynx__video_next_refresh(&m->video, m->guest_ticks,
                                                             &refresh_tick);
        if (refresh_pending && refresh_tick < m->cpu_ready_at) refresh_tick = m->cpu_ready_at;
        if (refresh_pending && m->sprite.grant_kind != SUZY_SPRITE_GRANT_NONE &&
            refresh_tick < m->sprite.grant_release_tick) {
            refresh_tick = m->sprite.grant_release_tick;
        }
        if (refresh_pending && refresh_tick < target) {
            const lynx__machine_event refresh_event = {
                refresh_tick, (uint8_t)LYNX__MACHINE_EVENT_REFRESH_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(refresh_event, next)) {
                next = refresh_event;
                has_event = true;
            }
        }
        /* Every pending ordered event, Suzy included, must be known before the
           sample-only prefix below is bounded by next.tick; otherwise that
           arithmetic advance can step past a pending math deadline. */
        uint64_t suzy_tick = 0u;
        const bool suzy_pending = lynx__suzy_next(&m->suzy, m->guest_ticks, &suzy_tick);
        if (suzy_pending && suzy_tick < target) {
            const lynx__machine_event suzy_event = {
                suzy_tick, (uint8_t)LYNX__MACHINE_EVENT_SUZY_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(suzy_event, next)) {
                next = suzy_event;
                has_event = true;
            }
        }
        /* The cart release (trailing edge of a granted access) and the hold
           expiry are ordered machine events. Both are below Suzy, CPU and the
           sprite grant, so a same-tick release or hold expiry happens first. */
        uint64_t cart_tick = 0u;
        bool cart_pending = false;
        if (m->cart.read_pending != 0u) {
            cart_tick = m->cart.release_tick;
            cart_pending = true;
        }
        if (m->cart.blind_write != 0u &&
            (!cart_pending || m->cart.ready_tick < cart_tick)) {
            cart_tick = m->cart.ready_tick;
            cart_pending = true;
        }
        if (cart_pending && cart_tick < target) {
            const lynx__machine_event cart_event = {
                cart_tick, (uint8_t)LYNX__MACHINE_EVENT_CART_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(cart_event, next)) {
                next = cart_event;
                has_event = true;
            }
        }
        /* Sprite start and in-flight release are ordered machine events before
           the sample-only prefix can advance over them. CPU remains the third
           bus owner, ahead of a newly eligible Suzy request at an equal tick. */
        uint64_t sprite_tick = 0u;
        const bool sprite_pending = sprite_next_tick(m, m->guest_ticks, &sprite_tick);
        if (sprite_pending && sprite_tick < target) {
            const lynx__machine_event sprite_event = {
                sprite_tick, (uint8_t)LYNX__MACHINE_EVENT_SPRITE_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(sprite_event, next)) {
                next = sprite_event;
                has_event = true;
            }
        }
        const bool cpu_available = m->bus_hold == 0u && m->sprite.cpu_sleeping == 0u;
        uint64_t cpu_tick = m->cpu_ready_at > m->guest_ticks ?
                                m->cpu_ready_at : m->guest_ticks;
        if (m->video.dma_busy_until > cpu_tick) cpu_tick = m->video.dma_busy_until;
        if (m->video.refresh_busy_until > cpu_tick) cpu_tick = m->video.refresh_busy_until;
        if (m->sprite.grant_kind != SUZY_SPRITE_GRANT_NONE &&
            m->sprite.grant_release_tick > cpu_tick) {
            cpu_tick = m->sprite.grant_release_tick;
        }
        if (suzy_pending && suzy_tick > cpu_tick && cpu_math_write_blocked(m)) {
            cpu_tick = suzy_tick;
        }
        if (cpu_available && cpu_tick < target) {
            const lynx__machine_event cpu_event = {
                cpu_tick, (uint8_t)LYNX__MACHINE_EVENT_CPU_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(cpu_event, next)) {
                next = cpu_event;
                has_event = true;
            }
        }
        if (capture == NULL) {
            /* No PCM span can observe sample values in this legacy call. Keep
               samples as ordered scheduler events when they coincide with
               real work, but advance a sample-only prefix arithmetically. */
            const uint64_t before_tick = has_event ? next.tick : target;
            const uint64_t sampled_through =
                lynx__audio_advance_sample_phase_before(&m->audio, before_tick);
            if (sampled_through != 0u) {
                if (sampled_through > m->guest_ticks) {
                    machine_set_guest_tick(m, sampled_through);
                }
                m->audio.same_tick_sample_cursor = 1u;
            }
        }
        if (m->audio.next_sample_tick < target) {
            const lynx__machine_event sample_event = {
                m->audio.next_sample_tick,
                (uint8_t)LYNX__MACHINE_EVENT_SAMPLE_PRIORITY,
                (uint8_t)LYNX__MACHINE_EVENT_SEQUENCE};
            if (!has_event || lynx__machine_event_before(sample_event, next)) {
                next = sample_event;
                has_event = true;
            }
        }
        if (!has_event) {
            /* No eligible work before the exclusive target. This is also the
               bounded idle path while the private CPU grant gate is held. */
            machine_set_guest_tick(m, target);
            break;
        }
        if (next.priority <= (uint8_t)LYNX__MACHINE_EVENT_AUDIO_PRIORITY) {
            const bool timer_due = timer_tick == next.tick && timer_tick < target;
            const bool audio_due = audio_tick == next.tick && audio_tick < target;
            /* Device/link work can publish several ordered audio events and
               a same-tick sample follows it. Reserve the whole bounded
               device/link/sample group before mutating any of that state, so
               an undersized span cannot leave half of the tick visible. A
               later CPU-triggered audio write is a separate ordered group;
               its capacity check remains immediately before the bus write. */
            if (capture != NULL) {
                const bool sample_due_here =
                    m->audio.next_sample_tick == next.tick && next.tick < target;
                const bool event_span_short =
                    capture->events.count > capture->events.capacity ||
                    capture->events.capacity - capture->events.count <
                        LYNX_AV_MIN_EVENT_CAPACITY;
                const bool pcm_span_short = sample_due_here &&
                    capture->pcm_count >= capture->pcm_capacity;
                if (event_span_short || pcm_span_short) {
                    *stop = LYNX_STOP_OUTPUT;
                    break;
                }
            }
            if (lynx__uart_tx_completion_pending(m)) {
                uint8_t preview_mask = 0u;
                const lynx__work_status preview = lynx__timer_audio_preview_borrows(
                    &m->timer_bank, &m->audio, next.tick, m->guest_ticks,
                    timer_due, audio_due, &preview_mask);
                if (preview == LYNX__WORK_OK && (preview_mask & 0x10u) != 0u) {
                    *stop = LYNX_STOP_OUTPUT;
                    break;
                }
            }
            lynx__audio_event_sink *sink = capture != NULL ? &capture->events : NULL;
            uint8_t borrow_mask = 0u;
            const lynx__work_status work = lynx__timer_audio_apply(
                &m->timer_bank, &m->audio, next.tick, m->guest_ticks,
                timer_due, audio_due, sink, &borrow_mask);
            if (work != LYNX__WORK_OK) {
                *stop = work == LYNX__WORK_OUTPUT ? LYNX_STOP_OUTPUT : LYNX_STOP_UNAVAILABLE;
                break;
            }
            machine_set_guest_tick_after_device(m, next.tick);
            lynx__uart_apply_timer_borrows(m, next.tick, borrow_mask);
            const bool frame_complete = timer_due ?
                lynx__video_timer_apply(&m->video, borrow_mask, next.tick) : false;
            machine_update_wake_request(m);
            if (frame_complete) {
                if (stop_on_frame) {
                    *stop = LYNX_STOP_FRAME;
                    break;
                }
                lynx__video_discard_frame(&m->video, next.tick);
            }
            continue;
        }
        if (next.priority == (uint8_t)LYNX__MACHINE_EVENT_VIDEO_PRIORITY) {
            machine_set_guest_tick(m, next.tick);
            m->cpu_page_latch = 0u;
            m->cpu_page_stream_open = 0u;
            lynx__video_dma_apply(&m->video, m->ram, next.tick);
            continue;
        }
        if (next.priority == (uint8_t)LYNX__MACHINE_EVENT_REFRESH_PRIORITY) {
            machine_set_guest_tick(m, next.tick);
            m->cpu_page_latch = 0u;
            m->cpu_page_stream_open = 0u;
            lynx__video_refresh_apply(&m->video, next.tick);
            continue;
        }
        if (next.priority == (uint8_t)LYNX__MACHINE_EVENT_SAMPLE_PRIORITY) {
            if (capture != NULL && capture->pcm_count >= capture->pcm_capacity) {
                *stop = LYNX_STOP_OUTPUT;
                break;
            }
            machine_set_guest_tick(m, next.tick);
            lynx_pcm_frame sample;
            if (!lynx__audio_sample(&m->audio, next.tick, &sample)) {
                *stop = LYNX_STOP_UNAVAILABLE;
                break;
            }
            if (capture != NULL) capture->pcm[capture->pcm_count++] = sample;
            lynx__audio_mark_sample(&m->audio);
            continue;
        }
        if (next.priority == (uint8_t)LYNX__MACHINE_EVENT_CART_PRIORITY) {
            machine_set_guest_tick(m, next.tick);
            lynx__cart_event(m, next.tick);
            continue;
        }
        if (next.priority == (uint8_t)LYNX__MACHINE_EVENT_SUZY_PRIORITY) {
            machine_set_guest_tick(m, next.tick);
            lynx__suzy_apply(&m->suzy, next.tick);
            continue;
        }
        if (next.priority == (uint8_t)LYNX__MACHINE_EVENT_SPRITE_PRIORITY) {
            machine_set_guest_tick(m, next.tick);
            if (m->sprite.grant_kind != SUZY_SPRITE_GRANT_NONE) {
                sprite_release_event(m);
            } else {
                sprite_begin_grant(m, next.tick);
            }
            continue;
        }
        if (next.tick > m->guest_ticks) {
            machine_set_guest_tick(m, next.tick);
        }
        const uint64_t grant = m->guest_ticks;
        const uint16_t addr = m->cpu.req_addr;
        const uint8_t flags = m->cpu.req_flags;
        if (!bus_request_available(m, addr, flags)) {
            *stop = LYNX_STOP_UNAVAILABLE;
            break;
        }
        if (lynx__cpu_at_boundary(&m->cpu) && m->cpu.req_kind == LYNX__CK_OPCODE) {
            uint8_t opcode = 0u;
            if (!bus_opcode_peek(m, addr, &opcode)) {
                *stop = LYNX_STOP_UNAVAILABLE;
                break;
            }
            if (!lynx__cpu_opcode_defined(m->cpu.profile, opcode)) {
                *stop = LYNX_STOP_UNDEFINED;
                break;
            }
        }
        lynx__bus_timing price;
        const uint8_t request_kind = m->cpu.req_kind;
        const bool page_stream_policy =
            lynx__timing_policy_video2_compatible(m->cfg.timing_policy);
        bool instruction_byte = false;
        bool mapped_instruction = false;
        if (page_stream_policy) {
            instruction_byte = request_kind == LYNX__CK_OPCODE || request_kind == LYNX__CK_OPERAND;
            mapped_instruction = instruction_byte && (m->mapctl & 0x80u) == 0u &&
                lynx__bus_decode(m->mapctl, addr) == LYNX__BUS_ROUTE_RAM;
            price.ticks = mapped_instruction && m->cpu_page_stream_open != 0u &&
                (addr & 0x000Fu) != 0u ? 4u : 5u;
            price.sample = 0u;
        } else if (m->cfg.timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1) {
            price.ticks = 5u;
            price.sample = 0u;
            uint8_t opcode = 0u;
            if (lynx__bus_decode(m->mapctl, addr) == LYNX__BUS_ROUTE_RAM &&
                bus_opcode_peek(m, addr, &opcode) &&
                lynx__bus_page_opcode_eligible(m->mapctl, m->cpu_page_latch,
                                               addr, m->cpu.req_kind, opcode,
                                               m->cpu.profile)) {
                price.ticks = 4u;
            }
        } else {
            price = lynx__bus_timing_of(m->cost_model, lynx__bus_region_of(addr),
                                        m->cpu.req_kind);
        }
        /* A cart data access is priced through the named parameter and samples
           at the grant. The override follows the decoded route, so a MAPCTL
           mapping that turns $FCB2/$FCB3 into ordinary RAM keeps the ordinary
           price and result. */
        if (lynx__bus_decode(m->mapctl, addr) == LYNX__BUS_ROUTE_SUZY &&
            lynx__cart_data_available(m, addr)) {
            price.ticks = m->cart.cost_ticks;
            price.sample = 0u;
        }
        const uint8_t write_value = m->cpu.req_data;
        uint8_t data = 0u;
        if (capture != NULL && (flags & LYNX__CF_WRITE) != 0u &&
            lynx__bus_decode(m->mapctl, addr) == LYNX__BUS_ROUTE_MIKEY &&
            lynx__audio_available(addr) &&
            capture->events.capacity - capture->events.count < LYNX_AV_MIN_EVENT_CAPACITY) {
            *stop = LYNX_STOP_OUTPUT;
            break;
        }
        lynx__audio_event_sink *sink = capture != NULL ? &capture->events : NULL;
        bool output_full = false;
        if (!bus_access(m, addr, m->cpu.req_data, flags, grant + price.sample,
                        grant + price.ticks, &data, sink, &output_full)) {
            *stop = output_full ? LYNX_STOP_OUTPUT : LYNX_STOP_UNAVAILABLE;
            break;
        }
        if (m->cfg.timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1 &&
            (m->mapctl & 0x80u) == 0u &&
            lynx__bus_decode(m->mapctl, addr) == LYNX__BUS_ROUTE_RAM &&
            (addr >> 8) < UINT8_MAX) {
            m->cpu_page_latch = (uint8_t)((addr >> 8) + 1u);
        } else {
            m->cpu_page_latch = 0u;
        }
        machine_update_wake_request(m);
        /* The scan has already established that timer work at this exact tick
           is complete. Mark only after a successful bus action so refused
           requests preserve the whole instance byte-for-byte. */
        lynx__timer_mark_tick(&m->timer_bank, grant);
        /* CPU-side device writes (including explicit CTLB strobes handled by
           bus_access) precede any natural root newly enabled at this tick. */
        m->audio.same_tick_device_cursor = (uint8_t)(
            m->audio.same_tick_device_cursor | LYNX__AUDIO_DEVICE_APPLIED);
        const uint8_t lines =
            (m->timer_bank.pending != 0u || lynx__uart_irq_pending(m) != 0u) ?
                (uint8_t)LYNX__LINE_IRQ : 0u;
        const uint8_t mode = page_stream_policy && request_kind == LYNX__CK_OPERAND ?
                                 table[m->cpu.opcode].mode : LYNX__M_IMPL;
        lynx__cpu_complete(&m->cpu, table, data, lines);
        if (page_stream_policy) {
            if (instruction_byte) {
                /* The low-nibble boundary costs a full cycle and still opens RAM. */
                const bool branch_redirect = (mode == LYNX__M_REL || mode == LYNX__M_ZPREL) &&
                    data != 0u && m->cpu.req_kind == LYNX__CK_DUMMY_STREAM;
                m->cpu_page_stream_open = mapped_instruction && !branch_redirect ? 1u : 0u;
            } else if (request_kind != LYNX__CK_DUMMY && request_kind != LYNX__CK_DUMMY_STREAM) {
                /* Internal cycles cost a full cycle without fetching a new byte.
                   Data, stack, indirect pointer and vector traffic replace RAM. */
                m->cpu_page_stream_open = 0u;
            }
        }
        m->cpu_ready_at = grant + price.ticks;
        /* Emitted after the bus access, CPU continuation and next-ready commit
           but before the watch break, so a stop-causing write is still traced.
           Opcode and operand requests are CPU fetches; writes are bus writes;
           every other completed CPU access is a bus read. */
        const uint8_t trace_kind =
            (flags & LYNX__CF_WRITE) != 0u ? LYNX_TRACE_KIND_BUS_WRITE :
            (request_kind == LYNX__CK_OPCODE || request_kind == LYNX__CK_OPERAND) ?
                LYNX_TRACE_KIND_CPU_FETCH : LYNX_TRACE_KIND_BUS_READ;
        trace_append(m, grant, addr,
                     (flags & LYNX__CF_WRITE) != 0u ? write_value : data, trace_kind);
        const uint32_t watched_addr = (uint32_t)addr;
        if ((flags & LYNX__CF_WRITE) != 0u && m->host_observation.watch_armed != 0u &&
            watched_addr >= m->host_observation.watch_addr &&
            watched_addr - m->host_observation.watch_addr < m->host_observation.watch_len) {
            /* The bus mutation, CPU continuation and next-ready tick are all
               committed before this host-only one-shot observation returns. */
            m->host_observation.watch_event.hit = 1u;
            m->host_observation.watch_event.address = watched_addr;
            m->host_observation.watch_event.value = write_value;
            m->host_observation.watch_event.hit_tick = grant;
            m->host_observation.watch_event.return_tick = grant + 1u;
            m->host_observation.watch_armed = 0u;
            machine_set_guest_tick(m, grant + 1u);
            *stop = LYNX_STOP_WATCH;
            break;
        }
    }
    *consumed = m->guest_ticks - start;
    return LYNX_OK;
}

lynx_status lynx_advance(lynx_machine *m, uint64_t budget, uint64_t *consumed,
                         lynx_stop_reason *stop)
{
    return machine_advance(m, budget, consumed, stop, false, NULL);
}

static bool span_valid(const void *ptr, size_t size)
{
    const uintptr_t begin = (uintptr_t)ptr;
    return size <= UINTPTR_MAX - begin;
}

static bool span_overlap(const void *a, size_t a_size, const void *b, size_t b_size)
{
    const uintptr_t a_begin = (uintptr_t)a;
    const uintptr_t b_begin = (uintptr_t)b;
    const uintptr_t a_end = a_begin + (uintptr_t)a_size;
    const uintptr_t b_end = b_begin + (uintptr_t)b_size;
    return a_begin < b_end && b_begin < a_end;
}

static bool frame_spans_disjoint(const lynx_machine *m, const lynx_frame_buffers *buffers,
                                 lynx_frame_result *result)
{
    const size_t descriptor_size = sizeof *buffers;
    const size_t result_size = sizeof *result;
    const size_t pens_size = buffers->pens_capacity;
    const size_t palettes_size = buffers->palettes_capacity;
    const size_t ticks_size = buffers->line_ticks_capacity * sizeof(uint64_t);
    if (buffers->line_ticks_capacity > SIZE_MAX / sizeof(uint64_t) ||
        !span_valid(buffers, descriptor_size) || !span_valid(result, result_size) ||
        !span_valid(buffers->pens, pens_size) || !span_valid(buffers->palettes, palettes_size) ||
        !span_valid(buffers->line_ticks, ticks_size)) return false;
    const struct { const void *ptr; size_t size; } spans[] = {
        {m, sizeof *m}, {buffers, descriptor_size}, {result, result_size},
        {buffers->pens, pens_size}, {buffers->palettes, palettes_size},
        {buffers->line_ticks, ticks_size}
    };
    for (size_t i = 0u; i < sizeof spans / sizeof spans[0]; i++) {
        for (size_t j = i + 1u; j < sizeof spans / sizeof spans[0]; j++) {
            if (span_overlap(spans[i].ptr, spans[i].size, spans[j].ptr, spans[j].size)) return false;
        }
    }
    return true;
}

lynx_status lynx_set_input(lynx_machine *m, uint32_t pressed_mask)
{
    if (m == NULL) return LYNX_ERR_ARGUMENT;
    if (!machine_valid(m)) return LYNX_ERR_STATE;
    return lynx__input_set(&m->video, pressed_mask);
}

lynx_status lynx_advance_frame(lynx_machine *m, uint64_t budget,
                               const lynx_frame_buffers *buffers,
                               lynx_frame_result *result)
{
    if (m == NULL || buffers == NULL || result == NULL) return LYNX_ERR_ARGUMENT;
    if (!machine_valid(m) || m->has_content == 0u) return LYNX_ERR_STATE;
    if (m->cfg.timing_policy == LYNX_TIMING_POLICY_LEGACY_FLAT5) return LYNX_ERR_UNAVAILABLE;
    if (!span_valid(buffers, sizeof *buffers) || !span_valid(result, sizeof *result) ||
        span_overlap(m, sizeof *m, buffers, sizeof *buffers) ||
        span_overlap(m, sizeof *m, result, sizeof *result) ||
        span_overlap(buffers, sizeof *buffers, result, sizeof *result)) return LYNX_ERR_ARGUMENT;
    if (buffers->struct_size != (uint32_t)sizeof *buffers || buffers->reserved != 0u ||
        result->struct_size != (uint32_t)sizeof *result || buffers->pens == NULL ||
        buffers->palettes == NULL || buffers->line_ticks == NULL) return LYNX_ERR_ARGUMENT;
    if (buffers->pens_capacity < LYNX_FRAME_PENS_CAPACITY ||
        buffers->palettes_capacity < LYNX_FRAME_PALETTE_CAPACITY ||
        buffers->line_ticks_capacity < LYNX_FRAME_LINE_TICKS_CAPACITY) return LYNX_ERR_CAPACITY;
    if (((uintptr_t)buffers->line_ticks % _Alignof(uint64_t)) != 0u) return LYNX_ERR_ALIGNMENT;
    if (!frame_spans_disjoint(m, buffers, result)) return LYNX_ERR_ARGUMENT;

    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    const lynx_status status = machine_advance(m, budget, &consumed, &stop, true, NULL);
    if (status != LYNX_OK) return status;
    const uint64_t frame_start = stop == LYNX_STOP_FRAME ? m->video.frame_start_tick : 0u;
    const uint64_t frame_end = stop == LYNX_STOP_FRAME ? m->video.frame_end_tick : 0u;
    const uint64_t sequence = stop == LYNX_STOP_FRAME ? m->video.frame_sequence : 0u;
    const uint32_t rows = stop == LYNX_STOP_FRAME ? m->video.capture_rows : 0u;
    const uint32_t flags = stop == LYNX_STOP_FRAME && m->video.capture_partial != 0u ?
                               LYNX_FRAME_PARTIAL : 0u;
    if (stop == LYNX_STOP_FRAME) {
        lynx__video_copy_frame(&m->video, buffers);
        lynx__video_discard_frame(&m->video, frame_end);
    }
    result->stop = stop;
    result->ticks_consumed = consumed;
    result->frame_start_tick = frame_start;
    result->frame_end_tick = frame_end;
    result->sequence = sequence;
    result->row_count = rows;
    result->flags = flags;
    return LYNX_OK;
}

static bool av_spans_disjoint(const lynx_machine *m, const lynx_av_buffers *buffers,
                              const lynx_av_result *result)
{
    if (buffers->frame.line_ticks_capacity > SIZE_MAX / sizeof(uint64_t) ||
        buffers->pcm_capacity > SIZE_MAX / sizeof(lynx_pcm_frame) ||
        buffers->event_capacity > SIZE_MAX / sizeof(lynx_audio_event)) return false;
    const struct { const void *ptr; size_t size; } spans[] = {
        {m, sizeof *m},
        {buffers, sizeof *buffers},
        {result, sizeof *result},
        {buffers->frame.pens, buffers->frame.pens_capacity},
        {buffers->frame.palettes, buffers->frame.palettes_capacity},
        {buffers->frame.line_ticks, buffers->frame.line_ticks_capacity * sizeof(uint64_t)},
        {buffers->pcm, buffers->pcm_capacity * sizeof(lynx_pcm_frame)},
        {buffers->events, buffers->event_capacity * sizeof(lynx_audio_event)}
    };
    for (size_t i = 0u; i < sizeof spans / sizeof spans[0]; i++) {
        if (!span_valid(spans[i].ptr, spans[i].size)) return false;
    }
    for (size_t i = 0u; i < sizeof spans / sizeof spans[0]; i++) {
        for (size_t j = i + 1u; j < sizeof spans / sizeof spans[0]; j++) {
            if (span_overlap(spans[i].ptr, spans[i].size, spans[j].ptr, spans[j].size)) return false;
        }
    }
    return true;
}

lynx_status lynx_advance_av(lynx_machine *m, uint64_t budget,
                            const lynx_av_buffers *buffers,
                            lynx_av_result *result)
{
    if (m == NULL || buffers == NULL || result == NULL) return LYNX_ERR_ARGUMENT;
    if (!machine_valid(m) || m->has_content == 0u) return LYNX_ERR_STATE;
    if (m->cfg.timing_policy == LYNX_TIMING_POLICY_LEGACY_FLAT5) return LYNX_ERR_UNAVAILABLE;
    if (!span_valid(buffers, sizeof *buffers) || !span_valid(result, sizeof *result) ||
        span_overlap(m, sizeof *m, buffers, sizeof *buffers) ||
        span_overlap(m, sizeof *m, result, sizeof *result) ||
        span_overlap(buffers, sizeof *buffers, result, sizeof *result)) return LYNX_ERR_ARGUMENT;
    if (buffers->struct_size != (uint32_t)sizeof *buffers || buffers->reserved != 0u ||
        buffers->frame.struct_size != (uint32_t)sizeof buffers->frame ||
        buffers->frame.reserved != 0u || result->struct_size != (uint32_t)sizeof *result ||
        buffers->frame.pens == NULL || buffers->frame.palettes == NULL ||
        buffers->frame.line_ticks == NULL || buffers->pcm == NULL || buffers->events == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (buffers->frame.pens_capacity < LYNX_FRAME_PENS_CAPACITY ||
        buffers->frame.palettes_capacity < LYNX_FRAME_PALETTE_CAPACITY ||
        buffers->frame.line_ticks_capacity < LYNX_FRAME_LINE_TICKS_CAPACITY ||
        buffers->pcm_capacity == 0u ||
        buffers->event_capacity < LYNX_AV_MIN_EVENT_CAPACITY) return LYNX_ERR_CAPACITY;
    if (((uintptr_t)buffers->frame.line_ticks % _Alignof(uint64_t)) != 0u ||
        ((uintptr_t)buffers->pcm % _Alignof(lynx_pcm_frame)) != 0u ||
        ((uintptr_t)buffers->events % _Alignof(lynx_audio_event)) != 0u) return LYNX_ERR_ALIGNMENT;
    if (!av_spans_disjoint(m, buffers, result)) return LYNX_ERR_ARGUMENT;

    const uint64_t first_sample = m->audio.next_sample_ordinal;
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    machine_av_capture capture = {
        buffers->pcm, buffers->pcm_capacity, 0u,
        {buffers->events, buffers->event_capacity, 0u}};
    const lynx_status status = machine_advance(m, budget, &consumed, &stop, true, &capture);
    if (status != LYNX_OK) return status;
    const uint64_t frame_start = stop == LYNX_STOP_FRAME ? m->video.frame_start_tick : 0u;
    const uint64_t frame_end = stop == LYNX_STOP_FRAME ? m->video.frame_end_tick : 0u;
    const uint64_t frame_sequence = stop == LYNX_STOP_FRAME ? m->video.frame_sequence : 0u;
    const uint32_t rows = stop == LYNX_STOP_FRAME ? m->video.capture_rows : 0u;
    const uint32_t flags = stop == LYNX_STOP_FRAME && m->video.capture_partial != 0u ?
                               LYNX_FRAME_PARTIAL : 0u;
    if (stop == LYNX_STOP_FRAME) {
        lynx__video_copy_frame(&m->video, &buffers->frame);
        lynx__video_discard_frame(&m->video, frame_end);
    }
    result->stop = stop;
    result->ticks_consumed = consumed;
    result->frame_start_tick = frame_start;
    result->frame_end_tick = frame_end;
    result->frame_sequence = frame_sequence;
    result->row_count = rows;
    result->frame_flags = flags;
    result->first_sample_ordinal = first_sample;
    result->next_sample_ordinal = m->audio.next_sample_ordinal;
    result->pcm_count = (uint32_t)capture.pcm_count;
    result->event_count = (uint32_t)capture.events.count;
    return LYNX_OK;
}

lynx_status lynx_read_register(const lynx_machine *m, uint32_t reg, uint32_t *value)
{
    if (m == NULL || value == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    switch (reg) {
    case LYNX_REG_PC:
        *value = m->cpu.pc;
        break;
    case LYNX_REG_A:
        *value = m->cpu.a;
        break;
    case LYNX_REG_X:
        *value = m->cpu.x;
        break;
    case LYNX_REG_Y:
        *value = m->cpu.y;
        break;
    case LYNX_REG_S:
        *value = m->cpu.s;
        break;
    case LYNX_REG_P:
        *value = (uint32_t)m->cpu.p | 0x30u;
        break;
    case LYNX_REG_CPU_STATE: {
        /* Readiness is normalized when guest time passes the priced-cycle end;
           keep observation defensive against a stale or forged earlier value. */
        const uint64_t remaining = m->cpu_ready_at > m->guest_ticks ?
                                       m->cpu_ready_at - m->guest_ticks : 0u;
        *value = (uint32_t)m->cpu.flags | ((uint32_t)m->cpu.step << 8) |
                 ((uint32_t)m->cpu.opcode << 16) |
                 ((uint32_t)(remaining > UINT8_MAX ? UINT8_MAX : remaining) << 24);
        break;
    }
    case LYNX_REG_CPU_LATCH:
        *value = (uint32_t)m->cpu.ea | ((uint32_t)m->cpu.tmp << 16) |
                 ((uint32_t)m->cost_model << 24);
        break;
    case LYNX_REG_MAPCTL:
        *value = m->mapctl;
        break;
    default:
        return LYNX_ERR_RANGE;
    }
    return LYNX_OK;
}

/* Inspection destinations must be wholly outside the caller-owned instance.
   Treat an integer-address range that wraps as an invalid output range too. */
static bool output_overlaps_machine(const struct lynx_machine *m, const void *out, size_t len)
{
    const uintptr_t machine_begin = (uintptr_t)(const void *)m;
    const uintptr_t output_begin = (uintptr_t)out;
    if (sizeof *m > UINTPTR_MAX - machine_begin || len > UINTPTR_MAX - output_begin) {
        return true;
    }
    const uintptr_t machine_end = machine_begin + sizeof *m;
    const uintptr_t output_end = output_begin + (uintptr_t)len;
    return output_begin < machine_end && machine_begin < output_end;
}

lynx_status lynx_read_memory(const lynx_machine *m, uint32_t addr, uint8_t *out, size_t len)
{
    if (m == NULL || out == NULL || len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (addr >= LYNX_ADDRESS_SPACE || len > LYNX_ADDRESS_SPACE - addr) {
        return LYNX_ERR_RANGE;
    }
    if (output_overlaps_machine(m, out, len)) {
        return LYNX_ERR_ARGUMENT;
    }
    memcpy(out, &m->ram[addr], len);
    return LYNX_OK;
}

lynx_status lynx_read_cpu_memory(const lynx_machine *m, uint32_t addr, uint8_t *out, size_t len)
{
    if (m == NULL || out == NULL || len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (addr >= LYNX_ADDRESS_SPACE || len > LYNX_ADDRESS_SPACE - addr) {
        return LYNX_ERR_RANGE;
    }
    if (output_overlaps_machine(m, out, len)) {
        return LYNX_ERR_ARGUMENT;
    }
    /* First pass: every byte must have an implemented, side-effect-free mapped
       view. Unsupported Mikey, Suzy, ROM, vector and MAPCTL routes refuse
       atomically before any output byte is written. */
    for (size_t i = 0u; i < len; i++) {
        const uint16_t current = (uint16_t)(addr + (uint32_t)i);
        const lynx__bus_route route = lynx__bus_decode(m->mapctl, current);
        if (route != LYNX__BUS_ROUTE_RAM &&
            !((route == LYNX__BUS_ROUTE_MIKEY &&
               (lynx__cart_io_available(m, current) ||
                lynx__timer_available(current) ||
                lynx__video_available(current) ||
                lynx__audio_available(current) || lynx__uart_available(m, current))) ||
              (route == LYNX__BUS_ROUTE_SUZY &&
               (current == SUZY_SPRSYS || lynx__cart_data_available(m, current) ||
                lynx__input_available(current) ||
                lynx__suzy_available(current))) ||
              ((route == LYNX__BUS_ROUTE_ROM ||
                route == LYNX__BUS_ROUTE_VECTOR) &&
               lynx__cart_overlay_available(m, current)) ||
              (route == LYNX__BUS_ROUTE_MAPCTL && mapctl_read_available(m)))) {
            return LYNX_ERR_UNAVAILABLE;
        }
    }
    /* Second pass: peek device state without catching it up or doing bus I/O. */
    for (size_t i = 0u; i < len; i++) {
        const uint16_t current = (uint16_t)(addr + (uint32_t)i);
        const lynx__bus_route route = lynx__bus_decode(m->mapctl, current);
        if (route == LYNX__BUS_ROUTE_RAM) {
            out[i] = m->ram[current];
        } else if (route == LYNX__BUS_ROUTE_MAPCTL) {
            out[i] = mapctl_peek(m);
        } else if (route == LYNX__BUS_ROUTE_SUZY) {
            if (current == SUZY_SPRSYS) {
                out[i] = suzy_system_peek(m);
            } else if (lynx__cart_data_available(m, current)) {
                (void)lynx__cart_peek(m, current, &out[i]);
            } else if (lynx__input_available(current)) {
                out[i] = lynx__input_peek(&m->video, current);
            } else {
                out[i] = lynx__suzy_peek(&m->suzy, current);
            }
        } else if (lynx__cart_io_available(m, current)) {
            out[i] = lynx__cart_io_peek(m, current);
        } else if (lynx__cart_overlay_available(m, current)) {
            (void)lynx__cart_overlay_peek(m, current, &out[i]);
        } else if (lynx__video_available(current)) {
            out[i] = lynx__video_peek(&m->video, current);
        } else if (lynx__audio_available(current)) {
            out[i] = lynx__audio_peek(&m->audio, current);
        } else if (lynx__uart_available(m, current)) {
            out[i] = lynx__uart_peek(m, current);
        } else {
            out[i] = lynx__timer_peek(&m->timer_bank, current);
            if (current == 0xFD80u || current == 0xFD81u) {
                out[i] = (uint8_t)(out[i] | lynx__uart_irq_pending(m));
            }
        }
    }
    return LYNX_OK;
}

lynx_status lynx_guest_ticks(const lynx_machine *m, uint64_t *ticks)
{
    if (m == NULL || ticks == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    *ticks = m->guest_ticks;
    return LYNX_OK;
}

lynx_status lynx_get_identity(const lynx_machine *m, lynx_identity *out)
{
    if (m == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    memset(out, 0, sizeof *out);
    out->profile = m->cfg.profile;
    out->ram_policy = m->cfg.ram_policy;
    out->ram_seed = m->cfg.ram_seed;
    out->timing_policy = m->cfg.timing_policy;
    out->has_content = m->has_content;
    out->content_addr = m->content_addr;
    out->content_len = m->content_len;
    out->reserved = 0u;
    memcpy(out->content_sha256, m->content_sha256, sizeof out->content_sha256);
    memcpy(out->payload_sha256, m->payload_sha256, sizeof out->payload_sha256);
    out->content_format = m->content_format;
    out->startup_tier = m->startup_tier;
    out->entry_addr = m->entry_addr;
    out->object_len = m->object_len;
    out->shim_signature_profile = m->shim_signature_profile;
    out->audio_policy = LYNX_AUDIO_POLICY_DIGITAL_1;
    out->audio_rate_num = LYNX_AUDIO_RATE_NUM;
    out->audio_rate_den = LYNX_AUDIO_RATE_DEN;
    out->audio_channels = LYNX_AUDIO_PCM_CHANNELS;
    out->audio_bits = LYNX_AUDIO_PCM_BITS;
    return LYNX_OK;
}

const char *lynx_build_id(void)
{
    return lynx__build_id;
}

uint32_t lynx_api_version(void)
{
    return LYNX_API_VERSION;
}
