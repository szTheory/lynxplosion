/* The public header alone, compiled as C17 with warnings fatal. Including
   only "lynxplosion.h" proves the header is self-contained. The static
   assertions pin the sizes and values the snapshot format and the runner
   depend on, and the function-pointer table pins every public signature: a
   changed declaration stops this file compiling. */
#include "lynxplosion.h"

_Static_assert(sizeof(lynx_status) == 4, "status is 32 bits");
_Static_assert(sizeof(lynx_stop_reason) == 4, "stop reason is 32 bits");
_Static_assert(sizeof(lynx_config) == 32, "config layout");
_Static_assert(offsetof(lynx_config, timing_policy) == 24, "legacy config field offset");
_Static_assert(sizeof(lynx_machine_options) == 8, "machine options layout");
_Static_assert(offsetof(lynx_machine_options, flags) == 4, "machine options field offset");
_Static_assert(sizeof(lynx_uart_tx_row) == 16, "UART TX row layout");
_Static_assert(LYNX_UART_TX_CAPACITY == 64u, "UART TX observation bound");
_Static_assert(LYNX_UART_TX_FLAG_NINTH == 1u, "UART ninth-bit flag value");
_Static_assert(LYNX_UART_TX_FLAG_BREAK == 2u, "UART break flag value");
_Static_assert(offsetof(lynx_uart_tx_row, byte) == 8, "UART TX byte offset");
_Static_assert(offsetof(lynx_uart_tx_row, flags) == 9, "UART TX flags offset");
_Static_assert(offsetof(lynx_uart_tx_row, reserved) == 10, "UART TX reserved offset");
/* The uint64_t ram_seed gives lynx_identity 8-byte alignment, so the appended
   shim_signature_profile (a uint32_t at offset 136) ends at byte 140 and the
   compiler pads the struct to 144; the trailing 4 bytes are alignment padding. */
_Static_assert(sizeof(lynx_identity) == 144, "identity layout");
_Static_assert(offsetof(lynx_identity, payload_sha256) == 104, "identity payload digest offset");
_Static_assert(offsetof(lynx_identity, shim_signature_profile) == 136,
               "identity shim signature profile offset");
_Static_assert(sizeof(lynx_audio_event) == 16, "audio event layout");
_Static_assert(sizeof(lynx_pcm_frame) == 4, "PCM frame layout");
_Static_assert(sizeof(lynx_av_buffers) == 96, "A/V buffers layout");
_Static_assert(sizeof(lynx_av_result) == 72, "A/V result layout");
_Static_assert(sizeof(lynx_frame_buffers) == 56, "frame buffers layout");
_Static_assert(sizeof(lynx_frame_result) == 48, "frame result layout");
_Static_assert(sizeof(lynx_watch_event) == 32, "watch event layout");
_Static_assert(sizeof(lynx_trace_record) == 16, "trace record is a fixed 16-byte ABI");
_Static_assert(offsetof(lynx_trace_record, addr) == 8, "trace record addr offset");
_Static_assert(offsetof(lynx_trace_record, value) == 10, "trace record value offset");
_Static_assert(offsetof(lynx_trace_record, flags) == 11, "trace record flags offset");
_Static_assert(offsetof(lynx_trace_record, kind) == 12, "trace record kind offset");
_Static_assert(offsetof(lynx_trace_record, reserved) == 13, "trace record reserved offset");
_Static_assert(sizeof(lynx_trace_state) == 40, "trace status layout");
_Static_assert(LYNX_TRACE_KIND_CPU_FETCH == 1, "trace kind cpu fetch id");
_Static_assert(LYNX_TRACE_KIND_BUS_READ == 2, "trace kind bus read id");
_Static_assert(LYNX_TRACE_KIND_BUS_WRITE == 3, "trace kind bus write id");
_Static_assert(LYNX_CONTENT_BS93 == 2, "BS93 content format id");
_Static_assert(LYNX_CONTENT_LNX == 3, "LNX content format id");
_Static_assert(LYNX_STARTUP_A == 1, "tier A startup id");
_Static_assert(LYNX_STARTUP_CART == 2, "cart startup id");
_Static_assert(LYNX_STARTUP_SHIM == 3, "shim startup id");
_Static_assert(LYNX_SHIM_SIGNATURE_NONE == 0, "shim signature profile none id");
_Static_assert(LYNX_SHIM_SIGNATURE_PINNED == 1, "shim signature profile pinned id");
_Static_assert(LYNX_SHIM_SIGNATURE_CC65_V219 == 2, "shim signature profile cc65 v219 id");
_Static_assert(LYNX_STOP_HALT == 3, "stop reason HALT value");
_Static_assert(LYNX_STOP_WATCH == 2, "stop reason WATCH value");
_Static_assert(LYNX_STOP_UNDEFINED == 4, "stop reason UNDEFINED value");
_Static_assert(LYNX_STOP_UNAVAILABLE == 5, "stop reason UNAVAILABLE value");
_Static_assert(LYNX_STOP_OUTPUT == 6, "stop reason OUTPUT value");
_Static_assert(LYNX_ERR_UNAVAILABLE == 10, "status UNAVAILABLE value");
_Static_assert(LYNX_ERR_LNX_MAGIC == 11, "status LNX_MAGIC value");
_Static_assert(LYNX_ERR_LNX_VERSION == 12, "status LNX_VERSION value");
_Static_assert(LYNX_ERR_LNX_PAGE == 13, "status LNX_PAGE value");
_Static_assert(LYNX_ERR_LNX_SIZE == 14, "status LNX_SIZE value");
_Static_assert(LYNX_ERR_LNX_NO_ENTRY == 15, "status LNX_NO_ENTRY value");
_Static_assert(LYNX_ERR_LNX_STAGE1 == 16, "status LNX_STAGE1 value");
_Static_assert(LYNX_ERR_LNX_WINDOW == 17, "status LNX_WINDOW value");
_Static_assert(LYNX_ERR_LNX_1MB == 18, "status LNX_1MB value");
_Static_assert(LYNX_ERR_LNX_EEPROM == 19, "status LNX_EEPROM value");
_Static_assert(LYNX_ERR_SAVE_KEY == 20, "status SAVE_KEY value");
_Static_assert(LYNX_PROFILE_NONE == 0, "profile id none");
_Static_assert(LYNX_PROFILE_LYNX1 == 1, "profile id lynx1");
_Static_assert(LYNX_PROFILE_LYNX2 == 2, "profile id lynx2");
_Static_assert(LYNX_TIMING_POLICY_LEGACY_FLAT5 == 0, "legacy timing policy id");
_Static_assert(LYNX_TIMING_POLICY_VIDEO_POLICY1 == 1, "Video Policy 1 id");
_Static_assert(LYNX_TIMING_POLICY_VIDEO_POLICY2 == 2, "Video Policy 2 id");
_Static_assert(LYNX_TIMING_POLICY_SUZY1 == 3, "SUZY1 timing policy id");
_Static_assert(LYNX_REG_CPU_STATE == 6, "register id CPU_STATE");
_Static_assert(LYNX_REG_CPU_LATCH == 7, "register id CPU_LATCH");
_Static_assert(LYNX_REG_MAPCTL == 8, "register id MAPCTL");
_Static_assert(LYNX_REG_COUNT == 9, "register count");
_Static_assert(LYNX_ADDRESS_SPACE == 0x10000u, "address space size");
_Static_assert(LYNX_API_VERSION == 5u, "API version value");

