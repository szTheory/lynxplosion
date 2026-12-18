#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "internal.h"
#include "lynxplosion.h"
#include "sha256.h"

#define CHECK_NAMED(cond, name)                                                                    \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "ASSERT %s failed\n", (name));                                      \
            check_failures++;                                                                      \
        }                                                                                          \
    } while (0)

static void rehash_snapshot_payload(uint8_t *snapshot);
static uint8_t *save_snapshot_blob(const lynx_machine *machine, size_t *size);

static void append(uint8_t *program, size_t *length, uint8_t byte)
{
    program[*length] = byte;
    *length += 1u;
}

static size_t make_guest(uint8_t *program, uint16_t load_addr)
{
    size_t length = 0u;
#define EMIT(v) append(program, &length, (uint8_t)(v))
    EMIT(0x78u);                            /* SEI */
    EMIT(0xA9u); EMIT(0xFFu);              /* LDA #$FF */
    EMIT(0x8Du); EMIT(0x52u); EMIT(0xFCu); /* STA $FC52: D, CD low */
    EMIT(0xA9u); EMIT(0x00u);              /* LDA #$00 */
    EMIT(0x8Du); EMIT(0x53u); EMIT(0xFCu); /* STA $FC53: C, CD high */
    EMIT(0xA9u); EMIT(0x02u);              /* LDA #$02 */
    EMIT(0x8Du); EMIT(0x54u); EMIT(0xFCu); /* STA $FC54: AB low */
    EMIT(0xA9u); EMIT(0x00u);              /* LDA #$00 */
    EMIT(0x8Du); EMIT(0x55u); EMIT(0xFCu); /* STA $FC55: AB high starts multiply */
    EMIT(0xADu); EMIT(0x92u); EMIT(0xFCu); /* LDA $FC92: capture SPRSYS busy */
    EMIT(0x8Du); EMIT(0x00u); EMIT(0x04u); /* STA $0400 */
    EMIT(0xA2u); EMIT(0x00u);              /* LDX #0 */
    EMIT(0xE8u);                           /* wait: INX */
    EMIT(0xD0u); EMIT(0xFDu);              /* BNE wait */
    for (uint16_t offset = 0u; offset < 4u; offset++) {
        EMIT(0xADu); EMIT(0x60u + offset); EMIT(0xFCu); /* LDA H/G/F/E */
        EMIT(0x8Du); EMIT((uint8_t)(0x01u + offset)); EMIT(0x04u); /* STA $0401..4 */
    }
    EMIT(0xADu); EMIT(0x92u); EMIT(0xFCu); /* capture post-operation unsafe */
    EMIT(0x8Du); EMIT(0x05u); EMIT(0x04u); /* STA $0405 */
    EMIT(0xA9u); EMIT(0x04u);              /* LDA #clear unsafe */
    EMIT(0x8Du); EMIT(0x92u); EMIT(0xFCu); /* STA SPRSYS */
    const uint16_t loop_addr = (uint16_t)(load_addr + (uint16_t)length);
    EMIT(0x4Cu); EMIT((uint8_t)loop_addr); EMIT((uint8_t)(loop_addr >> 8)); /* JMP loop */
#undef EMIT
    return length;
}

static size_t make_object(uint8_t object[138])
{
    enum { LOAD_ADDRESS = 0x0200u, OBJECT_HEADER = 10u, PROGRAM_CAPACITY = 128u };
    uint8_t program[PROGRAM_CAPACITY];
    const size_t program_len = make_guest(program, LOAD_ADDRESS);
    const size_t object_len = OBJECT_HEADER + program_len;
    object[0] = 0x80u;
    object[1] = 0x08u;
    object[2] = (uint8_t)(LOAD_ADDRESS >> 8);
    object[3] = (uint8_t)LOAD_ADDRESS;
    object[4] = (uint8_t)(object_len >> 8);
    object[5] = (uint8_t)object_len;
    object[6] = 'B';
    object[7] = 'S';
    object[8] = '9';
    object[9] = '3';
    memcpy(object + OBJECT_HEADER, program, program_len);
    return object_len;
}

static size_t emit_write(uint8_t *program, size_t *length, uint16_t addr, uint8_t value)
{
    append(program, length, 0xA9u); /* LDA #value */
    append(program, length, value);
    append(program, length, 0x8Du); /* STA address */
    append(program, length, (uint8_t)addr);
    append(program, length, (uint8_t)(addr >> 8));
    return *length;
}

static size_t make_program_object(uint8_t *object, size_t capacity,
                                 const uint8_t *program, size_t program_len,
                                 uint16_t load_addr)
{
    const size_t header_len = 10u;
    const size_t object_len = header_len + program_len;
    if (object_len > capacity || object_len > UINT16_MAX) return 0u;
    object[0] = 0x80u;
    object[1] = 0x08u;
    object[2] = (uint8_t)(load_addr >> 8);
    object[3] = (uint8_t)load_addr;
    object[4] = (uint8_t)(object_len >> 8);
    object[5] = (uint8_t)object_len;
    object[6] = 'B';
    object[7] = 'S';
    object[8] = '9';
    object[9] = '3';
    memcpy(object + header_len, program, program_len);
    return object_len;
}

typedef struct suzy_write {
    uint16_t addr;
    uint8_t value;
} suzy_write;

typedef struct suzy_live_machine {
    lynx_machine *machine;
    void *allocation;
} suzy_live_machine;

static lynx_machine *make_machine(uint32_t profile, void **allocation);

static size_t make_guest_writes(uint8_t *program, uint16_t load_addr,
                                const suzy_write *writes, size_t write_count,
                                bool wait_after_command)
{
    size_t length = 0u;
    append(program, &length, 0x78u); /* SEI */
    for (size_t i = 0u; i < write_count; i++) {
        (void)emit_write(program, &length, writes[i].addr, writes[i].value);
        if (wait_after_command &&
            (writes[i].addr == 0xFC55u || writes[i].addr == 0xFC63u)) {
            append(program, &length, 0xA2u); append(program, &length, 0x00u); /* LDX #0 */
            append(program, &length, 0xE8u); /* wait: INX */
            append(program, &length, 0xD0u); append(program, &length, 0xFDu); /* BNE wait */
        }
    }
    const uint16_t loop_addr = (uint16_t)(load_addr + (uint16_t)length);
    append(program, &length, 0x4Cu); /* JMP loop */
    append(program, &length, (uint8_t)loop_addr);
    append(program, &length, (uint8_t)(loop_addr >> 8));
    return length;
}

static suzy_live_machine load_guest_program(uint32_t profile, const uint8_t *program,
                                            size_t program_len)
{
    enum { LOAD_ADDRESS = 0x0200u };
    uint8_t object[4106];
    const size_t object_len = make_program_object(object, sizeof object, program,
                                                   program_len, LOAD_ADDRESS);
    CHECK(object_len != 0u);
    suzy_live_machine live = {NULL, NULL};
    live.machine = make_machine(profile, &live.allocation);
    if (live.machine == NULL) return live;
    CHECK_EQ_U64(lynx_load_bll(live.machine, object, object_len), LYNX_OK);
    return live;
}

static suzy_live_machine load_guest_writes(uint32_t profile, const suzy_write *writes,
                                           size_t write_count)
{
    enum { LOAD_ADDRESS = 0x0200u };
    uint8_t program[4096];
    const size_t program_len = make_guest_writes(program, LOAD_ADDRESS, writes,
                                                  write_count, true);
    return load_guest_program(profile, program, program_len);
}

static void run_to_budget(suzy_live_machine *live, uint64_t budget)
{
    if (live->machine == NULL) return;
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live->machine, budget, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, budget);
}

static suzy_live_machine run_guest_writes(uint32_t profile, const suzy_write *writes,
                                          size_t write_count)
{
    suzy_live_machine live = load_guest_writes(profile, writes, write_count);
    run_to_budget(&live, 12000u);
    return live;
}

static void destroy_live_machine(suzy_live_machine *live)
{
    if (live->machine != NULL) lynx_machine_deinit(live->machine);
    free(live->allocation);
    live->machine = NULL;
    live->allocation = NULL;
}

static void peek_bytes(const lynx_machine *machine, uint16_t addr,
                       uint8_t *out, size_t length)
{
    CHECK_EQ_U64(lynx_read_cpu_memory(machine, addr, out, length), LYNX_OK);
}

static void expect_u32_bytes(const lynx_machine *machine, uint16_t addr, uint32_t value,
                             const char *invariant)
{
    uint8_t actual[4] = {0u};
    peek_bytes(machine, addr, actual, sizeof actual);
    for (uint32_t i = 0u; i < 4u; i++) {
        if (actual[i] != (uint8_t)(value >> (8u * i))) {
            fprintf(stderr, "suzy semantic failure: %s byte %u: got %02X expected %02X\n",
                    invariant, (unsigned)i, (unsigned)actual[i],
                    (unsigned)(uint8_t)(value >> (8u * i)));
        }
        CHECK_EQ_HEX(actual[i], (uint8_t)(value >> (8u * i)));
    }
}

static uint32_t test_timing_policy = LYNX_TIMING_POLICY_LEGACY_FLAT5;

static lynx_machine *make_machine(uint32_t profile, void **allocation)
{
    const size_t alignment = lynx_machine_align();
    const size_t size = lynx_machine_size();
    if (alignment == 0u || (alignment & (alignment - 1u)) != 0u || size == 0u ||
        size > SIZE_MAX - (alignment - 1u)) {
        CHECK(0 && "machine size/alignment must be valid");
        return NULL;
    }
    const size_t allocated_size = (size + alignment - 1u) & ~(alignment - 1u);
    *allocation = aligned_alloc(alignment, allocated_size);
    if (*allocation == NULL) {
        CHECK(0 && "machine allocation must succeed");
        return NULL;
    }
    lynx_config config;
    lynx_config_default(&config);
    config.profile = profile;
    config.timing_policy = test_timing_policy;
    lynx_machine *machine = NULL;
    CHECK_EQ_U64(lynx_machine_init(*allocation, size, &config, &machine), LYNX_OK);
    return machine;
}

static uint8_t read_sprsys(const lynx_machine *machine);

static void run_profile(uint32_t profile)
{
    uint8_t object[138];
    const size_t object_len = make_object(object);

    void *allocation = NULL;
    lynx_machine *machine = make_machine(profile, &allocation);
    if (machine == NULL) {
        free(allocation);
        return;
    }
    CHECK_EQ_U64(lynx_load_bll(machine, object, object_len), LYNX_OK);
    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    const lynx_status advance_status = lynx_advance(machine, 12000u, &consumed, &stop);
    CHECK_EQ_U64(advance_status, LYNX_OK);
    if (stop == LYNX_STOP_UNAVAILABLE) {
        fprintf(stderr, "semantic failure: profile %s refused guest access at $%04X\n",
                lynx_profile_name(profile), 0xFC52u);
    }
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);

    uint8_t guest_result[6] = {0u};
    CHECK_EQ_U64(lynx_read_memory(machine, 0x0400u, guest_result, sizeof guest_result), LYNX_OK);
    CHECK((guest_result[0] & 0x80u) != 0u);
    CHECK_EQ_HEX(guest_result[1], 0xFEu);
    CHECK_EQ_HEX(guest_result[2], 0x01u);
    CHECK_EQ_HEX(guest_result[3], 0x00u);
    CHECK_EQ_HEX(guest_result[4], 0x00u);
    CHECK((guest_result[5] & 0x04u) != 0u);
    CHECK((read_sprsys(machine) & 0x04u) == 0u);

    uint8_t mapped_product[4] = {0u};
    CHECK_EQ_U64(lynx_read_cpu_memory(machine, 0xFC60u, mapped_product,
                                      sizeof mapped_product), LYNX_OK);
    CHECK_EQ_HEX(mapped_product[0], 0xFEu);
    CHECK_EQ_HEX(mapped_product[1], 0x01u);
    CHECK_EQ_HEX(mapped_product[2], 0x00u);
    CHECK_EQ_HEX(mapped_product[3], 0x00u);
    lynx_machine_deinit(machine);
    free(allocation);
}

static uint8_t read_sprsys(const lynx_machine *machine)
{
    uint8_t value = 0u;
    CHECK_EQ_U64(lynx_read_cpu_memory(machine, 0xFC92u, &value, 1u), LYNX_OK);
    return value;
}

static void compare_public_snapshot_observations(const lynx_machine *left,
                                                 const lynx_machine *right,
                                                 const char *name)
{
    uint8_t left_digest[32], right_digest[32];
    CHECK_EQ_U64(lynx_state_digest(left, left_digest), LYNX_OK);
    CHECK_EQ_U64(lynx_state_digest(right, right_digest), LYNX_OK);
    CHECK_NAMED(memcmp(left_digest, right_digest, sizeof left_digest) == 0, name);

    for (uint32_t reg = 0u; reg < LYNX_REG_COUNT; reg++) {
        uint32_t left_value = UINT32_MAX, right_value = UINT32_MAX;
        CHECK_EQ_U64(lynx_read_register(left, reg, &left_value), LYNX_OK);
        CHECK_EQ_U64(lynx_read_register(right, reg, &right_value), LYNX_OK);
        CHECK_NAMED(left_value == right_value, name);
    }

    uint8_t *left_ram = malloc(LYNX_ADDRESS_SPACE);
    uint8_t *right_ram = malloc(LYNX_ADDRESS_SPACE);
    CHECK(left_ram != NULL && right_ram != NULL);
    if (left_ram != NULL && right_ram != NULL) {
        CHECK_EQ_U64(lynx_read_memory(left, 0u, left_ram, LYNX_ADDRESS_SPACE), LYNX_OK);
        CHECK_EQ_U64(lynx_read_memory(right, 0u, right_ram, LYNX_ADDRESS_SPACE), LYNX_OK);
        CHECK_NAMED(memcmp(left_ram, right_ram, LYNX_ADDRESS_SPACE) == 0, name);
    }
    free(left_ram);
    free(right_ram);
}

static bool scaled_sleep_row_checkpoint(const lynx_machine *machine)
{
    const lynx__sprite_state *sprite = &machine->sprite;
    return sprite->busy != 0u && sprite->cpu_sleeping != 0u &&
           sprite->phase == 4u && sprite->grant_kind == 2u && sprite->row == 1u &&
           sprite->source == 0x0002u;
}

static void run_snapshot_profile(uint32_t profile)
{
    uint8_t object[138];
    const size_t object_len = make_object(object);
    void *source_allocation = NULL;
    lynx_machine *source = make_machine(profile, &source_allocation);
    if (source == NULL) {
        free(source_allocation);
        return;
    }
    CHECK_EQ_U64(lynx_load_bll(source, object, object_len), LYNX_OK);
    CHECK_EQ_U64(lynx_watch_configure(source, 0xFC55u, 1u), LYNX_OK);

    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    CHECK_EQ_U64(lynx_advance(source, 2000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_WATCH);
    lynx_watch_event event;
    memset(&event, 0, sizeof event);
    CHECK_EQ_U64(lynx_watch_get(source, &event), LYNX_OK);
    CHECK_EQ_U64(event.hit, 1u);
    CHECK_EQ_U64(event.address, 0xFC55u);
    CHECK_EQ_HEX(event.value, 0u);
    CHECK_EQ_U64(event.return_tick, event.hit_tick + 1u);
    CHECK((read_sprsys(source) & 0x80u) != 0u);

    size_t snapshot_size = 0u;
    CHECK_EQ_U64(lynx_snapshot_size(source, &snapshot_size), LYNX_OK);
    uint8_t *snapshot = malloc(snapshot_size);
    CHECK(snapshot != NULL);
    if (snapshot == NULL) {
        lynx_machine_deinit(source);
        free(source_allocation);
        return;
    }
    size_t written = 0u;
    CHECK_EQ_U64(lynx_snapshot_save(source, snapshot, snapshot_size, &written), LYNX_OK);
    CHECK_EQ_U64(written, snapshot_size);

    void *restored_allocation = NULL;
    lynx_machine *restored = make_machine(profile, &restored_allocation);
    if (restored == NULL) {
        free(snapshot);
        lynx_machine_deinit(source);
        free(source_allocation);
        free(restored_allocation);
        return;
    }
    CHECK_EQ_U64(lynx_load_bll(restored, object, object_len), LYNX_OK);
    CHECK_EQ_U64(lynx_snapshot_restore(restored, snapshot, snapshot_size), LYNX_OK);
    CHECK((read_sprsys(restored) & 0x80u) != 0u);

    uint8_t source_digest[32];
    uint8_t restored_digest[32];
    CHECK_EQ_U64(lynx_state_digest(source, source_digest), LYNX_OK);
    CHECK_EQ_U64(lynx_state_digest(restored, restored_digest), LYNX_OK);
    CHECK(memcmp(source_digest, restored_digest, sizeof source_digest) == 0);

    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(source, &now), LYNX_OK);
    const uint64_t deadline = event.hit_tick + 44u;
    CHECK(deadline > now);
    const uint64_t to_deadline = deadline - now;
    CHECK_EQ_U64(lynx_advance(source, to_deadline, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, to_deadline);
    CHECK_EQ_U64(lynx_advance(restored, to_deadline, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, to_deadline);
    CHECK_EQ_U64(lynx_guest_ticks(source, &now), LYNX_OK);
    CHECK_EQ_U64(now, deadline);
    CHECK((read_sprsys(source) & 0x80u) != 0u);
    CHECK((read_sprsys(restored) & 0x80u) != 0u);

    CHECK_EQ_U64(lynx_advance(source, 1u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 1u);
    CHECK_EQ_U64(lynx_advance(restored, 1u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 1u);
    CHECK((read_sprsys(source) & 0x80u) == 0u);
    CHECK((read_sprsys(restored) & 0x80u) == 0u);
    CHECK((read_sprsys(source) & 0x04u) != 0u);
    CHECK((read_sprsys(restored) & 0x04u) != 0u);

    CHECK_EQ_U64(lynx_advance(source, 12000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 12000u);
    CHECK_EQ_U64(lynx_advance(restored, 12000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 12000u);

    uint8_t guest_result[6] = {0u};
    CHECK_EQ_U64(lynx_read_memory(source, 0x0400u, guest_result,
                                  sizeof guest_result), LYNX_OK);
    CHECK((guest_result[0] & 0x80u) != 0u);
    CHECK_EQ_HEX(guest_result[1], 0xFEu);
    CHECK_EQ_HEX(guest_result[2], 0x01u);
    CHECK_EQ_HEX(guest_result[3], 0x00u);
    CHECK_EQ_HEX(guest_result[4], 0x00u);
    CHECK((guest_result[5] & 0x04u) != 0u);
    CHECK((read_sprsys(source) & 0x04u) == 0u);

    uint8_t *source_ram = malloc(LYNX_ADDRESS_SPACE);
    uint8_t *restored_ram = malloc(LYNX_ADDRESS_SPACE);
    CHECK(source_ram != NULL && restored_ram != NULL);
    if (source_ram != NULL && restored_ram != NULL) {
        CHECK_EQ_U64(lynx_read_memory(source, 0u, source_ram, LYNX_ADDRESS_SPACE), LYNX_OK);
        CHECK_EQ_U64(lynx_read_memory(restored, 0u, restored_ram,
                                      LYNX_ADDRESS_SPACE), LYNX_OK);
        CHECK(memcmp(source_ram, restored_ram, LYNX_ADDRESS_SPACE) == 0);
    }
    CHECK_EQ_U64(lynx_state_digest(source, source_digest), LYNX_OK);
    CHECK_EQ_U64(lynx_state_digest(restored, restored_digest), LYNX_OK);
    CHECK(memcmp(source_digest, restored_digest, sizeof source_digest) == 0);
    uint8_t *source_final = malloc(snapshot_size);
    uint8_t *restored_final = malloc(snapshot_size);
    CHECK(source_final != NULL && restored_final != NULL);
    if (source_final != NULL && restored_final != NULL) {
        CHECK_EQ_U64(lynx_snapshot_save(source, source_final, snapshot_size, &written), LYNX_OK);
        CHECK_EQ_U64(lynx_snapshot_save(restored, restored_final, snapshot_size, &written), LYNX_OK);
        CHECK(memcmp(source_final, restored_final, snapshot_size) == 0);
    }
    free(source_final);
    free(restored_final);
    free(source_ram);
    free(restored_ram);
    free(snapshot);
    lynx_machine_deinit(restored);
    lynx_machine_deinit(source);
    free(restored_allocation);
    free(source_allocation);
}

static void run_suzy_sprite_tracer(uint32_t profile);
static void run_suzy_scaled_sprite_work(uint32_t profile);
static void run_suzy_literal_background(uint32_t profile);
static void run_suzy_packed_padding_restore(uint32_t profile);
static void run_suzy_snapshot_field_sensitivity(uint32_t profile);
static void run_suzy_sprite_cpu_release(uint32_t profile);
static void run_suzy_video_refresh_sprite_order(uint32_t profile);
static void run_painter_literal_scale_step(uint32_t profile);
static void run_painter_literal_flip_controls(uint32_t profile);
static void run_painter_literal_quadrants(uint32_t profile);
static void run_painter_literal_clip_edges(uint32_t profile);
static void run_painter_literal_restore(uint32_t profile, bool later_quadrant);
static void assert_video_span(const lynx_machine *machine, uint16_t address,
                              const uint8_t *expected, size_t length,
                              const char *name);

static int case_tracer(void)
{
    /* SUZY1 is an additive opt-in policy. Keep this assertion in the existing
       tracer so the first production slice proves that public initialization
       accepts the policy before exercising the guest path below. */
    {
        lynx_config config;
        lynx_config_default(&config);
        config.profile = LYNX_PROFILE_LYNX1;
        config.timing_policy = LYNX_TIMING_POLICY_SUZY1;
        const size_t size = lynx_machine_size();
        const size_t alignment = lynx_machine_align();
        const size_t allocated_size = (size + alignment - 1u) & ~(alignment - 1u);
        void *allocation = aligned_alloc(alignment, allocated_size);
        lynx_machine *machine = NULL;
        CHECK(allocation != NULL);
        if (allocation != NULL) {
            const lynx_status status = lynx_machine_init(allocation, size, &config, &machine);
            CHECK_EQ_U64(status, LYNX_OK);
            if (status == LYNX_OK) lynx_machine_deinit(machine);
            free(allocation);
        }
    }
    run_profile(LYNX_PROFILE_LYNX1);
    run_profile(LYNX_PROFILE_LYNX2);
    run_suzy_sprite_tracer(LYNX_PROFILE_LYNX1);
    run_suzy_sprite_tracer(LYNX_PROFILE_LYNX2);
    run_suzy_scaled_sprite_work(LYNX_PROFILE_LYNX1);
    run_suzy_scaled_sprite_work(LYNX_PROFILE_LYNX2);
    run_suzy_literal_background(LYNX_PROFILE_LYNX1);
    run_suzy_literal_background(LYNX_PROFILE_LYNX2);
    run_suzy_sprite_cpu_release(LYNX_PROFILE_LYNX1);
    run_suzy_sprite_cpu_release(LYNX_PROFILE_LYNX2);
    run_suzy_video_refresh_sprite_order(LYNX_PROFILE_LYNX1);
    run_suzy_video_refresh_sprite_order(LYNX_PROFILE_LYNX2);
    test_timing_policy = LYNX_TIMING_POLICY_LEGACY_FLAT5;
    return check_failures == 0 ? 0 : 1;
}

static int case_painter_literal(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        run_painter_literal_scale_step(profiles[i]);
        run_painter_literal_flip_controls(profiles[i]);
        run_painter_literal_quadrants(profiles[i]);
        run_painter_literal_clip_edges(profiles[i]);
        run_painter_literal_restore(profiles[i], false);
        run_painter_literal_restore(profiles[i], true);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static void run_suzy_sprite_tracer(uint32_t profile)
{
    const suzy_write workload[] = {
        /* One legal SCB, one non-empty row, and its terminal offset. */
        {0x0300u, 0x00u}, {0x0301u, 0x88u}, {0x0302u, 0x20u},
        {0x0303u, 0x00u}, {0x0304u, 0x00u},
        {0x0305u, 0x10u}, {0x0306u, 0x03u},
        {0x0307u, 0x00u}, {0x0308u, 0x00u},
        {0x0309u, 0x00u}, {0x030Au, 0x00u},
        {0x0310u, 0x02u}, {0x0311u, 0xA5u}, {0x0312u, 0x00u},
        {0xFC10u, 0x00u}, {0xFC11u, 0x03u},
        {0xFC90u, 0x01u}, {0xFC92u, 0x20u},
        {0xFC91u, 0x01u}, {0xFD91u, 0x00u}
    };
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine source = load_guest_writes(
        profile, workload, sizeof workload / sizeof workload[0]);
    if (source.machine == NULL) {
        destroy_live_machine(&source);
        test_timing_policy = LYNX_TIMING_POLICY_LEGACY_FLAT5;
        return;
    }

    bool found_in_flight = false;
    for (uint32_t step = 0u; step < 5000u && !found_in_flight; step++) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        const lynx_status status = lynx_advance(source.machine, 1u, &consumed, &stop);
        CHECK_EQ_U64(status, LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 1u);
        found_in_flight = source.machine->sprite.grant_kind == 1u;
    }
    CHECK_NAMED(found_in_flight && source.machine->sprite.grant_addr != 0u &&
                source.machine->sprite.grant_release_tick ==
                    source.machine->sprite.grant_start_tick + 5u &&
                source.machine->guest_ticks >= source.machine->sprite.grant_start_tick &&
                source.machine->guest_ticks < source.machine->sprite.grant_release_tick,
                "suzy.tracer guest reaches a live five-tick raw-RAM grant");
    CHECK_EQ_U64(source.machine->cfg.timing_policy, LYNX_TIMING_POLICY_SUZY1);
    CHECK_EQ_U64(source.machine->video.timing_policy,
                 LYNX_TIMING_POLICY_VIDEO_POLICY2);

    size_t snapshot_size = 0u;
    CHECK_EQ_U64(lynx_snapshot_size(source.machine, &snapshot_size), LYNX_OK);
    CHECK_EQ_U64(snapshot_size,
                 LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN);
    uint8_t *snapshot = malloc(snapshot_size);
    CHECK(snapshot != NULL);
    size_t written = 0u;
    if (snapshot != NULL) {
        CHECK_EQ_U64(lynx_snapshot_save(source.machine, snapshot, snapshot_size,
                                        &written), LYNX_OK);
        CHECK_EQ_U64(written, snapshot_size);
        CHECK_EQ_U64(snapshot[8], LYNX__SNAPSHOT_FORMAT_SUZY);
        CHECK_EQ_U64(snapshot[LYNX__SNAPSHOT_HEADER_LEN +
                              LYNX__SNAPSHOT_FEATURE_OFFSET],
                     LYNX__SNAPSHOT_FEATURE_VIDEO_POLICY2 |
                         LYNX__SNAPSHOT_FEATURE_SUZY);

        suzy_live_machine restored = load_guest_writes(
            profile, workload, sizeof workload / sizeof workload[0]);
        if (restored.machine != NULL) {
            CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot,
                                               snapshot_size), LYNX_OK);
            CHECK_EQ_U64(restored.machine->sprite.grant_kind,
                         source.machine->sprite.grant_kind);
            CHECK_EQ_U64(restored.machine->sprite.grant_addr,
                         source.machine->sprite.grant_addr);
            CHECK_EQ_U64(restored.machine->sprite.grant_start_tick,
                         source.machine->sprite.grant_start_tick);
            CHECK_EQ_U64(restored.machine->sprite.grant_release_tick,
                         source.machine->sprite.grant_release_tick);
            uint8_t source_digest[32], restored_digest[32];
            CHECK_EQ_U64(lynx_state_digest(source.machine, source_digest), LYNX_OK);
            CHECK_EQ_U64(lynx_state_digest(restored.machine, restored_digest), LYNX_OK);
            CHECK(memcmp(source_digest, restored_digest, sizeof source_digest) == 0);
            uint8_t *source_ram = malloc(LYNX_ADDRESS_SPACE);
            uint8_t *restored_ram = malloc(LYNX_ADDRESS_SPACE);
            CHECK(source_ram != NULL && restored_ram != NULL);
            if (source_ram != NULL && restored_ram != NULL) {
                CHECK_EQ_U64(lynx_read_memory(source.machine, 0u, source_ram,
                                              LYNX_ADDRESS_SPACE), LYNX_OK);
                CHECK_EQ_U64(lynx_read_memory(restored.machine, 0u, restored_ram,
                                              LYNX_ADDRESS_SPACE), LYNX_OK);
                CHECK(memcmp(source_ram, restored_ram, LYNX_ADDRESS_SPACE) == 0);
            }
            free(source_ram);
            free(restored_ram);

            uint64_t source_consumed = 0u, restored_consumed = 0u;
            lynx_stop_reason source_stop = LYNX_STOP_UNAVAILABLE;
            lynx_stop_reason restored_stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(source.machine, 5000u, &source_consumed,
                                      &source_stop), LYNX_OK);
            CHECK_EQ_U64(lynx_advance(restored.machine, 5000u, &restored_consumed,
                                      &restored_stop), LYNX_OK);
            CHECK_EQ_U64(source_stop, LYNX_STOP_BUDGET);
            CHECK_EQ_U64(restored_stop, LYNX_STOP_BUDGET);
            CHECK_EQ_U64(source_consumed, restored_consumed);
            CHECK_EQ_U64(source.machine->sprite.busy, 0u);
            CHECK_EQ_U64(restored.machine->sprite.busy, 0u);
            CHECK_EQ_U64(source.machine->sprite.done_pending, 1u);
            CHECK_EQ_U64(restored.machine->sprite.done_pending, 1u);
            CHECK_EQ_U64(source.machine->sprite.chain_counter, 14u);
            CHECK_EQ_U64(restored.machine->sprite.chain_counter, 14u);
            CHECK_EQ_U64(lynx_state_digest(source.machine, source_digest), LYNX_OK);
            CHECK_EQ_U64(lynx_state_digest(restored.machine, restored_digest), LYNX_OK);
            CHECK(memcmp(source_digest, restored_digest, sizeof source_digest) == 0);
            destroy_live_machine(&restored);
        }
    }
    free(snapshot);
    destroy_live_machine(&source);
}

static suzy_live_machine load_scaled_sprite_guest(uint32_t profile,
                                                  uint16_t horizontal_scale,
                                                  uint16_t vertical_scale,
                                                  const uint8_t *row_data,
                                                  size_t row_data_length)
{
    enum { LOAD_ADDRESS = 0x0200u, SCB_ADDRESS = 0xFCF0u, DATA_ADDRESS = 0xFFFEu };
    const suzy_write launch[] = {
        {0xFC10u, (uint8_t)SCB_ADDRESS},
        {0xFC11u, (uint8_t)(SCB_ADDRESS >> 8)},
        {0xFC90u, 0x01u},
        {0xFC91u, 0x01u},
        {0xFD91u, 0x00u}
    };
    uint8_t program[128];
    const size_t program_length = make_guest_writes(
        program, LOAD_ADDRESS, launch, sizeof launch / sizeof launch[0], false);
    suzy_live_machine live = load_guest_program(profile, program, program_length);
    if (live.machine == NULL) return live;

    /* The tracer reads raw physical RAM even at MMIO-numeric addresses. The
       row stream starts at $FFFE and its byte pointer wraps through $FFFF. */
    const uint8_t scb[15] = {
        0xC0u, 0x98u, 0x20u,
        0u, 0u,
        (uint8_t)DATA_ADDRESS, (uint8_t)(DATA_ADDRESS >> 8),
        0u, 0u, 0u, 0u,
        (uint8_t)horizontal_scale, (uint8_t)(horizontal_scale >> 8),
        (uint8_t)vertical_scale, (uint8_t)(vertical_scale >> 8)
    };
    memcpy(live.machine->ram + SCB_ADDRESS, scb, sizeof scb);
    /* Keep this test guest focused on fetch and scale grants after the
       production painter path becomes live: its synthetic workload is wholly
       off-screen and therefore produces no video or collision effects. */
    live.machine->ram[SCB_ADDRESS + 7u] = 200u;
    for (size_t i = 0u; i < row_data_length; i++) {
        live.machine->ram[(uint16_t)(DATA_ADDRESS + i)] = row_data[i];
    }
    return live;
}

static suzy_live_machine load_literal_background(uint32_t profile, uint8_t x, uint8_t y)
{
    enum { LOAD = 0x0200u, SCB = 0x0400u, ROWS = 0x0500u };
    const suzy_write launch[] = {
        {0xFC08u, 0xFFu}, {0xFC09u, 0xFFu}, /* raw video base wraps */
        {0xFC0Au, 0x00u}, {0xFC0Bu, 0x60u}, /* separate collision base */
        {0xFC10u, 0x00u}, {0xFC11u, 0x04u},
        {0xFC90u, 0x01u}, {0xFC91u, 0x01u}, {0xFD91u, 0x00u}
    };
    uint8_t program[128];
    const size_t length = make_guest_writes(
        program, LOAD, launch, sizeof launch / sizeof launch[0], false);
    suzy_live_machine live = load_guest_program(profile, program, length);
    if (live.machine != NULL) {
        const uint8_t scb[] = {
            0xC1u, 0x90u, 0u, 0u, 0u, 0u, 0x05u, x, 0u, y, 0u,
            0u, 0x02u, 0u, 0x02u, /* 2x in both directions */
            0x31u, 0xE2u, 0x45u, 0x67u, 0x89u, 0xABu, 0xCDu, 0xEFu
        };
        const uint8_t rows[] = {3u, 0x20u, 0x00u, 0u};
        memcpy(live.machine->ram + SCB, scb, sizeof scb);
        memcpy(live.machine->ram + ROWS, rows, sizeof rows);
        memset(live.machine->ram + 0x6000u, 0x5Bu, 8160u);
        live.machine->ram[0xFFFFu] = 0xC7u;
        memset(live.machine->ram, 0xC7u, 163u);
        live.machine->ram[8158u] = 0xC7u; /* x=159, y=101 */
        live.machine->ram[8159u] = 0xC7u; /* first byte below the raster */
    }
    return live;
}

static void run_suzy_literal_background(uint32_t profile)
{
    suzy_live_machine live = load_literal_background(profile, 1u, 0u);
    suzy_live_machine restored = load_literal_background(profile, 1u, 0u);
    suzy_live_machine clipped = load_literal_background(profile, 159u, 101u);
    if (live.machine == NULL || restored.machine == NULL || clipped.machine == NULL) {
        CHECK(false);
        goto cleanup;
    }
    unsigned full = 0u, partial = 0u, restored_grants = 0u;
    uint8_t last_kind = 0u;
    for (unsigned step = 0u; step < 1000u && live.machine->sprite.done_pending == 0u; step++) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        const lynx__sprite_state *sprite = &live.machine->sprite;
        const uint8_t kind = sprite->grant_kind;
        if ((kind == 3u || kind == 4u) &&
            sprite->grant_start_tick + 1u == live.machine->guest_ticks) {
            CHECK_EQ_U64(sprite->grant_release_tick - sprite->grant_start_tick,
                         kind == 3u ? 5u : 10u);
            CHECK_EQ_U64(sprite->cpu_sleeping, 1u);
            full += kind == 3u ? 1u : 0u;
            partial += kind == 4u ? 1u : 0u;
            if (kind != last_kind || sprite->stretch_accumulator == 0) {
                size_t size = 0u;
                uint8_t *snapshot = save_snapshot_blob(live.machine, &size);
                if (snapshot != NULL) {
                    CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, size), LYNX_OK);
                    compare_public_snapshot_observations(live.machine, restored.machine,
                                                         "suzy.tracer.paint-grant-restores");
                    const size_t data_offset =
                        LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET + 10u;
                    snapshot[data_offset] ^= 0x01u;
                    rehash_snapshot_payload(snapshot);
                    CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, size),
                                 LYNX_ERR_SNAPSHOT_INVALID);
                    compare_public_snapshot_observations(live.machine, restored.machine,
                                                         "suzy.tracer.paint-grant-refusal-is-atomic");
                    free(snapshot);
                    restored_grants++;
                }
                last_kind = kind;
            }
        }
    }
    CHECK_NAMED(full == 2u && partial == 8u && restored_grants != 0u &&
                live.machine->sprite.done_pending != 0u,
                "suzy.tracer.literal-byte-paint-grants-complete");
    const uint8_t *ram = live.machine->ram;
    CHECK_NAMED(ram[0xFFFFu] == 0xCEu && ram[0u] == 0xE3u && ram[1u] == 0x33u &&
                ram[79u] == 0xCEu && ram[80u] == 0xE3u && ram[81u] == 0x33u &&
                ram[2u] == 0x37u && ram[78u] == 0xC7u && ram[82u] == 0x37u &&
                ram[159u] == 0xC7u,
                "suzy.tracer.literal-paint-pens-scale-wrap-and-preserve-nibbles");
    for (size_t address = 0x6000u; address < 0x6000u + 8160u; address++) {
        if (ram[address] != 0x5Bu) {
            CHECK_NAMED(false, "suzy.tracer.literal-background-leaves-collision-untouched");
            break;
        }
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    if (restored_grants != 0u) {
        const uint64_t remaining = live.machine->guest_ticks - restored.machine->guest_ticks;
        CHECK_EQ_U64(lynx_advance(restored.machine, remaining, &consumed, &stop), LYNX_OK);
        compare_public_snapshot_observations(live.machine, restored.machine,
                                             "suzy.tracer.literal-paint-resumes-to-done");
    }
    CHECK_EQ_U64(lynx_advance(clipped.machine, 1000u, &consumed, &stop), LYNX_OK);
    CHECK_NAMED(clipped.machine->sprite.done_pending != 0u &&
                clipped.machine->ram[8157u] == 0u &&
                clipped.machine->ram[8158u] == 0xCEu &&
                clipped.machine->ram[8159u] == 0xC7u,
                "suzy.tracer.literal-paint-clips-right-and-bottom");

cleanup:
    destroy_live_machine(&clipped);
    destroy_live_machine(&restored);
    destroy_live_machine(&live);
}

static suzy_live_machine load_painter_guest_config(
    uint32_t profile, uint8_t control0, uint8_t control1, uint8_t sprsys,
    uint8_t sprgo, uint16_t scb_address,
    uint8_t collision_index, uint16_t collision_base, uint16_t collision_offset,
    int16_t x, int16_t y, uint16_t horizontal_scale, uint16_t vertical_scale,
    const uint8_t *rows, size_t rows_length)
{
    enum { LOAD = 0x0200u, ROWS = 0x0320u, WITNESS = 0x03F0u };
    uint8_t program[256];
    size_t length = 0u;
    append(program, &length, 0x78u); /* SEI */
    (void)emit_write(program, &length, 0xFC08u, 0x00u); /* VIDBAS low */
    (void)emit_write(program, &length, 0xFC09u, 0x40u); /* VIDBAS high */
    (void)emit_write(program, &length, 0xFC0Au, (uint8_t)collision_base);
    (void)emit_write(program, &length, 0xFC0Bu, (uint8_t)(collision_base >> 8));
    (void)emit_write(program, &length, 0xFC24u, (uint8_t)collision_offset);
    (void)emit_write(program, &length, 0xFC25u, (uint8_t)(collision_offset >> 8));
    (void)emit_write(program, &length, 0xFC04u, 0x00u); /* HOFF */
    (void)emit_write(program, &length, 0xFC05u, 0x00u);
    (void)emit_write(program, &length, 0xFC06u, 0x00u); /* VOFF */
    (void)emit_write(program, &length, 0xFC07u, 0x00u);
    (void)emit_write(program, &length, 0xFC28u, 0x00u); /* HSIZOFF */
    (void)emit_write(program, &length, 0xFC29u, 0x00u);
    (void)emit_write(program, &length, 0xFC2Au, 0x00u); /* VSIZOFF */
    (void)emit_write(program, &length, 0xFC2Bu, 0x00u);
    (void)emit_write(program, &length, 0xFC10u, (uint8_t)scb_address);
    (void)emit_write(program, &length, 0xFC11u, (uint8_t)(scb_address >> 8));
    (void)emit_write(program, &length, 0xFC90u, 0x01u); /* SUZYBUSEN */
    (void)emit_write(program, &length, 0xFC92u, sprsys); /* painter mode */
    (void)emit_write(program, &length, 0xFC91u, sprgo); /* SPRGO */
    (void)emit_write(program, &length, 0xFD91u, 0x00u); /* CPUSLEEP */
    append(program, &length, 0xA9u); append(program, &length, 0xA5u);
    append(program, &length, 0x8Du); append(program, &length, (uint8_t)WITNESS);
    append(program, &length, (uint8_t)(WITNESS >> 8));
    const uint16_t loop = (uint16_t)(LOAD + length);
    append(program, &length, 0x4Cu);
    append(program, &length, (uint8_t)loop);
    append(program, &length, (uint8_t)(loop >> 8));

    suzy_live_machine live = load_guest_program(profile, program, length);
    if (live.machine != NULL) {
        const uint8_t scb[] = {
            control0, control1, collision_index, 0x00u, 0x00u,
            (uint8_t)ROWS, (uint8_t)(ROWS >> 8),
            (uint8_t)x, (uint8_t)((uint16_t)x >> 8),
            (uint8_t)y, (uint8_t)((uint16_t)y >> 8),
            (uint8_t)horizontal_scale, (uint8_t)(horizontal_scale >> 8),
            (uint8_t)vertical_scale, (uint8_t)(vertical_scale >> 8),
            0x0Au, 0x56u, 0x78u, 0x9Bu, 0xCDu, 0xEFu, 0x12u, 0x34u
        };
        memcpy(live.machine->ram + scb_address, scb, sizeof scb);
        if (rows_length <= 256u) memcpy(live.machine->ram + ROWS, rows, rows_length);
        memset(live.machine->ram + 0x4000u, 0xC7u, 8160u);
        if (collision_base != 0u || collision_offset != 0u)
            live.machine->ram[(uint16_t)(scb_address + collision_offset)] = 0x00u;
    }
    return live;
}

static suzy_live_machine load_painter_guest(uint32_t profile, uint8_t control0,
                                            uint8_t control1,
                                            uint8_t sprsys,
                                            int16_t x, int16_t y,
                                            uint16_t horizontal_scale,
                                            uint16_t vertical_scale,
                                            const uint8_t *rows,
                                            size_t rows_length)
{
    return load_painter_guest_config(profile, control0, control1, sprsys, 0x01u,
        0x0300u, 0u, 0u, 0u, x, y, horizontal_scale, vertical_scale, rows, rows_length);
}

static suzy_live_machine load_painter_literal_guest(uint32_t profile,
                                                    uint8_t control0,
                                                    int16_t x, int16_t y,
                                                    uint16_t horizontal_scale,
                                                    uint16_t vertical_scale,
                                                    const uint8_t *rows,
                                                    size_t rows_length)
{
    return load_painter_guest(profile, control0, 0x90u, 0x20u, x, y,
                              horizontal_scale, vertical_scale, rows, rows_length);
}

static suzy_live_machine load_painter_geometry_guest_config(
    uint32_t profile, uint8_t control0, uint8_t sprsys, int16_t x, int16_t y,
    uint16_t horizontal_scale, uint16_t vertical_scale, uint16_t stretch,
    uint16_t tilt, const uint8_t *rows, size_t rows_length)
{
    suzy_live_machine live = load_painter_guest(
        profile, control0, 0xB0u, sprsys, x, y, horizontal_scale,
        vertical_scale, rows, rows_length);
    if (live.machine != NULL) {
        uint8_t *scb = live.machine->ram + 0x0300u;
        memmove(scb + 19u, scb + 15u, 8u); /* REHVST palette follows tilt */
        scb[15] = (uint8_t)stretch;
        scb[16] = (uint8_t)(stretch >> 8);
        scb[17] = (uint8_t)tilt;
        scb[18] = (uint8_t)(tilt >> 8);
    }
    return live;
}

static suzy_live_machine load_painter_geometry_guest(
    uint32_t profile, uint8_t sprsys, int16_t x, int16_t y,
    uint16_t horizontal_scale, uint16_t vertical_scale,
    uint16_t stretch, uint16_t tilt, const uint8_t *rows, size_t rows_length)
{
    return load_painter_geometry_guest_config(profile, 0xC0u, sprsys, x, y,
        horizontal_scale, vertical_scale, stretch, tilt, rows, rows_length);
}

static bool override_guest_write(lynx_machine *machine, uint16_t address,
                                 uint8_t value)
{
    for (uint16_t offset = 0u; offset < 250u; offset++) {
        uint8_t *instruction = machine->ram + 0x0200u + offset;
        if (instruction[0] == 0xA9u && instruction[2] == 0x8Du &&
            instruction[3] == (uint8_t)address &&
            instruction[4] == (uint8_t)(address >> 8)) {
            instruction[1] = value;
            return true;
        }
    }
    return false;
}

static void run_painter_literal_scale_positive(uint32_t profile)
{
    static const uint8_t rows[] = {3u, 0x12u, 0x34u, 0u};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine live = load_painter_literal_guest(
        profile, 0xC0u, 1, 2, 0x0180u, 0x0100u, rows, sizeof rows);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        test_timing_policy = previous_policy;
        return;
    }
    uint8_t before[3] = {0u, 0u, 0u};
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x40A0u, before, sizeof before), LYNX_OK);
    CHECK_NAMED(before[0] == 0xC7u && before[1] == 0xC7u && before[2] == 0xC7u,
                "sprite.literal.scale-step-sentinels-before");

    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live.machine, 5000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 5000u);
    uint8_t after[3] = {0u, 0u, 0u};
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x40A0u, after, sizeof after), LYNX_OK);
    CHECK_NAMED(after[0] == 0xCAu && after[1] == 0x55u && after[2] == 0x67u,
                "sprite.literal.scale-step");
    CHECK_NAMED(after[0] == 0xCAu && after[1] == 0x55u && after[2] == 0x67u,
                "sprite.literal.scale-step-neighbor-preservation");
    uint8_t witness = 0u;
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x03F0u, &witness, 1u), LYNX_OK);
    CHECK_NAMED(witness == 0xA5u && live.machine->sprite.done_pending != 0u,
                "sprite.literal.scale-step-cpu-resumes-after-completion");
    destroy_live_machine(&live);
    test_timing_policy = previous_policy;
}

static void run_painter_literal_negative_clip(uint32_t profile)
{
    static const uint8_t rows[] = {3u, 0x12u, 0x34u, 0u};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine live = load_painter_literal_guest(
        profile, 0xC0u, -1, 2, 0x0180u, 0x0100u, rows, sizeof rows);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        test_timing_policy = previous_policy;
        return;
    }
    static const uint8_t negative_before[] = {0xC7u, 0xC7u, 0xC7u};
    static const uint8_t negative_after[] = {0x55u, 0x67u, 0xC7u};
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    assert_video_span(live.machine, 0x40A0u, negative_before,
                      sizeof negative_before, "sprite.literal.clip-edge-negative-x-before");
    CHECK_EQ_U64(lynx_advance(live.machine, 5000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 5000u);
    assert_video_span(live.machine, 0x40A0u, negative_after,
                      sizeof negative_after, "sprite.literal.clip-edge-negative-x");
    CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                "sprite.literal.clip-edge-negative-x-completes");
    destroy_live_machine(&live);
    test_timing_policy = previous_policy;
}

static void run_painter_literal_scale_step(uint32_t profile)
{
    run_painter_literal_scale_positive(profile);
    run_painter_literal_negative_clip(profile);
}

static void assert_video_span(const lynx_machine *machine, uint16_t address,
                              const uint8_t *expected, size_t length,
                              const char *name)
{
    uint8_t actual[16] = {0u};
    CHECK(length <= sizeof actual);
    if (length > sizeof actual) return;
    CHECK_EQ_U64(lynx_read_memory(machine, address, actual, length), LYNX_OK);
    CHECK_NAMED(memcmp(actual, expected, length) == 0, name);
}

static void run_painter_literal_flip_controls(uint32_t profile)
{
    static const uint8_t rows[] = {3u, 0x12u, 0x34u, 3u, 0x43u, 0x21u, 0u};
    static const uint8_t noflip_y19[] =
        {0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t noflip_y20[] =
        {0xC7u, 0xC7u, 0xA5u, 0x67u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t noflip_y21[] =
        {0xC7u, 0xC7u, 0x76u, 0x57u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t hflip_y20[] =
        {0xC7u, 0x65u, 0xA7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t hflip_y21[] =
        {0xC7u, 0x56u, 0x77u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t vflip_y19[] =
        {0xC7u, 0xC7u, 0x76u, 0x57u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t both_y19[] =
        {0xC7u, 0x56u, 0x77u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t both_y20[] =
        {0xC7u, 0x65u, 0xA7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const uint8_t blank_y21[] =
        {0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u, 0xC7u};
    static const struct {
        uint8_t control0;
        const uint8_t *y19;
        const uint8_t *y20;
        const uint8_t *y21;
        const char *name;
    } cases[] = {
        {0xC0u, noflip_y19, noflip_y20, noflip_y21, "no-flip"},
        {0xE0u, noflip_y19, hflip_y20, hflip_y21, "horizontal-flip"},
        {0xD0u, vflip_y19, noflip_y20, blank_y21, "vertical-flip"},
        {0xF0u, both_y19, both_y20, blank_y21, "both-flips"}
    };

    for (size_t i = 0u; i < sizeof cases / sizeof cases[0]; i++) {
        suzy_live_machine live = load_painter_literal_guest(
            profile, cases[i].control0, 20, 20, 0x0100u, 0x0100u,
            rows, sizeof rows);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 5000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 5000u);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                    "sprite.literal.flip-guest-completes");
        char name[96];
        (void)snprintf(name, sizeof name, "sprite.literal.%s-pivot-row-above", cases[i].name);
        assert_video_span(live.machine, (uint16_t)(0x4000u + 19u * 80u + 8u),
                          cases[i].y19, 8u, name);
        (void)snprintf(name, sizeof name, "sprite.literal.%s-pivot-row", cases[i].name);
        assert_video_span(live.machine, (uint16_t)(0x4000u + 20u * 80u + 8u),
                          cases[i].y20, 8u, name);
        (void)snprintf(name, sizeof name, "sprite.literal.%s-pivot-row-below", cases[i].name);
        assert_video_span(live.machine, (uint16_t)(0x4000u + 21u * 80u + 8u),
                          cases[i].y21, 8u, name);
        destroy_live_machine(&live);
    }
}

static void run_painter_literal_quadrants(uint32_t profile)
{
    /* Hand-derived table at H=V=$0100, offsets 0, reference (20,20):
       Q0 (+x,+y) leaves bottom-right bytes x=22..23/y=21 as $5A;
       Q1 (-x,+y) leaves bottom-left x=17/y=21 as $C8; Q2 (-x,-y)
       leaves top-left x=17/y=19 as $CD; Q3 (+x,-y)
       leaves top-right bytes x=22..23/y=19 as $32.
       Epyx specifies quadrant changes, flips, nibble order and the $007F
       default size correction. This guest sets both size offsets to zero,
       so the literal software interpretation anchors each quadrant at the
       same signed SCB reference and steps its source pixels in that quadrant's
       direction. The corners do not overlap and each packed byte preserves
       the neighboring sentinel nibble. */
    static const uint8_t rows[] = {
        3u, 0x12u, 0x34u, 3u, 0x43u, 0x21u, 1u,
        3u, 0x56u, 0x78u, 3u, 0x87u, 0x65u, 1u,
        3u, 0x9Au, 0xBCu, 3u, 0xCBu, 0xA9u, 1u,
        3u, 0xDEu, 0xF0u, 3u, 0x0Fu, 0xEDu, 0u
    };
    suzy_live_machine live = load_painter_literal_guest(
        profile, 0xC0u, 20, 20, 0x0100u, 0x0100u, rows, sizeof rows);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, 10000u);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                "sprite.literal.four-quadrant-guest-completes");
    uint8_t corners[4] = {0u, 0u, 0u, 0u};
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x469Bu, corners, 1u), LYNX_OK);
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x4698u, corners + 1u, 1u), LYNX_OK);
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x45F8u, corners + 2u, 1u), LYNX_OK);
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x45FBu, corners + 3u, 1u), LYNX_OK);
    CHECK_NAMED(corners[0] == 0x57u && corners[1] == 0xC7u &&
                corners[2] == 0xC7u && corners[3] == 0x37u,
                "sprite.literal.asymmetric-four-quadrant-pixels-and-neighbor-nibbles");
    destroy_live_machine(&live);
}

static void run_painter_literal_clip_edges(uint32_t profile)
{
    static const uint8_t one_row[] = {2u, 0x12u, 0u};
    static const uint8_t two_rows[] = {2u, 0x12u, 2u, 0x34u, 0u};
    static const struct {
        uint8_t control0;
        int16_t x, y;
        const uint8_t *rows;
        size_t rows_length;
        uint16_t address;
        uint8_t expected[4];
        const char *name;
    } cases[] = {
        {0xC0u, 159, 5, one_row, sizeof one_row, 0x41DEu,
         {0xC7u, 0xCAu, 0xC7u, 0xC7u}, "right"},
        {0xE0u, 0, 5, one_row, sizeof one_row, 0x4190u,
         {0xA7u, 0xC7u, 0xC7u, 0xC7u}, "left"},
        {0xC0u, 5, 101, two_rows, sizeof two_rows, 0x5F92u,
         {0xCAu, 0xC7u, 0xC7u, 0xC7u}, "bottom"},
        {0xD0u, 5, 0, two_rows, sizeof two_rows, 0x4002u,
         {0xCAu, 0xC7u, 0xC7u, 0xC7u}, "top"}
    };

    for (size_t i = 0u; i < sizeof cases / sizeof cases[0]; i++) {
        suzy_live_machine live = load_painter_literal_guest(
            profile, cases[i].control0, cases[i].x, cases[i].y,
            0x0100u, 0x0100u, cases[i].rows, cases[i].rows_length);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        live.machine->ram[0x5FE0u] = 0xC7u; /* first raw byte below the raster */
        static const uint8_t untouched[] = {0xC7u, 0xC7u, 0xC7u, 0xC7u};
        char name[96];
        (void)snprintf(name, sizeof name, "sprite.literal.clip-edge-%s-sentinels-before",
                       cases[i].name);
        assert_video_span(live.machine, cases[i].address, untouched,
                          sizeof untouched, name);
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 6000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 6000u);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        (void)snprintf(name, sizeof name, "sprite.literal.clip-edge-%s", cases[i].name);
        assert_video_span(live.machine, cases[i].address, cases[i].expected,
                          sizeof cases[i].expected, name);
        CHECK_NAMED(live.machine->ram[0x5FE0u] == 0xC7u,
                    "sprite.literal.clip-edge-never-writes-after-raster");
        destroy_live_machine(&live);
    }
}

static void advance_painter_sliced(lynx_machine *machine, uint64_t budget,
                                   const char *name)
{
    static const uint64_t slices[] = {1u, 3u, 7u, 2u, 11u};
    uint64_t remaining = budget;
    size_t index = 0u;
    while (remaining != 0u) {
        const uint64_t amount = remaining < slices[index %
            (sizeof slices / sizeof slices[0])] ? remaining :
            slices[index % (sizeof slices / sizeof slices[0])];
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        const lynx_status status = lynx_advance(machine, amount, &consumed, &stop);
        CHECK_NAMED(status == LYNX_OK && stop == LYNX_STOP_BUDGET &&
                    consumed == amount, name);
        if (status != LYNX_OK || stop != LYNX_STOP_BUDGET || consumed != amount) return;
        remaining -= amount;
        index++;
    }
}

static void run_painter_literal_restore(uint32_t profile, bool later_quadrant)
{
    static const uint8_t partial_rows[] = {2u, 0x12u, 0u};
    static const uint8_t quadrant_rows[] = {
        3u, 0x12u, 0x34u, 3u, 0x43u, 0x21u, 1u,
        3u, 0x56u, 0x78u, 3u, 0x87u, 0x65u, 1u,
        3u, 0x9Au, 0xBCu, 3u, 0xCBu, 0xA9u, 1u,
        3u, 0xDEu, 0xF0u, 3u, 0x0Fu, 0xEDu, 0u
    };
    const uint8_t *rows = later_quadrant ? quadrant_rows : partial_rows;
    const size_t rows_length = later_quadrant ? sizeof quadrant_rows :
                                                sizeof partial_rows;
    suzy_live_machine source = load_painter_literal_guest(
        profile, 0xC0u, later_quadrant ? 20 : 1, later_quadrant ? 20 : 2,
        0x0100u, 0x0100u, rows, rows_length);
    if (source.machine == NULL) {
        destroy_live_machine(&source);
        return;
    }

    bool found = false;
    for (uint32_t step = 0u; step < 10000u && !found; step++) {
        const lynx__sprite_state *sprite = &source.machine->sprite;
        if (later_quadrant) {
            found = sprite->quadrant == 1u && sprite->phase == 2u &&
                    sprite->grant_kind == 1u &&
                    source.machine->guest_ticks > sprite->grant_start_tick;
        } else {
            found = sprite->phase == 4u && sprite->grant_kind ==
                        LYNX__SPRITE_GRANT_RMW &&
                    source.machine->guest_ticks > sprite->grant_start_tick &&
                    source.machine->guest_ticks < sprite->grant_release_tick &&
                    source.machine->ram[sprite->grant_addr] == sprite->grant_data;
        }
        if (!found) {
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(source.machine, 1u, &consumed, &stop), LYNX_OK);
            CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
            CHECK_EQ_U64(consumed, 1u);
        }
    }
    CHECK_NAMED(found, later_quadrant ?
                "sprite.literal.snapshot-reaches-later-quadrant-read" :
                "sprite.literal.snapshot-reaches-committed-partial-write");
    if (!found) {
        destroy_live_machine(&source);
        return;
    }
    if (!later_quadrant) {
        const lynx__sprite_state *sprite = &source.machine->sprite;
        CHECK_NAMED(sprite->grant_data == 0xCAu &&
                    ((sprite->grant_data ^ sprite->read_latch) & 0xF0u) == 0u &&
                    ((sprite->grant_data ^ sprite->read_latch) & 0x0Fu) != 0u,
                    "sprite.literal.snapshot-partial-write-preserves-committed-neighbor");
    }

    size_t snapshot_size = 0u;
    uint8_t *snapshot = save_snapshot_blob(source.machine, &snapshot_size);
    CHECK_NAMED(snapshot != NULL &&
                snapshot_size == LYNX__SNAPSHOT_HEADER_LEN +
                                 LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN,
                "sprite.literal.snapshot-format-10-fixed-record");
    if (snapshot == NULL) {
        destroy_live_machine(&source);
        return;
    }

    suzy_live_machine restored = load_painter_literal_guest(
        profile, 0xC0u, later_quadrant ? 20 : 1, later_quadrant ? 20 : 2,
        0x0100u, 0x0100u, rows, rows_length);
    suzy_live_machine watched = load_painter_literal_guest(
        profile, 0xC0u, later_quadrant ? 20 : 1, later_quadrant ? 20 : 2,
        0x0100u, 0x0100u, rows, rows_length);
    if (restored.machine == NULL || watched.machine == NULL) {
        destroy_live_machine(&watched);
        destroy_live_machine(&restored);
        free(snapshot);
        destroy_live_machine(&source);
        return;
    }
    CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size), LYNX_OK);
    CHECK_EQ_U64(lynx_snapshot_restore(watched.machine, snapshot, snapshot_size), LYNX_OK);
    CHECK_EQ_U64(lynx_watch_configure(watched.machine, 0x03F0u, 1u), LYNX_OK);
    compare_public_snapshot_observations(source.machine, restored.machine,
        later_quadrant ? "sprite.literal.snapshot-quadrant-read-restores" :
                         "sprite.literal.snapshot-partial-write-restores");
    compare_public_snapshot_observations(source.machine, watched.machine,
                                         "sprite.literal.snapshot-watched-restores");

    /* Repaired-checksum mutations exercise reachable painter state. Rejected
       data must leave the restored target and caller bytes untouched. */
    const size_t record = LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET;
    uint8_t *mutant = malloc(snapshot_size);
    uint8_t *caller_before = malloc(snapshot_size);
    uint8_t *target_before = save_snapshot_blob(restored.machine, &snapshot_size);
    CHECK(mutant != NULL && caller_before != NULL && target_before != NULL);
    if (mutant != NULL && caller_before != NULL && target_before != NULL) {
        const struct { size_t offset; uint8_t value; const char *name; } cases[] = {
            {record + 159u, 0u, "unreachable-pending-operation"},
            {record + 120u, (uint8_t)(snapshot[record + 120u] ^ 1u),
             "forged-literal-palette"},
            /* chain_counter is little-endian at S_CHAIN_COUNTER = 84; its high
               bytes are zero in a live state, so byte 86 = 1 makes 65,536,
               above the runtime step limit and unreachable by any run. */
            {record + 86u, 1u, "unreachable-chain-counter"}
        };
        for (size_t i = 0u; i < sizeof cases / sizeof cases[0]; i++) {
            memcpy(mutant, snapshot, snapshot_size);
            mutant[cases[i].offset] = cases[i].value;
            rehash_snapshot_payload(mutant);
            memcpy(caller_before, mutant, snapshot_size);
            const lynx_status status = lynx_snapshot_restore(
                restored.machine, mutant, snapshot_size);
            char assertion[112];
            (void)snprintf(assertion, sizeof assertion,
                           "sprite.literal.snapshot-refuses-%s-profile-%u-atomically",
                           cases[i].name, profile);
            CHECK_NAMED(status == LYNX_ERR_SNAPSHOT_INVALID &&
                        memcmp(caller_before, mutant, snapshot_size) == 0,
                        assertion);
            size_t after_size = 0u;
            uint8_t *after = save_snapshot_blob(restored.machine, &after_size);
            CHECK_NAMED(after != NULL && after_size == snapshot_size &&
                        memcmp(target_before, after, snapshot_size) == 0,
                        assertion);
            free(after);
            compare_public_snapshot_observations(source.machine, restored.machine,
                                                  assertion);
        }
    }
    free(target_before);
    free(caller_before);
    free(mutant);

    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(source.machine, 10u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10u);
    CHECK_EQ_U64(lynx_advance(restored.machine, 10u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10u);
    advance_painter_sliced(watched.machine, 10u,
                           "sprite.literal.snapshot-sliced-common-tick");
    compare_public_snapshot_observations(source.machine, restored.machine,
                                         "sprite.literal.snapshot-common-tick-coarse");
    compare_public_snapshot_observations(source.machine, watched.machine,
                                         "sprite.literal.snapshot-common-tick-sliced");

    uint64_t watch_consumed = 0u;
    CHECK_EQ_U64(lynx_advance(watched.machine, 10000u, &watch_consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_WATCH);
    CHECK(watch_consumed > 0u && watch_consumed < 10000u);
    CHECK_EQ_U64(lynx_advance(source.machine, watch_consumed, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, watch_consumed);
    advance_painter_sliced(restored.machine, watch_consumed,
                           "sprite.literal.snapshot-sliced-completion");
    compare_public_snapshot_observations(source.machine, restored.machine,
                                         "sprite.literal.snapshot-coarse-completion");
    compare_public_snapshot_observations(source.machine, watched.machine,
                                         "sprite.literal.snapshot-watched-completion");
    lynx_watch_event event;
    memset(&event, 0, sizeof event);
    CHECK_EQ_U64(lynx_watch_get(watched.machine, &event), LYNX_OK);
    CHECK_NAMED(event.hit == 1u && event.address == 0x03F0u &&
                event.value == 0xA5u && event.return_tick == event.hit_tick + 1u,
                "sprite.literal.snapshot-watched-completion-boundary");
    uint8_t witness = 0u;
    CHECK_EQ_U64(lynx_read_memory(source.machine, 0x03F0u, &witness, 1u), LYNX_OK);
    CHECK_NAMED(witness == 0xA5u && source.machine->sprite.done_pending != 0u &&
                restored.machine->sprite.done_pending != 0u &&
                watched.machine->sprite.done_pending != 0u,
                "sprite.literal.snapshot-all-resumes-complete-guest");

    destroy_live_machine(&watched);
    destroy_live_machine(&restored);
    free(snapshot);
    destroy_live_machine(&source);
}

static void run_painter_packed_equivalence(uint32_t profile)
{
    static const uint8_t literal_rows[] = {3u, 0x12u, 0x34u, 0u};
    /* MSB-first: literal packet count=3, indices 1, 2 and 3, then a zero row
       header. A literal row carries the same three pens before its stop bit. */
    static const uint8_t packed_rows[] = {4u, 0x90u, 0x91u, 0x80u, 0u};
    static const uint8_t expected[] = {0xC7u, 0xCAu, 0x56u, 0xC7u};
    suzy_live_machine literal = load_painter_literal_guest(
        profile, 0xC0u, 5, 5, 0x0100u, 0x0100u,
        literal_rows, sizeof literal_rows);
    suzy_live_machine packed = load_painter_guest(
        profile, 0xC0u, 0x10u, 0x20u, 5, 5, 0x0100u, 0x0100u,
        packed_rows, sizeof packed_rows);
    if (literal.machine == NULL || packed.machine == NULL) {
        destroy_live_machine(&packed);
        destroy_live_machine(&literal);
        return;
    }

    static const uint8_t untouched[] = {0xC7u, 0xC7u, 0xC7u, 0xC7u};
    assert_video_span(literal.machine, 0x4191u, untouched, sizeof untouched,
                      "sprite.packed.literal-equivalence-before");
    assert_video_span(packed.machine, 0x4191u, untouched, sizeof untouched,
                      "sprite.packed.packed-equivalence-before");
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(literal.machine, 5000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 5000u);
    CHECK_EQ_U64(lynx_advance(packed.machine, 5000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 5000u);
    assert_video_span(literal.machine, 0x4191u, expected, sizeof expected,
                      "sprite.packed.literal-control-bytes");
    assert_video_span(packed.machine, 0x4191u, expected, sizeof expected,
                      "sprite.packed.exact-pens");
    CHECK_NAMED(literal.machine->sprite.done_pending != 0u &&
                packed.machine->sprite.done_pending != 0u,
                "sprite.packed.equivalent-guests-complete");
    destroy_live_machine(&packed);
    destroy_live_machine(&literal);
}

static void run_painter_packed_repeat(uint32_t profile)
{
    static const uint8_t literal_rows[] = {3u, 0x11u, 0x11u, 0u};
    /* MSB-first: repeat packet count=3, index 1, then a zero row header. A
       repeat of one is not encodable: a zero header ends the row. */
    static const uint8_t packed_rows[] = {3u, 0x10u, 0x80u, 0u};
    static const uint8_t expected[] = {0xC7u, 0xCAu, 0xAAu, 0xC7u};
    suzy_live_machine literal = load_painter_literal_guest(
        profile, 0xC0u, 5, 5, 0x0100u, 0x0100u,
        literal_rows, sizeof literal_rows);
    suzy_live_machine packed = load_painter_guest(
        profile, 0xC0u, 0x10u, 0x20u, 5, 5, 0x0100u, 0x0100u,
        packed_rows, sizeof packed_rows);
    if (literal.machine == NULL || packed.machine == NULL) {
        destroy_live_machine(&packed);
        destroy_live_machine(&literal);
        return;
    }

    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(literal.machine, 5000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 5000u);
    CHECK_EQ_U64(lynx_advance(packed.machine, 5000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 5000u);
    assert_video_span(literal.machine, 0x4191u, expected, sizeof expected,
                      "sprite.packed.repeat-literal-control-bytes");
    assert_video_span(packed.machine, 0x4191u, expected, sizeof expected,
                      "sprite.packed.repeated-exact-pens");
    CHECK_NAMED(literal.machine->sprite.done_pending != 0u &&
                packed.machine->sprite.done_pending != 0u,
                "sprite.packed.repeated-guests-complete");
    destroy_live_machine(&packed);
    destroy_live_machine(&literal);
}

static unsigned append_test_bits(uint8_t *bytes, unsigned bit_offset,
                                 unsigned value, unsigned width)
{
    for (unsigned bit = width; bit != 0u; bit--) {
        if (((value >> (bit - 1u)) & 1u) != 0u)
            bytes[bit_offset / 8u] |= (uint8_t)(1u << (7u - bit_offset % 8u));
        bit_offset++;
    }
    return bit_offset;
}

static size_t make_packed_test_row(uint8_t *row, uint8_t bpp,
                                   uint8_t count, bool literal, uint8_t pen)
{
    memset(row, 0, 16u);
    const unsigned header = (literal ? 0x10u : 0u) | (unsigned)(count - 1u);
    unsigned bits = append_test_bits(row + 1u, 0u, header, 5u);
    const uint8_t payload_count = literal ? count : 1u;
    for (uint8_t index = 0u; index < payload_count; index++)
        bits = append_test_bits(row + 1u, bits, pen, bpp);
    bits = append_test_bits(row + 1u, bits, 0u, 5u); /* row marker */
    const size_t data_bytes = (bits + 7u) / 8u;
    row[0] = (uint8_t)(data_bytes + 1u);
    row[1u + data_bytes] = 0u;
    return data_bytes + 2u;
}

static void run_painter_packed_depth_and_bounds(uint32_t profile)
{
    static const uint8_t two_pixel_expected[] = {0xAAu, 0xC7u};
    static const uint8_t sixteen_pixel_expected[] = {
        0xAAu, 0xAAu, 0xAAu, 0xAAu, 0xAAu, 0xAAu, 0xAAu, 0xAAu, 0xC7u
    };
    for (uint8_t bpp = 1u; bpp <= 4u; bpp++) {
        uint8_t rows[16] = {0u};
        const size_t rows_length = make_packed_test_row(rows, bpp, 2u, false, 1u);
        const uint8_t control0 = (uint8_t)((bpp - 1u) << 6);
        suzy_live_machine live = load_painter_guest(
            profile, control0, 0x10u, 0x20u, 4, 5, 0x0100u, 0x0100u,
            rows, rows_length);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 4000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 4000u);
        char name[72];
        (void)snprintf(name, sizeof name, "sprite.packed.bpp-%u-repeat-depth", bpp);
        assert_video_span(live.machine, 0x4192u, two_pixel_expected,
                          sizeof two_pixel_expected, name);
        CHECK_NAMED(live.machine->sprite.done_pending != 0u, name);
        destroy_live_machine(&live);
    }

    for (unsigned kind = 0u; kind < 2u; kind++) {
        uint8_t rows[16] = {0u};
        const size_t rows_length = make_packed_test_row(
            rows, 1u, 16u, kind != 0u, 1u);
        suzy_live_machine live = load_painter_guest(
            profile, 0x00u, 0x10u, 0x20u, 4, 5, 0x0100u, 0x0100u,
            rows, rows_length);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 6000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 6000u);
        assert_video_span(live.machine, 0x4192u, sixteen_pixel_expected,
                          sizeof sixteen_pixel_expected,
                          kind != 0u ? "sprite.packed.max-count-literal" :
                                       "sprite.packed.max-count-repeat");
        destroy_live_machine(&live);
    }

    static const uint8_t truncated_row[] = {2u, 0x08u, 0u, 0xFFu, 0u};
    static const uint8_t untouched[] = {0xC7u, 0xC7u, 0xC7u};
    suzy_live_machine truncated = load_painter_guest(
        profile, 0xC0u, 0x10u, 0x20u, 4, 5, 0x0100u, 0x0100u,
        truncated_row, sizeof truncated_row);
    if (truncated.machine != NULL) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(truncated.machine, 3000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 3000u);
        assert_video_span(truncated.machine, 0x4192u, untouched,
                          sizeof untouched, "sprite.packed.incomplete-packet-drops-at-row-end");
        CHECK_NAMED(truncated.machine->sprite.done_pending != 0u &&
                    truncated.machine->sprite.source == 0x0322u &&
                    truncated.machine->ram[0x0323u] == 0xFFu,
                    "sprite.packed.incomplete-packet-never-reads-past-row");
    }
    destroy_live_machine(&truncated);
}

static void run_painter_packed_snapshot(uint32_t profile, bool repeated)
{
    static const uint8_t literal_rows[] = {5u, 0x88u, 0x90u, 0x00u, 0xFFu, 0u};
    static const uint8_t repeat_rows[] = {4u, 0x08u, 0x80u, 0xFFu, 0u};
    const uint8_t *rows = repeated ? repeat_rows : literal_rows;
    const size_t rows_length = repeated ? sizeof repeat_rows : sizeof literal_rows;
    suzy_live_machine source = load_painter_guest(
        profile, 0xC0u, 0x10u, 0x20u, 5, 5, 0x0100u, 0x0100u,
        rows, rows_length);
    if (source.machine == NULL) {
        destroy_live_machine(&source);
        return;
    }

    bool found = false;
    for (unsigned step = 0u; step < 10000u && !found; step++) {
        const lynx__sprite_state *sprite = &source.machine->sprite;
        const bool packet_active = (sprite->row_end_seen &
            (repeated ? LYNX__SPRITE_DECODER_REPEAT_PACKET :
                        LYNX__SPRITE_DECODER_LITERAL_PACKET)) != 0u;
        if (packet_active && sprite->busy != 0u && sprite->phase >= 3u &&
            (repeated ? (sprite->phase == 4u && sprite->output_cursor == 2u &&
                         sprite->output_length == 0u &&
                         sprite->grant_kind == LYNX__SPRITE_GRANT_RMW &&
                         source.machine->guest_ticks > sprite->grant_start_tick &&
                         source.machine->guest_ticks < sprite->grant_release_tick) :
                        (sprite->phase == 3u && sprite->input_cursor == 1u &&
                         sprite->output_cursor == 0u && sprite->output_length == 8u))) {
            found = true;
        } else {
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(source.machine, 1u, &consumed, &stop), LYNX_OK);
            CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
            CHECK_EQ_U64(consumed, 1u);
        }
    }
    CHECK_NAMED(found, repeated ? "sprite.packed.snapshot-reaches-repeat-packet" :
                                  "sprite.packed.snapshot-reaches-literal-packet");
    if (!found) {
        destroy_live_machine(&source);
        return;
    }

    size_t snapshot_size = 0u;
    uint8_t *snapshot = save_snapshot_blob(source.machine, &snapshot_size);
    CHECK_NAMED(snapshot != NULL && snapshot_size ==
                LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN,
                "sprite.packed.snapshot-format-10-fixed-record");
    suzy_live_machine restored = load_painter_guest(
        profile, 0xC0u, 0x10u, 0x20u, 5, 5, 0x0100u, 0x0100u,
        rows, rows_length);
    if (snapshot == NULL || restored.machine == NULL) {
        destroy_live_machine(&restored);
        free(snapshot);
        destroy_live_machine(&source);
        return;
    }
    CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size), LYNX_OK);
    compare_public_snapshot_observations(source.machine, restored.machine,
        repeated ? "sprite.packed.snapshot-repeat-packet-restores" :
                   "sprite.packed.snapshot-literal-packet-restores");

    const size_t record = LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET;
    uint8_t *mutant = malloc(snapshot_size);
    uint8_t *caller_before = malloc(snapshot_size);
    uint8_t *target_before = save_snapshot_blob(restored.machine, &snapshot_size);
    CHECK(mutant != NULL && caller_before != NULL && target_before != NULL);
    if (mutant != NULL && caller_before != NULL && target_before != NULL) {
        memcpy(mutant, snapshot, snapshot_size);
        mutant[record + 155u] = repeated ? 1u : 7u; /* impossible BPP-4 packet length */
        rehash_snapshot_payload(mutant);
        memcpy(caller_before, mutant, snapshot_size);
        const lynx_status status = lynx_snapshot_restore(
            restored.machine, mutant, snapshot_size);
        const char *assertion = repeated ?
            "sprite.packed.snapshot-refuses-repeat-length-atomically" :
            "sprite.packed.snapshot-refuses-literal-length-atomically";
        CHECK_NAMED(status == LYNX_ERR_SNAPSHOT_INVALID &&
                    memcmp(caller_before, mutant, snapshot_size) == 0,
                    assertion);
        size_t after_size = 0u;
        uint8_t *after = save_snapshot_blob(restored.machine, &after_size);
        CHECK_NAMED(after != NULL && after_size == snapshot_size &&
                    memcmp(target_before, after, snapshot_size) == 0, assertion);
        free(after);
        compare_public_snapshot_observations(source.machine, restored.machine, assertion);
    }
    free(target_before);
    free(caller_before);
    free(mutant);

    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(source.machine, 37u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 37u);
    advance_painter_sliced(restored.machine, 37u,
                           "sprite.packed.snapshot-sliced-common-tick");
    compare_public_snapshot_observations(source.machine, restored.machine,
                                         "sprite.packed.snapshot-common-tick");
    CHECK_EQ_U64(lynx_advance(source.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    advance_painter_sliced(restored.machine, 10000u,
                           "sprite.packed.snapshot-sliced-completion");
    compare_public_snapshot_observations(source.machine, restored.machine,
        repeated ? "sprite.packed.snapshot-repeat-packet-completes" :
                   "sprite.packed.snapshot-literal-packet-completes");

    destroy_live_machine(&restored);
    free(snapshot);
    destroy_live_machine(&source);
}

static void run_painter_geometry_lines(uint32_t profile)
{
    static const uint8_t two_pens[] = {3u, 0x12u, 0x34u, 0u};
    static const uint8_t one_pen[] = {3u, 0x11u, 0x11u, 0u};
    static const uint8_t stretched_y10[] = {0xA5u, 0x67u, 0xC7u};
    static const uint8_t stretched_y11[] = {0xA5u, 0x56u, 0xC7u};
    static const uint8_t stretched_y12[] = {0xAAu, 0x55u, 0x66u};
    suzy_live_machine live = load_painter_geometry_guest(
        profile, 0x20u, 10, 10, 0x0100u, 0x0300u, 0x0080u, 0u,
        two_pens, sizeof two_pens);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    assert_video_span(live.machine, 0x4325u, stretched_y10,
                      sizeof stretched_y10, "sprite.geometry.line-steps-y10");
    assert_video_span(live.machine, 0x4375u, stretched_y11,
                      sizeof stretched_y11, "sprite.geometry.line-steps-y11");
    assert_video_span(live.machine, 0x43C5u, stretched_y12,
                      sizeof stretched_y12, "sprite.geometry.line-steps-y12");
    CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                "sprite.geometry.line-steps-complete");
    destroy_live_machine(&live);

    static const uint8_t tilt_y10[] = {0xAAu, 0xC7u, 0xC7u};
    static const uint8_t tilt_y11[] = {0xAAu, 0xA7u, 0xC7u};
    live = load_painter_geometry_guest(
        profile, 0x20u, -1, 10, 0x0100u, 0x0200u, 0u, 0x0100u,
        one_pen, sizeof one_pen);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    assert_video_span(live.machine, 0x4320u, tilt_y10,
                      sizeof tilt_y10, "sprite.geometry.tilt-steps-after-clipped-line");
    assert_video_span(live.machine, 0x4370u, tilt_y11,
                      sizeof tilt_y11, "sprite.geometry.tilt-line-two");
    CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                "sprite.geometry.tilt-completes");
    destroy_live_machine(&live);

    static const uint8_t negative_tilt_y10[] = {0xC7u, 0xCAu, 0xAAu};
    static const uint8_t negative_tilt_y11[] = {0xC7u, 0xAAu, 0xA7u};
    static const uint8_t negative_tilt_y12[] = {0xCAu, 0xAAu, 0xC7u};
    live = load_painter_geometry_guest(
        profile, 0x20u, 3, 10, 0x0100u, 0x0300u, 0u, 0xFF00u,
        one_pen, sizeof one_pen);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    assert_video_span(live.machine, 0x4320u, negative_tilt_y10,
                      sizeof negative_tilt_y10, "sprite.geometry.negative-tilt-y10");
    assert_video_span(live.machine, 0x4370u, negative_tilt_y11,
                      sizeof negative_tilt_y11, "sprite.geometry.negative-tilt-y11");
    assert_video_span(live.machine, 0x43C0u, negative_tilt_y12,
                      sizeof negative_tilt_y12, "sprite.geometry.negative-tilt-y12");
    destroy_live_machine(&live);

    static const uint8_t shrinking_y15[] = {0xA5u, 0x67u, 0xC7u};
    static const uint8_t shrinking_y16[] = {0x57u, 0xC7u, 0xC7u};
    static const uint8_t shrinking_y17[] = {0xC7u, 0xC7u, 0xC7u};
    live = load_painter_geometry_guest(
        profile, 0x20u, 10, 15, 0x0100u, 0x0300u, 0xFF80u, 0u,
        two_pens, sizeof two_pens);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    assert_video_span(live.machine, 0x44B5u, shrinking_y15,
                      sizeof shrinking_y15, "sprite.geometry.negative-stretch-y15");
    assert_video_span(live.machine, 0x4505u, shrinking_y16,
                      sizeof shrinking_y16, "sprite.geometry.negative-stretch-y16");
    assert_video_span(live.machine, 0x4555u, shrinking_y17,
                      sizeof shrinking_y17, "sprite.geometry.shrink-to-zero-y17");
    destroy_live_machine(&live);

    static const uint8_t vertical_rows[] = {
        3u, 0x11u, 0x11u, 3u, 0x22u, 0x22u, 3u, 0x33u, 0x33u, 0u
    };
    static const uint8_t vertical_y20[] = {0xAAu, 0xA7u, 0xC7u};
    static const uint8_t vertical_y21[] = {0x55u, 0x55u, 0xC7u};
    static const uint8_t vertical_y22[] = {0x66u, 0x66u, 0x66u};
    static const uint8_t vertical_y23[] = {0x66u, 0x66u, 0x66u};
    live = load_painter_geometry_guest(
        profile, 0x30u, 10, 20, 0x0100u, 0x0100u, 0x0080u, 0u,
        vertical_rows, sizeof vertical_rows);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_EQ_U64(lynx_advance(live.machine, 12000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 12000u);
    assert_video_span(live.machine, 0x4645u, vertical_y20,
                      sizeof vertical_y20, "sprite.geometry.vstretch-y20");
    assert_video_span(live.machine, 0x4695u, vertical_y21,
                      sizeof vertical_y21, "sprite.geometry.vstretch-y21");
    assert_video_span(live.machine, 0x46E5u, vertical_y22,
                      sizeof vertical_y22, "sprite.geometry.vstretch-y22");
    assert_video_span(live.machine, 0x4735u, vertical_y23,
                      sizeof vertical_y23, "sprite.geometry.vstretch-y23");
    destroy_live_machine(&live);

    static const uint8_t viewport_expected[] = {0xA5u, 0x67u};
    live = load_painter_geometry_guest(
        profile, 0x20u, 10, 10, 0x0100u, 0x0100u, 0u, 0u,
        two_pens, sizeof two_pens);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_NAMED(override_guest_write(live.machine, 0xFC04u, 0xFEu) &&
                override_guest_write(live.machine, 0xFC05u, 0xFFu) &&
                override_guest_write(live.machine, 0xFC06u, 0xFFu) &&
                override_guest_write(live.machine, 0xFC07u, 0xFFu),
                "sprite.geometry.signed-viewport-guest-writes");
    CHECK_EQ_U64(lynx_advance(live.machine, 8000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 8000u);
    assert_video_span(live.machine, 0x4376u, viewport_expected,
                      sizeof viewport_expected, "sprite.geometry.signed-viewport-offsets");
    destroy_live_machine(&live);

    static const uint8_t flipped_y20[] = {0xC7u, 0x65u, 0xA7u};
    static const uint8_t flipped_y19[] = {0xC7u, 0x56u, 0x77u};
    static const uint8_t flipped_rows[] = {
        3u, 0x12u, 0x34u, 3u, 0x43u, 0x21u, 0u
    };
    live = load_painter_geometry_guest_config(
        profile, 0xF0u, 0x20u, 20, 20, 0x0100u, 0x0100u, 0u, 0u,
        flipped_rows, sizeof flipped_rows);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    assert_video_span(live.machine, 0x4648u, flipped_y20,
                      sizeof flipped_y20, "sprite.geometry.flipped-traversal-y20");
    assert_video_span(live.machine, 0x45F8u, flipped_y19,
                      sizeof flipped_y19, "sprite.geometry.flipped-traversal-y19");
    destroy_live_machine(&live);

    static const uint8_t clipped_visible[] = {0xAAu, 0xA7u};
    static const uint8_t clipped_untouched[] = {0xC7u, 0xC7u};
    live = load_painter_geometry_guest(
        profile, 0x20u, -10, 10, 0x0100u, 0x0200u, 0u, 0x0A00u,
        one_pen, sizeof one_pen);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 10000u);
    assert_video_span(live.machine, 0x4320u, clipped_untouched,
                      sizeof clipped_untouched, "sprite.geometry.wholly-clipped-line");
    assert_video_span(live.machine, 0x4370u, clipped_visible,
                      sizeof clipped_visible, "sprite.geometry.clipped-line-tilt-state");
    destroy_live_machine(&live);
}

static suzy_live_machine load_painter_reuse_chain(uint32_t profile)
{
    static const uint8_t first_rows[] = {3u, 0x12u, 0x34u, 0u};
    static const uint8_t second_rows[] = {3u, 0x21u, 0x43u, 0u};
    suzy_live_machine live = load_painter_geometry_guest(
        profile, 0x20u, 2, 2, 0x0100u, 0x0100u, 0x0080u, 0x0080u,
        first_rows, sizeof first_rows);
    if (live.machine != NULL) {
        uint8_t *first = live.machine->ram + 0x0300u;
        first[3] = 0x40u;
        first[4] = 0x03u;
        const uint8_t second_scb[] = {
            0xC0u, 0x98u, 0u, 0u, 0u, 0x60u, 0x03u,
            10u, 0u, 5u, 0u, 0u, 1u, 0u, 2u
        };
        memcpy(live.machine->ram + 0x0340u, second_scb, sizeof second_scb);
        memcpy(live.machine->ram + 0x0360u, second_rows, sizeof second_rows);
    }
    return live;
}

static void run_painter_palette_geometry_reuse(uint32_t profile)
{
    static const uint8_t first_scb[] = {0xA5u, 0x67u};
    static const uint8_t second_line1[] = {0x5Au, 0x77u};
    static const uint8_t second_line2[] = {0x5Au, 0xA7u, 0xC7u};
    suzy_live_machine source = load_painter_reuse_chain(profile);
    if (source.machine == NULL) {
        destroy_live_machine(&source);
        return;
    }

    bool found = false;
    for (unsigned step = 0u; step < 10000u && !found; step++) {
        const lynx__sprite_state *sprite = &source.machine->sprite;
        found = sprite->scb == 0x0340u && sprite->phase == 4u &&
            sprite->row == 2u && sprite->tilt_accumulator == 0x0080 &&
            sprite->horizontal_scale == 0x0180u &&
            sprite->grant_kind == LYNX__SPRITE_GRANT_RMW &&
            source.machine->guest_ticks > sprite->grant_start_tick &&
            source.machine->guest_ticks < sprite->grant_release_tick;
        if (!found) {
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(source.machine, 1u, &consumed, &stop), LYNX_OK);
            CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
            CHECK_EQ_U64(consumed, 1u);
        }
    }
    CHECK_NAMED(found, "sprite.geometry.snapshot-reaches-reused-palette-line-boundary");
    if (!found) {
        destroy_live_machine(&source);
        return;
    }

    size_t snapshot_size = 0u;
    uint8_t *snapshot = save_snapshot_blob(source.machine, &snapshot_size);
    suzy_live_machine restored = load_painter_reuse_chain(profile);
    if (snapshot == NULL || restored.machine == NULL) {
        destroy_live_machine(&restored);
        free(snapshot);
        destroy_live_machine(&source);
        return;
    }
    CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size), LYNX_OK);
    compare_public_snapshot_observations(source.machine, restored.machine,
        "sprite.geometry.snapshot-reused-palette-line-restores");

    const size_t record = LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET;
    uint8_t *mutant = malloc(snapshot_size);
    uint8_t *caller_before = malloc(snapshot_size);
    uint8_t *target_before = save_snapshot_blob(restored.machine, &snapshot_size);
    CHECK(mutant != NULL && caller_before != NULL && target_before != NULL);
    if (mutant != NULL && caller_before != NULL && target_before != NULL) {
        memcpy(mutant, snapshot, snapshot_size);
        mutant[record + 77u] ^= 1u; /* alters active line's integer tilt position */
        rehash_snapshot_payload(mutant);
        memcpy(caller_before, mutant, snapshot_size);
        const lynx_status status = lynx_snapshot_restore(
            restored.machine, mutant, snapshot_size);
        CHECK_NAMED(status == LYNX_ERR_SNAPSHOT_INVALID &&
                    memcmp(caller_before, mutant, snapshot_size) == 0,
                    "sprite.geometry.snapshot-refuses-unreachable-line-tilt-atomically");
        size_t after_size = 0u;
        uint8_t *after = save_snapshot_blob(restored.machine, &after_size);
        CHECK_NAMED(after != NULL && after_size == snapshot_size &&
                    memcmp(target_before, after, snapshot_size) == 0,
                    "sprite.geometry.snapshot-refusal-leaves-target-unchanged");
        free(after);
        compare_public_snapshot_observations(source.machine, restored.machine,
            "sprite.geometry.snapshot-refusal-preserves-observations");
    }
    free(target_before);
    free(caller_before);
    free(mutant);

    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(source.machine, 31u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 31u);
    advance_painter_sliced(restored.machine, 31u,
                           "sprite.geometry.snapshot-sliced-common-tick");
    compare_public_snapshot_observations(source.machine, restored.machine,
        "sprite.geometry.snapshot-common-tick");
    CHECK_EQ_U64(lynx_advance(source.machine, 12000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 12000u);
    advance_painter_sliced(restored.machine, 12000u,
                           "sprite.geometry.snapshot-sliced-completion");
    compare_public_snapshot_observations(source.machine, restored.machine,
        "sprite.geometry.snapshot-completes-after-chain-reuse");
    assert_video_span(source.machine, 0x40A1u, first_scb, sizeof first_scb,
                      "sprite.geometry.first-scb-palette-installed");
    assert_video_span(source.machine, 0x4195u, second_line1, sizeof second_line1,
                      "sprite.geometry.second-scb-reuses-palette-and-size");
    assert_video_span(source.machine, 0x41E5u, second_line2, sizeof second_line2,
                      "sprite.geometry.reused-stretch-tilt-step-line-by-line");

    destroy_live_machine(&restored);
    free(snapshot);
    destroy_live_machine(&source);
}

static int case_painter_packed(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        run_painter_packed_equivalence(profiles[i]);
        run_painter_packed_repeat(profiles[i]);
        run_painter_packed_depth_and_bounds(profiles[i]);
        run_painter_packed_snapshot(profiles[i], false);
        run_painter_packed_snapshot(profiles[i], true);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static int case_painter_geometry(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        run_painter_geometry_lines(profiles[i]);
        run_painter_palette_geometry_reuse(profiles[i]);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static suzy_live_machine load_painter_collision_guest(
    uint32_t profile, uint8_t type, uint8_t pen, uint8_t sprsys,
    uint16_t scb_address,
    uint8_t scb_collision, uint8_t sprgo, uint8_t prior_collision,
    uint16_t colloff)
{
    /* Three literal pens: index A, index 0, index A. The first two pixels
       keep the original pen/transparent pair and the third is clipped by the
       asserted byte span. */
    static const uint8_t row[] = {3u, 0xA0u, 0xA0u, 0u};
    suzy_live_machine live = load_painter_guest_config(
        profile, (uint8_t)(0xC0u | type), 0x90u, sprsys, sprgo, scb_address,
        scb_collision, 0x6000u, colloff, 0, 0, 0x0100u, 0x0100u,
        row, sizeof row);
    if (live.machine != NULL) {
        live.machine->ram[scb_address + 15u + 5u] = (uint8_t)(pen << 4);
        live.machine->ram[0x6000u] = prior_collision;
    }
    return live;
}

static void run_painter_collision_mode_cases(uint32_t profile)
{
    static const struct {
        uint8_t type, pen, video, collision, depository;
        const char *name;
    } cases[] = {
        {0u, 0x0Au, 0xA0u, 0x33u, 0x00u, "background-ordinary"},
        {1u, 0x0Au, 0xA0u, 0xD2u, 0x00u, "background-no-collision"},
        {2u, 0x0Au, 0xA7u, 0x32u, 0x0Du, "boundary-shadow-ordinary"},
        {3u, 0x0Au, 0xA7u, 0x32u, 0x0Du, "boundary-ordinary"},
        {4u, 0x0Au, 0xA7u, 0x32u, 0x0Du, "normal-ordinary"},
        {5u, 0x0Au, 0xA7u, 0xD2u, 0x00u, "non-collidable-ordinary"},
        {6u, 0x0Au, 0x67u, 0x32u, 0x0Du, "xor-shadow-ordinary"},
        {7u, 0x0Au, 0xA7u, 0x32u, 0x0Du, "shadow-ordinary"},
        {0u, 0x0Eu, 0xE0u, 0xD3u, 0x00u, "background-shadow-E"},
        {1u, 0x0Eu, 0xE0u, 0xD2u, 0x00u, "background-no-collision-E"},
        {2u, 0x0Eu, 0xE7u, 0xD2u, 0x00u, "boundary-shadow-E"},
        {3u, 0x0Eu, 0xE7u, 0x32u, 0x0Du, "boundary-E"},
        {4u, 0x0Eu, 0xE7u, 0x32u, 0x0Du, "normal-E"},
        {5u, 0x0Eu, 0xE7u, 0xD2u, 0x00u, "non-collidable-E"},
        {6u, 0x0Eu, 0x27u, 0xD2u, 0x00u, "xor-shadow-E"},
        {7u, 0x0Eu, 0xE7u, 0xD2u, 0x00u, "shadow-E"},
        {0u, 0x0Fu, 0xF0u, 0x33u, 0x00u, "background-F"},
        {1u, 0x0Fu, 0xF0u, 0xD2u, 0x00u, "background-no-collision-F"},
        {2u, 0x0Fu, 0xC7u, 0x32u, 0x0Du, "boundary-shadow-F"},
        {3u, 0x0Fu, 0xC7u, 0x32u, 0x0Du, "boundary-F"},
        {4u, 0x0Fu, 0xF7u, 0x32u, 0x0Du, "normal-F"},
        {5u, 0x0Fu, 0xF7u, 0xD2u, 0x00u, "non-collidable-F"},
        {6u, 0x0Fu, 0x37u, 0x32u, 0x0Du, "xor-shadow-F"},
        {7u, 0x0Fu, 0xF7u, 0x32u, 0x0Du, "shadow-F"}
    };
    for (size_t index = 0u; index < sizeof cases / sizeof cases[0]; index++) {
        suzy_live_machine live = load_painter_collision_guest(
            profile, cases[index].type, cases[index].pen, 0u, 0x0300u,
            3u, 0x01u, 0xD2u, 0x0017u);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
        uint8_t actual_video = 0u, actual_collision = 0u, actual_depository = 0u;
        CHECK_EQ_U64(lynx_read_memory(live.machine, 0x4000u, &actual_video, 1u), LYNX_OK);
        CHECK_EQ_U64(lynx_read_memory(live.machine, 0x6000u, &actual_collision, 1u), LYNX_OK);
        CHECK_EQ_U64(lynx_read_memory(live.machine, 0x0317u, &actual_depository, 1u), LYNX_OK);
        char name[96];
        (void)snprintf(name, sizeof name, "sprite.collision.mode-%s-video", cases[index].name);
        CHECK_NAMED(actual_video == cases[index].video, name);
        (void)snprintf(name, sizeof name, "sprite.collision.mode-%s-buffer", cases[index].name);
        CHECK_NAMED(actual_collision == cases[index].collision, name);
        (void)snprintf(name, sizeof name, "sprite.collision.mode-%s-depository", cases[index].name);
        CHECK_NAMED(actual_depository == cases[index].depository, name);
        CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                    "sprite.collision.mode-guest-completes");
        destroy_live_machine(&live);
    }

    for (uint8_t disable = 0u; disable < 2u; disable++) {
        const uint8_t global_disable = disable == 0u ? 0x20u : 0u;
        const uint8_t scb_collision = disable == 1u ? 0x23u : 0x03u;
        suzy_live_machine live = load_painter_collision_guest(
            profile, 4u, 0x0Au, global_disable, 0x0300u,
            scb_collision, 0x01u, 0xD2u, 0x0017u);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        live.machine->ram[0x0317u] = 0x7Eu;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
        uint8_t collision = 0u, depository = 0u;
        CHECK_EQ_U64(lynx_read_memory(live.machine, 0x6000u, &collision, 1u), LYNX_OK);
        CHECK_EQ_U64(lynx_read_memory(live.machine, 0x0317u, &depository, 1u), LYNX_OK);
        CHECK_NAMED(collision == 0xD2u && depository == 0x7Eu,
                    "sprite.collision.global-and-scb-inhibit-preserve-raw-state");
        destroy_live_machine(&live);
    }

    suzy_live_machine everon = load_painter_collision_guest(
        profile, 5u, 0x0Au, 0u, 0x0300u, 0x03u, 0x05u, 0xD2u, 0x0017u);
    if (everon.machine != NULL) {
        everon.machine->ram[0x0317u] = 0x7Eu;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(everon.machine, 10000u, &consumed, &stop), LYNX_OK);
        uint8_t depository = 0u;
        CHECK_EQ_U64(lynx_read_memory(everon.machine, 0x0317u, &depository, 1u), LYNX_OK);
        CHECK_NAMED(depository == 0u,
                    "sprite.collision.everon-deposits-for-noncollidable-type");
    }
    destroy_live_machine(&everon);
}

static void run_painter_collision_write(uint32_t profile)
{
    suzy_live_machine live = load_painter_collision_guest(
        profile, 4u, 0x0Au, 0u, 0x0300u, 3u, 0x01u, 0xD2u, 0x0017u);
    suzy_live_machine restored = load_painter_collision_guest(
        profile, 4u, 0x0Au, 0u, 0x0300u, 3u, 0x01u, 0xD2u, 0x0017u);
    if (live.machine == NULL || restored.machine == NULL) {
        destroy_live_machine(&live);
        destroy_live_machine(&restored);
        return;
    }
    bool restored_video_grant = false;
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    for (uint32_t tick = 0u; tick < 3000u && !restored_video_grant; tick++) {
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        const uint8_t kind = live.machine->sprite.grant_kind;
        if ((kind == LYNX__SPRITE_GRANT_WRITE || kind == LYNX__SPRITE_GRANT_RMW) &&
            live.machine->sprite.collision_mask != 0u) {
            size_t size = 0u;
            uint8_t *snapshot = save_snapshot_blob(live.machine, &size);
            CHECK(snapshot != NULL);
            if (snapshot != NULL) {
                CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, size),
                             LYNX_OK);
                compare_public_snapshot_observations(
                    live.machine, restored.machine,
                    "sprite.collision.video-grant-with-collision-stage-restores");
                free(snapshot);
                restored_video_grant = true;
            }
        }
    }
    CHECK_NAMED(restored_video_grant,
                "sprite.collision.video-grant-with-collision-stage-reached");
    bool restored_collision_grant = false;
    for (uint32_t tick = 0u; tick < 100u && !restored_collision_grant; tick++) {
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(lynx_advance(restored.machine, 1u, &consumed, &stop), LYNX_OK);
        if (live.machine->sprite.grant_kind ==
            LYNX__SPRITE_GRANT_COLLISION_RMW) {
            size_t size = 0u;
            uint8_t *snapshot = save_snapshot_blob(live.machine, &size);
            CHECK(snapshot != NULL);
            if (snapshot != NULL) {
                CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, size),
                             LYNX_OK);
                compare_public_snapshot_observations(
                    live.machine, restored.machine,
                    "sprite.collision.committed-buffer-grant-restores-once");
                uint8_t *target_before = save_snapshot_blob(restored.machine, &size);
                const size_t mask_offset = LYNX__SNAPSHOT_HEADER_LEN +
                    LYNX__SNAPSHOT_SUZY_OFFSET + 158u;
                snapshot[mask_offset] |= 0x04u;
                rehash_snapshot_payload(snapshot);
                uint8_t *bad_before = malloc(size);
                CHECK(bad_before != NULL);
                if (bad_before != NULL) memcpy(bad_before, snapshot, size);
                CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, size),
                             LYNX_ERR_SNAPSHOT_INVALID);
                compare_public_snapshot_observations(
                    live.machine, restored.machine,
                    "sprite.collision.bad-mask-refusal-is-atomic");
                uint8_t *target_after = save_snapshot_blob(restored.machine, &size);
                CHECK(target_before != NULL && target_after != NULL);
                if (target_before != NULL && target_after != NULL)
                    CHECK(memcmp(target_before, target_after, size) == 0);
                if (bad_before != NULL) CHECK(memcmp(bad_before, snapshot, size) == 0);
                free(target_after);
                free(target_before);
                free(bad_before);
            }
            free(snapshot);
            restored_collision_grant = true;
        }
    }
    CHECK_NAMED(restored_collision_grant,
                "sprite.collision.buffer-grant-restores-before-release");
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(lynx_advance(restored.machine, 10000u, &consumed, &stop), LYNX_OK);
    uint8_t video = 0u, collision = 0u, depository = 0u;
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x4000u, &video, 1u), LYNX_OK);
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x6000u, &collision, 1u), LYNX_OK);
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x0317u, &depository, 1u), LYNX_OK);
    CHECK_NAMED(video == 0xA7u && collision == 0x32u && depository == 0x0Du,
                "sprite.collision.write");
    compare_public_snapshot_observations(live.machine, restored.machine,
                                         "sprite.collision.restore-completes-once");
    CHECK_NAMED(live.machine->sprite.done_pending != 0u,
                "sprite.collision.guest-completes");
    destroy_live_machine(&restored);
    destroy_live_machine(&live);
}

static int case_painter_collision(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        run_painter_collision_mode_cases(profiles[i]);
        run_painter_collision_write(profiles[i]);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static void install_painter_alias_scb(lynx_machine *machine, uint16_t address,
                                      uint8_t control0, uint8_t collision_index,
                                      uint16_t next_scb, uint16_t source,
                                      int16_t x)
{
    const uint8_t scb[] = {
        control0, 0x90u, collision_index,
        (uint8_t)next_scb, (uint8_t)(next_scb >> 8),
        (uint8_t)source, (uint8_t)(source >> 8),
        (uint8_t)x, (uint8_t)((uint16_t)x >> 8), 0u, 0u,
        0u, 1u, 0u, 1u,
        0x0Au, 0x56u, 0x78u, 0x9Bu, 0xCDu, 0xEFu, 0x12u, 0x34u
    };
    for (size_t i = 0u; i < sizeof scb; i++)
        machine->ram[(uint16_t)(address + i)] = scb[i];
}

static void run_painter_source_alias(uint32_t profile)
{
    static const uint8_t first_row[] = {2u, 0xA0u, 0u};
    /* Two data bytes: the second is the depository byte, which the collision
       deposit overwrites with $0D. The corrected stop-bit literal decode reads
       pens 0, D, 0 from $0D,$00, so the high nibble at $4001 stays transparent
       and the low nibble takes pen D while $50,$00 would give pen 5. */
    static const uint8_t second_row[] = {3u, 0x50u, 0u};
    suzy_live_machine source = load_painter_collision_guest(
        profile, 4u, 0x0Au, 0u, 0x0300u, 3u, 0x01u, 0xD2u, 0xFFE1u);
    suzy_live_machine restored = load_painter_collision_guest(
        profile, 4u, 0x0Au, 0u, 0x0300u, 3u, 0x01u, 0xD2u, 0xFFE1u);
    if (source.machine == NULL || restored.machine == NULL) {
        destroy_live_machine(&source);
        destroy_live_machine(&restored);
        return;
    }
    install_painter_alias_scb(source.machine, 0x0300u, 0xC4u, 3u,
                              0x0400u, 0x0500u, 0);
    install_painter_alias_scb(source.machine, 0x0400u, 0xC4u, 0u,
                              0u, 0x02E0u, 2);
    memcpy(source.machine->ram + 0x0500u, first_row, sizeof first_row);
    memcpy(source.machine->ram + 0x02E0u, second_row, sizeof second_row);
    memcpy(restored.machine->ram, source.machine->ram, LYNX_ADDRESS_SPACE);

    bool captured_depository = false;
    for (uint32_t tick = 0u; tick < 5000u && !captured_depository; tick++) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(source.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        captured_depository = source.machine->sprite.grant_kind ==
            LYNX__SPRITE_GRANT_DEPOSITORY;
    }
    CHECK_NAMED(captured_depository, "sprite.alias.depository-grant-reached");
    uint8_t aliased_source = 0u;
    CHECK_EQ_U64(lynx_read_memory(source.machine, 0x02E1u, &aliased_source, 1u), LYNX_OK);
    CHECK_NAMED(aliased_source == 0x0Du,
                "sprite.alias.commit-order");
    if (captured_depository) {
        /* COLLOFF has already been consumed for this SCB. Changing the live
           register cannot retarget its committed, in-flight depository grant. */
        source.machine->suzy.registers[0x24u] = 0xE0u;
        source.machine->suzy.registers[0x25u] = 0xFFu;
        size_t snapshot_size = 0u;
        uint8_t *snapshot = save_snapshot_blob(source.machine, &snapshot_size);
        CHECK(snapshot != NULL);
        if (snapshot != NULL) {
            const lynx_status restore_status = lynx_snapshot_restore(
                restored.machine, snapshot, snapshot_size);
            CHECK_NAMED(restore_status == LYNX_OK,
                        "sprite.alias.latched-colloff-snapshot");
            if (restore_status == LYNX_OK)
                compare_public_snapshot_observations(
                    source.machine, restored.machine,
                    "sprite.alias.committed-source-alias-restores-before-release");
            free(snapshot);
        }
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(source.machine, 10000u, &consumed, &stop), LYNX_OK);
    advance_painter_sliced(restored.machine, 10000u,
                           "sprite.alias.source-alias-sliced-completion");
    uint8_t aliased_video = 0u;
    CHECK_EQ_U64(lynx_read_memory(source.machine, 0x4001u, &aliased_video, 1u), LYNX_OK);
    /* Pens 0, D, 0 from the deposited byte: pen 0 leaves x=2 transparent and
       pen D paints x=3 with palette entry 2. The original $50 byte would have
       produced pens 5, 0, 0 and low nibble 8 instead. */
    CHECK_NAMED(aliased_video == 0xC2u,
                "sprite.alias.later-row-grant-consumes-depository-byte");
    compare_public_snapshot_observations(source.machine, restored.machine,
                                         "sprite.alias.source-effect-restores-once");
    destroy_live_machine(&restored);
    destroy_live_machine(&source);
}

static void run_painter_scb_alias(uint32_t profile)
{
    static const uint8_t first_row[] = {2u, 0xA0u, 0u};
    static const uint8_t original_second_row[] = {2u, 0x50u, 0u};
    suzy_live_machine live = load_painter_collision_guest(
        profile, 4u, 0x0Au, 0u, 0x0500u, 3u, 0x01u, 0xD2u, 0xFE05u);
    suzy_live_machine restored = load_painter_collision_guest(
        profile, 4u, 0x0Au, 0u, 0x0500u, 3u, 0x01u, 0xD2u, 0xFE05u);
    if (live.machine == NULL || restored.machine == NULL) {
        destroy_live_machine(&live);
        destroy_live_machine(&restored);
        return;
    }
    install_painter_alias_scb(live.machine, 0x0500u, 0xC4u, 3u,
                              0x0300u, 0x0600u, 0);
    install_painter_alias_scb(live.machine, 0x0300u, 0xC4u, 0u,
                              0u, 0x0320u, 20);
    memcpy(live.machine->ram + 0x0600u, first_row, sizeof first_row);
    memcpy(live.machine->ram + 0x0320u, original_second_row,
           sizeof original_second_row);
    live.machine->ram[0x030Du] = 2u;
    live.machine->ram[0x030Eu] = 0xA0u;
    live.machine->ram[0x030Fu] = 0u;
    live.machine->ram[0x0314u] = 0xA0u;
    memcpy(restored.machine->ram, live.machine->ram, LYNX_ADDRESS_SPACE);

    bool deposit_grant = false;
    for (uint32_t tick = 0u; tick < 5000u && !deposit_grant; tick++) {
        uint64_t one = 0u;
        lynx_stop_reason one_stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &one, &one_stop), LYNX_OK);
        deposit_grant = live.machine->sprite.grant_kind ==
            LYNX__SPRITE_GRANT_DEPOSITORY;
    }
    CHECK_NAMED(deposit_grant, "sprite.alias.scb-depository-grant-reached");
    if (deposit_grant) {
        size_t snapshot_size = 0u;
        uint8_t *snapshot = save_snapshot_blob(live.machine, &snapshot_size);
        CHECK(snapshot != NULL);
        if (snapshot != NULL) {
            CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot,
                                               snapshot_size), LYNX_OK);
            compare_public_snapshot_observations(
                live.machine, restored.machine,
                "sprite.alias.committed-scb-alias-restores-before-release");
            free(snapshot);
        }
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live.machine, 10000u, &consumed, &stop), LYNX_OK);
    advance_painter_sliced(restored.machine, 10000u,
                           "sprite.alias.scb-alias-sliced-completion");
    uint8_t aliased_scb = 0u, video = 0u;
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x0305u, &aliased_scb, 1u), LYNX_OK);
    CHECK_EQ_U64(lynx_read_memory(live.machine, 0x400Au, &video, 1u), LYNX_OK);
    CHECK_NAMED(aliased_scb == 0x0Du && video == 0xA7u,
                "sprite.alias.next-scb-fetch-consumes-committed-pointer-byte");
    compare_public_snapshot_observations(live.machine, restored.machine,
                                         "sprite.alias.scb-effect-restores-once");
    destroy_live_machine(&live);
    destroy_live_machine(&restored);
}

static void run_painter_address_wraps(uint32_t profile)
{
    {
        suzy_live_machine video = load_painter_collision_guest(
            profile, 4u, 0x0Au, 0x20u, 0x0300u, 3u, 0x01u, 0xD2u, 0x0017u);
        if (video.machine != NULL) {
            CHECK_NAMED(override_guest_write(video.machine, 0xFC08u, 0xFFu) &&
                        override_guest_write(video.machine, 0xFC09u, 0xFFu),
                        "sprite.alias.video-base-wrap-fixture");
            video.machine->ram[0x0307u] = 2u;
            video.machine->ram[0xFFFFu] = 0xC7u;
            video.machine->ram[0x0000u] = 0xC7u;
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(video.machine, 10000u, &consumed, &stop), LYNX_OK);
            CHECK_NAMED(video.machine->ram[0xFFFFu] == 0xC7u &&
                        video.machine->ram[0x0000u] == 0xA7u,
                        "sprite.alias.video-address-wraps-at-ffff");
        }
        destroy_live_machine(&video);
    }

    {
        suzy_live_machine collision = load_painter_collision_guest(
            profile, 4u, 0x0Au, 0u, 0x0300u, 3u, 0x01u, 0xD2u, 0x0017u);
        if (collision.machine != NULL) {
            CHECK_NAMED(override_guest_write(collision.machine, 0xFC0Au, 0xFFu) &&
                        override_guest_write(collision.machine, 0xFC0Bu, 0xFFu),
                        "sprite.alias.collision-base-wrap-fixture");
            collision.machine->ram[0x0307u] = 2u;
            collision.machine->ram[0xFFFFu] = 0xD2u;
            collision.machine->ram[0x0000u] = 0xC7u;
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(collision.machine, 10000u, &consumed, &stop), LYNX_OK);
            CHECK_NAMED(collision.machine->ram[0xFFFFu] == 0xD2u &&
                        collision.machine->ram[0x0000u] == 0x37u,
                        "sprite.alias.collision-address-wraps-at-ffff");
        }
        destroy_live_machine(&collision);
    }

    {
        suzy_live_machine depository = load_painter_collision_guest(
            profile, 4u, 0x0Au, 0u, 0x0002u, 3u, 0x01u, 0xD2u, 0xFFFEu);
        if (depository.machine != NULL) {
            depository.machine->ram[0x0000u] = 0u;
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(depository.machine, 10000u, &consumed, &stop), LYNX_OK);
            CHECK_NAMED(depository.machine->ram[0x0000u] == 0x0Du,
                        "sprite.alias.depository-address-wraps-to-zero");
        }
        destroy_live_machine(&depository);
    }

    {
        static const uint8_t rows[] = {2u, 0xA0u, 0u};
        suzy_live_machine wrapped_scb = load_painter_collision_guest(
            profile, 4u, 0x0Au, 0x20u, 0x0300u, 0u, 0x01u, 0xD2u, 0u);
        if (wrapped_scb.machine != NULL) {
            CHECK_NAMED(override_guest_write(wrapped_scb.machine, 0xFC10u, 0xF0u) &&
                        override_guest_write(wrapped_scb.machine, 0xFC11u, 0xFFu),
                        "sprite.alias.scb-start-wrap-fixture");
            install_painter_alias_scb(wrapped_scb.machine, 0xFFF0u, 0xC4u, 0u,
                                      0u, 0x0100u, 0);
            wrapped_scb.machine->ram[0x0004u] = 0xA0u;
            memcpy(wrapped_scb.machine->ram + 0x0100u, rows, sizeof rows);
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(wrapped_scb.machine, 10000u, &consumed, &stop), LYNX_OK);
            CHECK_NAMED(wrapped_scb.machine->ram[0x4000u] == 0xA7u,
                        "sprite.alias.scb-fetch-straddles-ffff");
        }
        destroy_live_machine(&wrapped_scb);
    }

    {
        /* The row record starts at $FFFE: the two-byte literal payload lives at
           $FFFF and $0000, so the fetch crosses the end of the address space.
           The corrected stop-bit decode reads pens A, A, F from $AA,$F0; the
           first two fill $4000 and the third sets the high nibble of $4001. */
        suzy_live_machine wrapped_row = load_painter_collision_guest(
            profile, 4u, 0x0Au, 0x20u, 0x0300u, 0u, 0x01u, 0xD2u, 0u);
        if (wrapped_row.machine != NULL) {
            /* A zero collision offset made the fixture clear SCB byte 0 as its
               collision-byte initialization, dropping the declared 4-bpp type
               to the 1-bpp default. Restore the intended SCB header so the
               wrap check reads the typed literal row, not the stomped one. */
            wrapped_row.machine->ram[0x0300u] = 0xC4u;
            wrapped_row.machine->ram[0x0305u] = 0xFEu;
            wrapped_row.machine->ram[0x0306u] = 0xFFu;
            wrapped_row.machine->ram[0xFFFEu] = 3u;
            wrapped_row.machine->ram[0xFFFFu] = 0xAAu;
            wrapped_row.machine->ram[0x0000u] = 0xF0u;
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(wrapped_row.machine, 10000u, &consumed, &stop), LYNX_OK);
            CHECK_NAMED(wrapped_row.machine->ram[0x4000u] == 0xAAu &&
                        wrapped_row.machine->ram[0x4001u] == 0x47u,
                        "sprite.alias.row-fetch-straddles-ffff");
        }
        destroy_live_machine(&wrapped_row);
    }

    {
        suzy_live_machine mmio = load_painter_collision_guest(
            profile, 4u, 0x0Au, 0u, 0x0300u, 3u, 0x01u, 0xD2u, 0xF910u);
        if (mmio.machine != NULL) {
            for (uint32_t tick = 0u; tick < 1000u &&
                 mmio.machine->sprite.cpu_sleeping == 0u; tick++) {
                uint64_t one = 0u;
                lynx_stop_reason one_stop = LYNX_STOP_UNAVAILABLE;
                CHECK_EQ_U64(lynx_advance(mmio.machine, 1u, &one, &one_stop), LYNX_OK);
            }
            uint8_t mapped_before = 0u, mapped_after = 0u, physical = 0u;
            CHECK_EQ_U64(lynx_read_cpu_memory(mmio.machine, 0xFC10u,
                                              &mapped_before, 1u), LYNX_OK);
            CHECK_EQ_U64(lynx_watch_configure(mmio.machine, 0xFC10u, 1u), LYNX_OK);
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(mmio.machine, 10000u, &consumed, &stop), LYNX_OK);
            CHECK_EQ_U64(lynx_read_memory(mmio.machine, 0xFC10u, &physical, 1u), LYNX_OK);
            CHECK_EQ_U64(lynx_read_cpu_memory(mmio.machine, 0xFC10u,
                                              &mapped_after, 1u), LYNX_OK);
            lynx_watch_event event;
            memset(&event, 0, sizeof event);
            CHECK_EQ_U64(lynx_watch_get(mmio.machine, &event), LYNX_OK);
            CHECK_NAMED(physical == 0x0Du && mapped_before == mapped_after &&
                        event.hit == 0u,
                        "sprite.alias.mmio-numeric-depository-is-raw-ram-only");
        }
        destroy_live_machine(&mmio);
    }
}

static void run_painter_full_screen(uint32_t profile)
{
    uint8_t row[83] = {0u};
    row[0] = 82u;
    row[81] = 0u;
    row[82] = 0u;
    suzy_live_machine live = load_painter_guest_config(
        profile, 0xC0u, 0x90u, 0x20u, 0x01u, 0x0300u,
        0u, 0u, 0u, 0, 0, 0x0100u, 0x6600u, row, sizeof row);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    live.machine->ram[0x3FFFu] = 0xC7u;
    live.machine->ram[0x5FE0u] = 0xC7u;
    live.machine->video.refresh_next_tick = live.machine->guest_ticks + 1000u;
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live.machine, 100000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 100000u);
    bool all_filled = true;
    for (uint32_t offset = 0u; offset < LYNX__VIDEO_CAPTURE_PENS; offset++) {
        if (live.machine->ram[0x4000u + offset] != 0u) {
            all_filled = false;
            break;
        }
    }
    CHECK_NAMED(all_filled, "sprite.bounds.full-screen-complete");
    CHECK_NAMED(live.machine->ram[0x3FFFu] == 0xC7u &&
                live.machine->ram[0x5FE0u] == 0xC7u,
                "sprite.bounds.full-screen-neighbors-untouched");
    CHECK_NAMED(live.machine->sprite.busy == 0u &&
                live.machine->sprite.done_pending == 1u &&
                live.machine->sprite.chain_counter < LYNX__SUZY_SPRITE_STEP_LIMIT,
                "sprite.bounds.valid-fill-completes-before-work-cap");
    CHECK_NAMED(live.machine->sprite.chain_counter == 16549u,
                "sprite.bounds.full-screen-grant-inventory");
    CHECK_NAMED(live.machine->video.refresh_busy_until != 0u,
                "sprite.bounds.refresh-competes-with-full-screen-fill");
    destroy_live_machine(&live);
}

static suzy_live_machine make_painter_two_cycle(uint32_t profile)
{
    static const uint8_t end[] = {0u};
    suzy_live_machine live = load_painter_guest_config(
        profile, 0xC0u, 0x98u, 0x20u, 0x01u, 0x0300u,
        0u, 0u, 0u, 200, 0, 0x0100u, 0x0100u, end, sizeof end);
    if (live.machine != NULL) {
        live.machine->ram[0x0303u] = 0x40u;
        live.machine->ram[0x0304u] = 0x03u;
        install_painter_alias_scb(live.machine, 0x0340u, 0xC0u, 0u,
                                  0x0300u, 0x0320u, 200);
    }
    return live;
}

static void advance_painter_mixed(lynx_machine *machine, uint64_t budget,
                                  const char *name)
{
    static const uint64_t chunks[] = {1u, 3u, 19u, 257u, 997u};
    uint64_t remaining = budget;
    size_t index = 0u;
    while (remaining != 0u) {
        uint64_t chunk = chunks[index++ % (sizeof chunks / sizeof chunks[0])];
        if (chunk > remaining) chunk = remaining;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(machine, chunk, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, chunk);
        remaining -= consumed;
    }
    CHECK_NAMED(machine->sprite.busy == 0u && machine->sprite.done_pending == 1u &&
                machine->sprite.chain_counter == LYNX__SUZY_SPRITE_STEP_LIMIT,
                name);
}

/* Steps the two-SCB cycle to its bounded horizon and asserts the software
   stop. The focused painter control runs only this coarse path so a removed
   cyclic stop fails the named assertion without reaching the sliced checks. */
static suzy_live_machine painter_cycle_coarse(uint32_t profile)
{
    const uint64_t horizon = 250000u;
    suzy_live_machine coarse = make_painter_two_cycle(profile);
    if (coarse.machine == NULL) return coarse;
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(coarse.machine, horizon, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, horizon);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_NAMED(coarse.machine->sprite.busy == 0u &&
                coarse.machine->sprite.done_pending == 1u &&
                coarse.machine->sprite.chain_counter == LYNX__SUZY_SPRITE_STEP_LIMIT,
                "sprite.bounds.chain-stops");
    return coarse;
}

static void run_painter_two_cycle_bounds(uint32_t profile)
{
    const uint64_t horizon = 250000u;
    suzy_live_machine coarse = painter_cycle_coarse(profile);
    suzy_live_machine sliced = make_painter_two_cycle(profile);
    suzy_live_machine near_cap = make_painter_two_cycle(profile);
    suzy_live_machine restored = make_painter_two_cycle(profile);
    if (coarse.machine == NULL || sliced.machine == NULL || near_cap.machine == NULL ||
        restored.machine == NULL) {
        destroy_live_machine(&coarse);
        destroy_live_machine(&sliced);
        destroy_live_machine(&near_cap);
        destroy_live_machine(&restored);
        return;
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    advance_painter_mixed(sliced.machine, horizon,
                          "sprite.bounds.two-scb-chain-stops");
    compare_public_snapshot_observations(coarse.machine, sliced.machine,
                                         "sprite.bounds.cycle-coarse-equals-sliced");
    uint8_t coarse_digest[32], sliced_digest[32];
    CHECK_EQ_U64(lynx_state_digest(coarse.machine, coarse_digest), LYNX_OK);
    CHECK_EQ_U64(lynx_state_digest(sliced.machine, sliced_digest), LYNX_OK);
    CHECK_NAMED(memcmp(coarse_digest, sliced_digest, sizeof coarse_digest) == 0,
                "sprite.bounds.cycle-digest-matches-after-slicing");

    for (uint32_t tick = 0u; tick < 1000u && near_cap.machine->sprite.busy == 0u; tick++) {
        CHECK_EQ_U64(lynx_advance(near_cap.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
    }
    const uint32_t near_target = LYNX__SUZY_SPRITE_STEP_LIMIT - 16u;
    while (near_cap.machine->sprite.chain_counter + 256u < near_target &&
           near_cap.machine->sprite.busy != 0u) {
        CHECK_EQ_U64(lynx_advance(near_cap.machine, 1000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1000u);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    }
    while (near_cap.machine->sprite.chain_counter < near_target &&
           near_cap.machine->sprite.busy != 0u) {
        CHECK_EQ_U64(lynx_advance(near_cap.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
    }
    CHECK_NAMED(near_cap.machine->sprite.chain_counter == near_target,
                "sprite.bounds.near-cap-checkpoint-reached");
    size_t snapshot_size = 0u;
    uint8_t *snapshot = save_snapshot_blob(near_cap.machine, &snapshot_size);
    CHECK(snapshot != NULL);
    if (snapshot != NULL) {
        CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size), LYNX_OK);
        compare_public_snapshot_observations(near_cap.machine, restored.machine,
                                             "sprite.bounds.near-cap-snapshot-restores");
        free(snapshot);
    }
    uint64_t cap_steps = 0u;
    while (near_cap.machine->sprite.busy != 0u && cap_steps < 2000u) {
        CHECK_EQ_U64(lynx_advance(near_cap.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        cap_steps++;
    }
    uint64_t restored_cap_steps = 0u;
    while (restored.machine->sprite.busy != 0u && restored_cap_steps < 2000u) {
        CHECK_EQ_U64(lynx_advance(restored.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        restored_cap_steps++;
    }
    CHECK_NAMED(near_cap.machine->sprite.chain_counter == LYNX__SUZY_SPRITE_STEP_LIMIT &&
                near_cap.machine->sprite.done_pending == 1u,
                "sprite.bounds.chain-stops");
    CHECK_NAMED(restored.machine->sprite.chain_counter == LYNX__SUZY_SPRITE_STEP_LIMIT &&
                restored.machine->sprite.done_pending == 1u &&
                cap_steps == restored_cap_steps,
                "sprite.bounds.restored-cycle-stops-at-cap");
    CHECK_NAMED(near_cap.machine->guest_ticks == 167645u && cap_steps == 85u,
                "sprite.bounds.measured-two-scb-cap-horizon");
    compare_public_snapshot_observations(near_cap.machine, restored.machine,
                                         "sprite.bounds.near-cap-restore-matches");
    destroy_live_machine(&restored);
    destroy_live_machine(&near_cap);
    destroy_live_machine(&sliced);
    destroy_live_machine(&coarse);
}

static int case_painter_bounds(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        run_painter_full_screen(profiles[i]);
        run_painter_two_cycle_bounds(profiles[i]);
        run_suzy_scaled_sprite_work(profiles[i]);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static int case_painter_alias(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        run_painter_source_alias(profiles[i]);
        run_painter_scb_alias(profiles[i]);
        run_painter_address_wraps(profiles[i]);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

/* Focused single-case selectors. The copied-source fault controls run these
   so one mutation reaches exactly its paired semantic assertion. */
static int case_painter_control_scale(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++)
        run_painter_literal_scale_positive(profiles[i]);
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static int case_painter_control_clip(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++)
        run_painter_literal_clip_edges(profiles[i]);
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static int case_painter_control_collision(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++)
        run_painter_collision_write(profiles[i]);
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static int case_painter_control_bounds(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        suzy_live_machine coarse = painter_cycle_coarse(profiles[i]);
        destroy_live_machine(&coarse);
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

/* Seeded painter isolation. Two explicit stable nonzero seeds fill untouched
   video bytes before the guest runs, so the preserved footprint varies with the
   seed while a same-seed fresh machine reproduces its own observations. */
static const uint32_t painter_seeds[] = {UINT32_C(0x5EED1234), UINT32_C(0xA5A5C3C3)};

static uint8_t painter_seed_byte(uint32_t seed, uint16_t address)
{
    uint32_t value = seed ^ ((uint32_t)address * UINT32_C(0x9E3779B1));
    value ^= value >> 13;
    value *= UINT32_C(0x85EBCA6B);
    value ^= value >> 16;
    return (uint8_t)(value == 0u ? 0x5Au : value);
}

static suzy_live_machine load_painter_seeded_guest(uint32_t profile, uint32_t seed)
{
    static const uint8_t rows[] = {3u, 0x12u, 0x34u, 0u};
    suzy_live_machine live = load_painter_literal_guest(
        profile, 0xC0u, 1, 2, 0x0180u, 0x0100u, rows, sizeof rows);
    if (live.machine != NULL) {
        for (uint32_t offset = 0u; offset < 0x80u; offset++) {
            const uint16_t address = (uint16_t)(0x4080u + offset);
            live.machine->ram[address] = painter_seed_byte(seed, address);
        }
    }
    return live;
}

/* The guest paints two pens into 0x40A0/0x40A1 and one into 0x40A2's high
   nibble; every other seeded byte must survive untouched. */
static void check_painter_seeded_footprint(const lynx_machine *machine, uint32_t seed,
                                           const char *name)
{
    uint8_t actual[0x24] = {0u};
    CHECK_EQ_U64(lynx_read_memory(machine, 0x4080u, actual, sizeof actual), LYNX_OK);
    bool matches = true;
    for (uint32_t i = 0u; i < sizeof actual; i++) {
        const uint16_t address = (uint16_t)(0x4080u + i);
        uint8_t expected = painter_seed_byte(seed, address);
        if (address == 0x40A0u) expected = (uint8_t)((expected & 0xF0u) | 0x0Au);
        else if (address == 0x40A1u) expected = 0x55u;
        else if (address == 0x40A2u) expected = (uint8_t)((expected & 0x0Fu) | 0x60u);
        if (actual[i] != expected) matches = false;
    }
    CHECK_NAMED(matches, name);
}

static void run_painter_seeded(uint32_t profile, uint32_t seed,
                               uint8_t digest[32])
{
    const uint64_t budget = 5000u;
    suzy_live_machine source = load_painter_seeded_guest(profile, seed);
    suzy_live_machine repeat = load_painter_seeded_guest(profile, seed);
    suzy_live_machine sliced = load_painter_seeded_guest(profile, seed);
    suzy_live_machine restored = load_painter_seeded_guest(profile, seed);
    if (source.machine == NULL || repeat.machine == NULL || sliced.machine == NULL ||
        restored.machine == NULL) {
        destroy_live_machine(&source);
        destroy_live_machine(&repeat);
        destroy_live_machine(&sliced);
        destroy_live_machine(&restored);
        return;
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(source.machine, 30u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, 30u);
    size_t snapshot_size = 0u;
    uint8_t *snapshot = save_snapshot_blob(source.machine, &snapshot_size);
    CHECK(snapshot != NULL);
    if (snapshot != NULL) {
        CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size),
                     LYNX_OK);
        free(snapshot);
    }
    CHECK_EQ_U64(lynx_advance(source.machine, budget - 30u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, budget - 30u);
    CHECK_EQ_U64(lynx_advance(restored.machine, budget - 30u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, budget - 30u);
    run_to_budget(&repeat, budget);
    advance_painter_sliced(sliced.machine, budget, "sprite.seeded.sliced-run");
    check_painter_seeded_footprint(source.machine, seed, "sprite.seeded.footprint-written");
    check_painter_seeded_footprint(repeat.machine, seed, "sprite.seeded.footprint-repeat");
    compare_public_snapshot_observations(source.machine, repeat.machine,
                                         "sprite.seeded.fresh-repeat-matches");
    compare_public_snapshot_observations(source.machine, sliced.machine,
                                         "sprite.seeded.sliced-matches");
    compare_public_snapshot_observations(source.machine, restored.machine,
                                         "sprite.seeded.restore-matches");
    CHECK_EQ_U64(lynx_state_digest(source.machine, digest), LYNX_OK);
    destroy_live_machine(&restored);
    destroy_live_machine(&sliced);
    destroy_live_machine(&repeat);
    destroy_live_machine(&source);
}

static int case_painter_seeded(void)
{
    static const uint32_t profiles[] = {LYNX_PROFILE_LYNX1, LYNX_PROFILE_LYNX2};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    for (size_t i = 0u; i < sizeof profiles / sizeof profiles[0]; i++) {
        uint8_t digests[2][32] = {{0u}, {0u}};
        for (size_t s = 0u; s < sizeof painter_seeds / sizeof painter_seeds[0]; s++)
            run_painter_seeded(profiles[i], painter_seeds[s], digests[s]);
        CHECK_NAMED(memcmp(digests[0], digests[1], sizeof digests[0]) != 0,
                    "sprite.seeded.distinct-seeds-differ");
    }
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

typedef struct suzy_snapshot_probe {
    const char *name;
    size_t state_offset;
    size_t wire_offset;
    size_t width;
    uint64_t value;
} suzy_snapshot_probe;

/* The wire offsets below are an independent fixture for the fixed format-10
   record. This deliberately sets dormant painter-ready fields through the
   internal codec boundary; it does not select unfinished painter stages in a
   guest program. */
#define SUZY_PROBE(field, wire, bytes, raw) \
    {#field, offsetof(lynx__sprite_state, field), (wire), (bytes), (raw)}
static const suzy_snapshot_probe suzy_snapshot_probes[] = {
    SUZY_PROBE(busy, 0u, 1u, 1u),
    SUZY_PROBE(bus_enabled, 1u, 1u, 1u),
    SUZY_PROBE(stop_requested, 2u, 1u, 1u),
    SUZY_PROBE(done_pending, 3u, 1u, 1u),
    SUZY_PROBE(cpu_sleeping, 4u, 1u, 1u),
    SUZY_PROBE(collision_inhibit, 5u, 1u, 1u),
    SUZY_PROBE(grant_kind, 6u, 1u, 1u),
    SUZY_PROBE(phase, 7u, 1u, 1u),
    SUZY_PROBE(grant_addr, 8u, 2u, 0x1234u),
    SUZY_PROBE(grant_data, 10u, 1u, 0xA5u),
    SUZY_PROBE(read_latch, 11u, 1u, 0x5Au),
    SUZY_PROBE(scb_cursor, 12u, 1u, 1u),
    SUZY_PROBE(scb_length, 13u, 1u, 1u),
    SUZY_PROBE(quadrant, 14u, 1u, 1u),
    SUZY_PROBE(bit_count, 15u, 1u, 1u),
    SUZY_PROBE(grant_start_tick, 16u, 8u, 0x0102030405060708u),
    SUZY_PROBE(grant_release_tick, 24u, 8u, 0x1112131415161718u),
    SUZY_PROBE(scb, 32u, 2u, 0x1234u),
    SUZY_PROBE(next_scb, 34u, 2u, 0x2345u),
    SUZY_PROBE(source, 36u, 2u, 0x3456u),
    SUZY_PROBE(destination, 38u, 2u, 0x4567u),
    SUZY_PROBE(collision, 40u, 2u, 0x5678u),
    SUZY_PROBE(depository, 42u, 2u, 0x6789u),
    SUZY_PROBE(row, 44u, 2u, 0x789Au),
    SUZY_PROBE(column, 46u, 2u, 0x89ABu),
    SUZY_PROBE(horizontal_scale, 48u, 2u, 0x2345u),
    SUZY_PROBE(vertical_scale, 50u, 2u, 0x3456u),
    SUZY_PROBE(stretch, 52u, 2u, 0x4567u),
    SUZY_PROBE(tilt, 54u, 2u, 0x5678u),
    SUZY_PROBE(x, 56u, 2u, 0x1234u),
    SUZY_PROBE(y, 58u, 2u, 0x2345u),
    SUZY_PROBE(row_end, 60u, 2u, 0x3456u),
    SUZY_PROBE(row_source_start, 62u, 2u, 0x4567u),
    SUZY_PROBE(horizontal_accumulator, 64u, 4u, 0x12345678u),
    SUZY_PROBE(vertical_accumulator, 68u, 4u, 0x23456789u),
    SUZY_PROBE(stretch_accumulator, 72u, 4u, 0x3456789Au),
    SUZY_PROBE(tilt_accumulator, 76u, 4u, 0x456789ABu),
    SUZY_PROBE(decoder_shift, 80u, 4u, 0x56789ABCu),
    SUZY_PROBE(chain_counter, 84u, 4u, 0x6789ABCDu),
    SUZY_PROBE(scb_staging, 88u, 1u, 0x12u),
    SUZY_PROBE(pens, 120u, 1u, 0x02u),
    SUZY_PROBE(packed_source_latch, 136u, 1u, 0x34u),
    SUZY_PROBE(output_latch, 144u, 1u, 0x56u),
    SUZY_PROBE(input_cursor, 152u, 1u, 1u),
    SUZY_PROBE(input_length, 153u, 1u, 1u),
    SUZY_PROBE(output_cursor, 154u, 1u, 1u),
    SUZY_PROBE(output_length, 155u, 1u, 1u),
    SUZY_PROBE(pending_pixel_value, 156u, 1u, 0x78u),
    SUZY_PROBE(collision_data, 157u, 1u, 0x9Au),
    SUZY_PROBE(collision_mask, 158u, 1u, 0xBCu),
    SUZY_PROBE(pending_operation, 159u, 1u, 1u),
    SUZY_PROBE(pending_pixel_address, 160u, 2u, 0x1234u),
    SUZY_PROBE(pending_collision_address, 162u, 2u, 0x2345u),
    SUZY_PROBE(quadrant_origin_x, 164u, 2u, 0x3456u),
    SUZY_PROBE(quadrant_origin_y, 166u, 2u, 0x4567u),
    SUZY_PROBE(row_repeat_count, 168u, 2u, 0x0102u),
    SUZY_PROBE(row_source_length, 170u, 2u, 0x0304u),
    SUZY_PROBE(sprinit, 172u, 1u, 0xA5u),
    SUZY_PROBE(latched_mode_bits, 173u, 1u, 0x14u),
    SUZY_PROBE(row_end_seen, 174u, 1u, 1u)
};
#undef SUZY_PROBE

static void set_suzy_snapshot_probe(lynx__sprite_state *sprite,
                                    const suzy_snapshot_probe *probe)
{
    uint8_t *field = (uint8_t *)sprite + probe->state_offset;
    switch (probe->width) {
    case 1u: {
        const uint8_t value = (uint8_t)probe->value;
        memcpy(field, &value, sizeof value);
        break;
    }
    case 2u: {
        const uint16_t value = (uint16_t)probe->value;
        memcpy(field, &value, sizeof value);
        break;
    }
    case 4u: {
        const uint32_t value = (uint32_t)probe->value;
        memcpy(field, &value, sizeof value);
        break;
    }
    case 8u:
        memcpy(field, &probe->value, sizeof probe->value);
        break;
    default:
        CHECK(0 && "unsupported format-10 probe width");
        break;
    }
}

static void run_suzy_snapshot_field_sensitivity(uint32_t profile)
{
    static const uint8_t loop[] = {0x4Cu, 0x00u, 0x02u};
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine base = load_guest_program(profile, loop, sizeof loop);
    if (base.machine == NULL) {
        destroy_live_machine(&base);
        test_timing_policy = previous_policy;
        return;
    }

    size_t snapshot_size = 0u;
    CHECK_EQ_U64(lynx_snapshot_size(base.machine, &snapshot_size), LYNX_OK);
    uint8_t *snapshot = malloc(snapshot_size);
    CHECK(snapshot != NULL);
    uint8_t baseline[32];
    CHECK_EQ_U64(lynx_state_digest(base.machine, baseline), LYNX_OK);
    const size_t record = LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET;
    if (snapshot != NULL) {
        for (size_t i = 0u;
             i < sizeof suzy_snapshot_probes / sizeof suzy_snapshot_probes[0]; i++) {
            const suzy_snapshot_probe *probe = &suzy_snapshot_probes[i];
            lynx_machine *copy = malloc(sizeof *copy);
            CHECK(copy != NULL);
            if (copy == NULL) continue;
            memcpy(copy, base.machine, sizeof *copy);
            set_suzy_snapshot_probe(&copy->sprite, probe);

            uint8_t digest[32];
            CHECK_EQ_U64(lynx_state_digest(copy, digest), LYNX_OK);
            CHECK_NAMED(memcmp(digest, baseline, sizeof digest) != 0,
                        probe->name);
            size_t written = 0u;
            CHECK_EQ_U64(lynx_snapshot_save(copy, snapshot, snapshot_size,
                                            &written), LYNX_OK);
            CHECK_EQ_U64(written, snapshot_size);
            for (size_t byte = 0u; byte < probe->width; byte++) {
                CHECK_NAMED(snapshot[record + probe->wire_offset + byte] ==
                                (uint8_t)(probe->value >> (byte * 8u)),
                            probe->name);
            }
            free(copy);
        }
    }
    free(snapshot);
    destroy_live_machine(&base);
    test_timing_policy = previous_policy;
}

typedef struct suzy_snapshot_corruption {
    const char *name;
    size_t offset;
    size_t width;
    uint64_t value;
} suzy_snapshot_corruption;

static void write_test_le(uint8_t *bytes, uint64_t value, size_t width)
{
    for (size_t i = 0u; i < width; i++) {
        bytes[i] = (uint8_t)(value >> (i * 8u));
    }
}

static uint64_t read_test_le(const uint8_t *bytes, size_t width)
{
    uint64_t value = 0u;
    for (size_t i = 0u; i < width; i++) {
        value |= (uint64_t)bytes[i] << (i * 8u);
    }
    return value;
}

static void exercise_suzy_snapshot_malformations(const uint8_t *snapshot,
                                                 size_t snapshot_size,
                                                 lynx_machine *target,
                                                 uint32_t profile)
{
    const size_t record = LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET;
    const size_t pending_mask = LYNX__SNAPSHOT_HEADER_LEN + 32u +
                                LYNX_ADDRESS_SPACE + LYNX__TIMER_COUNT * 4u;
    const size_t absent_uart = LYNX__SNAPSHOT_HEADER_LEN +
                               LYNX__SNAPSHOT_FEATURE_OFFSET +
                               LYNX__SNAPSHOT_FEATURE_MASK_LEN;
    const suzy_snapshot_corruption cases[] = {
        {"phase-tag", record + 7u, 1u, 5u},
        {"grant-role", record + 6u, 1u, 3u},
        {"scb-length", record + 13u, 1u, 4u},
        {"scb-cursor", record + 12u, 1u, UINT8_MAX},
        {"grant-operation", record + 159u, 1u, 0u},
        {"grant-release", record + 24u, 8u, 0u},
        {"sleep-boolean", record + 4u, 1u, 2u},
        {"sleep-with-pending-irq", pending_mask, 1u, 1u},
        {"absent-pixel-work", record + 156u, 1u, 1u},
        {"reserved-byte", record + 175u, 1u, 1u},
        {"absent-uart-record", absent_uart, 1u, 1u}
    };
    uint8_t *mutant = malloc(snapshot_size);
    uint8_t *caller_before = malloc(snapshot_size);
    uint8_t *machine_before = malloc(sizeof *target);
    CHECK(mutant != NULL && caller_before != NULL && machine_before != NULL);
    if (mutant == NULL || caller_before == NULL || machine_before == NULL) {
        free(mutant);
        free(caller_before);
        free(machine_before);
        return;
    }

    for (size_t i = 0u; i < sizeof cases / sizeof cases[0]; i++) {
        memcpy(mutant, snapshot, snapshot_size);
        write_test_le(mutant + cases[i].offset, cases[i].value, cases[i].width);
        rehash_snapshot_payload(mutant);
        memcpy(caller_before, mutant, snapshot_size);
        memcpy(machine_before, target, sizeof *target);
        const lynx_status status = lynx_snapshot_restore(target, mutant, snapshot_size);
        char assertion[128];
        (void)snprintf(assertion, sizeof assertion,
                       "suzy.snapshot_refusal.%s-profile-%u-atomic",
                       cases[i].name, profile);
        CHECK_NAMED(status == LYNX_ERR_SNAPSHOT_INVALID &&
                    memcmp(machine_before, target, sizeof *target) == 0 &&
                    memcmp(caller_before, mutant, snapshot_size) == 0,
                    assertion);
    }

    /* A refresh that released on this public boundary is individually valid,
       but it cannot overlap the real sprite column grant that began one tick
       earlier. First prove that the video record is valid without the sprite
       owner, then restore the original and test cross-owner refusal. */
    const size_t video = LYNX__SNAPSHOT_HEADER_LEN + 65604u;
    const uint64_t ticks = read_test_le(
        snapshot + LYNX__SNAPSHOT_HEADER_LEN + 16u, 8u);
    memcpy(mutant, snapshot, snapshot_size);
    write_test_le(mutant + video + 32u, ((ticks / 256u) + 1u) * 256u, 8u);
    write_test_le(mutant + video + 40u, ticks, 8u);
    write_test_le(mutant + record + 16u, ticks - 1u, 8u);
    write_test_le(mutant + record + 24u, ticks, 8u);
    rehash_snapshot_payload(mutant);
    memcpy(caller_before, mutant, snapshot_size);
    memset(mutant + record, 0, LYNX__SUZY_SPRITE_SNAPSHOT_LEN);
    rehash_snapshot_payload(mutant);
    CHECK_NAMED(lynx_snapshot_restore(target, mutant, snapshot_size) == LYNX_OK,
                "suzy.snapshot_refusal.overlap-video-control-is-valid");
    CHECK_EQ_U64(lynx_snapshot_restore(target, snapshot, snapshot_size), LYNX_OK);
    memcpy(mutant, caller_before, snapshot_size);
    memcpy(machine_before, target, sizeof *target);
    const lynx_status overlap_status = lynx_snapshot_restore(target, mutant,
                                                              snapshot_size);
    CHECK_NAMED(overlap_status == LYNX_ERR_SNAPSHOT_INVALID &&
                memcmp(machine_before, target, sizeof *target) == 0 &&
                memcmp(caller_before, mutant, snapshot_size) == 0,
                "suzy.snapshot_refusal.cross-owner-refresh-overlap-atomic");
    CHECK_EQ_U64(lynx_snapshot_restore(target, snapshot, snapshot_size), LYNX_OK);

    /* A future CPU cycle release is also a bus owner. Keep the CPU/video
       candidate independently valid, then prove it cannot coexist with the
       sprite grant in the same public snapshot. */
    memcpy(mutant, snapshot, snapshot_size);
    write_test_le(mutant + LYNX__SNAPSHOT_HEADER_LEN + 24u, ticks + 1u, 8u);
    rehash_snapshot_payload(mutant);
    memcpy(caller_before, mutant, snapshot_size);
    memset(mutant + record, 0, LYNX__SUZY_SPRITE_SNAPSHOT_LEN);
    rehash_snapshot_payload(mutant);
    CHECK_NAMED(lynx_snapshot_restore(target, mutant, snapshot_size) == LYNX_OK,
                "suzy.snapshot_refusal.overlap-cpu-control-is-valid");
    CHECK_EQ_U64(lynx_snapshot_restore(target, snapshot, snapshot_size), LYNX_OK);
    memcpy(mutant, caller_before, snapshot_size);
    memcpy(machine_before, target, sizeof *target);
    const lynx_status cpu_overlap_status = lynx_snapshot_restore(
        target, mutant, snapshot_size);
    CHECK_NAMED(cpu_overlap_status == LYNX_ERR_SNAPSHOT_INVALID &&
                memcmp(machine_before, target, sizeof *target) == 0 &&
                memcmp(caller_before, mutant, snapshot_size) == 0,
                "suzy.snapshot_refusal.cpu-grant-overlap-atomic");
    CHECK_EQ_U64(lynx_snapshot_restore(target, snapshot, snapshot_size), LYNX_OK);

    free(machine_before);
    free(caller_before);
    free(mutant);
}

static void run_suzy_scaled_sprite_work(uint32_t profile)
{
    static const uint8_t rows[] = {
        0x04u, 0x12u, 0x34u, 0x56u, /* 3-byte row, next offset wraps to $0002 */
        0x02u, 0x78u,               /* 1-byte row */
        0x00u
    };
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine source = load_scaled_sprite_guest(
        profile, 0x0200u, 0x0300u, rows, sizeof rows);
    if (source.machine == NULL) {
        destroy_live_machine(&source);
        test_timing_policy = previous_policy;
        return;
    }

    bool found_scaled_grant = false;
    for (uint32_t step = 0u; step < 5000u && !found_scaled_grant; step++) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(source.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 1u);
        found_scaled_grant = source.machine->sprite.busy != 0u &&
            source.machine->sprite.phase == 4u &&
            source.machine->sprite.grant_kind == 2u &&
            source.machine->sprite.row == 1u &&
            source.machine->sprite.source == 0x0002u;
    }
    CHECK_NAMED(found_scaled_grant,
                "suzy.tracer.scaled-literal-row-prices-wrapped-raw-ram-work");
    if (found_scaled_grant) {
        CHECK_NAMED(scaled_sleep_row_checkpoint(source.machine),
                    "suzy.tracer.sleeping-scaled-row-grant-is-reachable");
        CHECK_NAMED(source.machine->sprite.scb_length == 15u &&
                    source.machine->sprite.horizontal_scale == 0x0200u &&
                    source.machine->sprite.vertical_scale == 0x0300u,
                    "suzy.tracer.variable-scb-loads-8.8-size-fields");
        CHECK_NAMED(source.machine->sprite.grant_release_tick ==
                        source.machine->sprite.grant_start_tick + 1u &&
                    source.machine->sprite.stretch_accumulator > 0 &&
                    source.machine->sprite.chain_counter <=
                        LYNX__SUZY_SPRITE_STEP_LIMIT,
                    "suzy.tracer.scaled-column-has-positive-bounded-price");

        size_t snapshot_size = 0u;
        CHECK_EQ_U64(lynx_snapshot_size(source.machine, &snapshot_size), LYNX_OK);
        uint8_t *snapshot = malloc(snapshot_size);
        CHECK(snapshot != NULL);
        if (snapshot != NULL) {
            size_t written = 0u;
            CHECK_EQ_U64(lynx_snapshot_save(source.machine, snapshot, snapshot_size,
                                            &written), LYNX_OK);
            CHECK_EQ_U64(written, snapshot_size);

            /* A watched launch is a host-only observation. Catch it through the
               public write-watch seam, then bring the guest to the same sleeping,
               in-flight row tick as the checkpoint above. */
            suzy_live_machine watched = load_scaled_sprite_guest(
                profile, 0x0200u, 0x0300u, rows, sizeof rows);
            if (watched.machine != NULL) {
                CHECK_EQ_U64(lynx_watch_configure(watched.machine, 0xFC91u, 1u), LYNX_OK);
                bool watch_hit = false;
                for (uint32_t step = 0u; step < 5000u && !watch_hit; step++) {
                    uint64_t one_tick = 0u;
                    lynx_stop_reason watch_stop = LYNX_STOP_UNAVAILABLE;
                    CHECK_EQ_U64(lynx_advance(watched.machine, 1u, &one_tick,
                                              &watch_stop), LYNX_OK);
                    CHECK_EQ_U64(one_tick, 1u);
                    if (watch_stop == LYNX_STOP_WATCH) {
                        lynx_watch_event event;
                        memset(&event, 0, sizeof event);
                        CHECK_EQ_U64(lynx_watch_get(watched.machine, &event), LYNX_OK);
                        CHECK_EQ_U64(event.hit, 1u);
                        CHECK_EQ_U64(event.address, 0xFC91u);
                        watch_hit = true;
                    } else {
                        CHECK_EQ_U64(watch_stop, LYNX_STOP_BUDGET);
                    }
                }
                CHECK_NAMED(watch_hit, "suzy.tracer.snapshot-watch-observes-launch-write");
                CHECK_EQ_U64(lynx_watch_clear(watched.machine), LYNX_OK);
                while (watched.machine->guest_ticks < source.machine->guest_ticks) {
                    uint64_t one_tick = 0u;
                    lynx_stop_reason watch_stop = LYNX_STOP_UNAVAILABLE;
                    CHECK_EQ_U64(lynx_advance(watched.machine, 1u, &one_tick,
                                              &watch_stop), LYNX_OK);
                    CHECK_EQ_U64(watch_stop, LYNX_STOP_BUDGET);
                    CHECK_EQ_U64(one_tick, 1u);
                }
                CHECK_EQ_U64(watched.machine->guest_ticks, source.machine->guest_ticks);
                CHECK_NAMED(scaled_sleep_row_checkpoint(watched.machine),
                            "suzy.tracer.watched-path-reaches-common-row-tick");
                compare_public_snapshot_observations(
                    source.machine, watched.machine,
                    "suzy.tracer.watched-and-unwatched-common-tick");
            }

            suzy_live_machine restored = load_scaled_sprite_guest(
                profile, 0x0200u, 0x0300u, rows, sizeof rows);
            if (restored.machine != NULL) {
                CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot,
                                                   snapshot_size), LYNX_OK);
                CHECK_NAMED(scaled_sleep_row_checkpoint(restored.machine),
                            "suzy.tracer.restore-keeps-sleeping-row-grant");
                CHECK_EQ_U64(restored.machine->sprite.grant_kind,
                             source.machine->sprite.grant_kind);
                CHECK_EQ_U64(restored.machine->sprite.grant_addr,
                             source.machine->sprite.grant_addr);
                CHECK_EQ_U64(restored.machine->sprite.grant_start_tick,
                             source.machine->sprite.grant_start_tick);
                CHECK_EQ_U64(restored.machine->sprite.grant_release_tick,
                             source.machine->sprite.grant_release_tick);
                compare_public_snapshot_observations(
                    source.machine, restored.machine,
                    "suzy.tracer.restored-and-source-common-checkpoint");
                exercise_suzy_snapshot_malformations(snapshot, snapshot_size,
                                                     restored.machine, profile);

                /* Repeat the restore through fresh storage so the saved record is
                   independently reusable and never depends on prior application. */
                suzy_live_machine repeated = load_scaled_sprite_guest(
                    profile, 0x0200u, 0x0300u, rows, sizeof rows);
                if (repeated.machine != NULL) {
                    CHECK_EQ_U64(lynx_snapshot_restore(repeated.machine, snapshot,
                                                       snapshot_size), LYNX_OK);
                    compare_public_snapshot_observations(
                        restored.machine, repeated.machine,
                        "suzy.tracer.repeated-fresh-restore-equals-first");
                }

                uint64_t source_consumed = 0u;
                uint64_t restored_consumed = 0u;
                lynx_stop_reason source_stop = LYNX_STOP_UNAVAILABLE;
                lynx_stop_reason restored_stop = LYNX_STOP_UNAVAILABLE;
                CHECK_EQ_U64(lynx_advance(source.machine, 2000u, &source_consumed,
                                          &source_stop), LYNX_OK);
                static const uint8_t slice_sizes[] = {1u, 3u, 2u, 7u, 1u, 5u};
                uint64_t remaining = 2000u;
                size_t slice_index = 0u;
                while (remaining != 0u) {
                    uint64_t chunk = slice_sizes[slice_index++ %
                        (sizeof slice_sizes / sizeof slice_sizes[0])];
                    if (chunk > remaining) chunk = remaining;
                    CHECK_EQ_U64(lynx_advance(restored.machine, chunk,
                                              &restored_consumed, &restored_stop), LYNX_OK);
                    CHECK_EQ_U64(restored_stop, LYNX_STOP_BUDGET);
                    CHECK_EQ_U64(restored_consumed, chunk);
                    remaining -= restored_consumed;
                }
                CHECK_EQ_U64(source_stop, LYNX_STOP_BUDGET);
                CHECK_EQ_U64(source_consumed, 2000u);
                CHECK_EQ_U64(restored.machine->sprite.busy, 0u);
                CHECK_EQ_U64(source.machine->sprite.busy, 0u);
                CHECK_NAMED(source.machine->sprite.busy == 0u &&
                            source.machine->sprite.done_pending == 1u &&
                            source.machine->sprite.chain_counter == 66u,
                            "suzy.tracer.two-scaled-rows-complete-with-priced-work");
                uint8_t source_digest[32], restored_digest[32];
                CHECK_EQ_U64(lynx_state_digest(source.machine, source_digest), LYNX_OK);
                CHECK_EQ_U64(lynx_state_digest(restored.machine, restored_digest), LYNX_OK);
                CHECK_NAMED(memcmp(source_digest, restored_digest,
                                   sizeof source_digest) == 0,
                            "suzy.tracer.scaled-work-snapshot-and-slicing-match");
                CHECK_EQ_U64(source.machine->sprite.chain_counter,
                             restored.machine->sprite.chain_counter);
                CHECK_EQ_U64(source.machine->sprite.row, restored.machine->sprite.row);
                CHECK_EQ_U64(source.machine->sprite.source, restored.machine->sprite.source);
                compare_public_snapshot_observations(
                    source.machine, restored.machine,
                    "suzy.tracer.continuous-and-sliced-common-completion");
                CHECK_NAMED(source.machine->ram[0x9000u] == 0u &&
                            restored.machine->ram[0x9000u] == 0u,
                            "suzy.tracer.scaled-work-does-not-paint-video");

                uint8_t *malformed = malloc(snapshot_size);
                CHECK(malformed != NULL);
                if (malformed != NULL) {
                    uint8_t before_digest[32], after_digest[32];
                    const size_t sprite_record = LYNX__SNAPSHOT_HEADER_LEN +
                                                 LYNX__SNAPSHOT_SUZY_OFFSET;
                    memcpy(malformed, snapshot, snapshot_size);
                    memset(malformed + sprite_record + 72u, 0xFF, 4u);
                    rehash_snapshot_payload(malformed);
                    CHECK_EQ_U64(lynx_state_digest(restored.machine, before_digest), LYNX_OK);
                    CHECK_NAMED(lynx_snapshot_restore(restored.machine, malformed,
                                                       snapshot_size) ==
                                    LYNX_ERR_SNAPSHOT_INVALID,
                                "suzy.tracer.snapshot-rejects-negative-scaled-work");
                    CHECK_EQ_U64(lynx_state_digest(restored.machine, after_digest), LYNX_OK);
                    CHECK_NAMED(memcmp(before_digest, after_digest,
                                       sizeof before_digest) == 0,
                                "suzy.tracer.snapshot-scaled-work-refusal-is-atomic");

                    memcpy(malformed, snapshot, snapshot_size);
                    malformed[sprite_record + 168u] = 0x01u;
                    malformed[sprite_record + 169u] = 0x01u;
                    rehash_snapshot_payload(malformed);
                    CHECK_EQ_U64(lynx_state_digest(restored.machine, before_digest), LYNX_OK);
                    CHECK_NAMED(lynx_snapshot_restore(restored.machine, malformed,
                                                       snapshot_size) ==
                                    LYNX_ERR_SNAPSHOT_INVALID,
                                "suzy.tracer.snapshot-rejects-out-of-range-unsigned-repeat");
                    CHECK_EQ_U64(lynx_state_digest(restored.machine, after_digest), LYNX_OK);
                    CHECK_NAMED(memcmp(before_digest, after_digest,
                                       sizeof before_digest) == 0,
                                "suzy.tracer.snapshot-unsigned-refusal-is-atomic");
                    free(malformed);
                }
                destroy_live_machine(&repeated);
                destroy_live_machine(&restored);
            }
            destroy_live_machine(&watched);
            free(snapshot);
        }
    }
    destroy_live_machine(&source);

    static const uint8_t partial_bpp_row[] = {0x02u, 0xFFu, 0x00u};
    suzy_live_machine partial = load_scaled_sprite_guest(
        profile, 0x0100u, 0x0100u, partial_bpp_row, sizeof partial_bpp_row);
    if (partial.machine != NULL) {
        partial.machine->ram[0xFCF0u] = 0x80u; /* three bits per literal pixel */
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(partial.machine, 1000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 1000u);
        CHECK_NAMED(partial.machine->sprite.busy == 0u &&
                    partial.machine->sprite.done_pending == 1u &&
                    partial.machine->sprite.chain_counter == 20u,
                    "suzy.tracer.literal-stop-bit-pens-count-for-scaled-work");
    }
    destroy_live_machine(&partial);

    static const uint8_t packed_row[] = {0x03u, 0x0Du, 0x00u, 0x00u};
    suzy_live_machine packed = load_scaled_sprite_guest(
        profile, 0x0200u, 0x0300u, packed_row, sizeof packed_row);
    if (packed.machine != NULL) {
        packed.machine->ram[0xFCF1u] = 0x18u; /* packed mode, reload H/V, reuse palette */
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(packed.machine, 2000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 2000u);
        CHECK_NAMED(packed.machine->sprite.busy == 0u &&
                    packed.machine->sprite.done_pending == 1u &&
                    packed.machine->sprite.chain_counter == 35u,
                    "suzy.tracer.packed-run-count-adds-priced-scaled-columns");
    }
    destroy_live_machine(&packed);

    static const uint8_t end_only[] = {0u};
    suzy_live_machine skipped = load_scaled_sprite_guest(
        profile, 0x0200u, 0x0300u, end_only, sizeof end_only);
    if (skipped.machine != NULL) {
        const uint8_t second_scb[15] = {
            0xC0u, 0x98u, 0x20u, 0u, 0u,
            0x00u, 0x04u, 0u, 0u, 0u, 0u,
            0x00u, 0x01u, 0x00u, 0x01u
        };
        skipped.machine->ram[0xFCF0u] = 0xC4u; /* collidable mode, skipped SCB */
        skipped.machine->ram[0xFCF1u] = 0x9Cu; /* next pointer at $FD00 */
        skipped.machine->ram[0xFCF2u] = 0x03u;
        skipped.machine->ram[0xFCF3u] = 0x00u;
        skipped.machine->ram[0xFCF4u] = 0xFDu;
        memcpy(skipped.machine->ram + 0xFD00u, second_scb, sizeof second_scb);
        skipped.machine->ram[0x0400u] = 0u;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(skipped.machine, 2000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 2000u);
        CHECK_NAMED(skipped.machine->sprite.busy == 0u &&
                    skipped.machine->sprite.done_pending == 1u &&
                    skipped.machine->sprite.chain_counter == 21u,
                    "suzy.tracer.skipped-scb-stages-five-byte-prefix-and-follows-next");
        CHECK_NAMED(skipped.machine->ram[0xFCF0u] == 0xC4u,
                    "sprite.bounds.skipped-collidable-scb-does-not-deposit");
    }
    destroy_live_machine(&skipped);

    uint8_t maximum_row[256] = {0u};
    maximum_row[0] = 0xFFu; /* 254 source bytes, then the next offset */
    memset(maximum_row + 1u, 0x55, 254u);
    maximum_row[255] = 0u;
    suzy_live_machine longest = load_scaled_sprite_guest(
        profile, 0u, 0u, maximum_row, sizeof maximum_row);
    if (longest.machine != NULL) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(longest.machine, 4000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 4000u);
        CHECK_NAMED(longest.machine->sprite.busy == 0u &&
                    longest.machine->sprite.done_pending == 1u &&
                    longest.machine->sprite.chain_counter == 271u,
                    "suzy.tracer.maximum-254-byte-row-terminates-after-raw-wrap");
    }
    destroy_live_machine(&longest);

    suzy_live_machine cyclic = load_scaled_sprite_guest(
        profile, 0x0100u, 0x0100u, end_only, sizeof end_only);
    if (cyclic.machine != NULL) {
        cyclic.machine->ram[0xFCF3u] = 0xF0u;
        cyclic.machine->ram[0xFCF4u] = 0xFCu;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(cyclic.machine, 250000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 250000u);
        CHECK_NAMED(cyclic.machine->sprite.busy == 0u &&
                    cyclic.machine->sprite.done_pending == 1u &&
                    cyclic.machine->sprite.chain_counter ==
                        LYNX__SUZY_SPRITE_STEP_LIMIT,
                    "suzy.tracer.cyclic-scb-chain-stops-at-priced-step-bound");
    }
    destroy_live_machine(&cyclic);

    static const uint8_t maximal_scale_row[] = {0x02u, 0xA5u, 0u};
    suzy_live_machine maximal = load_scaled_sprite_guest(
        profile, UINT16_MAX, UINT16_MAX, maximal_scale_row,
        sizeof maximal_scale_row);
    if (maximal.machine != NULL) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(maximal.machine, 250000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 250000u);
        CHECK_NAMED(maximal.machine->sprite.busy == 0u &&
                    maximal.machine->sprite.done_pending == 1u &&
                    maximal.machine->sprite.chain_counter ==
                        LYNX__SUZY_SPRITE_STEP_LIMIT,
                    "suzy.tracer.maximal-8.8-scale-is-tick-bounded");
    }
    destroy_live_machine(&maximal);

    suzy_live_machine headroom = load_scaled_sprite_guest(
        profile, 0x0100u, 0x0100u, end_only, sizeof end_only);
    if (headroom.machine != NULL) {
        const uint64_t limit = UINT64_MAX - LYNX__TICK_HEADROOM;
        headroom.machine->guest_ticks = limit - 3u;
        headroom.machine->cpu_ready_at = 0u;
        headroom.machine->video.refresh_next_tick = UINT64_MAX;
        headroom.machine->sprite.busy = 1u;
        headroom.machine->sprite.bus_enabled = 1u;
        headroom.machine->sprite.cpu_sleeping = 1u;
        headroom.machine->sprite.phase = 4u;
        headroom.machine->sprite.scb = 0xFCF0u;
        headroom.machine->sprite.scb_length = 15u;
        headroom.machine->sprite.scb_staging[0] = 0xC0u;
        headroom.machine->sprite.scb_staging[1] = 0x98u;
        headroom.machine->sprite.source = 0x0100u;
        headroom.machine->sprite.row_end = 0x0100u;
        headroom.machine->sprite.row_source_length = 1u;
        headroom.machine->sprite.input_length = 1u;
        headroom.machine->sprite.input_cursor = 1u;
        headroom.machine->sprite.row_repeat_count = 1u;
        headroom.machine->sprite.stretch_accumulator = 4;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(headroom.machine, 100u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 3u);
        CHECK_NAMED(headroom.machine->guest_ticks == limit &&
                    headroom.machine->sprite.grant_kind == 2u &&
                    headroom.machine->sprite.grant_release_tick == limit &&
                    headroom.machine->sprite.chain_counter == 3u,
                    "suzy.tracer.scaled-column-grant-respects-terminal-tick-headroom");
    }
    destroy_live_machine(&headroom);
    test_timing_policy = previous_policy;
}

static void run_suzy_sprite_cpu_release(uint32_t profile)
{
    const suzy_write workload[] = {
        {0x0300u, 0xC0u}, {0x0301u, 0x88u}, {0x0302u, 0x20u},
        {0x0303u, 0x00u}, {0x0304u, 0x00u},
        {0x0305u, 0x10u}, {0x0306u, 0x03u},
        {0x0307u, 0x00u}, {0x0308u, 0x00u},
        {0x0309u, 0x00u}, {0x030Au, 0x00u},
        {0x0310u, 0x02u}, {0x0311u, 0xA5u}, {0x0312u, 0x00u},
        {0xFC10u, 0x00u}, {0xFC11u, 0x03u},
        {0xFC90u, 0x01u}, {0xFC91u, 0x01u}, {0xFD91u, 0x00u}
    };
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine live = load_guest_writes(
        profile, workload, sizeof workload / sizeof workload[0]);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        test_timing_policy = previous_policy;
        return;
    }

    bool found_read_grant = false;
    for (uint32_t step = 0u; step < 1000u && !found_read_grant; step++) {
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        found_read_grant = live.machine->sprite.grant_kind == 1u &&
            live.machine->sprite.grant_release_tick > live.machine->guest_ticks;
    }
    CHECK_NAMED(found_read_grant,
                "suzy.tracer.guest-start-reaches-inflight-raw-read");
    if (found_read_grant) {
        const uint64_t release = live.machine->sprite.grant_release_tick;
        const uint64_t before_release = release - live.machine->guest_ticks;
        const uint16_t request_before = live.machine->cpu.req_addr;
        live.machine->sprite.cpu_sleeping = 0u; /* model a wake with a request posted */
        live.machine->cpu_ready_at = live.machine->sprite.grant_start_tick;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, before_release - 1u,
                                  &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, before_release - 1u);
        CHECK_NAMED(live.machine->sprite.grant_kind == 1u &&
                    live.machine->cpu.req_addr == request_before,
                    "suzy.tracer.inflight-raw-grant-is-not-preempted");
        const uint64_t final_budget = release - live.machine->guest_ticks + 1u;
        CHECK_EQ_U64(lynx_advance(live.machine, final_budget, &consumed, &stop), LYNX_OK);
        CHECK_NAMED(live.machine->sprite.grant_kind == 0u &&
                    live.machine->cpu_ready_at > release,
                    "suzy.tracer.cpu-request-owns-next-release-boundary");
    }
    destroy_live_machine(&live);
    test_timing_policy = previous_policy;
}

static void run_suzy_video_refresh_sprite_order(uint32_t profile)
{
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    static const uint8_t end_only[] = {0u};
    suzy_live_machine live = load_scaled_sprite_guest(
        profile, 0u, 0u, end_only, sizeof end_only);
    if (live.machine != NULL) {
        lynx_machine *machine = live.machine;
        machine->video.dispctl = 0x0Du;
        machine->video.row_active = 1u;
        machine->video.dma_cursor = 0u;
        machine->video.dma_next_tick = 1u;
        machine->video.refresh_next_tick = 1u;
        machine->cpu_ready_at = 1u;
        machine->sprite.busy = 1u;
        machine->sprite.bus_enabled = 1u;
        machine->sprite.cpu_sleeping = 1u;
        machine->sprite.phase = 1u;
        machine->sprite.scb = 0x0300u;
        machine->sprite.scb_length = 11u;
        machine->ram[0x0300u] = 0xC0u;
        machine->ram[0x0301u] = 0x88u;
        machine->ram[0x0305u] = 0x10u;
        machine->ram[0x0306u] = 0x03u;
        machine->ram[0x0310u] = 0u;

        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(machine, 47u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 47u);
        CHECK_NAMED(machine->video.dma_busy_until == 41u &&
                    machine->video.refresh_busy_until == 46u &&
                    machine->sprite.grant_kind == 1u &&
                    machine->sprite.grant_start_tick == 46u &&
                    machine->cpu_ready_at <= machine->guest_ticks,
                    "suzy.tracer.video-then-refresh-release-before-sprite");

    }
    destroy_live_machine(&live);
    test_timing_policy = previous_policy;
}

static void run_suzy_packed_padding_restore(uint32_t profile)
{
    /* An early end marker leaves one declared padding byte to drain. */
    const uint8_t rows[] = {3u, 0u, 0xFFu, 0u};
    suzy_live_machine live =
        load_scaled_sprite_guest(profile, 0x0100u, 0x0100u, rows, sizeof rows);
    suzy_live_machine restored =
        load_scaled_sprite_guest(profile, 0x0100u, 0x0100u, rows, sizeof rows);
    if (live.machine == NULL || restored.machine == NULL) {
        CHECK(false);
        goto cleanup;
    }
    live.machine->ram[0xFCF1u] = 0x18u;
    for (unsigned step = 0u; step < 1000u && live.machine->sprite.row_end_seen == 0u; step++) {
        run_to_budget(&live, 1u);
    }
    lynx__sprite_state *sprite = &live.machine->sprite;
    const bool in_flight = sprite->row_end_seen == 1u && sprite->grant_kind == 1u &&
                           sprite->grant_release_tick >= live.machine->guest_ticks;
    CHECK_NAMED(in_flight && sprite->input_cursor == 1u && sprite->input_length == 2u,
                "suzy.snapshot-tracer.packed-marker-precedes-padding");
    if (!in_flight) goto cleanup;

    /* A waking CPU gets the bus at the read release before the next sprite
       fetch. That leaves a reachable row-data state with no sprite grant. */
    sprite->cpu_sleeping = 0u;
    run_to_budget(&live, sprite->grant_release_tick - live.machine->guest_ticks + 1u);
    CHECK_NAMED(sprite->grant_kind == 0u && sprite->row_end_seen == 1u,
                "suzy.snapshot-tracer.packed-padding-waits-between-grants");
    size_t size = 0u;
    uint8_t *snapshot = save_snapshot_blob(live.machine, &size);
    if (snapshot != NULL) {
        CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, size), LYNX_OK);
        compare_public_snapshot_observations(live.machine, restored.machine,
                                             "suzy.snapshot-tracer.packed-padding-restores");

        /* A pending packed fetch can retain at most four header bits. */
        const size_t offset = LYNX__SNAPSHOT_HEADER_LEN + LYNX__SNAPSHOT_SUZY_OFFSET;
        snapshot[offset + 174u] = 0u; /* row_end_seen */
        snapshot[offset + 15u] = 5u;  /* one bit too many for row-data refill */
        rehash_snapshot_payload(snapshot);
        CHECK_NAMED(lynx_snapshot_restore(restored.machine, snapshot, size) ==
                    LYNX_ERR_SNAPSHOT_INVALID, "suzy.snapshot-tracer.packed-refill-bit-bound");
        compare_public_snapshot_observations(live.machine, restored.machine,
                                             "suzy.snapshot-tracer.packed-refill-refusal-atomic");
        free(snapshot);

        sprite->cpu_sleeping = 1u;
        restored.machine->sprite.cpu_sleeping = 1u;
        run_to_budget(&live, 1000u);
        run_to_budget(&restored, 1000u);
        CHECK_NAMED(sprite->done_pending == 1u && sprite->input_cursor == 0u,
                    "suzy.snapshot-tracer.packed-padding-drains-to-done");
        compare_public_snapshot_observations(live.machine, restored.machine,
                                             "suzy.snapshot-tracer.packed-padding-resumes");
    }

cleanup:
    destroy_live_machine(&restored);
    destroy_live_machine(&live);
}

static int case_snapshot_tracer(void)
{
    run_snapshot_profile(LYNX_PROFILE_LYNX1);
    run_snapshot_profile(LYNX_PROFILE_LYNX2);
    run_suzy_snapshot_field_sensitivity(LYNX_PROFILE_LYNX1);
    run_suzy_snapshot_field_sensitivity(LYNX_PROFILE_LYNX2);
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    run_suzy_packed_padding_restore(LYNX_PROFILE_LYNX1);
    run_suzy_packed_padding_restore(LYNX_PROFILE_LYNX2);
    test_timing_policy = previous_policy;
    return check_failures == 0 ? 0 : 1;
}

static void run_unsigned_vector(uint32_t profile, uint16_t cd, uint16_t ab)
{
    const suzy_write writes[] = {
        {0xFC92u, 0x00u}, {0xFC52u, (uint8_t)cd},
        {0xFC53u, (uint8_t)(cd >> 8)}, {0xFC54u, (uint8_t)ab},
        {0xFC55u, (uint8_t)(ab >> 8)}
    };
    suzy_live_machine live = run_guest_writes(profile, writes,
                                               sizeof writes / sizeof writes[0]);
    if (live.machine != NULL) {
        const uint32_t expected = (uint32_t)((uint64_t)cd * (uint64_t)ab);
        expect_u32_bytes(live.machine, 0xFC60u, expected,
                         "suzy.arithmetic unsigned product matches uint64 model");
    }
    destroy_live_machine(&live);
}

static void run_signed_vectors(uint32_t profile)
{
    const suzy_write negative[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine live = run_guest_writes(profile, negative,
                                               sizeof negative / sizeof negative[0]);
    if (live.machine != NULL) {
        expect_u32_bytes(live.machine, 0xFC60u, UINT32_C(0xFFFFFFF1),
                         "suzy.arithmetic signed FFFD times 5 is FFFFFFF1");
        CHECK((read_sprsys(live.machine) & 0x24u) == 0x24u);
    }
    destroy_live_machine(&live);

    const suzy_write stale_sign[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u},
        {0xFC52u, 0x05u}, {0xFC54u, 0x03u}, {0xFC55u, 0x00u}
    };
    live = run_guest_writes(profile, stale_sign,
                            sizeof stale_sign / sizeof stale_sign[0]);
    if (live.machine != NULL) {
        expect_u32_bytes(live.machine, 0xFC60u, UINT32_C(0xFFFFFFF1),
                         "suzy.arithmetic low write preserves stale CD sign latch");
    }
    destroy_live_machine(&live);

    const suzy_write signed_8000[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0x00u}, {0xFC53u, 0x80u},
        {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
    };
    live = run_guest_writes(profile, signed_8000,
                            sizeof signed_8000 / sizeof signed_8000[0]);
    if (live.machine != NULL) {
        expect_u32_bytes(live.machine, 0xFC60u, UINT32_C(0x00010000),
                         "suzy.arithmetic signed 8000 remains positive");
        CHECK((read_sprsys(live.machine) & 0x24u) == 0x04u);
    }
    destroy_live_machine(&live);
}

static int case_arithmetic(void)
{
    static const uint16_t edges[] = {0u, 1u, 0xFFFFu, 0x8000u};
    for (uint32_t profile = LYNX_PROFILE_LYNX1; profile <= LYNX_PROFILE_LYNX2; profile++) {
        for (size_t i = 0u; i < sizeof edges / sizeof edges[0]; i++) {
            run_unsigned_vector(profile, edges[i], edges[(i + 1u) % 4u]);
        }
        uint32_t seed = UINT32_C(0x6D2B79F5);
        for (uint32_t i = 0u; i < 12u; i++) {
            seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
            const uint16_t cd = (uint16_t)(seed >> 16);
            seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
            const uint16_t ab = (uint16_t)(seed >> 16);
            run_unsigned_vector(profile, cd, ab);
        }
        run_signed_vectors(profile);
    }
    return check_failures == 0 ? 0 : 1;
}

static int case_flags(void)
{
    for (uint32_t profile = LYNX_PROFILE_LYNX1; profile <= LYNX_PROFILE_LYNX2; profile++) {
        const suzy_write accumulate[] = {
            {0xFC6Cu, 0xF0u}, {0xFC6Du, 0xFFu},
            {0xFC6Eu, 0xFFu}, {0xFC6Fu, 0xFFu},
            {0xFC92u, 0x40u}, {0xFC52u, 0x10u}, {0xFC53u, 0x00u},
            {0xFC54u, 0x10u}, {0xFC55u, 0x00u}
        };
        suzy_live_machine live = run_guest_writes(profile, accumulate,
                                                   sizeof accumulate / sizeof accumulate[0]);
        if (live.machine != NULL) {
            expect_u32_bytes(live.machine, 0xFC60u, UINT32_C(0x00000100),
                             "suzy.flags accumulator multiply product");
            expect_u32_bytes(live.machine, 0xFC6Cu, UINT32_C(0x000000F0),
                             "suzy.flags accumulator wraps low32");
            CHECK((read_sprsys(live.machine) & 0x64u) == 0x64u);
        }
        destroy_live_machine(&live);

        const suzy_write clear_warning[] = {
            {0xFC6Cu, 0xF0u}, {0xFC6Du, 0xFFu},
            {0xFC6Eu, 0xFFu}, {0xFC6Fu, 0xFFu},
            {0xFC92u, 0x40u}, {0xFC52u, 0x10u}, {0xFC53u, 0x00u},
            {0xFC54u, 0x10u}, {0xFC55u, 0x00u}, {0xFC6Cu, 0x00u}
        };
        live = run_guest_writes(profile, clear_warning,
                                sizeof clear_warning / sizeof clear_warning[0]);
        if (live.machine != NULL) CHECK((read_sprsys(live.machine) & 0x64u) == 0x24u);
        destroy_live_machine(&live);

        const suzy_write negative_zero[] = {
            {0xFC92u, 0x80u}, {0xFC52u, 0x00u}, {0xFC53u, 0x00u},
            {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
        };
        live = run_guest_writes(profile, negative_zero,
                                sizeof negative_zero / sizeof negative_zero[0]);
        if (live.machine != NULL) {
            expect_u32_bytes(live.machine, 0xFC60u, 0u,
                             "suzy.flags negative zero does not set negation carry");
            CHECK((read_sprsys(live.machine) & 0x24u) == 0x04u);
        }
        destroy_live_machine(&live);

        const suzy_write signed_accumulate[] = {
            {0xFC92u, 0xC0u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
            {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
        };
        live = run_guest_writes(profile, signed_accumulate,
                                sizeof signed_accumulate / sizeof signed_accumulate[0]);
        if (live.machine != NULL) {
            expect_u32_bytes(live.machine, 0xFC60u, UINT32_C(0xFFFFFFF1),
                             "suzy.flags signed product remains two-complement");
            expect_u32_bytes(live.machine, 0xFC6Cu, UINT32_C(0xFFFFFFF1),
                             "suzy.flags signed accumulation uses low32 sum");
            CHECK((read_sprsys(live.machine) & 0x64u) == 0x04u);
        }
        destroy_live_machine(&live);

        const suzy_write divide_remainder[] = {
            {0xFC92u, 0xC0u}, {0xFC56u, 0x0Au}, {0xFC57u, 0x00u},
            {0xFC60u, 0x00u}, {0xFC61u, 0x00u}, {0xFC62u, 0x01u},
            {0xFC63u, 0x00u}
        };
        live = run_guest_writes(profile, divide_remainder,
                                sizeof divide_remainder / sizeof divide_remainder[0]);
        if (live.machine != NULL) {
            expect_u32_bytes(live.machine, 0xFC52u, UINT32_C(0x00001999),
                             "suzy.arithmetic division quotient");
            expect_u32_bytes(live.machine, 0xFC6Cu, 6u,
                             "suzy.arithmetic selected remainder policy");
            CHECK((read_sprsys(live.machine) & 0x64u) == 0x24u);
        }
        destroy_live_machine(&live);

        const suzy_write divide_exact[] = {
            {0xFC92u, 0x00u}, {0xFC56u, 0xFFu}, {0xFC57u, 0x00u},
            {0xFC60u, 0xFFu}, {0xFC61u, 0xFFu}, {0xFC62u, 0x00u},
            {0xFC63u, 0x00u}
        };
        live = run_guest_writes(profile, divide_exact,
                                sizeof divide_exact / sizeof divide_exact[0]);
        if (live.machine != NULL) {
            expect_u32_bytes(live.machine, 0xFC52u, UINT32_C(0x00000101),
                             "suzy.arithmetic exact division quotient");
            expect_u32_bytes(live.machine, 0xFC6Cu, 0u,
                             "suzy.arithmetic exact division remainder");
            CHECK((read_sprsys(live.machine) & 0x64u) == 0x04u);
        }
        destroy_live_machine(&live);

        const suzy_write divide_zero[] = {
            {0xFC56u, 0x00u}, {0xFC57u, 0x00u},
            {0xFC60u, 0x34u}, {0xFC61u, 0x12u}, {0xFC62u, 0x00u},
            {0xFC63u, 0x00u}
        };
        live = run_guest_writes(profile, divide_zero,
                                sizeof divide_zero / sizeof divide_zero[0]);
        if (live.machine != NULL) {
            expect_u32_bytes(live.machine, 0xFC52u, UINT32_MAX,
                             "suzy.arithmetic divide by zero quotient");
            expect_u32_bytes(live.machine, 0xFC6Cu, 0u,
                             "suzy.arithmetic divide by zero remainder policy");
            CHECK((read_sprsys(live.machine) & 0x64u) == 0x64u);
        }
        destroy_live_machine(&live);
    }
    return check_failures == 0 ? 0 : 1;
}

static void run_register_refusal(uint32_t profile, uint16_t address)
{
    enum { LOAD_ADDRESS = 0x0200u };
    const suzy_write write = {address, 0xA5u};
    uint8_t program[64];
    uint8_t object[128];
    const size_t program_len = make_guest_writes(program, LOAD_ADDRESS, &write, 1u, true);
    const size_t object_len = make_program_object(object, sizeof object, program,
                                                   program_len, LOAD_ADDRESS);
    void *allocation = NULL;
    lynx_machine *machine = make_machine(profile, &allocation);
    if (machine == NULL) {
        free(allocation);
        return;
    }
    CHECK_EQ_U64(lynx_load_bll(machine, object, object_len), LYNX_OK);
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    CHECK_EQ_U64(lynx_advance(machine, 2000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_UNAVAILABLE);
    uint8_t actual = 0u;
    CHECK_EQ_U64(lynx_read_memory(machine, address, &actual, 1u), LYNX_OK);
    CHECK_EQ_HEX(actual, 0u);
    CHECK_EQ_U64(lynx_read_cpu_memory(machine, address, &actual, 1u), LYNX_ERR_UNAVAILABLE);
    lynx_machine_deinit(machine);
    free(allocation);
}

static int case_registers(void)
{
    for (uint32_t profile = LYNX_PROFILE_LYNX1; profile <= LYNX_PROFILE_LYNX2; profile++) {
        suzy_write writes[48];
        uint8_t expected[48];
        for (uint8_t i = 0u; i < 48u; i++) {
            expected[i] = (uint8_t)(i * 13u + 0x37u);
            writes[i].addr = (uint16_t)(0xFC00u + i);
            writes[i].value = expected[i];
        }
        suzy_live_machine live = run_guest_writes(profile, writes, 48u);
        if (live.machine != NULL) {
            uint8_t actual[48];
            peek_bytes(live.machine, 0xFC40u, actual, sizeof actual);
            CHECK(memcmp(actual, expected, sizeof actual) == 0);
        }
        destroy_live_machine(&live);

        const suzy_write mirror_writes[] = {
            {0xFC40u, 0xA1u}, {0xFC42u, 0xB2u}, {0xFC50u, 0xC3u},
            {0xFC58u, 0xD4u}, {0xFC64u, 0xE5u}, {0xFC68u, 0xF6u},
            {0xFC13u, 0xFFu}, {0xFC15u, 0x55u}, {0xFC23u, 0xAAu}
        };
        live = run_guest_writes(profile, mirror_writes,
                                sizeof mirror_writes / sizeof mirror_writes[0]);
        if (live.machine != NULL) {
            const uint16_t base_addrs[] = {0xFC00u, 0xFC02u, 0xFC10u};
            const uint8_t expected_values[] = {0xA1u, 0xB2u, 0xC3u};
            for (size_t i = 0u; i < sizeof base_addrs / sizeof base_addrs[0]; i++) {
                uint8_t actual = 0u;
                peek_bytes(live.machine, base_addrs[i], &actual, 1u);
                CHECK_EQ_HEX(actual, expected_values[i]);
            }
            const uint16_t math_addrs[] = {0xFC53u, 0xFC55u, 0xFC63u};
            const uint8_t math_values[] = {0xFFu, 0x55u, 0xAAu};
            for (size_t i = 0u; i < sizeof math_addrs / sizeof math_addrs[0]; i++) {
                uint8_t actual = 0u;
                peek_bytes(live.machine, math_addrs[i], &actual, 1u);
                CHECK_EQ_HEX(actual, math_values[i]);
            }
            CHECK((read_sprsys(live.machine) & 0x80u) == 0u);
        }
        destroy_live_machine(&live);
        run_register_refusal(profile, 0xFC30u);
        run_register_refusal(profile, 0xFC70u);
    }
    return check_failures == 0 ? 0 : 1;
}

static size_t make_status_poll_program(uint8_t *program, uint16_t load_addr,
                                       const suzy_write *writes, size_t write_count)
{
    size_t length = 0u;
    append(program, &length, 0x78u); /* SEI */
    for (size_t i = 0u; i < write_count; i++) {
        (void)emit_write(program, &length, writes[i].addr, writes[i].value);
    }
    const uint16_t poll_addr = (uint16_t)(load_addr + (uint16_t)length);
    append(program, &length, 0xADu); append(program, &length, 0x92u); append(program, &length, 0xFCu);
    append(program, &length, 0x30u); append(program, &length, 0xFBu); /* BMI poll */
    append(program, &length, 0x8Du); append(program, &length, 0x00u); append(program, &length, 0x04u);
    const uint16_t done_addr = (uint16_t)(load_addr + (uint16_t)length);
    append(program, &length, 0x4Cu); append(program, &length, (uint8_t)done_addr);
    append(program, &length, (uint8_t)(done_addr >> 8));
    (void)poll_addr;
    return length;
}

/* The same status-poll guest with nop_count NOPs between the command write and the poll
   loop. The padding moves the first status read, and so every later one, across the cycle
   lattice around the completion deadline. Padding in front of the writes would not: it
   shifts the command write and its deadline by the same ticks. */
static size_t make_status_poll_program_padded(uint8_t *program, uint16_t load_addr,
                                              const suzy_write *writes, size_t write_count,
                                              uint32_t nop_count)
{
    size_t length = 0u;
    append(program, &length, 0x78u); /* SEI */
    for (size_t i = 0u; i < write_count; i++) {
        (void)emit_write(program, &length, writes[i].addr, writes[i].value);
    }
    for (uint32_t i = 0u; i < nop_count; i++) {
        append(program, &length, 0xEAu); /* NOP */
    }
    append(program, &length, 0xADu); append(program, &length, 0x92u); append(program, &length, 0xFCu);
    append(program, &length, 0x30u); append(program, &length, 0xFBu); /* BMI poll */
    append(program, &length, 0x8Du); append(program, &length, 0x00u); append(program, &length, 0x04u);
    const uint16_t done_addr = (uint16_t)(load_addr + (uint16_t)length);
    append(program, &length, 0x4Cu); append(program, &length, (uint8_t)done_addr);
    append(program, &length, (uint8_t)(done_addr >> 8)); /* JMP self */
    return length;
}

static bool start_watched_operation(lynx_machine *machine, uint16_t command,
                                    uint64_t *start_tick)
{
    CHECK_EQ_U64(lynx_watch_configure(machine, command, 1u), LYNX_OK);
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    CHECK_EQ_U64(lynx_advance(machine, 2000u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_WATCH);
    lynx_watch_event event;
    memset(&event, 0, sizeof event);
    CHECK_EQ_U64(lynx_watch_get(machine, &event), LYNX_OK);
    CHECK_EQ_HEX(event.address, command);
    CHECK_EQ_U64(event.hit, 1u);
    *start_tick = event.hit_tick;
    return stop == LYNX_STOP_WATCH && event.hit == 1u && event.address == command;
}

static void check_deadline_case(uint32_t profile, const suzy_write *writes,
                                size_t write_count, uint16_t command,
                                uint64_t duration, uint16_t result_address,
                                uint32_t result)
{
    suzy_live_machine live = load_guest_writes(profile, writes, write_count);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(live.machine, command, &start);
    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    const uint64_t deadline = start + duration;
    CHECK(deadline > now);
    if (deadline <= now) {
        destroy_live_machine(&live);
        return;
    }

    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(live.machine, 0u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, 0u);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK((read_sprsys(live.machine) & 0x80u) != 0u);

    const uint64_t to_before_deadline = deadline - 1u - now;
    CHECK_EQ_U64(lynx_advance(live.machine, to_before_deadline, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, to_before_deadline);
    CHECK((read_sprsys(live.machine) & 0x80u) != 0u);
    CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, 1u);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    CHECK_EQ_U64(now, deadline);
    CHECK((read_sprsys(live.machine) & 0x80u) != 0u);
    CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(consumed, 1u);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    CHECK_EQ_U64(now, deadline + 1u);
    CHECK((read_sprsys(live.machine) & 0x80u) == 0u);
    CHECK((read_sprsys(live.machine) & 0x04u) != 0u);
    expect_u32_bytes(live.machine, result_address, result,
                     "suzy.lifecycle event publishes exact result");
    destroy_live_machine(&live);
}

static bool control_wait_for_guest_write(lynx_machine *machine, uint16_t addr,
                                         uint8_t value, const char *assertion)
{
    CHECK_EQ_U64(lynx_watch_configure(machine, addr, 1u), LYNX_OK);
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    const lynx_status status = lynx_advance(machine, 1000000u, &consumed, &stop);
    if (status != LYNX_OK || stop != LYNX_STOP_WATCH) {
        fprintf(stderr, "suzy lifecycle failure: guest did not reach write $%04X (status=%u stop=%u)\n",
                (unsigned)addr, (unsigned)status, (unsigned)stop);
        CHECK_NAMED(false, assertion);
        return false;
    }
    lynx_watch_event event;
    memset(&event, 0, sizeof event);
    CHECK_EQ_U64(lynx_watch_get(machine, &event), LYNX_OK);
    const bool matched = event.hit == 1u && event.address == addr && event.value == value;
    CHECK_NAMED(matched, assertion);
    return matched;
}

static void run_suzy_control_transitions(uint32_t profile)
{
    static const suzy_write writes[] = {
        /* One literal SCB row and a terminal quadrant marker. */
        {0x0300u, 0x00u}, {0x0301u, 0x80u}, {0x0302u, 0x20u},
        {0x0303u, 0x00u}, {0x0304u, 0x00u},
        {0x0305u, 0x10u}, {0x0306u, 0x03u},
        {0x0307u, 0x00u}, {0x0308u, 0x00u},
        {0x0309u, 0x00u}, {0x030Au, 0x00u},
        {0x0310u, 0x02u}, {0x0311u, 0xA5u}, {0x0312u, 0x00u},
        {0xFC10u, 0x00u}, {0xFC11u, 0x03u},
        {0xFC83u, 0xF3u}, {0xFC92u, 0x20u},
        /* Launch first with the bus disabled, then start math before any grant. */
        {0xFC52u, 0x02u}, {0xFC53u, 0x00u}, {0xFC54u, 0x03u},
        {0xFC91u, 0x01u}, {0xFC55u, 0x00u}, {0x0400u, 0xA1u},
        {0xFC90u, 0x01u}, {0xFD91u, 0x00u}, {0x0401u, 0xA2u},
        /* Sticky done makes repeated sleep writes fall through immediately. */
        {0xFD91u, 0x00u}, {0x0402u, 0xA3u},
        {0xFD91u, 0x00u}, {0x0403u, 0xA4u},
        {0xFD90u, 0xA5u}, {0x0404u, 0xA5u},
        /* Idle sleep must also fall through. */
        {0xFD91u, 0x00u}, {0x0405u, 0xA6u},
        /* A bus-off launch stays busy but cannot sleep or make progress. */
        {0xFC90u, 0x00u}, {0xFC91u, 0x01u},
        {0xFD91u, 0x00u}, {0x0406u, 0xA7u},
        {0xFC90u, 0x01u}, {0xFD91u, 0x00u}, {0x0407u, 0xA8u}
    };

    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine live = load_guest_writes(profile, writes,
                                                sizeof writes / sizeof writes[0]);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        test_timing_policy = previous_policy;
        return;
    }

    static const uint16_t write_only[] = {
        0xFC83u, 0xFC90u, 0xFC91u, 0xFD90u, 0xFD91u
    };
    for (size_t i = 0u; i < sizeof write_only / sizeof write_only[0]; i++) {
        uint8_t value = 0xA5u;
        CHECK_EQ_U64(lynx_read_cpu_memory(live.machine, write_only[i], &value, 1u),
                     LYNX_ERR_UNAVAILABLE);
        CHECK_EQ_HEX(value, 0xA5u);
    }
    uint8_t status = 0u;
    CHECK_EQ_U64(lynx_read_cpu_memory(live.machine, 0xFC92u, &status, 1u), LYNX_OK);

    /* The math command is watched after SPRGO, so both busy states are seen
       before either operation completes. */
    const bool launch_seen = control_wait_for_guest_write(
        live.machine, 0xFC55u, 0x00u, "suzy.lifecycle.guest-launch-write");
    CHECK_EQ_U64(live.machine->sprite.sprinit, 0xF3u);
    CHECK_EQ_U64(live.machine->sprite.bus_enabled, 0u);
    CHECK_EQ_U64(live.machine->sprite.busy, 1u);
    CHECK_EQ_U64(live.machine->suzy.operation, 1u);
    CHECK_NAMED((read_sprsys(live.machine) & 0x81u) == 0x81u,
                "suzy.lifecycle.math-and-sprite-busy-are-independent");

    size_t snapshot_size = 0u;
    CHECK_EQ_U64(lynx_snapshot_size(live.machine, &snapshot_size), LYNX_OK);
    uint8_t *snapshot = malloc(snapshot_size);
    CHECK(snapshot != NULL);
    if (snapshot != NULL) {
        size_t written = 0u;
        CHECK_EQ_U64(lynx_snapshot_save(live.machine, snapshot, snapshot_size, &written),
                     LYNX_OK);
        CHECK_EQ_U64(written, snapshot_size);
        suzy_live_machine restored = load_guest_writes(
            profile, writes, sizeof writes / sizeof writes[0]);
        if (restored.machine != NULL) {
            CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size),
                         LYNX_OK);
            CHECK_NAMED(restored.machine->sprite.sprinit == 0xF3u &&
                        restored.machine->sprite.busy == 1u &&
                        restored.machine->sprite.bus_enabled == 0u &&
                        restored.machine->suzy.operation == 1u,
                        "suzy.lifecycle.v10-restores-launch-and-sprinit");
        }
        destroy_live_machine(&restored);
    }
    free(snapshot);

    const bool first_done = control_wait_for_guest_write(
        live.machine, 0x0401u, 0xA2u, "suzy.lifecycle.sleep-until-sprite-done");
    CHECK_NAMED(first_done && live.machine->sprite.busy == 0u &&
                live.machine->sprite.done_pending == 1u &&
                live.machine->sprite.bus_enabled == 1u &&
                live.machine->sprite.cpu_sleeping == 0u,
                "suzy.lifecycle.completion-wakes-and-latches-done");
    CHECK_NAMED(control_wait_for_guest_write(live.machine, 0x0402u, 0xA3u,
                                             "suzy.lifecycle.done-survives-first-resleep") &&
                live.machine->sprite.done_pending == 1u &&
                live.machine->sprite.cpu_sleeping == 0u,
                "suzy.lifecycle.done-survives-first-resleep");
    CHECK_NAMED(control_wait_for_guest_write(live.machine, 0x0403u, 0xA4u,
                                             "suzy.lifecycle.done-survives-second-resleep") &&
                live.machine->sprite.done_pending == 1u &&
                live.machine->sprite.cpu_sleeping == 0u,
                "suzy.lifecycle.done-survives-second-resleep");
    CHECK_NAMED(control_wait_for_guest_write(live.machine, 0x0404u, 0xA5u,
                                             "suzy.lifecycle.value-ignored-ack") &&
                live.machine->sprite.done_pending == 0u &&
                live.machine->sprite.bus_enabled == 1u &&
                live.machine->sprite.busy == 0u,
                "suzy.lifecycle.value-ignored-ack-clears-only-done");
    CHECK_NAMED(control_wait_for_guest_write(live.machine, 0x0405u, 0xA6u,
                                             "suzy.lifecycle.idle-sleep-does-not-yield") &&
                live.machine->sprite.cpu_sleeping == 0u,
                "suzy.lifecycle.idle-sleep-does-not-yield");
    CHECK_NAMED(control_wait_for_guest_write(live.machine, 0x0406u, 0xA7u,
                                             "suzy.lifecycle.bus-off-sleep-does-not-yield") &&
                live.machine->sprite.busy == 1u &&
                live.machine->sprite.bus_enabled == 0u &&
                live.machine->sprite.cpu_sleeping == 0u &&
                live.machine->sprite.grant_kind == 0u,
                "suzy.lifecycle.bus-off-sleep-does-not-yield");
    const uint32_t raw_before_peek = live.machine->sprite.chain_counter;
    const uint8_t sleep_before_peek = live.machine->sprite.cpu_sleeping;
    for (size_t i = 0u; i < sizeof write_only / sizeof write_only[0]; i++) {
        uint8_t value = 0xA5u;
        CHECK_EQ_U64(lynx_read_cpu_memory(live.machine, write_only[i], &value, 1u),
                     LYNX_ERR_UNAVAILABLE);
    }
    CHECK_NAMED(live.machine->sprite.chain_counter == raw_before_peek &&
                live.machine->sprite.cpu_sleeping == sleep_before_peek,
                "suzy.lifecycle.pure-peek-has-no-control-effects");
    CHECK_NAMED(control_wait_for_guest_write(live.machine, 0x0407u, 0xA8u,
                                             "suzy.lifecycle.bus-resume-completes") &&
                live.machine->sprite.busy == 0u &&
                live.machine->sprite.done_pending == 1u,
                "suzy.lifecycle.bus-resume-completes");
    CHECK(launch_seen);
    destroy_live_machine(&live);
    test_timing_policy = previous_policy;
}

static void run_suzy_irq_sleep_wake(uint32_t profile, bool masked)
{
    enum { LOAD_ADDRESS = 0x0200u, IRQ_HANDLER = 0x0500u };
    static const suzy_write setup[] = {
        {0x0300u, 0x00u}, {0x0301u, 0x80u}, {0x0302u, 0x20u},
        {0x0303u, 0x00u}, {0x0304u, 0x00u},
        {0x0305u, 0x10u}, {0x0306u, 0x03u},
        {0x0307u, 0x00u}, {0x0308u, 0x00u},
        {0x0309u, 0x00u}, {0x030Au, 0x00u},
        {0x0310u, 0x02u}, {0x0311u, 0xA5u}, {0x0312u, 0x00u},
        {0xFC10u, 0x00u}, {0xFC11u, 0x03u},
        {0xFC83u, 0xF3u}, {0xFC90u, 0x01u}, {0xFC91u, 0x01u},
        {0xFFF9u, 0x08u}, {0xFFFEu, (uint8_t)IRQ_HANDLER},
        {0xFFFFu, (uint8_t)(IRQ_HANDLER >> 8)},
        /* Timer 0's four source-0 counts expire 64 ticks after this write. */
        {0xFD00u, 0x04u}, {0xFD02u, 0x04u}, {0xFD01u, 0x88u}
    };
    uint8_t program[512];
    size_t length = 0u;
    for (size_t i = 0u; i < sizeof setup / sizeof setup[0]; i++) {
        (void)emit_write(program, &length, setup[i].addr, setup[i].value);
    }
    append(program, &length, masked ? 0x78u : 0x58u); /* SEI or CLI before sleep. */
    append(program, &length, 0x9Cu); /* STZ CPUSLEEP */
    append(program, &length, 0x91u);
    append(program, &length, 0xFDu);
    if (masked) {
        append(program, &length, 0xA9u); append(program, &length, 0x5Au);
        append(program, &length, 0x8Du); append(program, &length, 0x01u);
        append(program, &length, 0x04u); /* store wake marker at $0401 */
    } else {
        append(program, &length, 0x78u); /* IRQ must enter before this SEI fetch. */
    }
    const uint16_t loop = (uint16_t)(LOAD_ADDRESS + (uint16_t)length);
    append(program, &length, 0x4Cu);
    append(program, &length, (uint8_t)loop);
    append(program, &length, (uint8_t)(loop >> 8));

    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine live = load_guest_program(profile, program, length);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        test_timing_policy = previous_policy;
        return;
    }
    static const uint8_t irq_handler[] = {0xA9u, 0xA5u, 0x8Du, 0x00u, 0x04u, 0x40u};
    memcpy(live.machine->ram + IRQ_HANDLER, irq_handler, sizeof irq_handler);

    const uint16_t marker = masked ? 0x0401u : 0x0400u;
    const uint8_t marker_value = masked ? 0x5Au : 0xA5u;
    const bool woke = control_wait_for_guest_write(
        live.machine, marker, marker_value,
        masked ? "suzy.lifecycle.masked-irq-wakes-without-vector" :
                 "suzy.lifecycle.unmasked-irq-enters-before-sei");
    if (masked) {
        CHECK_NAMED(woke && live.machine->sprite.cpu_sleeping == 0u &&
                    live.machine->timer_bank.pending != 0u &&
                    (live.machine->cpu.p & 0x04u) != 0u &&
                    live.machine->ram[0x0400u] == 0u,
                    "suzy.lifecycle.masked-irq-wakes-without-vector");
    } else {
        CHECK_NAMED(woke && live.machine->sprite.cpu_sleeping == 0u &&
                    live.machine->timer_bank.pending != 0u &&
                    live.machine->cpu.pc == IRQ_HANDLER + 5u &&
                    live.machine->cpu.req_kind == LYNX__CK_OPCODE &&
                    (live.machine->cpu.p & 0x04u) != 0u,
                    "suzy.lifecycle.unmasked-irq-enters-before-sei");
    }
    destroy_live_machine(&live);
    test_timing_policy = previous_policy;
}

static bool bw_step(lynx_machine *machine, uint64_t ticks);
static bool bw_same(const lynx_machine *a, const lynx_machine *b);

static bool tie_registers_equal(const lynx_machine *a, const lynx_machine *b)
{
    static const uint32_t ids[] = {LYNX_REG_A, LYNX_REG_X, LYNX_REG_Y,
                                   LYNX_REG_P, LYNX_REG_S, LYNX_REG_PC};
    for (size_t i = 0u; i < sizeof ids / sizeof ids[0]; i++) {
        uint32_t value_a = 0u;
        uint32_t value_b = 1u;
        if (lynx_read_register(a, ids[i], &value_a) != LYNX_OK ||
            lynx_read_register(b, ids[i], &value_b) != LYNX_OK || value_a != value_b) {
            return false;
        }
    }
    return true;
}

/* D-14 (W7). One sweep of the status-poll guest, padded with NOPs between the command write
   and the poll loop so the SPRSYS read lands on different cycles around the completion
   deadline. For every padding three fresh instances run to one fixed tick: one coarse advance,
   one-tick advances and an irregular slice list that also stops at deadline - 1 - (nops % 4),
   the deadline and deadline + 1 + (nops % 3), so a slice boundary falls where the status read
   and the completion meet. All three must agree on the canonical digest, guest ticks, RAM
   (including the result byte at 0x0400), the CPU registers and every Suzy field. The one-tick
   run observes the alignment, never assumes it:
   - straddle sweep (exact false): the last status read that still sees the operation busy is
     granted within one flat5 bus cycle before the deadline, so its cycle ends after it;
   - exact sweep (exact true): a status read is pending with cpu_ready_at equal to the
     deadline at the deadline tick, so it is granted on the same tick the operation completes,
     and the read granted on the following step sees the completed operation (completion
     before CPU at a tie). No machine bus-hold seam is used here. */
typedef struct read_tie_sweep {
    const suzy_write *writes;
    size_t write_count;
    uint32_t max_nops;
    uint64_t final_tick;
    bool exact;
    const char *slicing_id;
    const char *aligned_id;
    const char *ordered_id; /* NULL for the straddle sweep */
} read_tie_sweep;

static void read_tie_sweep_run(uint32_t profile, const read_tie_sweep *sweep)
{
    enum { LOAD_ADDRESS = 0x0200u, FLAT5_CYCLE_TICKS = 5u };
    static const uint64_t irregular[] = {1u, 7u, 29u, 113u, 3u};
    uint32_t aligned = 0u;
    uint32_t ordered = 0u;
    bool equal = true;
    for (uint32_t nops = 0u; nops <= sweep->max_nops; nops++) {
        uint8_t program[256];
        const size_t length = make_status_poll_program_padded(
            program, LOAD_ADDRESS, sweep->writes, sweep->write_count, nops);
        suzy_live_machine coarse = load_guest_program(profile, program, length);
        suzy_live_machine stepped = load_guest_program(profile, program, length);
        suzy_live_machine sliced = load_guest_program(profile, program, length);
        bool ok = coarse.machine != NULL && stepped.machine != NULL && sliced.machine != NULL;
        bool aligned_here = false;
        bool armed = false;
        uint64_t deadline = 0u;
        if (ok) {
            ok = bw_step(coarse.machine, sweep->final_tick);
            for (uint64_t tick = 0u; ok && tick < sweep->final_tick; tick++) {
                ok = bw_step(stepped.machine, 1u);
                const lynx_machine *m = stepped.machine;
                if (ok && armed) {
                    uint32_t accumulator = 0u;
                    ok = lynx_read_register(m, LYNX_REG_A, &accumulator) == LYNX_OK;
                    if (ok && (accumulator & 0x80u) == 0u && (accumulator & 0x04u) != 0u) ordered++;
                    armed = false;
                }
                if (ok && deadline == 0u && m->suzy.operation != 0u) deadline = m->suzy.deadline_tick;
                if (!ok || m->suzy.operation == 0u || m->cpu.req_addr != 0xFC92u ||
                    m->cpu.req_kind != LYNX__CK_READ) {
                    continue;
                }
                if (sweep->exact) {
                    if (m->guest_ticks == m->suzy.deadline_tick &&
                        m->cpu_ready_at == m->suzy.deadline_tick) {
                        aligned_here = true;
                        armed = true;
                    }
                } else if (m->cpu_ready_at <= m->suzy.deadline_tick &&
                           m->suzy.deadline_tick - m->cpu_ready_at < FLAT5_CYCLE_TICKS) {
                    aligned_here = true;
                }
            }
            ok = ok && deadline > 8u;
            const uint64_t marks[3] = {deadline - 1u - (nops % 4u), deadline,
                                       deadline + 1u + (nops % 3u)};
            uint64_t done = 0u;
            for (uint64_t slice = 0u; ok && done < sweep->final_tick && slice < sweep->final_tick;
                 slice++) {
                uint64_t chunk = irregular[slice % (sizeof irregular / sizeof irregular[0])];
                for (size_t k = 0u; k < sizeof marks / sizeof marks[0]; k++) {
                    if (marks[k] > done && marks[k] - done < chunk) chunk = marks[k] - done;
                }
                if (chunk > sweep->final_tick - done) chunk = sweep->final_tick - done;
                ok = bw_step(sliced.machine, chunk);
                done += chunk;
            }
            ok = ok && done == sweep->final_tick &&
                 bw_same(coarse.machine, stepped.machine) &&
                 bw_same(coarse.machine, sliced.machine) &&
                 coarse.machine->ram[0x0400u] == stepped.machine->ram[0x0400u] &&
                 coarse.machine->ram[0x0400u] == sliced.machine->ram[0x0400u] &&
                 tie_registers_equal(coarse.machine, stepped.machine) &&
                 tie_registers_equal(coarse.machine, sliced.machine);
        }
        if (!ok) {
            fprintf(stderr, "suzy semantic failure: completion read slicing differs "
                    "(profile %u nops %u exact %d)\n", (unsigned)profile, (unsigned)nops,
                    (int)sweep->exact);
            equal = false;
        }
        if (aligned_here) aligned++;
        destroy_live_machine(&coarse);
        destroy_live_machine(&stepped);
        destroy_live_machine(&sliced);
    }
    printf("# completion read sweep profile %u exact %d: %u of %u paddings aligned, %u ordered\n",
           (unsigned)profile, (int)sweep->exact, (unsigned)aligned,
           (unsigned)(sweep->max_nops + 1u), (unsigned)ordered);
    CHECK_NAMED(equal, sweep->slicing_id);
    CHECK_NAMED(aligned >= 1u, sweep->aligned_id);
    if (sweep->ordered_id != NULL) {
        if (ordered != aligned) {
            fprintf(stderr, "suzy semantic failure: %u of %u exact ties did not see the completion "
                    "(profile %u)\n", (unsigned)(aligned - ordered), (unsigned)aligned,
                    (unsigned)profile);
        }
        CHECK_NAMED(aligned >= 1u && ordered == aligned, sweep->ordered_id);
    }
}

static void completion_read_tie_slicing(uint32_t profile)
{
    const suzy_write multiply[] = {
        {0xFC52u, 0x03u}, {0xFC53u, 0x00u},
        {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
    };
    /* Division takes 176 + 14 * clz16(NP) ticks, a multiple of five only for clz16 1, 6, 11
       and 16, so divisor 0x4000 (190 ticks) and 0 (400 ticks) can put a grant on the deadline
       tick under flat5; a multiply (44 or 54 ticks) never can. */
    const suzy_write divide_4000[] = {
        {0xFC56u, 0x00u}, {0xFC57u, 0x40u}, {0xFC60u, 0x00u},
        {0xFC61u, 0x00u}, {0xFC62u, 0x01u}, {0xFC63u, 0x00u}
    };
    const suzy_write divide_zero[] = {
        {0xFC56u, 0x00u}, {0xFC57u, 0x00u}, {0xFC60u, 0x00u},
        {0xFC61u, 0x00u}, {0xFC62u, 0x01u}, {0xFC63u, 0x00u}
    };
    const read_tie_sweep straddle = {
        multiply, sizeof multiply / sizeof multiply[0], 7u, 400u, false,
        "suzy.lifecycle.completion-read-straddle-slicing",
        "suzy.lifecycle.completion-read-straddle-aligned", NULL
    };
    const read_tie_sweep tie_4000 = {
        divide_4000, sizeof divide_4000 / sizeof divide_4000[0], 10u, 480u, true,
        "suzy.lifecycle.completion-read-tie-slicing",
        "suzy.lifecycle.completion-read-tie-aligned",
        "suzy.lifecycle.completion-read-tie-ordered"
    };
    const read_tie_sweep tie_zero = {
        divide_zero, sizeof divide_zero / sizeof divide_zero[0], 10u, 700u, true,
        "suzy.lifecycle.completion-read-tie-slicing",
        "suzy.lifecycle.completion-read-tie-aligned",
        "suzy.lifecycle.completion-read-tie-ordered"
    };
    read_tie_sweep_run(profile, &straddle);
    read_tie_sweep_run(profile, &tie_4000);
    read_tie_sweep_run(profile, &tie_zero);
}

static int case_completion_read_tie(void)
{
    enum { LOAD_ADDRESS = 0x0200u };
    const suzy_write writes[] = {
        {0xFC52u, 0x03u}, {0xFC53u, 0x00u},
        {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
    };
    uint8_t program[256];
    const size_t program_len = make_status_poll_program(program, LOAD_ADDRESS, writes,
                                                         sizeof writes / sizeof writes[0]);
    suzy_live_machine live = load_guest_program(LYNX_PROFILE_LYNX1, program, program_len);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return check_failures == 0 ? 0 : 1;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(live.machine, 0xFC55u, &start);
    const uint64_t deadline = start + 44u;
    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    bool held_status_read = false;
    for (uint32_t i = 0u; i < 80u && now < deadline; i++) {
        if (live.machine->cpu.req_addr == 0xFC92u &&
            live.machine->cpu.req_kind == LYNX__CK_READ &&
            live.machine->cpu_ready_at <= deadline) {
            held_status_read = true;
            break;
        }
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
        CHECK_EQ_U64(consumed, 1u);
        CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    }
    CHECK_NAMED(held_status_read, "suzy.lifecycle.status-read-pending-at-deadline");
    if (held_status_read) {
        CHECK_EQ_U64(lynx__machine_set_bus_hold(live.machine, 1u), LYNX_OK);
        CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
        const uint64_t to_deadline = deadline - now;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, to_deadline, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, to_deadline);
        CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
        CHECK_EQ_U64(now, deadline);
        CHECK((read_sprsys(live.machine) & 0x80u) != 0u);
        CHECK_EQ_U64(lynx__machine_set_bus_hold(live.machine, 0u), LYNX_OK);
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        uint32_t accumulator = 0u;
        CHECK_EQ_U64(lynx_read_register(live.machine, LYNX_REG_A, &accumulator), LYNX_OK);
        CHECK_NAMED((read_sprsys(live.machine) & 0x80u) == 0u &&
                    (accumulator & 0x80u) == 0u && (accumulator & 0x04u) != 0u,
                    "suzy.lifecycle.completion-before-status-read");
    }
    destroy_live_machine(&live);
    completion_read_tie_slicing(LYNX_PROFILE_LYNX1);
    completion_read_tie_slicing(LYNX_PROFILE_LYNX2);
    return check_failures == 0 ? 0 : 1;
}

static int case_reset_load(void);
/* A write to the target is "held" when the CPU's pending request is that write,
   a math operation is still active and its deadline has not been reached. It is
   detected from the request and the Suzy record, never from cpu_ready_at, which
   the wait does not touch. */
static bool busy_wait_held_at(const lynx_machine *m, uint16_t target)
{
    return m->cpu.req_addr == target && (m->cpu.req_flags & LYNX__CF_WRITE) != 0u &&
           m->suzy.operation != 0u && m->guest_ticks < m->suzy.deadline_tick;
}

static int case_busy_backing_refusal(void);
static int case_headroom_refusal(void);

static int case_lifecycle(void)
{
    static const uint16_t divisors[] = {0x8000u, 0x4000u, 0x0001u, 0x0000u};
    for (uint32_t profile = LYNX_PROFILE_LYNX1; profile <= LYNX_PROFILE_LYNX2; profile++) {
        const suzy_write plain[] = {
            {0xFC52u, 0x03u}, {0xFC53u, 0x00u},
            {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
        };
        check_deadline_case(profile, plain, sizeof plain / sizeof plain[0],
                            0xFC55u, 44u, 0xFC60u, 6u);
        const suzy_write signed_mul[] = {
            {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
            {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
        };
        check_deadline_case(profile, signed_mul, sizeof signed_mul / sizeof signed_mul[0],
                            0xFC55u, 54u, 0xFC60u, UINT32_C(0xFFFFFFF1));
        const suzy_write accum_mul[] = {
            {0xFC92u, 0x40u}, {0xFC52u, 0x10u}, {0xFC53u, 0x00u},
            {0xFC54u, 0x10u}, {0xFC55u, 0x00u}
        };
        check_deadline_case(profile, accum_mul, sizeof accum_mul / sizeof accum_mul[0],
                            0xFC55u, 54u, 0xFC6Cu, 0x100u);
        for (size_t i = 0u; i < sizeof divisors / sizeof divisors[0]; i++) {
            const uint16_t divisor = divisors[i];
            const uint64_t duration = 176u + 14u * (uint64_t)(i == 0u ? 0u :
                i == 1u ? 1u : i == 2u ? 15u : 16u);
            const uint32_t quotient = divisor == 0u ? UINT32_MAX :
                UINT32_C(0x00010000) / divisor;
            const suzy_write divide[] = {
                {0xFC56u, (uint8_t)divisor}, {0xFC57u, (uint8_t)(divisor >> 8)},
                {0xFC60u, 0x00u}, {0xFC61u, 0x00u},
                {0xFC62u, 0x01u}, {0xFC63u, 0x00u}
            };
            check_deadline_case(profile, divide, sizeof divide / sizeof divide[0],
                                0xFC63u, duration, 0xFC52u, quotient);
        }
    }
    run_suzy_control_transitions(LYNX_PROFILE_LYNX1);
    run_suzy_control_transitions(LYNX_PROFILE_LYNX2);
    run_suzy_irq_sleep_wake(LYNX_PROFILE_LYNX1, false);
    run_suzy_irq_sleep_wake(LYNX_PROFILE_LYNX2, false);
    run_suzy_irq_sleep_wake(LYNX_PROFILE_LYNX1, true);
    run_suzy_irq_sleep_wake(LYNX_PROFILE_LYNX2, true);
    (void)case_completion_read_tie();
    (void)case_reset_load();
    (void)case_busy_backing_refusal();
    (void)case_headroom_refusal();
    return check_failures == 0 ? 0 : 1;
}

enum { SNAP_PAYLOAD_HASH_OFFSET = 220u, SNAP_SUZY_RECORD_OFFSET = 78108u };

static void rehash_snapshot_payload(uint8_t *snapshot)
{
    uint8_t digest[32];
    const uint32_t payload_length = (uint32_t)snapshot[216u] |
        ((uint32_t)snapshot[217u] << 8) | ((uint32_t)snapshot[218u] << 16) |
        ((uint32_t)snapshot[219u] << 24);
    lynx__sha256 sha;
    lynx__sha256_init(&sha);
    lynx__sha256_update(&sha, snapshot + LYNX__SNAPSHOT_HEADER_LEN,
                        payload_length);
    lynx__sha256_final(&sha, digest);
    memcpy(snapshot + SNAP_PAYLOAD_HASH_OFFSET, digest, sizeof digest);
}

static uint8_t *save_snapshot_blob(const lynx_machine *machine, size_t *size)
{
    CHECK_EQ_U64(lynx_snapshot_size(machine, size), LYNX_OK);
    uint8_t *snapshot = malloc(*size);
    CHECK(snapshot != NULL);
    if (snapshot != NULL) {
        size_t written = 0u;
        CHECK_EQ_U64(lynx_snapshot_save(machine, snapshot, *size, &written), LYNX_OK);
        CHECK_EQ_U64(written, *size);
    }
    return snapshot;
}

static void advance_through_math_deadline(lynx_machine *machine, uint64_t deadline)
{
    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(machine, &now), LYNX_OK);
    CHECK(deadline >= now);
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(machine, deadline - now, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, deadline - now);
    CHECK((read_sprsys(machine) & 0x80u) != 0u);
    CHECK_EQ_U64(lynx_advance(machine, 1u, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, 1u);
    CHECK((read_sprsys(machine) & 0x80u) == 0u);
}

static void advance_to_math_deadline(lynx_machine *machine, uint64_t deadline)
{
    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(machine, &now), LYNX_OK);
    CHECK(deadline >= now);
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    CHECK_EQ_U64(lynx_advance(machine, deadline - now, &consumed, &stop), LYNX_OK);
    CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
    CHECK_EQ_U64(consumed, deadline - now);
    CHECK((read_sprsys(machine) & 0x80u) != 0u);
}

static int case_snapshot_refusal(void)
{
    const suzy_write signed_mul[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine source = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                  sizeof signed_mul / sizeof signed_mul[0]);
    suzy_live_machine victim = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                  sizeof signed_mul / sizeof signed_mul[0]);
    if (source.machine == NULL || victim.machine == NULL) {
        destroy_live_machine(&source);
        destroy_live_machine(&victim);
        return check_failures == 0 ? 0 : 1;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(source.machine, 0xFC55u, &start);
    size_t snapshot_size = 0u;
    uint8_t *active = save_snapshot_blob(source.machine, &snapshot_size);
    if (active == NULL) {
        destroy_live_machine(&source);
        destroy_live_machine(&victim);
        return check_failures == 0 ? 0 : 1;
    }
    uint8_t *forged = malloc(snapshot_size);
    uint8_t *before = malloc(sizeof *victim.machine);
    CHECK(forged != NULL && before != NULL);
    if (forged != NULL && before != NULL) {
        const size_t record = LYNX__SNAPSHOT_HEADER_LEN + SNAP_SUZY_RECORD_OFFSET;
        static const char *const forged_names[] = {
            "suzy.snapshot_refusal.forged-kind-is-atomic",
            "suzy.snapshot_refusal.forged-sign-is-atomic",
            "suzy.snapshot_refusal.forged-mode-is-atomic",
            "suzy.snapshot_refusal.forged-idle-is-atomic",
            "suzy.snapshot_refusal.forged-deadline-is-atomic",
            "suzy.snapshot_refusal.forged-start-is-atomic",
            "suzy.snapshot_refusal.forged-backing-is-atomic"
        };
        CHECK_EQ_U64(lynx_watch_configure(victim.machine, 0x1234u, 1u), LYNX_OK);
        for (size_t i = 0u; i < sizeof forged_names / sizeof forged_names[0]; i++) {
            memcpy(forged, active, snapshot_size);
            switch (i) {
            case 0u:
                forged[record + 54u] = 3u;
                break;
            case 1u:
                forged[record + 70u] ^= 1u;
                break;
            case 2u:
                forged[record + 55u] = 0x10u;
                break;
            case 3u:
                forged[record + 54u] = 0u;
                break;
            case 4u:
                forged[record + 80u]++;
                break;
            case 5u:
                forged[record + 72u]++;
                break;
            case 6u:
                forged[record + 0x14u] ^= 1u;
                break;
            default:
                CHECK(0 && "complete forged snapshot table");
                continue;
            }
            rehash_snapshot_payload(forged);
            memcpy(before, victim.machine, sizeof *victim.machine);
            const lynx_status status = lynx_snapshot_restore(victim.machine, forged, snapshot_size);
            CHECK_NAMED(status == LYNX_ERR_SNAPSHOT_INVALID &&
                        memcmp(before, victim.machine, sizeof *victim.machine) == 0,
                        forged_names[i]);
        }
    }
    free(forged);
    free(before);

    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(source.machine, &now), LYNX_OK);
    const uint64_t deadline = source.machine->suzy.deadline_tick;
    advance_to_math_deadline(source.machine, deadline);
    free(active);
    active = save_snapshot_blob(source.machine, &snapshot_size);
    CHECK(active != NULL);
    if (active != NULL) {
        CHECK_EQ_U64(lynx_snapshot_restore(victim.machine, active, snapshot_size), LYNX_OK);
        CHECK_EQ_U64(lynx_guest_ticks(victim.machine, &now), LYNX_OK);
        CHECK_EQ_U64(now, deadline);
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(source.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        CHECK((read_sprsys(source.machine) & 0x80u) == 0u);
        CHECK_EQ_U64(lynx_advance(victim.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        CHECK((read_sprsys(victim.machine) & 0x80u) == 0u);
        expect_u32_bytes(victim.machine, 0xFC60u, UINT32_C(0xFFFFFFF1),
                         "suzy.snapshot_refusal.equal-deadline-is-reachable");
    }
    free(active);
    destroy_live_machine(&source);
    destroy_live_machine(&victim);

    const suzy_write changed_control[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u}, {0xFC92u, 0x4Cu}
    };
    uint8_t program[256];
    const size_t program_len = make_guest_writes(program, 0x0200u, changed_control,
                                                  sizeof changed_control / sizeof changed_control[0],
                                                  false);
    source = load_guest_program(LYNX_PROFILE_LYNX1, program, program_len);
    victim = load_guest_program(LYNX_PROFILE_LYNX1, program, program_len);
    if (source.machine != NULL && victim.machine != NULL) {
        CHECK_EQ_U64(lynx_watch_configure(source.machine, 0xFC55u, 1u), LYNX_OK);
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_BUDGET;
        CHECK_EQ_U64(lynx_advance(source.machine, 2000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_WATCH);
        CHECK_EQ_U64(lynx_watch_configure(source.machine, 0xFC92u, 1u), LYNX_OK);
        CHECK_EQ_U64(lynx_advance(source.machine, 2000u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(stop, LYNX_STOP_WATCH);
        CHECK_EQ_HEX(source.machine->suzy.mode, 0x40u);
        CHECK_EQ_HEX(source.machine->suzy.latched_modes, 0x80u);
        CHECK_EQ_HEX(source.machine->video.lefthand, 1u);
        const uint64_t saved_deadline = source.machine->suzy.deadline_tick;
        size_t changed_size = 0u;
        uint8_t *changed = save_snapshot_blob(source.machine, &changed_size);
        CHECK(changed != NULL);
        if (changed != NULL) {
            CHECK_EQ_U64(lynx_snapshot_restore(victim.machine, changed, changed_size), LYNX_OK);
            advance_through_math_deadline(source.machine, saved_deadline);
            advance_through_math_deadline(victim.machine, saved_deadline);
            uint8_t *source_final = save_snapshot_blob(source.machine, &changed_size);
            size_t victim_size = 0u;
            uint8_t *victim_final = save_snapshot_blob(victim.machine, &victim_size);
            CHECK(source_final != NULL && victim_final != NULL);
            if (source_final != NULL && victim_final != NULL) {
                CHECK_EQ_U64(changed_size, victim_size);
                CHECK(memcmp(source_final, victim_final, source_final != NULL ? changed_size : 0u) == 0);
            }
            free(source_final);
            free(victim_final);
        }
        free(changed);
    }
    destroy_live_machine(&source);
    destroy_live_machine(&victim);
    return check_failures == 0 ? 0 : 1;
}

static int case_fault_snapshot(void)
{
    const suzy_write signed_mul[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine source = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                  sizeof signed_mul / sizeof signed_mul[0]);
    suzy_live_machine restored = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                    sizeof signed_mul / sizeof signed_mul[0]);
    if (source.machine == NULL || restored.machine == NULL) {
        destroy_live_machine(&source);
        destroy_live_machine(&restored);
        return check_failures == 0 ? 0 : 1;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(source.machine, 0xFC55u, &start);
    size_t snapshot_size = 0u;
    uint8_t *snapshot = save_snapshot_blob(source.machine, &snapshot_size);
    if (snapshot != NULL) {
        CHECK_EQ_U64(lynx_snapshot_restore(restored.machine, snapshot, snapshot_size), LYNX_OK);
        const uint64_t deadline = source.machine->suzy.deadline_tick;
        advance_through_math_deadline(source.machine, deadline);
        advance_through_math_deadline(restored.machine, deadline);
        uint8_t source_product[4] = {0u};
        uint8_t restored_product[4] = {0u};
        peek_bytes(source.machine, 0xFC60u, source_product, sizeof source_product);
        peek_bytes(restored.machine, 0xFC60u, restored_product, sizeof restored_product);
        CHECK_EQ_HEX(source_product[0], 0xF1u);
        CHECK_NAMED(memcmp(source_product, restored_product, sizeof source_product) == 0,
                    "suzy.snapshot.continuation-suffix");
    }
    free(snapshot);
    destroy_live_machine(&source);
    destroy_live_machine(&restored);
    return check_failures == 0 ? 0 : 1;
}

static uint32_t peek_result_word(const lynx_machine *machine, uint16_t addr)
{
    uint8_t bytes[4] = {0u};
    peek_bytes(machine, addr, bytes, sizeof bytes);
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int case_fault_decoder(void)
{
    const suzy_write writes[] = {
        {0xFC52u, 0xFFu}, {0xFC53u, 0x00u},
        {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine live = run_guest_writes(LYNX_PROFILE_LYNX1, writes,
                                               sizeof writes / sizeof writes[0]);
    if (live.machine != NULL) {
        CHECK_NAMED(peek_result_word(live.machine, 0xFC60u) == UINT32_C(0x000001FE),
                    "suzy.fault.decoder-mapped-command-result");
    }
    destroy_live_machine(&live);
    return check_failures == 0 ? 0 : 1;
}

static int case_fault_result(void)
{
    const suzy_write writes[] = {
        {0xFC52u, 0xFFu}, {0xFC53u, 0x00u},
        {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine live = run_guest_writes(LYNX_PROFILE_LYNX1, writes,
                                               sizeof writes / sizeof writes[0]);
    if (live.machine != NULL) {
        CHECK_NAMED(peek_result_word(live.machine, 0xFC60u) == UINT32_C(0x000001FE),
                    "suzy.fault.result-independent-product");
    }
    destroy_live_machine(&live);
    return check_failures == 0 ? 0 : 1;
}

static int case_fault_completion(void)
{
    enum { LOAD_ADDRESS = 0x0200u };
    const suzy_write writes[] = {
        {0xFC52u, 0x03u}, {0xFC53u, 0x00u},
        {0xFC54u, 0x02u}, {0xFC55u, 0x00u}
    };
    uint8_t program[256];
    const size_t program_len = make_status_poll_program(program, LOAD_ADDRESS, writes,
                                                         sizeof writes / sizeof writes[0]);
    suzy_live_machine live = load_guest_program(LYNX_PROFILE_LYNX1, program, program_len);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return check_failures == 0 ? 0 : 1;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(live.machine, 0xFC55u, &start);
    const uint64_t deadline = start + 44u;
    uint64_t now = 0u;
    CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    bool held_status_read = false;
    for (uint32_t i = 0u; i < 80u && now < deadline; i++) {
        if (live.machine->cpu.req_addr == 0xFC92u &&
            live.machine->cpu.req_kind == LYNX__CK_READ &&
            live.machine->cpu_ready_at <= deadline) {
            held_status_read = true;
            break;
        }
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, 1u);
        CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
    }
    CHECK_NAMED(held_status_read, "suzy.lifecycle.status-read-pending-at-deadline");
    if (held_status_read) {
        CHECK_EQ_U64(lynx__machine_set_bus_hold(live.machine, 1u), LYNX_OK);
        CHECK_EQ_U64(lynx_guest_ticks(live.machine, &now), LYNX_OK);
        const uint64_t to_deadline = deadline - now;
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
        CHECK_EQ_U64(lynx_advance(live.machine, to_deadline, &consumed, &stop), LYNX_OK);
        CHECK_EQ_U64(consumed, to_deadline);
        CHECK_EQ_U64(lynx__machine_set_bus_hold(live.machine, 0u), LYNX_OK);
        CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
        uint32_t accumulator = 0u;
        CHECK_EQ_U64(lynx_read_register(live.machine, LYNX_REG_A, &accumulator), LYNX_OK);
        CHECK_NAMED((accumulator & 0x80u) == 0u && (accumulator & 0x04u) != 0u,
                    "suzy.lifecycle.completion-before-status-read");
    }
    destroy_live_machine(&live);
    return check_failures == 0 ? 0 : 1;
}

static int case_reset_load(void)
{
    const suzy_write signed_mul[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine busy = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                sizeof signed_mul / sizeof signed_mul[0]);
    suzy_live_machine reset_reference = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                           sizeof signed_mul / sizeof signed_mul[0]);
    if (busy.machine == NULL || reset_reference.machine == NULL) {
        destroy_live_machine(&busy);
        destroy_live_machine(&reset_reference);
        return check_failures == 0 ? 0 : 1;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(busy.machine, 0xFC55u, &start);
    uint8_t *before = malloc(sizeof *busy.machine);
    CHECK(before != NULL);
    if (before != NULL) {
        memcpy(before, busy.machine, sizeof *busy.machine);
        uint8_t malformed[10] = {0u};
        CHECK_NAMED(lynx_load_bll(busy.machine, malformed, sizeof malformed) != LYNX_OK &&
                    memcmp(before, busy.machine, sizeof *busy.machine) == 0,
                    "suzy.lifecycle.refused-load-preserves-busy-instance");
    }
    free(before);
    CHECK_EQ_U64(lynx_reset(busy.machine), LYNX_OK);
    CHECK_EQ_U64(lynx_reset(reset_reference.machine), LYNX_OK);
    CHECK_NAMED(busy.machine->suzy.operation == 0u && busy.machine->suzy.deadline_tick == 0u &&
                memcmp(busy.machine, reset_reference.machine, sizeof *busy.machine) == 0,
                "suzy.lifecycle.reset-cancels-and-matches-fresh-reset");
    destroy_live_machine(&busy);
    destroy_live_machine(&reset_reference);

    const uint8_t replacement_program[] = {0x4Cu, 0x00u, 0x02u};
    uint8_t object[32];
    const size_t object_length = make_program_object(object, sizeof object,
                                                     replacement_program,
                                                     sizeof replacement_program, 0x0200u);
    CHECK(object_length != 0u);
    busy = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                             sizeof signed_mul / sizeof signed_mul[0]);
    suzy_live_machine load_reference = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                          sizeof signed_mul / sizeof signed_mul[0]);
    if (busy.machine != NULL && load_reference.machine != NULL) {
        (void)start_watched_operation(busy.machine, 0xFC55u, &start);
        CHECK_EQ_U64(lynx_load_bll(busy.machine, object, object_length), LYNX_OK);
        CHECK_EQ_U64(lynx_load_bll(load_reference.machine, object, object_length), LYNX_OK);
        CHECK_NAMED(busy.machine->suzy.operation == 0u && busy.machine->suzy.deadline_tick == 0u &&
                    memcmp(busy.machine, load_reference.machine, sizeof *busy.machine) == 0,
                    "suzy.lifecycle.accepted-load-cancels-and-matches-fresh-load");
    }
    destroy_live_machine(&busy);
    destroy_live_machine(&load_reference);
    return check_failures == 0 ? 0 : 1;
}

static int case_busy_backing_refusal(void)
{
    const suzy_write signed_mul[] = {
        {0xFC92u, 0x80u}, {0xFC52u, 0xFDu}, {0xFC53u, 0xFFu},
        {0xFC54u, 0x05u}, {0xFC55u, 0x00u}
    };
    suzy_live_machine live = load_guest_writes(LYNX_PROFILE_LYNX1, signed_mul,
                                                sizeof signed_mul / sizeof signed_mul[0]);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return check_failures == 0 ? 0 : 1;
    }
    uint64_t start = 0u;
    (void)start_watched_operation(live.machine, 0xFC55u, &start);
    uint8_t *before = malloc(sizeof *live.machine);
    CHECK(before != NULL);
    if (before != NULL) {
        memcpy(before, live.machine, sizeof *live.machine);
        static const uint8_t protected_indices[] = {
            0x12u, 0x13u, 0x14u, 0x15u, 0x16u, 0x17u,
            0x20u, 0x21u, 0x22u, 0x23u,
            0x2Cu, 0x2Du, 0x2Eu, 0x2Fu
        };
        for (size_t i = 0u; i < sizeof protected_indices; i++) {
            const uint16_t base = (uint16_t)(0xFC00u + protected_indices[i]);
            const uint16_t addresses[] = {base, (uint16_t)(base + 0x40u)};
            for (size_t view = 0u; view < sizeof addresses / sizeof addresses[0]; view++) {
                CHECK_NAMED(!lynx__suzy_write(&live.machine->suzy, addresses[view], 0xA5u,
                                              live.machine->guest_ticks) &&
                            memcmp(before, live.machine, sizeof *live.machine) == 0,
                            "suzy.lifecycle.busy-backing-refusal-both-views");
            }
        }
    }
    free(before);
    CHECK(live.machine->suzy.operation == 1u);
    CHECK(live.machine->guest_ticks < live.machine->suzy.deadline_tick);
    CHECK(lynx__suzy_valid(&live.machine->suzy, live.machine->guest_ticks));
    destroy_live_machine(&live);

    static const uint16_t cpu_targets[] = {0xFC12u, 0xFC52u};
    for (size_t i = 0u; i < sizeof cpu_targets / sizeof cpu_targets[0]; i++) {
        const suzy_write with_busy_write[] = {
            {0xFC52u, 0x02u}, {0xFC53u, 0x00u},
            {0xFC54u, 0x03u}, {0xFC55u, 0x00u},
            {cpu_targets[i], 0xA5u}
        };
        uint8_t program[128];
        const size_t program_length = make_guest_writes(program, 0x0200u, with_busy_write,
                                                         sizeof with_busy_write /
                                                             sizeof with_busy_write[0],
                                                         false);
        live = load_guest_program(LYNX_PROFILE_LYNX1, program, program_length);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        live.machine->ram[cpu_targets[i]] = 0x5Au;
        start = 0u;
        (void)start_watched_operation(live.machine, 0xFC55u, &start);
        /* Software scheduling policy: the busy backing write is held until the
           operation completes, then lands in program order. Every one-tick
           call must make progress; none may stop as unavailable. */
        const uint64_t deadline = live.machine->suzy.deadline_tick;
        CHECK(live.machine->suzy.operation == 1u);
        bool held_seen = false;
        for (uint32_t step = 0u; step < 200u && live.machine->guest_ticks <= deadline; step++) {
            uint64_t consumed = UINT64_MAX;
            lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
            CHECK_EQ_U64(lynx_advance(live.machine, 1u, &consumed, &stop), LYNX_OK);
            CHECK_EQ_U64(stop, LYNX_STOP_BUDGET);
            CHECK_EQ_U64(consumed, 1u);
            if (stop != LYNX_STOP_BUDGET || consumed != 1u) break;
            if (busy_wait_held_at(live.machine, cpu_targets[i])) held_seen = true;
        }
        CHECK_EQ_U64(live.machine->guest_ticks, deadline + 1u);
        const uint32_t product = (uint32_t)live.machine->suzy.registers[0x20u] |
                                 ((uint32_t)live.machine->suzy.registers[0x21u] << 8) |
                                 ((uint32_t)live.machine->suzy.registers[0x22u] << 16) |
                                 ((uint32_t)live.machine->suzy.registers[0x23u] << 24);
        CHECK_NAMED(held_seen && live.machine->suzy.operation == 0u &&
                    product == 6u &&
                    live.machine->suzy.registers[cpu_targets[i] & 0x3Fu] == 0xA5u &&
                    live.machine->suzy.registers[(cpu_targets[i] & 0x3Fu) + 1u] == 0u,
                    "suzy.lifecycle.busy-write-held-cpu");
        CHECK_EQ_HEX(live.machine->ram[cpu_targets[i]], 0x5Au);
        destroy_live_machine(&live);
    }
    return check_failures == 0 ? 0 : 1;
}

static void write_plain_operands(lynx__suzy_state *suzy, uint64_t tick)
{
    CHECK(lynx__suzy_write(suzy, 0xFC52u, 0x02u, tick));
    CHECK(lynx__suzy_write(suzy, 0xFC53u, 0x00u, tick));
    CHECK(lynx__suzy_write(suzy, 0xFC54u, 0x03u, tick));
}

static int case_headroom_refusal(void)
{
    const uint64_t latest_start = UINT64_MAX - (uint64_t)LYNX__TICK_HEADROOM - 44u;
    lynx__suzy_state allowed;
    lynx__suzy_init(&allowed);
    write_plain_operands(&allowed, latest_start);
    CHECK(lynx__suzy_write(&allowed, 0xFC55u, 0x00u, latest_start));
    CHECK_EQ_U64(allowed.start_tick, latest_start);
    CHECK_EQ_U64(allowed.deadline_tick, UINT64_MAX - (uint64_t)LYNX__TICK_HEADROOM);
    CHECK(lynx__suzy_valid(&allowed, allowed.deadline_tick));

    lynx__suzy_state refused;
    lynx__suzy_init(&refused);
    write_plain_operands(&refused, latest_start + 1u);
    const lynx__suzy_state before = refused;
    CHECK_NAMED(!lynx__suzy_write(&refused, 0xFC55u, 0x00u, latest_start + 1u) &&
                memcmp(&before, &refused, sizeof refused) == 0,
                "suzy.lifecycle.headroom-rejects-overflowing-deadline-atomically");
    CHECK(lynx__suzy_valid(&refused, latest_start + 1u));
    return check_failures == 0 ? 0 : 1;
}

static int case_coarse_deadline(void)
{
    /* A running CPU whose granted cycle straddles a pending Suzy deadline, with
       an audio sample tick between the deadline and the next CPU tick, must not
       let a coarse advance step past the deadline. The NOP count sweeps the
       alignment between deadline, CPU cycles and sample ticks. */
    enum { LOAD_ADDRESS = 0x0200u };
    static const suzy_write divide_by_one[] = {
        {0xFC56u, 0x01u}, {0xFC57u, 0x00u}, {0xFC60u, 0x00u},
        {0xFC61u, 0x00u}, {0xFC62u, 0x01u}, {0xFC63u, 0x00u}
    };
    for (uint32_t policy = 0u; policy <= 1u; policy++) {
        for (uint32_t nops = 0u; nops <= 400u; nops++) {
            uint8_t program[1024];
            size_t length = 0u;
            append(program, &length, 0x78u); /* SEI */
            for (uint32_t i = 0u; i < nops; i++) append(program, &length, 0xEAu);
            for (size_t i = 0u; i < sizeof divide_by_one / sizeof divide_by_one[0]; i++) {
                (void)emit_write(program, &length, divide_by_one[i].addr, divide_by_one[i].value);
            }
            const uint16_t loop_addr = (uint16_t)(LOAD_ADDRESS + (uint16_t)length);
            append(program, &length, 0x4Cu);
            append(program, &length, (uint8_t)loop_addr);
            append(program, &length, (uint8_t)(loop_addr >> 8));

            test_timing_policy = policy;
            suzy_live_machine live = load_guest_program(LYNX_PROFILE_LYNX1, program, length);
            test_timing_policy = LYNX_TIMING_POLICY_LEGACY_FLAT5;
            if (live.machine == NULL) {
                destroy_live_machine(&live);
                return check_failures == 0 ? 0 : 1;
            }
            CHECK_EQ_U64(lynx_watch_configure(live.machine, 0xFC63u, 1u), LYNX_OK);
            uint64_t consumed = 0u;
            lynx_stop_reason stop = LYNX_STOP_BUDGET;
            for (uint32_t chunk = 0u; chunk < 64u && stop != LYNX_STOP_WATCH; chunk++) {
                CHECK_EQ_U64(lynx_advance(live.machine, 200u, &consumed, &stop), LYNX_OK);
            }
            CHECK_EQ_U64(stop, LYNX_STOP_WATCH);
            if (stop != LYNX_STOP_WATCH) {
                destroy_live_machine(&live);
                return 1;
            }
            const uint64_t deadline = live.machine->suzy.deadline_tick;
            CHECK_EQ_U64(lynx_advance(live.machine, 5000u, &consumed, &stop), LYNX_OK);
            const bool completed = live.machine->suzy.operation == 0u &&
                                   (read_sprsys(live.machine) & 0x80u) == 0u;
            if (!completed) {
                fprintf(stderr, "suzy semantic failure: policy %u nops %u deadline %llu left busy\n",
                        (unsigned)policy, (unsigned)nops, (unsigned long long)deadline);
            }
            CHECK_NAMED(completed, "suzy.coarse_deadline.operation-completes");
            size_t size = 0u;
            uint8_t *blob = save_snapshot_blob(live.machine, &size);
            if (blob != NULL) {
                CHECK_NAMED(lynx_snapshot_restore(live.machine, blob, size) == LYNX_OK,
                            "suzy.coarse_deadline.own-snapshot-restores");
                free(blob);
            }
            destroy_live_machine(&live);
            if (check_failures != 0) return 1; /* first failing alignment is enough */
        }
    }
    return check_failures == 0 ? 0 : 1;
}

/* busy_wait: a CPU write to a Suzy math backing register while a math operation
   is busy is held until the operation completes, then lands in program order.
   This is an unverified software scheduling policy, not measured hardware
   behaviour, and these tests pin it as that software outcome only. */
extern lynx_status lynx__load_flat_test_image(lynx_machine *m, const uint8_t *bytes,
                                              size_t len, uint32_t load_addr);

enum { BW_NONE = 0, BW_MULTIPLY = 1, BW_DIVIDE = 2 };
enum { BW_READ_STATUS = 1, BW_READ_JOYSTICK = 2, BW_READ_SWITCHES = 4 };
enum { BW_STEP_CAP = 700 };

/* The 28 blocked addresses as six index runs, listed for both register views. */
typedef struct bw_range {
    uint8_t first;
    uint8_t count;
} bw_range;

static const bw_range bw_blocked_ranges[] = {
    {0x12u, 6u}, {0x20u, 4u}, {0x2Cu, 4u}, {0x52u, 6u}, {0x60u, 4u}, {0x6Cu, 4u}
};

typedef struct bw_spec {
    uint8_t operation;     /* BW_* operation the guest starts */
    bool divide_by_zero;
    bool cli;              /* CLI instead of SEI */
    uint32_t nops;         /* NOP padding before the operand writes */
    uint16_t pre_addr;     /* optional write before the target (0 = none) */
    uint8_t pre_value;
    uint16_t target;       /* the write issued while the operation is busy (0 = none) */
    uint8_t value;
    uint8_t reads;         /* BW_READ_* reads issued after the target write */
} bw_spec;

static void bw_emit_read(uint8_t *program, size_t *length, uint16_t source, uint16_t sink)
{
    append(program, length, 0xADu); /* LDA source */
    append(program, length, (uint8_t)source);
    append(program, length, (uint8_t)(source >> 8));
    append(program, length, 0x8Du); /* STA sink */
    append(program, length, (uint8_t)sink);
    append(program, length, (uint8_t)(sink >> 8));
}

static size_t bw_build(uint8_t *program, const bw_spec *spec)
{
    size_t length = 0u;
    append(program, &length, spec->cli ? 0x58u : 0x78u);
    for (uint32_t i = 0u; i < spec->nops; i++) append(program, &length, 0xEAu);
    if (spec->operation == BW_MULTIPLY) {
        (void)emit_write(program, &length, 0xFC56u, 0x23u); /* divisor 0x0123 for a repeat divide */
        (void)emit_write(program, &length, 0xFC57u, 0x01u);
        (void)emit_write(program, &length, 0xFC52u, 0x34u); /* CD = 0x1234 */
        (void)emit_write(program, &length, 0xFC53u, 0x12u);
        (void)emit_write(program, &length, 0xFC54u, 0xA7u); /* AB = 0x05A7 */
        (void)emit_write(program, &length, 0xFC55u, 0x05u); /* starts the multiply */
    } else if (spec->operation == BW_DIVIDE) {
        (void)emit_write(program, &length, 0xFC56u,
                        (uint8_t)(spec->divide_by_zero ? 0x00u : 0x23u));
        (void)emit_write(program, &length, 0xFC57u,
                        (uint8_t)(spec->divide_by_zero ? 0x00u : 0x01u));
        (void)emit_write(program, &length, 0xFC60u, 0xBAu); /* dividend 0x00FEDCBA */
        (void)emit_write(program, &length, 0xFC61u, 0xDCu);
        (void)emit_write(program, &length, 0xFC62u, 0xFEu);
        (void)emit_write(program, &length, 0xFC63u, 0x00u); /* starts the divide */
    }
    if (spec->pre_addr != 0u) {
        (void)emit_write(program, &length, spec->pre_addr, spec->pre_value);
    }
    if (spec->target != 0u) {
        (void)emit_write(program, &length, spec->target, spec->value);
    }
    if ((spec->reads & BW_READ_STATUS) != 0u) bw_emit_read(program, &length, 0xFC92u, 0x0400u);
    if ((spec->reads & BW_READ_JOYSTICK) != 0u) bw_emit_read(program, &length, 0xFCB0u, 0x0401u);
    if ((spec->reads & BW_READ_SWITCHES) != 0u) bw_emit_read(program, &length, 0xFCB1u, 0x0402u);
    const uint16_t loop_addr = (uint16_t)(0x0200u + (uint16_t)length);
    append(program, &length, 0x4Cu); /* JMP self */
    append(program, &length, (uint8_t)loop_addr);
    append(program, &length, (uint8_t)(loop_addr >> 8));
    return length;
}

static uint16_t bw_command(const bw_spec *spec)
{
    return spec->operation == BW_DIVIDE ? 0xFC63u : 0xFC55u;
}

static suzy_live_machine bw_load(uint32_t profile, uint32_t timing_policy, const bw_spec *spec)
{
    uint8_t program[256];
    const size_t length = bw_build(program, spec);
    test_timing_policy = timing_policy;
    suzy_live_machine live = load_guest_program(profile, program, length);
    test_timing_policy = LYNX_TIMING_POLICY_LEGACY_FLAT5;
    return live;
}

/* One bounded advance that must make exact progress and stop on BUDGET. */
static bool bw_step(lynx_machine *machine, uint64_t ticks)
{
    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    return lynx_advance(machine, ticks, &consumed, &stop) == LYNX_OK &&
           stop == LYNX_STOP_BUDGET && consumed == ticks;
}

/* One-tick steps until one tick before the deadline, bounded by BW_STEP_CAP so a regression
   ends the loop instead of hanging it (T-07.1-04). False when a step made no exact progress
   and when the cap is exhausted before that tick, so the caller's check fails closed. */
static bool bw_step_to_before(lynx_machine *machine, uint64_t deadline)
{
    for (uint32_t step = 0u; step < BW_STEP_CAP && machine->guest_ticks + 1u < deadline; step++) {
        if (!bw_step(machine, 1u)) return false;
    }
    return machine->guest_ticks + 1u >= deadline;
}

static uint16_t bw_word(const uint8_t *regs, uint8_t index)
{
    return (uint16_t)((uint16_t)regs[index] | (uint16_t)((uint16_t)regs[(uint8_t)(index + 1u)] << 8));
}

static uint32_t bw_dword(const uint8_t *regs, uint8_t index)
{
    return (uint32_t)bw_word(regs, index) |
           ((uint32_t)bw_word(regs, (uint8_t)(index + 2u)) << 16);
}

static void bw_put_dword(uint8_t *regs, uint8_t index, uint32_t value)
{
    for (uint8_t i = 0u; i < 4u; i++) regs[(uint8_t)(index + i)] = (uint8_t)(value >> (8u * i));
}

static uint64_t bw_leading_zeroes16(uint16_t value)
{
    uint64_t count = 0u;
    for (uint16_t mask = 0x8000u; mask != 0u && (value & mask) == 0u; mask = (uint16_t)(mask >> 1)) {
        count++;
    }
    return count;
}

/* Test-owned duration model: multiply 44 ticks; divide 176 + 14 per leading zero of the divisor. */
static uint64_t bw_duration(const uint8_t regs[48], bool divide)
{
    return divide ? 176u + 14u * bw_leading_zeroes16(bw_word(regs, 0x16u)) : 44u;
}

/* Test-owned model of a completed operation, computed from the register file. */
static void model_complete(uint8_t regs[48], bool divide)
{
    if (divide) {
        const uint32_t dividend = bw_dword(regs, 0x20u);
        const uint16_t divisor = bw_word(regs, 0x16u);
        bw_put_dword(regs, 0x12u, divisor == 0u ? UINT32_MAX : dividend / divisor);
        bw_put_dword(regs, 0x2Cu, divisor == 0u ? 0u : dividend % divisor);
    } else {
        bw_put_dword(regs, 0x20u, (uint32_t)bw_word(regs, 0x14u) * (uint32_t)bw_word(regs, 0x12u));
    }
}

/* Host-side model of the register effect of the held CPU write against the idle
   device: index = addr & 0x3F, store the value, and an even address also clears the
   next register. It deliberately leaves out two lynx__suzy_write side effects.
   First, the FC53 sign conversion (convert_signed_high in core/suzy.c) changes
   registers only in signed mode and clears a sign latch otherwise; every per-target
   case runs with mode 0, so it is a no-op here. Second, the FC6C warning clear
   writes the separate warning field, not the register file; the FC6C case checks
   that field on its own. The command side effect is checked against start_tick and
   the second completion rather than modelled here. */
static void model_held_write(uint8_t regs[48], uint16_t addr, uint8_t value)
{
    const uint8_t index = (uint8_t)(addr & 0x3Fu);
    regs[index] = value;
    if ((addr & 1u) == 0u && (uint8_t)(index + 1u) < 48u) regs[(uint8_t)(index + 1u)] = 0u;
}

static void bw_check_predicate_table(void)
{
    lynx__suzy_state idle;
    lynx__suzy_init(&idle);
    lynx__suzy_state busy;
    lynx__suzy_init(&busy);
    write_plain_operands(&busy, 0u);
    CHECK(lynx__suzy_write(&busy, 0xFC55u, 0x00u, 0u));
    CHECK(busy.operation != 0u);
    bool expected[256];
    memset(expected, 0, sizeof expected);
    for (size_t r = 0u; r < sizeof bw_blocked_ranges / sizeof bw_blocked_ranges[0]; r++) {
        for (uint8_t i = 0u; i < bw_blocked_ranges[r].count; i++) {
            expected[(uint8_t)(bw_blocked_ranges[r].first + i)] = true;
        }
    }
    bool exact = !lynx__suzy_math_write_blocked(NULL, 0xFC52u);
    uint32_t blocked = 0u;
    for (uint32_t addr = 0xFC00u; addr <= 0xFCFFu; addr++) {
        const bool actual = lynx__suzy_math_write_blocked(&busy, (uint16_t)addr);
        if (actual != expected[addr & 0xFFu]) exact = false;
        if (lynx__suzy_math_write_blocked(&idle, (uint16_t)addr)) exact = false;
        if (actual) {
            blocked++;
            if (addr == 0xFC92u || lynx__input_available((uint16_t)addr) ||
                !lynx__suzy_available((uint16_t)addr)) {
                exact = false;
            }
        }
    }
    CHECK_NAMED(exact && blocked == 28u, "suzy.busy_wait.predicate-table-exact-28");
}

/* One blocked address: held before the deadline, landed in program order at it. */
static void bw_check_target(uint16_t target)
{
    const uint8_t index = (uint8_t)(target & 0x3Fu);
    const bool divide = (index >= 0x12u && index <= 0x15u) || (index >= 0x2Cu && index <= 0x2Fu);
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = divide ? BW_DIVIDE : BW_MULTIPLY;
    spec.divide_by_zero = target == 0xFC6Cu || target == 0xFC6Du;
    spec.target = target;
    spec.value = 0xA5u;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    lynx_machine *machine = live.machine;
    machine->ram[target] = 0x5Au;
    uint64_t start = 0u;
    if (!start_watched_operation(machine, bw_command(&spec), &start)) {
        destroy_live_machine(&live);
        return;
    }
    const uint64_t deadline = machine->suzy.deadline_tick;
    const bool starts_new = target == 0xFC55u || target == 0xFC63u;
    uint8_t before[48];
    memcpy(before, machine->suzy.registers, sizeof before);
    bool progress = true;
    bool held_seen = false;
    bool undisturbed = true;
    bool ready_checked = false;
    bool ready_zero = false;
    bool remainder_checked = false;
    bool remainder_only = true;
    uint64_t ready_first = 0u;
    for (uint32_t step = 0u; step < BW_STEP_CAP && machine->guest_ticks <= deadline; step++) {
        if (!bw_step(machine, 1u)) {
            progress = false;
            break;
        }
        if (busy_wait_held_at(machine, target)) {
            held_seen = true;
            if (memcmp(before, machine->suzy.registers, sizeof before) != 0) undisturbed = false;
            uint32_t cpu_state = UINT32_MAX;
            CHECK_EQ_U64(lynx_read_register(machine, LYNX_REG_CPU_STATE, &cpu_state), LYNX_OK);
            if (!remainder_checked) {
                /* The held write is pending as soon as the cycle before it is granted, so
                   the first held ticks still count down that cycle. It is at most one flat5
                   cycle (5 ticks); a wait stored in cpu_ready_at would be far larger. */
                remainder_checked = true;
                ready_first = machine->cpu_ready_at;
                if (ready_first > machine->guest_ticks + 5u) remainder_only = false;
            }
            const uint64_t left = ready_first > machine->guest_ticks ?
                                      ready_first - machine->guest_ticks : 0u;
            if ((cpu_state >> 24) != left) remainder_only = false;
            if (machine->guest_ticks + 1u == deadline) {
                ready_checked = true;
                ready_zero = (cpu_state >> 24) == 0u;
            }
        }
    }
    uint8_t expected[48];
    memcpy(expected, before, sizeof expected);
    model_complete(expected, divide);
    model_held_write(expected, target, 0xA5u);
    bool landed = progress && held_seen && undisturbed &&
                  machine->guest_ticks == deadline + 1u &&
                  memcmp(machine->suzy.registers, expected, sizeof expected) == 0 &&
                  machine->ram[target] == 0x5Au;
    if (starts_new) {
        landed = landed && machine->suzy.operation == (target == 0xFC55u ? 1u : 2u) &&
                 machine->suzy.start_tick == deadline &&
                 machine->suzy.deadline_tick == deadline + bw_duration(expected, target == 0xFC63u);
    } else {
        landed = landed && machine->suzy.operation == 0u;
    }
    if (target == 0xFC6Cu) landed = landed && machine->suzy.warning == 0u;
    if (target == 0xFC6Du) landed = landed && machine->suzy.warning == 1u;
    if (!landed) {
        fprintf(stderr, "suzy semantic failure: busy write %04X progress=%d held=%d "
                "undisturbed=%d ticks=%llu deadline=%llu\n", (unsigned)target, (int)progress,
                (int)held_seen, (int)undisturbed, (unsigned long long)machine->guest_ticks,
                (unsigned long long)deadline);
    }
    CHECK_NAMED(landed, "suzy.busy_wait.target-lands-after-deadline");
    CHECK_NAMED(ready_checked && ready_zero, "suzy.busy_wait.cpu-state-ready-while-held");
    if (!(remainder_checked && remainder_only)) {
        fprintf(stderr, "suzy semantic failure: busy write %04X CPU_STATE is not the prior "
                "cycle remainder only\n", (unsigned)target);
    }
    CHECK_NAMED(remainder_checked && remainder_only,
                "suzy.busy_wait.cpu-state-prior-cycle-remainder-only");
    if (starts_new && landed) {
        const bool second_divide = target == 0xFC63u;
        const uint64_t second_deadline = machine->suzy.deadline_tick;
        uint8_t second[48];
        memcpy(second, expected, sizeof second);
        model_complete(second, second_divide);
        for (uint32_t step = 0u; step < BW_STEP_CAP && machine->guest_ticks <= second_deadline;
             step++) {
            if (!bw_step(machine, 1u)) break;
        }
        const bool second_landed = machine->suzy.operation == 0u &&
                                   memcmp(machine->suzy.registers, second, sizeof second) == 0;
        if (!second_landed) {
            fprintf(stderr, "suzy semantic failure: busy write %04X second completion differs "
                    "(operation=%u)\n", (unsigned)target, (unsigned)machine->suzy.operation);
        }
        CHECK_NAMED(second_landed, "suzy.busy_wait.target-lands-after-deadline");
    }
    destroy_live_machine(&live);
}

static void bw_check_livelock(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0xA5u;
    suzy_live_machine stepped = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    suzy_live_machine coarse = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (stepped.machine != NULL && coarse.machine != NULL) {
        bool progress = true;
        for (uint32_t call = 0u; call < 400u && progress; call++) {
            progress = bw_step(stepped.machine, 1u);
        }
        progress = progress && bw_step(coarse.machine, 1000u);
        CHECK_NAMED(progress && stepped.machine->guest_ticks == 400u &&
                    coarse.machine->guest_ticks == 1000u &&
                    stepped.machine->suzy.operation == 0u && coarse.machine->suzy.operation == 0u &&
                    stepped.machine->suzy.registers[0x12u] == 0xA5u &&
                    coarse.machine->suzy.registers[0x12u] == 0xA5u,
                    "suzy.busy_wait.livelock-guard-progress");
    }
    destroy_live_machine(&stepped);
    destroy_live_machine(&coarse);
}

/* Writes the wait must not touch land before the deadline: non-backing SCB and
   SPRSYS writes, with status and input reads unaffected. */
static void bw_check_non_backing(void)
{
    static const uint16_t targets[] = {0xFC00u, 0xFC24u, 0xFC2Bu, 0xFC65u, 0xFC92u};
    for (size_t i = 0u; i < sizeof targets / sizeof targets[0]; i++) {
        bw_spec spec;
        memset(&spec, 0, sizeof spec);
        spec.operation = BW_DIVIDE;
        spec.target = targets[i];
        spec.value = targets[i] == 0xFC92u ? 0x08u : 0xA5u;
        suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
        if (live.machine == NULL) {
            destroy_live_machine(&live);
            continue;
        }
        lynx_machine *machine = live.machine;
        uint64_t start = 0u;
        if (start_watched_operation(machine, 0xFC63u, &start)) {
            const uint64_t deadline = machine->suzy.deadline_tick;
            const bool progress = bw_step_to_before(machine, deadline);
            const bool landed = targets[i] == 0xFC92u
                ? machine->video.lefthand == 1u
                : machine->suzy.registers[targets[i] & 0x3Fu] == 0xA5u;
            const bool lands_early = progress && machine->suzy.operation != 0u && landed;
            if (!lands_early) {
                fprintf(stderr, "suzy semantic failure: non-backing write %04X progress=%d "
                        "busy=%d landed=%d\n", (unsigned)targets[i], (int)progress,
                        (int)(machine->suzy.operation != 0u), (int)landed);
            }
            CHECK_NAMED(lands_early, "suzy.busy_wait.non-backing-lands-before-deadline");
        }
        destroy_live_machine(&live);
    }

    bw_spec reads;
    memset(&reads, 0, sizeof reads);
    reads.operation = BW_DIVIDE;
    reads.reads = BW_READ_STATUS | BW_READ_JOYSTICK | BW_READ_SWITCHES;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &reads);
    if (live.machine != NULL) {
        lynx_machine *machine = live.machine;
        CHECK_EQ_U64(lynx_set_input(machine, LYNX_INPUT_A | LYNX_INPUT_PAUSE), LYNX_OK);
        uint64_t start = 0u;
        if (start_watched_operation(machine, 0xFC63u, &start)) {
            const uint64_t deadline = machine->suzy.deadline_tick;
            const bool progress = bw_step_to_before(machine, deadline);
            const bool reads_early = progress && machine->suzy.operation != 0u &&
                                     (machine->ram[0x0400u] & 0x80u) != 0u &&
                                     machine->ram[0x0401u] == 0x01u &&
                                     machine->ram[0x0402u] == 0x01u;
            if (!reads_early) {
                fprintf(stderr, "suzy semantic failure: status/joystick/switches reads before the "
                        "deadline status=%02X joystick=%02X switches=%02X\n",
                        (unsigned)machine->ram[0x0400u], (unsigned)machine->ram[0x0401u],
                        (unsigned)machine->ram[0x0402u]);
            }
            CHECK_NAMED(reads_early, "suzy.busy_wait.non-backing-lands-before-deadline");
        }
    }
    destroy_live_machine(&live);
}

static void bw_check_hole(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_DIVIDE;
    spec.target = 0xFC30u;
    spec.value = 0xA5u;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine != NULL) {
        uint64_t consumed = UINT64_MAX;
        lynx_stop_reason stop = LYNX_STOP_BUDGET;
        const lynx_status status = lynx_advance(live.machine, 1000u, &consumed, &stop);
        CHECK_NAMED(status == LYNX_OK && stop == LYNX_STOP_UNAVAILABLE && consumed < 1000u &&
                    live.machine->cpu.req_addr == 0xFC30u && live.machine->suzy.operation != 0u &&
                    live.machine->guest_ticks < live.machine->suzy.deadline_tick,
                    "suzy.busy_wait.hole-still-unavailable");
    }
    destroy_live_machine(&live);
}

/* MAPCTL hides Suzy: the same address is RAM, so nothing waits. */
static void bw_check_ram_routed(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_DIVIDE;
    spec.pre_addr = 0xFFF9u;
    spec.pre_value = 0x01u;
    spec.target = 0xFC52u;
    spec.value = 0xA5u;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine != NULL) {
        lynx_machine *machine = live.machine;
        uint64_t start = 0u;
        if (start_watched_operation(machine, 0xFC63u, &start)) {
            const uint64_t deadline = machine->suzy.deadline_tick;
            const bool progress = bw_step_to_before(machine, deadline);
            CHECK_NAMED(progress && machine->suzy.operation != 0u &&
                        machine->ram[0xFC52u] == 0xA5u && machine->suzy.registers[0x12u] == 0u,
                        "suzy.busy_wait.ram-routed-no-wait");
        }
    }
    destroy_live_machine(&live);
}

/* Flat test content has no Suzy at the CPU bus: the same address is plain RAM. The
   operation is started on the device record directly so the predicate is true. */
static void bw_check_flat(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.target = 0xFC52u;
    spec.value = 0xA5u;
    uint8_t program[64];
    const size_t length = bw_build(program, &spec);
    void *allocation = NULL;
    lynx_machine *machine = make_machine(LYNX_PROFILE_LYNX1, &allocation);
    if (machine != NULL) {
        CHECK_EQ_U64(lynx__load_flat_test_image(machine, program, length, 0x0200u), LYNX_OK);
        static const suzy_write divide[] = {
            {0xFC56u, 0x23u}, {0xFC57u, 0x01u}, {0xFC60u, 0xBAu},
            {0xFC61u, 0xDCu}, {0xFC62u, 0xFEu}, {0xFC63u, 0x00u}
        };
        for (size_t i = 0u; i < sizeof divide / sizeof divide[0]; i++) {
            CHECK(lynx__suzy_write(&machine->suzy, divide[i].addr, divide[i].value,
                                   machine->guest_ticks));
        }
        const bool blockable = lynx__suzy_math_write_blocked(&machine->suzy, 0xFC52u);
        const uint64_t deadline = machine->suzy.deadline_tick;
        const bool progress = bw_step_to_before(machine, deadline);
        CHECK_NAMED(blockable && progress && machine->suzy.operation != 0u &&
                    machine->ram[0xFC52u] == 0xA5u && machine->suzy.registers[0x12u] == 0u,
                    "suzy.busy_wait.flat-content-no-wait");
        lynx_machine_deinit(machine);
    }
    free(allocation);
}

/* D-04. A forged active operation whose deadline is before guest time cannot come
   from restore (lynx__suzy_valid rejects it) or from the public API (the scheduler
   applies completion at the deadline); only an internal poke makes it. The wait is
   not applied, so the write reaches lynx__suzy_write and is refused. This pins the
   refusal, not the suzy_pending conjunct in the wait condition: lynx__suzy_next
   already reports no deadline for a stale one, so the check would pass without that
   conjunct (review IN-01). */
static void bw_check_stale_deadline(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.target = 0xFC52u;
    spec.value = 0xA5u;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    lynx_machine *machine = live.machine;
    CHECK(bw_step(machine, 3u));
    static const suzy_write divide[] = {
        {0xFC56u, 0x23u}, {0xFC57u, 0x01u}, {0xFC60u, 0xBAu},
        {0xFC61u, 0xDCu}, {0xFC62u, 0xFEu}, {0xFC63u, 0x00u}
    };
    for (size_t i = 0u; i < sizeof divide / sizeof divide[0]; i++) {
        CHECK(lynx__suzy_write(&machine->suzy, divide[i].addr, divide[i].value,
                               machine->guest_ticks));
    }
    machine->suzy.deadline_tick = machine->guest_ticks - 1u;
    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    const lynx_status status = lynx_advance(machine, 1000u, &consumed, &stop);
    const bool refused = status == LYNX_OK && stop == LYNX_STOP_UNAVAILABLE && consumed < 1000u &&
                         machine->cpu.req_addr == 0xFC52u && machine->suzy.operation != 0u &&
                         machine->suzy.registers[0x12u] == 0u;
    uint8_t *before = malloc(sizeof *machine);
    bool repeat_refused = false;
    if (before != NULL) {
        memcpy(before, machine, sizeof *machine);
        repeat_refused = lynx_advance(machine, 10u, &consumed, &stop) == LYNX_OK &&
                         stop == LYNX_STOP_UNAVAILABLE && consumed == 0u &&
                         memcmp(before, machine, sizeof *machine) == 0;
    }
    free(before);
    CHECK_NAMED(refused && repeat_refused, "suzy.busy_wait.stale-deadline-degrades-to-refusal");
    destroy_live_machine(&live);
}

/* Three repeats of the terminal stop: each returns OK and UNAVAILABLE with consumed 0 and
   leaves the whole instance byte-identical. */
static bool bw_terminal_repeats(lynx_machine *machine)
{
    uint8_t *before = malloc(sizeof *machine);
    bool terminal = before != NULL;
    for (uint32_t repeat = 0u; repeat < 3u && terminal; repeat++) {
        uint64_t consumed = UINT64_MAX;
        lynx_stop_reason stop = LYNX_STOP_BUDGET;
        memcpy(before, machine, sizeof *machine);
        terminal = lynx_advance(machine, 1000u, &consumed, &stop) == LYNX_OK &&
                   stop == LYNX_STOP_UNAVAILABLE && consumed == 0u &&
                   memcmp(before, machine, sizeof *machine) == 0;
    }
    free(before);
    return terminal;
}

/* D-05. The terminal case. A command write whose operation cannot complete by the
   guest-time limit is refused by deadline_fits in lynx__suzy_write. The run stops
   UNAVAILABLE with guest time still below the limit and every repeat makes no
   progress, which differs from the guest-time-limit BUDGET return with consumed 0. */
static void bw_check_headroom(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    lynx_machine *machine = live.machine;
    bool pending = false;
    for (uint32_t step = 0u; step < 400u && !pending; step++) {
        CHECK(bw_step(machine, 1u));
        pending = machine->cpu.req_addr == 0xFC55u && (machine->cpu.req_flags & LYNX__CF_WRITE) != 0u;
    }
    CHECK(pending);
    const uint64_t limit = UINT64_MAX - (uint64_t)LYNX__TICK_HEADROOM;
    machine->guest_ticks = limit - 43u;
    machine->cpu_ready_at = machine->guest_ticks;
    machine->audio.next_sample_tick = UINT64_MAX;
    lynx__timer_init(&machine->timer_bank);
    lynx__video_init(&machine->video, LYNX_TIMING_POLICY_LEGACY_FLAT5);
    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    const lynx_status status = lynx_advance(machine, 1000u, &consumed, &stop);
    bool terminal = status == LYNX_OK && stop == LYNX_STOP_UNAVAILABLE &&
                    machine->guest_ticks < limit && machine->suzy.operation == 0u &&
                    machine->cpu.req_addr == 0xFC55u;
    terminal = terminal && bw_terminal_repeats(machine);
    CHECK_NAMED(pending && terminal, "suzy.busy_wait.headroom-terminal-unavailable");
    destroy_live_machine(&live);
}

/* D-05, held-repeat variant. A repeat command (FC55 behind a busy multiply, or FC63 behind a
   busy divide by zero, 400 ticks) held behind the running operation is performed at the old
   deadline, and its new operation cannot complete before the guest-time limit. The first call
   spends the wait (consumed above 0), the old operation completes and publishes its result,
   and the held command is then refused with the request kept; the repeat value 0x06 differs
   from the first command's value, so a store would show in the register file. Every repeat
   returns UNAVAILABLE with consumed 0 and an unchanged instance. The shift moves guest time,
   the ready tick and the operation window together so the Suzy record stays valid. */
static void bw_check_headroom_held_repeat(bool divide)
{
    const uint16_t command = divide ? 0xFC63u : 0xFC55u;
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = divide ? BW_DIVIDE : BW_MULTIPLY;
    spec.divide_by_zero = divide;
    spec.target = command;
    spec.value = 0x06u;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine == NULL) {
        destroy_live_machine(&live);
        return;
    }
    lynx_machine *machine = live.machine;
    bool held = false;
    for (uint32_t step = 0u; step < BW_STEP_CAP && !held; step++) {
        CHECK(bw_step(machine, 1u));
        held = busy_wait_held_at(machine, command);
    }
    CHECK_NAMED(held, "suzy.busy_wait.headroom-terminal-held-repeat-observed");
    if (!held) {
        destroy_live_machine(&live);
        return;
    }
    uint8_t expected[48];
    memcpy(expected, machine->suzy.registers, sizeof expected);
    model_complete(expected, divide);
    const uint64_t limit = UINT64_MAX - (uint64_t)LYNX__TICK_HEADROOM;
    const uint64_t delta = (limit - 20u) - machine->suzy.deadline_tick;
    machine->guest_ticks += delta;
    machine->cpu_ready_at += delta;
    machine->suzy.start_tick += delta;
    machine->suzy.deadline_tick += delta;
    machine->audio.next_sample_tick = UINT64_MAX;
    lynx__timer_init(&machine->timer_bank);
    lynx__video_init(&machine->video, LYNX_TIMING_POLICY_LEGACY_FLAT5);
    CHECK(lynx__suzy_valid(&machine->suzy, machine->guest_ticks));
    uint64_t consumed = UINT64_MAX;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    const lynx_status status = lynx_advance(machine, 1000u, &consumed, &stop);
    bool terminal = status == LYNX_OK && stop == LYNX_STOP_UNAVAILABLE &&
                    consumed > 0u && consumed < 1000u && machine->guest_ticks < limit &&
                    machine->suzy.operation == 0u && machine->cpu.req_addr == command &&
                    (machine->cpu.req_flags & LYNX__CF_WRITE) != 0u &&
                    memcmp(machine->suzy.registers, expected, sizeof expected) == 0;
    if (!terminal) {
        fprintf(stderr, "suzy semantic failure: held repeat %04X status=%d stop=%u consumed=%llu "
                "operation=%u request=%04X\n", (unsigned)command, (int)status, (unsigned)stop,
                (unsigned long long)consumed, (unsigned)machine->suzy.operation,
                (unsigned)machine->cpu.req_addr);
    }
    terminal = terminal && bw_terminal_repeats(machine);
    CHECK_NAMED(terminal, "suzy.busy_wait.headroom-terminal-held-repeat");
    destroy_live_machine(&live);
}

/* INP-01. A JOYSTICK read that follows a held math write is granted after the wait,
   so it samples the logical input in effect at that post-wait grant tick. The read
   moves with the held write by the existing grant rule, not by a new input rule. */
static void bw_check_input_grant(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0xA5u;
    spec.reads = BW_READ_JOYSTICK;
    suzy_live_machine control = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    suzy_live_machine subject = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    suzy_live_machine silent = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (control.machine != NULL && subject.machine != NULL && silent.machine != NULL) {
        CHECK_EQ_U64(lynx_set_input(control.machine, LYNX_INPUT_A), LYNX_OK);
        bool progress = bw_step(control.machine, 600u) && bw_step(silent.machine, 600u);
        bool held = false;
        for (uint32_t step = 0u; step < BW_STEP_CAP && !held && progress; step++) {
            progress = bw_step(subject.machine, 1u);
            held = busy_wait_held_at(subject.machine, 0xFC52u);
        }
        /* strictly between the first held tick and the deadline */
        progress = progress && bw_step(subject.machine, 1u) &&
                   busy_wait_held_at(subject.machine, 0xFC52u) &&
                   subject.machine->guest_ticks + 1u < subject.machine->suzy.deadline_tick;
        CHECK_EQ_U64(lynx_set_input(subject.machine, LYNX_INPUT_A), LYNX_OK);
        progress = progress && bw_step(subject.machine, 600u - subject.machine->guest_ticks);
        CHECK_NAMED(held && progress && silent.machine->ram[0x0401u] == 0x00u &&
                    control.machine->ram[0x0401u] == 0x01u &&
                    subject.machine->ram[0x0401u] == control.machine->ram[0x0401u],
                    "suzy.busy_wait.input-read-after-wait-samples-grant-tick");
    }
    destroy_live_machine(&control);
    destroy_live_machine(&subject);
    destroy_live_machine(&silent);
}

/* ---- determinism and interaction matrix for the wait ---- */

typedef struct bw_combo {
    uint32_t profile;
    uint32_t timing;
} bw_combo;

static const bw_combo bw_combos[] = {
    {LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5},
    {LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_VIDEO_POLICY1},
    {LYNX_PROFILE_LYNX2, LYNX_TIMING_POLICY_LEGACY_FLAT5},
    {LYNX_PROFILE_LYNX2, LYNX_TIMING_POLICY_VIDEO_POLICY1}
};

enum { BW_NOP_STRIDE = 7, BW_NOP_OFFSET = 0, BW_IRQ_COUNT_CAP = 60 };

static bool bw_suzy_equal(const lynx__suzy_state *a, const lynx__suzy_state *b)
{
    return memcmp(a->registers, b->registers, sizeof a->registers) == 0 &&
           a->sign_ab == b->sign_ab && a->sign_cd == b->sign_cd && a->mode == b->mode &&
           a->warning == b->warning && a->carry == b->carry && a->unsafe == b->unsafe &&
           a->operation == b->operation && a->latched_modes == b->latched_modes &&
           a->latched_ab == b->latched_ab && a->latched_cd == b->latched_cd &&
           a->latched_np == b->latched_np && a->latched_dividend == b->latched_dividend &&
           a->latched_accumulator == b->latched_accumulator &&
           a->latched_sign_ab == b->latched_sign_ab &&
           a->latched_sign_cd == b->latched_sign_cd &&
           a->start_tick == b->start_tick && a->deadline_tick == b->deadline_tick;
}

/* The canonical digest, guest ticks, raw RAM and every Suzy field agree. */
static bool bw_same(const lynx_machine *a, const lynx_machine *b)
{
    uint8_t digest_a[32];
    uint8_t digest_b[32];
    uint64_t ticks_a = 0u;
    uint64_t ticks_b = 1u;
    return lynx_state_digest(a, digest_a) == LYNX_OK && lynx_state_digest(b, digest_b) == LYNX_OK &&
           memcmp(digest_a, digest_b, sizeof digest_a) == 0 &&
           lynx_guest_ticks(a, &ticks_a) == LYNX_OK && lynx_guest_ticks(b, &ticks_b) == LYNX_OK &&
           ticks_a == ticks_b && memcmp(a->ram, b->ram, sizeof a->ram) == 0 &&
           bw_suzy_equal(&a->suzy, &b->suzy);
}

/* Timer 0 asserts an interrupt and the routine at 0x0300 stores a marker. */
static void bw_arm_irq(lynx_machine *machine, uint8_t timer_count)
{
    static const uint8_t isr[] = {0xA9u, 0xA5u, 0x8Du, 0x01u, 0x04u, 0x4Cu, 0x05u, 0x03u};
    machine->mapctl = 0x08u; /* vectors come from RAM */
    machine->ram[0xFFFEu] = 0x00u;
    machine->ram[0xFFFFu] = 0x03u;
    memcpy(&machine->ram[0x0300u], isr, sizeof isr);
    machine->timer_bank.timers[0].count = timer_count;
    machine->timer_bank.timers[0].control_a = 0x88u;
}

static suzy_live_machine bw_make(const bw_combo *combo, const bw_spec *spec, uint8_t irq_count)
{
    suzy_live_machine live = bw_load(combo->profile, combo->timing, spec);
    if (live.machine != NULL && irq_count != 0u) bw_arm_irq(live.machine, irq_count);
    return live;
}

/* What an uninterrupted one-tick run of a guest shows about its held write. */
typedef struct bw_window {
    bool found;
    uint64_t first_held;  /* T: the first tick at which the write is held */
    uint64_t deadline;    /* D: the operation's deadline */
    bool held_before_deadline;
    bool irq_pending_while_held;
    uint64_t landed_at;   /* first tick the held write is visible in the register file */
    uint64_t isr_at;      /* first tick the program counter is in the interrupt routine */
} bw_window;

static void bw_probe(const bw_combo *combo, const bw_spec *spec, uint8_t irq_count,
                     uint64_t horizon, bw_window *window)
{
    memset(window, 0, sizeof *window);
    suzy_live_machine live = bw_make(combo, spec, irq_count);
    if (live.machine != NULL) {
        lynx_machine *machine = live.machine;
        for (uint64_t step = 0u; step < horizon; step++) {
            if (!bw_step(machine, 1u)) break;
            const bool held = busy_wait_held_at(machine, spec->target);
            if (held && !window->found) {
                window->found = true;
                window->first_held = machine->guest_ticks;
                window->deadline = machine->suzy.deadline_tick;
            }
            if (held && machine->timer_bank.pending != 0u) window->irq_pending_while_held = true;
            if (window->found && machine->guest_ticks + 1u == window->deadline) {
                window->held_before_deadline = held;
            }
            if (window->landed_at == 0u &&
                machine->suzy.registers[spec->target & 0x3Fu] == spec->value) {
                window->landed_at = machine->guest_ticks;
            }
            if (window->isr_at == 0u && machine->cpu.pc >= 0x0300u && machine->cpu.pc < 0x0310u) {
                window->isr_at = machine->guest_ticks;
            }
        }
    }
    destroy_live_machine(&live);
}

/* Two-chunk splits at every tick in [T-5, D+5] equal one uninterrupted advance. */
static void busy_wait_split_matrix(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0x77u;
    for (size_t c = 0u; c < sizeof bw_combos / sizeof bw_combos[0]; c++) {
        const bw_combo *combo = &bw_combos[c];
        bw_window window;
        bw_probe(combo, &spec, 0u, 400u, &window);
        const bool observed = window.found && window.first_held > 5u &&
                              window.first_held < window.deadline;
        if (!observed) {
            fprintf(stderr, "suzy semantic failure: split window not observed (profile %u timing %u)\n",
                    (unsigned)combo->profile, (unsigned)combo->timing);
        }
        CHECK_NAMED(observed, "suzy.busy_wait.split-held-observed");
        if (!observed) continue;
        const uint64_t final_tick = window.deadline + 40u;
        suzy_live_machine reference = bw_make(combo, &spec, 0u);
        bool equal = reference.machine != NULL && bw_step(reference.machine, final_tick);
        bool held_inside = true;
        for (uint64_t split = window.first_held - 5u; equal && split <= window.deadline + 5u;
             split++) {
            suzy_live_machine candidate = bw_make(combo, &spec, 0u);
            bool ok = candidate.machine != NULL && bw_step(candidate.machine, split);
            if (ok && split >= window.first_held && split < window.deadline &&
                !busy_wait_held_at(candidate.machine, spec.target)) {
                held_inside = false;
            }
            ok = ok && bw_step(candidate.machine, final_tick - split) &&
                 bw_same(reference.machine, candidate.machine);
            if (!ok) {
                fprintf(stderr, "suzy semantic failure: split at %llu differs (profile %u timing %u)\n",
                        (unsigned long long)split, (unsigned)combo->profile, (unsigned)combo->timing);
                equal = false;
            }
            destroy_live_machine(&candidate);
        }
        if (!held_inside) {
            fprintf(stderr, "suzy semantic failure: a split inside the wait was not held "
                    "(profile %u timing %u)\n", (unsigned)combo->profile, (unsigned)combo->timing);
        }
        CHECK_NAMED(held_inside, "suzy.busy_wait.split-held-observed");
        CHECK_NAMED(equal, "suzy.busy_wait.split-equivalence");
        destroy_live_machine(&reference);
    }
}

/* A snapshot saved at every tick in [T-5, D+5], restored into a fresh instance, continues
   to the uninterrupted state. Saves inside [T, D) are asserted held. */
static void busy_wait_snapshot_matrix(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0x77u;
    for (size_t c = 0u; c < sizeof bw_combos / sizeof bw_combos[0]; c++) {
        const bw_combo *combo = &bw_combos[c];
        bw_window window;
        bw_probe(combo, &spec, 0u, 400u, &window);
        if (!window.found || window.first_held <= 5u || window.first_held >= window.deadline) {
            CHECK_NAMED(false, "suzy.busy_wait.snapshot-saved-mid-wait");
            continue;
        }
        const uint64_t final_tick = window.deadline + 40u;
        suzy_live_machine reference = bw_make(combo, &spec, 0u);
        bool equal = reference.machine != NULL && bw_step(reference.machine, final_tick);
        bool held_at_save = true;
        uint32_t saved_mid_wait = 0u;
        for (uint64_t split = window.first_held - 5u; equal && split <= window.deadline + 5u;
             split++) {
            suzy_live_machine saver = bw_make(combo, &spec, 0u);
            suzy_live_machine restored = bw_make(combo, &spec, 0u);
            bool ok = saver.machine != NULL && restored.machine != NULL &&
                      bw_step(saver.machine, split);
            if (ok && split >= window.first_held && split < window.deadline) {
                if (busy_wait_held_at(saver.machine, spec.target)) saved_mid_wait++;
                else held_at_save = false;
            }
            size_t size = 0u;
            uint8_t *blob = ok ? save_snapshot_blob(saver.machine, &size) : NULL;
            ok = ok && blob != NULL && lynx_snapshot_restore(restored.machine, blob, size) == LYNX_OK &&
                 bw_step(restored.machine, final_tick - split) &&
                 bw_same(reference.machine, restored.machine);
            if (!ok) {
                fprintf(stderr, "suzy semantic failure: snapshot at %llu differs (profile %u timing %u)\n",
                        (unsigned long long)split, (unsigned)combo->profile, (unsigned)combo->timing);
                equal = false;
            }
            free(blob);
            destroy_live_machine(&saver);
            destroy_live_machine(&restored);
        }
        CHECK_NAMED(held_at_save && saved_mid_wait >= 1u, "suzy.busy_wait.snapshot-saved-mid-wait");
        CHECK_NAMED(equal, "suzy.busy_wait.midwait-snapshot-equivalence");
        destroy_live_machine(&reference);
    }
}

/* Alignment sweep over NOP padding: coarse, one-tick and irregular slicing, plus a
   snapshot at the first held tick, agree. Padding moves the deadline across the
   refresh and sample lattices; the video refresh lattice itself is never written. */
static void busy_wait_nop_sweep(void)
{
    static const uint64_t irregular[] = {1u, 7u, 29u, 113u, 3u};
    uint32_t held_programs[2][2] = {{0u, 0u}, {0u, 0u}};
    bool equal = true;
    for (uint32_t op = 0u; op < 2u; op++) {
        for (uint32_t timing = 0u; timing <= 1u; timing++) {
            const bw_combo combo = {LYNX_PROFILE_LYNX1, timing};
            const uint32_t limit = op == 0u ? 60u : 150u;
            const uint64_t final_tick = op == 0u ? 700u : 1000u;
            for (uint32_t nops = BW_NOP_OFFSET; nops <= limit; nops += BW_NOP_STRIDE) {
                bw_spec spec;
                memset(&spec, 0, sizeof spec);
                spec.operation = op == 0u ? BW_MULTIPLY : BW_DIVIDE;
                spec.divide_by_zero = true;
                spec.nops = nops;
                spec.target = 0xFC52u;
                spec.value = 0x77u;
                suzy_live_machine reference = bw_make(&combo, &spec, 0u);
                suzy_live_machine stepped = bw_make(&combo, &spec, 0u);
                suzy_live_machine sliced = bw_make(&combo, &spec, 0u);
                suzy_live_machine restored = bw_make(&combo, &spec, 0u);
                bool ok = reference.machine != NULL && stepped.machine != NULL &&
                          sliced.machine != NULL && restored.machine != NULL;
                bool held = false;
                uint8_t *blob = NULL;
                size_t blob_size = 0u;
                uint64_t blob_tick = 0u;
                if (ok) {
                    ok = bw_step(reference.machine, final_tick);
                    for (uint64_t tick = 0u; ok && tick < final_tick; tick++) {
                        ok = bw_step(stepped.machine, 1u);
                        if (ok && !held && busy_wait_held_at(stepped.machine, spec.target)) {
                            held = true;
                            blob_tick = stepped.machine->guest_ticks;
                            blob = save_snapshot_blob(stepped.machine, &blob_size);
                        }
                    }
                    uint64_t done = 0u;
                    for (size_t i = 0u; ok && done < final_tick; i++) {
                        uint64_t chunk = irregular[i % (sizeof irregular / sizeof irregular[0])];
                        if (chunk > final_tick - done) chunk = final_tick - done;
                        ok = bw_step(sliced.machine, chunk);
                        done += chunk;
                    }
                    ok = ok && bw_same(reference.machine, stepped.machine) &&
                         bw_same(reference.machine, sliced.machine);
                    if (ok && held) {
                        ok = blob != NULL &&
                             lynx_snapshot_restore(restored.machine, blob, blob_size) == LYNX_OK &&
                             bw_step(restored.machine, final_tick - blob_tick) &&
                             bw_same(reference.machine, restored.machine);
                    }
                }
                if (!ok) {
                    fprintf(stderr, "suzy semantic failure: nop sweep op %u timing %u nops %u differs\n",
                            (unsigned)op, (unsigned)timing, (unsigned)nops);
                    equal = false;
                }
                if (held) held_programs[op][timing]++;
                free(blob);
                destroy_live_machine(&reference);
                destroy_live_machine(&stepped);
                destroy_live_machine(&sliced);
                destroy_live_machine(&restored);
            }
        }
    }
    printf("# nop sweep held programs: multiply/flat5=%u multiply/video1=%u "
           "divide/flat5=%u divide/video1=%u\n", (unsigned)held_programs[0][0],
           (unsigned)held_programs[0][1], (unsigned)held_programs[1][0],
           (unsigned)held_programs[1][1]);
    CHECK_NAMED(held_programs[0][0] >= 1u && held_programs[0][1] >= 1u &&
                held_programs[1][0] >= 1u && held_programs[1][1] >= 1u,
                "suzy.busy_wait.nop-sweep-held-minimum");
    CHECK_NAMED(equal, "suzy.busy_wait.nop-sweep-equivalence");
}

/* The smallest timer 0 count whose interrupt is asserted while the write is held. */
static uint8_t bw_pick_irq_count(const bw_combo *combo, const bw_spec *spec)
{
    for (uint8_t count = 1u; count <= BW_IRQ_COUNT_CAP; count++) {
        bw_window window;
        bw_probe(combo, spec, count, 700u, &window);
        if (window.found && window.irq_pending_while_held && window.held_before_deadline) {
            return count;
        }
    }
    return 0u;
}

/* D-08. With interrupts enabled and a timer interrupt asserted during the wait, the
   held store is visible before the routine's first fetch. T and D are taken from the
   interrupt guest's own uninterrupted run. Both CPU profiles and both timing policies. */
static void busy_wait_irq_order(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.cli = true;
    spec.operation = BW_DIVIDE;
    spec.divide_by_zero = true;
    spec.target = 0xFC52u;
    spec.value = 0x77u;
    for (size_t c = 0u; c < sizeof bw_combos / sizeof bw_combos[0]; c++) {
        const bw_combo *combo = &bw_combos[c];
        const uint8_t count = bw_pick_irq_count(combo, &spec);
        bw_window window;
        bw_probe(combo, &spec, count, 1000u, &window);
        const bool asserted = count != 0u && window.found && window.irq_pending_while_held;
        const bool splits_held = window.found && window.first_held > 1u &&
                                 window.first_held < window.deadline &&
                                 window.held_before_deadline;
        CHECK_NAMED(asserted, "suzy.busy_wait.irq-asserted-mid-wait");
        CHECK_NAMED(splits_held, "suzy.busy_wait.irq-held-at-splits");
        if (!asserted || !splits_held) continue;
        const uint64_t first = window.first_held;
        const uint64_t deadline = window.deadline;
        const uint64_t final_tick = deadline + 150u;
        suzy_live_machine reference = bw_make(combo, &spec, count);
        bool ok = reference.machine != NULL && bw_step(reference.machine, final_tick);
        CHECK_NAMED(ok && window.landed_at != 0u && window.isr_at != 0u &&
                    window.landed_at <= window.isr_at &&
                    reference.machine->ram[0x0401u] == 0xA5u &&
                    reference.machine->suzy.registers[0x12u] == 0x77u,
                    "suzy.busy_wait.irq-after-held-store");
        bool equal = ok;
        const uint64_t splits[] = {first - 1u, first, deadline - 1u, deadline, deadline + 1u};
        for (size_t i = 0u; equal && i < sizeof splits / sizeof splits[0]; i++) {
            suzy_live_machine candidate = bw_make(combo, &spec, count);
            bool same = candidate.machine != NULL && bw_step(candidate.machine, splits[i]);
            if (same && (splits[i] == first || splits[i] == deadline - 1u) &&
                !busy_wait_held_at(candidate.machine, spec.target)) {
                CHECK_NAMED(false, "suzy.busy_wait.irq-held-at-splits");
            }
            same = same && bw_step(candidate.machine, final_tick - splits[i]) &&
                   bw_same(reference.machine, candidate.machine);
            if (!same) equal = false;
            destroy_live_machine(&candidate);
        }
        const uint64_t saves[] = {first, first + (deadline - first) / 2u, deadline - 1u};
        for (size_t i = 0u; equal && i < sizeof saves / sizeof saves[0]; i++) {
            suzy_live_machine saver = bw_make(combo, &spec, count);
            suzy_live_machine restored = bw_make(combo, &spec, 0u);
            bool same = saver.machine != NULL && restored.machine != NULL &&
                        bw_step(saver.machine, saves[i]);
            if (same && !busy_wait_held_at(saver.machine, spec.target)) {
                CHECK_NAMED(false, "suzy.busy_wait.irq-held-at-splits");
            }
            size_t size = 0u;
            uint8_t *blob = same ? save_snapshot_blob(saver.machine, &size) : NULL;
            same = same && blob != NULL &&
                   lynx_snapshot_restore(restored.machine, blob, size) == LYNX_OK &&
                   bw_step(restored.machine, final_tick - saves[i]) &&
                   bw_same(reference.machine, restored.machine);
            if (!same) equal = false;
            free(blob);
            destroy_live_machine(&saver);
            destroy_live_machine(&restored);
        }
        if (!equal) {
            fprintf(stderr, "suzy semantic failure: irq-pending run differs (profile %u timing %u)\n",
                    (unsigned)combo->profile, (unsigned)combo->timing);
        }
        CHECK_NAMED(equal, "suzy.busy_wait.irq-pending-equivalence");
        destroy_live_machine(&reference);
    }
    printf("# irq order exercised for lynx1/lynx2 x flat5/video1 (four combinations)\n");
}

/* OUTPUT back-pressure with the write held. VIDEO_POLICY1, PCM capacity 1, NOP padding
   so a divide straddles a sample. The padding is searched until a call stops OUTPUT
   while the write is held; the resumed run equals a plain advance to the same tick. */
static void busy_wait_av_backpressure(void)
{
    static uint8_t pens[LYNX_FRAME_PENS_CAPACITY];
    static uint8_t palettes[LYNX_FRAME_PALETTE_CAPACITY];
    static uint64_t line_ticks[LYNX_FRAME_LINE_TICKS_CAPACITY];
    const bw_combo combo = {LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_VIDEO_POLICY1};
    bool held_stop = false;
    bool equal = false;
    for (uint32_t nops = 30u; nops <= 80u && !held_stop; nops++) {
        bw_spec spec;
        memset(&spec, 0, sizeof spec);
        spec.operation = BW_DIVIDE;
        spec.divide_by_zero = true;
        spec.nops = nops;
        spec.target = 0xFC52u;
        spec.value = 0x77u;
        suzy_live_machine capture = bw_make(&combo, &spec, 0u);
        suzy_live_machine reference = bw_make(&combo, &spec, 0u);
        if (capture.machine == NULL || reference.machine == NULL) {
            destroy_live_machine(&capture);
            destroy_live_machine(&reference);
            break;
        }
        lynx_pcm_frame pcm[1];
        lynx_audio_event events[LYNX_AV_MIN_EVENT_CAPACITY];
        lynx_av_buffers buffers;
        memset(&buffers, 0, sizeof buffers);
        buffers.struct_size = sizeof buffers;
        buffers.frame.struct_size = sizeof buffers.frame;
        buffers.frame.pens = pens;
        buffers.frame.pens_capacity = sizeof pens;
        buffers.frame.palettes = palettes;
        buffers.frame.palettes_capacity = sizeof palettes;
        buffers.frame.line_ticks = line_ticks;
        buffers.frame.line_ticks_capacity = sizeof line_ticks / sizeof line_ticks[0];
        buffers.pcm = pcm;
        buffers.pcm_capacity = 1u;
        buffers.events = events;
        buffers.event_capacity = LYNX_AV_MIN_EVENT_CAPACITY;
        uint64_t total = 0u;
        bool ok = true;
        bool stopped_held = false;
        for (uint32_t call = 0u; call < 60u && total < 1600u && ok; call++) {
            lynx_av_result result;
            memset(&result, 0, sizeof result);
            result.struct_size = sizeof result;
            const lynx_status status = lynx_advance_av(capture.machine, 1600u - total, &buffers,
                                                       &result);
            if (status != LYNX_OK || result.stop == LYNX_STOP_UNAVAILABLE ||
                (result.ticks_consumed == 0u && result.stop != LYNX_STOP_OUTPUT)) {
                ok = false;
                break;
            }
            total += result.ticks_consumed;
            if (result.stop == LYNX_STOP_OUTPUT &&
                busy_wait_held_at(capture.machine, spec.target)) {
                stopped_held = true;
            }
        }
        if (stopped_held) {
            held_stop = true;
            equal = ok && total == 1600u && bw_step(reference.machine, total) &&
                    bw_same(capture.machine, reference.machine);
            printf("# av output stop while held at nops=%u\n", (unsigned)nops);
        }
        destroy_live_machine(&capture);
        destroy_live_machine(&reference);
    }
    CHECK_NAMED(held_stop, "suzy.busy_wait.av-output-stop-mid-wait");
    CHECK_NAMED(equal, "suzy.busy_wait.av-output-backpressure");
}

/* Reset and load issued while the write is held equal a fresh reset and a fresh load. */
static void busy_wait_reset_load(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0x77u;
    const uint8_t replacement_program[] = {0x4Cu, 0x00u, 0x02u};
    uint8_t object[32];
    const size_t object_length = make_program_object(object, sizeof object, replacement_program,
                                                     sizeof replacement_program, 0x0200u);
    CHECK(object_length != 0u);
    for (size_t c = 0u; c < sizeof bw_combos / sizeof bw_combos[0]; c++) {
        const bw_combo *combo = &bw_combos[c];
        suzy_live_machine reset_busy = bw_make(combo, &spec, 0u);
        suzy_live_machine reset_fresh = bw_make(combo, &spec, 0u);
        suzy_live_machine load_busy = bw_make(combo, &spec, 0u);
        suzy_live_machine load_fresh = bw_make(combo, &spec, 0u);
        if (reset_busy.machine != NULL && reset_fresh.machine != NULL &&
            load_busy.machine != NULL && load_fresh.machine != NULL) {
            bool reset_held = false;
            bool load_held = false;
            for (uint32_t step = 0u; step < BW_STEP_CAP && !(reset_held && load_held); step++) {
                if (!reset_held) {
                    CHECK(bw_step(reset_busy.machine, 1u));
                    reset_held = busy_wait_held_at(reset_busy.machine, spec.target);
                }
                if (!load_held) {
                    CHECK(bw_step(load_busy.machine, 1u));
                    load_held = busy_wait_held_at(load_busy.machine, spec.target);
                }
            }
            CHECK_NAMED(reset_held && load_held, "suzy.busy_wait.reset-load-issued-mid-wait");
            CHECK_EQ_U64(lynx_reset(reset_busy.machine), LYNX_OK);
            CHECK_EQ_U64(lynx_reset(reset_fresh.machine), LYNX_OK);
            CHECK_EQ_U64(lynx_load_bll(load_busy.machine, object, object_length), LYNX_OK);
            CHECK_EQ_U64(lynx_load_bll(load_fresh.machine, object, object_length), LYNX_OK);
            CHECK_NAMED(reset_busy.machine->suzy.operation == 0u &&
                        memcmp(reset_busy.machine, reset_fresh.machine, sizeof *reset_busy.machine) == 0 &&
                        load_busy.machine->suzy.operation == 0u &&
                        memcmp(load_busy.machine, load_fresh.machine, sizeof *load_busy.machine) == 0,
                        "suzy.busy_wait.reset-load-midwait");
        }
        destroy_live_machine(&reset_busy);
        destroy_live_machine(&reset_fresh);
        destroy_live_machine(&load_busy);
        destroy_live_machine(&load_fresh);
    }
}

/* SMR-03 idempotency and independence: two sequential fresh runs and two interleaved
   instances (alternating calls with different slicing) of the same guest agree. Each
   interleaved instance is observed held, so the comparison spans a real wait. */
static void busy_wait_interleaved(void)
{
    static const uint64_t chunks_a[] = {1u, 1u, 2u};
    static const uint64_t chunks_b[] = {1u, 3u, 2u};
    const bw_combo combo = {LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5};
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0x77u;
    const uint64_t final_tick = 500u;
    suzy_live_machine first = bw_make(&combo, &spec, 0u);
    suzy_live_machine second = bw_make(&combo, &spec, 0u);
    suzy_live_machine left = bw_make(&combo, &spec, 0u);
    suzy_live_machine right = bw_make(&combo, &spec, 0u);
    if (first.machine != NULL && second.machine != NULL && left.machine != NULL &&
        right.machine != NULL) {
        bool progress = bw_step(first.machine, final_tick);
        progress = progress && bw_step(second.machine, final_tick);
        uint64_t done_left = 0u;
        uint64_t done_right = 0u;
        bool held_left = false;
        bool held_right = false;
        for (size_t i = 0u; progress && (done_left < final_tick || done_right < final_tick) &&
                            i < 1000u; i++) {
            uint64_t chunk = chunks_a[i % (sizeof chunks_a / sizeof chunks_a[0])];
            if (chunk > final_tick - done_left) chunk = final_tick - done_left;
            if (chunk != 0u) {
                progress = bw_step(left.machine, chunk);
                done_left += chunk;
                held_left = held_left || busy_wait_held_at(left.machine, spec.target);
            }
            chunk = chunks_b[i % (sizeof chunks_b / sizeof chunks_b[0])];
            if (chunk > final_tick - done_right) chunk = final_tick - done_right;
            if (progress && chunk != 0u) {
                progress = bw_step(right.machine, chunk);
                done_right += chunk;
                held_right = held_right || busy_wait_held_at(right.machine, spec.target);
            }
        }
        CHECK_NAMED(held_left && held_right, "suzy.busy_wait.interleaved-held-observed");
        CHECK_NAMED(progress && done_left == final_tick && done_right == final_tick &&
                    bw_same(first.machine, second.machine) &&
                    bw_same(first.machine, left.machine) && bw_same(first.machine, right.machine),
                    "suzy.busy_wait.interleaved-instances");
    }
    destroy_live_machine(&first);
    destroy_live_machine(&second);
    destroy_live_machine(&left);
    destroy_live_machine(&right);
}

static int case_busy_wait(void)
{
    bw_check_predicate_table();
    for (size_t r = 0u; r < sizeof bw_blocked_ranges / sizeof bw_blocked_ranges[0]; r++) {
        for (uint8_t i = 0u; i < bw_blocked_ranges[r].count; i++) {
            bw_check_target((uint16_t)(0xFC00u + bw_blocked_ranges[r].first + i));
        }
    }
    bw_check_livelock();
    bw_check_non_backing();
    bw_check_hole();
    bw_check_ram_routed();
    bw_check_flat();
    bw_check_stale_deadline();
    bw_check_headroom();
    bw_check_headroom_held_repeat(false);
    bw_check_headroom_held_repeat(true);
    bw_check_input_grant();
    busy_wait_split_matrix();
    busy_wait_snapshot_matrix();
    busy_wait_nop_sweep();
    busy_wait_irq_order();
    busy_wait_av_backpressure();
    busy_wait_reset_load();
    busy_wait_interleaved();
    return check_failures == 0 ? 0 : 1;
}

/* Mutation control for the wait: removing the single wait line must fail only this
   assertion. Every loop is bounded so the mutant cannot hang. */
static int case_fault_wait(void)
{
    bw_spec spec;
    memset(&spec, 0, sizeof spec);
    spec.operation = BW_MULTIPLY;
    spec.target = 0xFC52u;
    spec.value = 0xA5u;
    suzy_live_machine live = bw_load(LYNX_PROFILE_LYNX1, LYNX_TIMING_POLICY_LEGACY_FLAT5, &spec);
    if (live.machine != NULL) {
        bool progress = true;
        for (uint32_t call = 0u; call < 300u && progress; call++) {
            progress = bw_step(live.machine, 1u);
        }
        CHECK_NAMED(progress && live.machine->suzy.operation == 0u &&
                        live.machine->suzy.registers[0x12u] == 0xA5u,
                    "suzy.fault.busy-write-held-until-completion");
    }
    destroy_live_machine(&live);
    return check_failures == 0 ? 0 : 1;
}

static bool fault_advance_exact(lynx_machine *machine, uint64_t ticks)
{
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    return machine != NULL && lynx_advance(machine, ticks, &consumed, &stop) == LYNX_OK &&
           consumed == ticks && stop == LYNX_STOP_BUDGET;
}

static bool fault_wait_for_write(lynx_machine *machine, uint16_t address, uint8_t value,
                                 uint64_t budget)
{
    if (machine == NULL || lynx_watch_configure(machine, address, 1u) != LYNX_OK)
        return false;
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_UNAVAILABLE;
    if (lynx_advance(machine, budget, &consumed, &stop) != LYNX_OK || stop != LYNX_STOP_WATCH)
        return false;
    lynx_watch_event event;
    memset(&event, 0, sizeof event);
    return lynx_watch_get(machine, &event) == LYNX_OK && event.hit == 1u &&
           event.address == address && event.value == value;
}

static suzy_live_machine fault_phase9_guest(const suzy_write *writes, size_t count)
{
    const uint32_t previous_policy = test_timing_policy;
    test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
    suzy_live_machine live = load_guest_writes(LYNX_PROFILE_LYNX1, writes, count);
    test_timing_policy = previous_policy;
    return live;
}

static void fault_install_cycle_scb(lynx_machine *machine, uint16_t scb)
{
    uint8_t bytes[11] = {0xC0u, 0x88u, 0x20u, (uint8_t)scb, (uint8_t)(scb >> 8), 0x00u, 0x04u, 0u,
                         0u,    0u,    0u};
    memcpy(machine->ram + scb, bytes, sizeof bytes);
    machine->ram[0x0400u] = 0u;
}

static int case_fault_phase9(const char *selected)
{
#define RUN_PHASE9(name) (selected == NULL || strcmp(selected, (name)) == 0)
    const suzy_write start_bus_off[] = {
        {0xFC10u, 0x00u}, {0xFC11u, 0x03u}, {0xFC90u, 0x00u}, {0xFC91u, 0x01u}};
    if (RUN_PHASE9("launch_busy"))
    {
        suzy_live_machine launch =
            fault_phase9_guest(start_bus_off, sizeof start_bus_off / sizeof start_bus_off[0]);
        const bool launched = fault_wait_for_write(launch.machine, 0xFC91u, 0x01u, 1000u);
        CHECK_NAMED(launched && launch.machine != NULL && launch.machine->sprite.busy == 1u,
                    "suzy.fault.phase9.launch-latches-busy");
        destroy_live_machine(&launch);
    }

    if (RUN_PHASE9("sprgo_clear"))
    {
        const suzy_write clear_go[] = {{0xFC10u, 0x00u},
                                       {0xFC11u, 0x03u},
                                       {0xFC90u, 0x00u},
                                       {0xFC91u, 0x01u},
                                       {0xFC91u, 0x00u}};
        suzy_live_machine clear =
            fault_phase9_guest(clear_go, sizeof clear_go / sizeof clear_go[0]);
        const bool started_before_clear =
            fault_wait_for_write(clear.machine, 0xFC91u, 0x01u, 1000u) &&
            clear.machine->sprite.busy == 1u;
        const bool cleared_write = fault_wait_for_write(clear.machine, 0xFC91u, 0x00u, 1000u);
        CHECK_NAMED(started_before_clear && cleared_write && clear.machine != NULL &&
                        clear.machine->sprite.busy == 0u &&
                        clear.machine->sprite.done_pending == 0u,
                    "suzy.fault.phase9.sprgo-clear-cancels-without-done");
        destroy_live_machine(&clear);
    }

    if (RUN_PHASE9("stop_boundary"))
    {
        const suzy_write stop_guest[] = {{0xFC10u, 0x00u}, {0xFC11u, 0x03u}, {0xFC90u, 0x00u},
                                         {0xFC91u, 0x01u}, {0xFC92u, 0x02u}, {0xFC90u, 0x01u},
                                         {0xFD91u, 0x00u}};
        suzy_live_machine stop =
            fault_phase9_guest(stop_guest, sizeof stop_guest / sizeof stop_guest[0]);
        if (stop.machine != NULL)
        {
            fault_install_cycle_scb(stop.machine, 0x0300u);
            fault_install_cycle_scb(stop.machine, 0x0320u);
            stop.machine->ram[0x0303u] = 0x20u;
            stop.machine->ram[0x0304u] = 0x03u;
        }
        const bool stopped_budget = fault_advance_exact(stop.machine, 300u);
        CHECK_NAMED(stopped_budget && stop.machine != NULL && stop.machine->sprite.busy == 0u &&
                        stop.machine->sprite.done_pending == 1u &&
                        stop.machine->sprite.chain_counter < 100u,
                    "suzy.fault.phase9.sprsys-stop-takes-effect-at-current-boundary");
        destroy_live_machine(&stop);
    }

    if (RUN_PHASE9("bus_off_pause"))
    {
        suzy_live_machine pause =
            fault_phase9_guest(start_bus_off, sizeof start_bus_off / sizeof start_bus_off[0]);
        if (pause.machine != NULL)
        {
            fault_install_cycle_scb(pause.machine, 0x0300u);
            pause.machine->ram[0x0303u] = 0u;
            pause.machine->ram[0x0304u] = 0u;
        }
        const bool pause_launch = fault_wait_for_write(pause.machine, 0xFC91u, 0x01u, 1000u);
        if (pause.machine != NULL)
            pause.machine->sprite.cpu_sleeping = 1u;
        const bool disabled_hold = fault_advance_exact(pause.machine, 20u) &&
                                   pause.machine->sprite.busy == 1u &&
                                   pause.machine->sprite.chain_counter == 0u;
        if (pause.machine != NULL)
            pause.machine->sprite.bus_enabled = 1u;
        bool got_grant = false;
        for (uint32_t step = 0u; pause.machine != NULL && step < 8u && !got_grant; step++)
        {
            got_grant =
                fault_advance_exact(pause.machine, 1u) && pause.machine->sprite.grant_kind == 1u;
        }
        const uint32_t at_pause = pause.machine != NULL ? pause.machine->sprite.chain_counter : 0u;
        if (pause.machine != NULL)
            pause.machine->sprite.bus_enabled = 0u;
        const bool paused = got_grant && fault_advance_exact(pause.machine, 12u) &&
                            pause.machine->sprite.chain_counter == at_pause &&
                            pause.machine->sprite.grant_kind == 0u;
        if (pause.machine != NULL)
            pause.machine->sprite.bus_enabled = 1u;
        const bool resumed = fault_advance_exact(pause.machine, 300u) &&
                             pause.machine->sprite.busy == 0u &&
                             pause.machine->sprite.done_pending == 1u;
        CHECK_NAMED(pause_launch && disabled_hold && paused && resumed,
                    "suzy.fault.phase9.bus-off-launch-pause-resume");
        destroy_live_machine(&pause);
    }

    if (RUN_PHASE9("done_sticky"))
    {
        suzy_live_machine sticky =
            fault_phase9_guest(start_bus_off, sizeof start_bus_off / sizeof start_bus_off[0]);
        if (sticky.machine != NULL)
            sticky.machine->sprite.done_pending = 1u;
        const bool sticky_launch = fault_wait_for_write(sticky.machine, 0xFC91u, 0x01u, 1000u);
        const bool sticky_budget = fault_advance_exact(sticky.machine, 100u);
        CHECK_NAMED(sticky_launch && sticky_budget && sticky.machine != NULL &&
                        sticky.machine->sprite.busy == 1u &&
                        sticky.machine->sprite.done_pending == 1u,
                    "suzy.fault.phase9.launch-preserves-sticky-done");
        destroy_live_machine(&sticky);
    }

    if (RUN_PHASE9("ack_value"))
    {
        const suzy_write acknowledge[] = {{0xFD90u, 0xA5u}};
        suzy_live_machine ack =
            fault_phase9_guest(acknowledge, sizeof acknowledge / sizeof acknowledge[0]);
        if (ack.machine != NULL)
            ack.machine->sprite.done_pending = 1u;
        const bool ack_budget = fault_advance_exact(ack.machine, 100u);
        CHECK_NAMED(ack_budget && ack.machine != NULL && ack.machine->sprite.done_pending == 0u,
                    "suzy.fault.phase9.acknowledgement-ignores-data");
        destroy_live_machine(&ack);
    }

    if (RUN_PHASE9("irq_wake_resleep"))
    {
        /* A timer IRQ wakes a masked guest; after its pending latch is cleared,
           the same busy sprite permits the guest to sleep again. */
        static const suzy_write irq_setup[] = {{0xFC10u, 0x00u}, {0xFC11u, 0x03u}, {0xFC90u, 0x01u},
                                               {0xFC91u, 0x01u}, {0xFD00u, 0x04u}, {0xFD02u, 0x04u},
                                               {0xFD01u, 0x88u}};
        uint8_t irq_program[128];
        size_t irq_length = 0u;
        for (size_t i = 0u; i < sizeof irq_setup / sizeof irq_setup[0]; i++)
        {
            (void)emit_write(irq_program, &irq_length, irq_setup[i].addr, irq_setup[i].value);
        }
        append(irq_program, &irq_length, 0x78u); /* SEI: IRQ wakes without vector entry. */
        append(irq_program, &irq_length, 0x9Cu);
        append(irq_program, &irq_length, 0x91u);
        append(irq_program, &irq_length, 0xFDu); /* first CPUSLEEP */
        append(irq_program, &irq_length, 0xA9u);
        append(irq_program, &irq_length, 0xA5u);
        append(irq_program, &irq_length, 0x8Du);
        append(irq_program, &irq_length, 0x00u);
        append(irq_program, &irq_length, 0x04u); /* wake marker */
        append(irq_program, &irq_length, 0x9Cu);
        append(irq_program, &irq_length, 0x91u);
        append(irq_program, &irq_length, 0xFDu); /* second CPUSLEEP */
        const uint16_t irq_loop = (uint16_t)(0x0200u + (uint16_t)irq_length);
        append(irq_program, &irq_length, 0x4Cu);
        append(irq_program, &irq_length, (uint8_t)irq_loop);
        append(irq_program, &irq_length, (uint8_t)(irq_loop >> 8));
        const uint32_t previous_policy = test_timing_policy;
        test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
        suzy_live_machine irq = load_guest_program(LYNX_PROFILE_LYNX1, irq_program, irq_length);
        test_timing_policy = previous_policy;
        if (irq.machine != NULL)
            fault_install_cycle_scb(irq.machine, 0x0300u);
        const bool irq_woke = fault_wait_for_write(irq.machine, 0x0400u, 0xA5u, 1000u);
        bool reslept = false;
        if (irq_woke && irq.machine != NULL)
        {
            irq.machine->timer_bank.pending = 0u;
            irq.machine->wake_pending = 0u;
            if (irq.machine->sprite.busy == 0u)
            {
                irq.machine->sprite.busy = 1u;
                irq.machine->sprite.bus_enabled = 1u;
                irq.machine->sprite.phase = 1u;
                irq.machine->sprite.scb = 0x0300u;
                irq.machine->sprite.scb_length = 11u;
            }
            reslept = fault_wait_for_write(irq.machine, 0xFD91u, 0u, 100u) &&
                      irq.machine->sprite.cpu_sleeping == 1u;
        }
        CHECK_NAMED(irq_woke && reslept, "suzy.fault.phase9.irq-wake-and-re-sleep");
        destroy_live_machine(&irq);
    }

    if (RUN_PHASE9("pending_irq_i_set"))
    {
        uint8_t sleep_program[16];
        size_t sleep_length = 0u;
        append(sleep_program, &sleep_length, 0x9Cu);
        append(sleep_program, &sleep_length, 0x91u);
        append(sleep_program, &sleep_length, 0xFDu);
        append(sleep_program, &sleep_length, 0x4Cu);
        append(sleep_program, &sleep_length, 0x05u);
        append(sleep_program, &sleep_length, 0x02u);
        const uint32_t sleep_policy = test_timing_policy;
        test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
        suzy_live_machine pending =
            load_guest_program(LYNX_PROFILE_LYNX1, sleep_program, sleep_length);
        test_timing_policy = sleep_policy;
        if (pending.machine != NULL)
        {
            fault_install_cycle_scb(pending.machine, 0x0300u);
            pending.machine->sprite.busy = 1u;
            pending.machine->sprite.bus_enabled = 1u;
            pending.machine->sprite.phase = 1u;
            pending.machine->sprite.scb = 0x0300u;
            pending.machine->sprite.scb_length = 11u;
            pending.machine->cpu.p = (uint8_t)(pending.machine->cpu.p | 0x04u);
            pending.machine->timer_bank.pending = 1u;
            pending.machine->wake_pending = 1u;
        }
        const bool pending_write = fault_wait_for_write(pending.machine, 0xFD91u, 0u, 100u);
        if (pending.machine != NULL)
        {
            pending.machine->sprite.cpu_sleeping = 1u;
            (void)lynx__machine_set_bus_hold(pending.machine, pending.machine->bus_hold);
        }
        CHECK_NAMED(pending_write && pending.machine != NULL &&
                        pending.machine->sprite.cpu_sleeping == 0u &&
                        pending.machine->timer_bank.pending == 1u &&
                        (pending.machine->cpu.p & 0x04u) != 0u,
                    "suzy.fault.phase9.pending-irq-with-I-set-blocks-sleep");
        destroy_live_machine(&pending);
    }

    if (RUN_PHASE9("idle_sleep"))
    {
        uint8_t idle_program[16];
        size_t idle_length = 0u;
        append(idle_program, &idle_length, 0x78u);
        append(idle_program, &idle_length, 0x9Cu);
        append(idle_program, &idle_length, 0x91u);
        append(idle_program, &idle_length, 0xFDu);
        const uint32_t idle_policy = test_timing_policy;
        test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
        suzy_live_machine idle = load_guest_program(LYNX_PROFILE_LYNX1, idle_program, idle_length);
        test_timing_policy = idle_policy;
        if (idle.machine != NULL)
            idle.machine->sprite.bus_enabled = 1u;
        const bool idle_write = fault_wait_for_write(idle.machine, 0xFD91u, 0u, 100u);
        CHECK_NAMED(idle_write && idle.machine != NULL && idle.machine->sprite.cpu_sleeping == 0u,
                    "suzy.fault.phase9.idle-sleep-falls-through");
        destroy_live_machine(&idle);
    }

    if (RUN_PHASE9("bus_off_sleep"))
    {
        uint8_t bus_off_program[16];
        size_t bus_off_length = 0u;
        append(bus_off_program, &bus_off_length, 0x78u);
        append(bus_off_program, &bus_off_length, 0x9Cu);
        append(bus_off_program, &bus_off_length, 0x91u);
        append(bus_off_program, &bus_off_length, 0xFDu);
        const uint32_t bus_off_policy = test_timing_policy;
        test_timing_policy = LYNX_TIMING_POLICY_SUZY1;
        suzy_live_machine bus_off =
            load_guest_program(LYNX_PROFILE_LYNX1, bus_off_program, bus_off_length);
        test_timing_policy = bus_off_policy;
        if (bus_off.machine != NULL)
        {
            fault_install_cycle_scb(bus_off.machine, 0x0300u);
            bus_off.machine->sprite.busy = 1u;
            bus_off.machine->sprite.bus_enabled = 0u;
            bus_off.machine->sprite.phase = 1u;
            bus_off.machine->sprite.scb = 0x0300u;
            bus_off.machine->sprite.scb_length = 11u;
        }
        const bool bus_off_write = fault_wait_for_write(bus_off.machine, 0xFD91u, 0u, 100u);
        CHECK_NAMED(bus_off_write && bus_off.machine != NULL &&
                        bus_off.machine->sprite.cpu_sleeping == 0u,
                    "suzy.fault.phase9.bus-off-sleep-falls-through");
        destroy_live_machine(&bus_off);
    }
#undef RUN_PHASE9
    if (selected != NULL && strcmp(selected, "launch_busy") != 0 &&
        strcmp(selected, "sprgo_clear") != 0 && strcmp(selected, "stop_boundary") != 0 &&
        strcmp(selected, "bus_off_pause") != 0 && strcmp(selected, "done_sticky") != 0 &&
        strcmp(selected, "ack_value") != 0 && strcmp(selected, "irq_wake_resleep") != 0 &&
        strcmp(selected, "pending_irq_i_set") != 0 && strcmp(selected, "idle_sleep") != 0 &&
        strcmp(selected, "bus_off_sleep") != 0)
    {
        fprintf(stderr, "unknown phase-9 fault control '%s'\n", selected);
        return 2;
    }
    return check_failures == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc != 2 || argv[1] == NULL || argv[1][0] == '\0')
    {
        fprintf(stderr, "usage: lynx-test-suzy <case>\n");
        return 2;
    }
    const char *phase9_selected = NULL;
    if (strncmp(argv[1], "fault_phase9_", 13u) == 0)
    {
        phase9_selected = argv[1] + 13u;
    }
    if (strcmp(argv[1], "tracer") != 0 && strcmp(argv[1], "snapshot_tracer") != 0 &&
        strcmp(argv[1], "painter_literal") != 0 &&
        strcmp(argv[1], "painter_packed") != 0 &&
        strcmp(argv[1], "painter_geometry") != 0 &&
        strcmp(argv[1], "painter_collision") != 0 &&
        strcmp(argv[1], "painter_alias") != 0 &&
        strcmp(argv[1], "painter_bounds") != 0 &&
        strcmp(argv[1], "painter_seeded") != 0 &&
        strcmp(argv[1], "painter_control_scale") != 0 &&
        strcmp(argv[1], "painter_control_clip") != 0 &&
        strcmp(argv[1], "painter_control_collision") != 0 &&
        strcmp(argv[1], "painter_control_bounds") != 0 &&
        strcmp(argv[1], "arithmetic") != 0 && strcmp(argv[1], "flags") != 0 &&
        strcmp(argv[1], "registers") != 0 && strcmp(argv[1], "lifecycle") != 0 &&
        strcmp(argv[1], "snapshot_refusal") != 0 && strcmp(argv[1], "fault_decoder") != 0 &&
        strcmp(argv[1], "fault_result") != 0 && strcmp(argv[1], "fault_completion") != 0 &&
        strcmp(argv[1], "fault_snapshot") != 0 && strcmp(argv[1], "reset_load") != 0 &&
        strcmp(argv[1], "coarse_deadline") != 0 && strcmp(argv[1], "busy_wait") != 0 &&
        strcmp(argv[1], "fault_wait") != 0 && strcmp(argv[1], "fault_phase9") != 0 &&
        phase9_selected == NULL)
    {
        fprintf(stderr, "lynx-test-suzy: unknown case '%s'\n", argv[1]);
        return 2;
    }
    printf("TAP version 13\n1..1\n");
    int result = 0;
    if (strcmp(argv[1], "snapshot_tracer") == 0)
        result = case_snapshot_tracer();
    else if (strcmp(argv[1], "painter_literal") == 0)
        result = case_painter_literal();
    else if (strcmp(argv[1], "painter_packed") == 0)
        result = case_painter_packed();
    else if (strcmp(argv[1], "painter_geometry") == 0)
        result = case_painter_geometry();
    else if (strcmp(argv[1], "painter_collision") == 0)
        result = case_painter_collision();
    else if (strcmp(argv[1], "painter_alias") == 0)
        result = case_painter_alias();
    else if (strcmp(argv[1], "painter_bounds") == 0)
        result = case_painter_bounds();
    else if (strcmp(argv[1], "painter_seeded") == 0)
        result = case_painter_seeded();
    else if (strcmp(argv[1], "painter_control_scale") == 0)
        result = case_painter_control_scale();
    else if (strcmp(argv[1], "painter_control_clip") == 0)
        result = case_painter_control_clip();
    else if (strcmp(argv[1], "painter_control_collision") == 0)
        result = case_painter_control_collision();
    else if (strcmp(argv[1], "painter_control_bounds") == 0)
        result = case_painter_control_bounds();
    else if (strcmp(argv[1], "arithmetic") == 0)
        result = case_arithmetic();
    else if (strcmp(argv[1], "flags") == 0) result = case_flags();
    else if (strcmp(argv[1], "registers") == 0) result = case_registers();
    else if (strcmp(argv[1], "lifecycle") == 0) result = case_lifecycle();
    else if (strcmp(argv[1], "snapshot_refusal") == 0) result = case_snapshot_refusal();
    else if (strcmp(argv[1], "fault_decoder") == 0) result = case_fault_decoder();
    else if (strcmp(argv[1], "fault_result") == 0) result = case_fault_result();
    else if (strcmp(argv[1], "fault_completion") == 0) result = case_fault_completion();
    else if (strcmp(argv[1], "fault_snapshot") == 0) result = case_fault_snapshot();
    else if (strcmp(argv[1], "reset_load") == 0) result = case_reset_load();
    else if (strcmp(argv[1], "coarse_deadline") == 0) result = case_coarse_deadline();
    else if (strcmp(argv[1], "busy_wait") == 0) result = case_busy_wait();
    else if (strcmp(argv[1], "fault_wait") == 0) result = case_fault_wait();
    else if (strcmp(argv[1], "fault_phase9") == 0) result = case_fault_phase9(NULL);
    else if (phase9_selected != NULL) result = case_fault_phase9(phase9_selected);
    else result = case_tracer();
    printf("%s 1 - suzy.%s\n", result == 0 ? "ok" : "not ok", argv[1]);
    return result;
}