static void (*const config_default_fn)(lynx_config *) = lynx_config_default;
static const char *(*const profile_name_fn)(uint32_t) = lynx_profile_name;
static size_t (*const machine_size_fn)(void) = lynx_machine_size;
static size_t (*const machine_align_fn)(void) = lynx_machine_align;
static lynx_status (*const machine_init_fn)(void *, size_t, const lynx_config *,
                                            lynx_machine **) = lynx_machine_init;
static lynx_status (*const machine_init_ex_fn)(void *, size_t, const lynx_config *,
                                                const lynx_machine_options *,
                                                lynx_machine **) = lynx_machine_init_ex;
static lynx_status (*const uart_drain_tx_fn)(lynx_machine *, lynx_uart_tx_row *,
                                              size_t, size_t *) = lynx_uart_drain_tx;
static void (*const machine_deinit_fn)(lynx_machine *) = lynx_machine_deinit;
static lynx_status (*const reset_fn)(lynx_machine *) = lynx_reset;
/* Normal content startup uses the complete BS93 container. */
static lynx_status (*const load_bll_fn)(lynx_machine *, const uint8_t *, size_t) = lynx_load_bll;
static lynx_status (*const load_lnx_fn)(lynx_machine *, const uint8_t *, size_t) = lynx_load_lnx;
static lynx_status (*const load_lnx_shim_fn)(lynx_machine *, const uint8_t *, size_t) =
    lynx_load_lnx_shim;
static lynx_status (*const eeprom_key_fn)(const lynx_machine *, uint8_t *) =
    lynx_eeprom_key;
static lynx_status (*const eeprom_load_fn)(lynx_machine *, const uint8_t *,
                                           const uint8_t *, size_t) = lynx_eeprom_load;
static lynx_status (*const eeprom_save_fn)(const lynx_machine *, const uint8_t *,
                                           uint8_t *, size_t) = lynx_eeprom_save;
static lynx_status (*const advance_fn)(lynx_machine *, uint64_t, uint64_t *,
                                       lynx_stop_reason *) = lynx_advance;
static lynx_status (*const set_input_fn)(lynx_machine *, uint32_t) = lynx_set_input;
static lynx_status (*const advance_frame_fn)(lynx_machine *, uint64_t,
                                             const lynx_frame_buffers *,
                                             lynx_frame_result *) = lynx_advance_frame;
static lynx_status (*const advance_av_fn)(lynx_machine *, uint64_t,
                                          const lynx_av_buffers *,
                                          lynx_av_result *) = lynx_advance_av;
static lynx_status (*const watch_configure_fn)(lynx_machine *, uint32_t, size_t) =
    lynx_watch_configure;
static lynx_status (*const watch_clear_fn)(lynx_machine *) = lynx_watch_clear;
static lynx_status (*const watch_get_fn)(const lynx_machine *, lynx_watch_event *) =
    lynx_watch_get;
static lynx_status (*const trace_configure_fn)(lynx_machine *, lynx_trace_record *,
                                                size_t) = lynx_trace_configure;
static lynx_status (*const trace_disarm_fn)(lynx_machine *) = lynx_trace_disarm;
static lynx_status (*const trace_drain_fn)(lynx_machine *, lynx_trace_record *, size_t,
                                           size_t *) = lynx_trace_drain;
static lynx_status (*const trace_status_fn)(const lynx_machine *, lynx_trace_state *) =
    lynx_trace_status;
static lynx_status (*const read_register_fn)(const lynx_machine *, uint32_t,
                                             uint32_t *) = lynx_read_register;
static lynx_status (*const read_memory_fn)(const lynx_machine *, uint32_t, uint8_t *,
                                           size_t) = lynx_read_memory;
static lynx_status (*const read_cpu_memory_fn)(const lynx_machine *, uint32_t, uint8_t *,
                                               size_t) = lynx_read_cpu_memory;
static lynx_status (*const guest_ticks_fn)(const lynx_machine *, uint64_t *) = lynx_guest_ticks;
static lynx_status (*const get_identity_fn)(const lynx_machine *,
                                            lynx_identity *) = lynx_get_identity;
static lynx_status (*const state_digest_fn)(const lynx_machine *, uint8_t[32]) =
    lynx_state_digest;
static const char *(*const build_id_fn)(void) = lynx_build_id;
static uint32_t (*const api_version_fn)(void) = lynx_api_version;
static lynx_status (*const snapshot_size_fn)(const lynx_machine *, size_t *) = lynx_snapshot_size;
static lynx_status (*const snapshot_save_fn)(const lynx_machine *, uint8_t *, size_t,
                                             size_t *) = lynx_snapshot_save;
static lynx_status (*const snapshot_restore_fn)(lynx_machine *, const uint8_t *,
                                                size_t) = lynx_snapshot_restore;
static lynx_status (*const uart_validate_rx_timeline_fn)(const lynx_machine *,
                                                          const lynx_uart_rx_row *,
                                                          size_t) =
    lynx_uart_validate_rx_timeline;
static lynx_status (*const uart_inject_rx_fn)(lynx_machine *,
                                               const lynx_uart_rx_row *) =
    lynx_uart_inject_rx;

_Static_assert(LYNX_UART_RX_TIMELINE_CAPACITY == 64u,
               "RX replay bound is public and fixed");
_Static_assert(sizeof(lynx_uart_rx_row) == 16u,
               "RX timeline rows use a fixed 16-byte ABI");
_Static_assert(LYNX_UART_RX_FLAG_NINTH == 1u, "RX ninth-bit flag value");
_Static_assert(LYNX_UART_RX_FLAG_FRAMING == 2u, "RX framing flag value");
_Static_assert(LYNX_UART_RX_FLAG_BREAK == 4u, "RX break flag value");

int main(void);

int main(void)
{
    (void)config_default_fn;
    (void)profile_name_fn;
    (void)machine_size_fn;
    (void)machine_align_fn;
    (void)machine_init_fn;
    (void)machine_init_ex_fn;
    (void)uart_drain_tx_fn;
    (void)machine_deinit_fn;
    (void)reset_fn;
    (void)load_bll_fn;
    (void)load_lnx_fn;
    (void)load_lnx_shim_fn;
    (void)eeprom_key_fn;
    (void)eeprom_load_fn;
    (void)eeprom_save_fn;
    (void)advance_fn;
    (void)set_input_fn;
    (void)advance_frame_fn;
    (void)advance_av_fn;
    (void)watch_configure_fn;
    (void)watch_clear_fn;
    (void)watch_get_fn;
    (void)trace_configure_fn;
    (void)trace_disarm_fn;
    (void)trace_drain_fn;
    (void)trace_status_fn;
    (void)read_register_fn;
    (void)read_memory_fn;
    (void)read_cpu_memory_fn;
    (void)guest_ticks_fn;
    (void)get_identity_fn;
    (void)state_digest_fn;
    (void)build_id_fn;
    (void)api_version_fn;
    (void)snapshot_size_fn;
    (void)snapshot_save_fn;
    (void)snapshot_restore_fn;
    (void)uart_validate_rx_timeline_fn;
    (void)uart_inject_rx_fn;
    return 0;
}
