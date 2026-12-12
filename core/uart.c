/* UART register mapping and guest-owned transmit state transitions. The
   scheduler supplies natural Timer-4 borrow pulses. */

#include <stdint.h>
#include <string.h>

#include "internal.h"

enum {
    UART_SERCTL = 0xFD8Cu,
    UART_SERDAT = 0xFD8Du,
    UART_TIMER4_BORROW = 0x10u,
    UART_CONTROL_BITS = 0xD7u,
    UART_TX_HOLD_VALID = 0x01u,
    UART_TX_ACTIVE_VALID = 0x02u,
    UART_TX_NINTH_LATCHED = 0x04u,
    UART_TX_BREAK_ACTIVE = 0x08u,
    UART_RX_READY = 0x01u,
    UART_RX_NINTH = 0x02u,
    UART_RX_BREAK = 0x04u,
    UART_ERROR_PARITY = 0x01u,
    UART_ERROR_OVERRUN = 0x02u,
    UART_ERROR_FRAMING = 0x04u
};

bool lynx__uart_available(const lynx_machine *m, uint16_t addr)
{
    return (m->feature_flags & (uint32_t)LYNX_MACHINE_UART) != 0u &&
           (addr == UART_SERCTL || addr == UART_SERDAT);
}

static uint8_t uart_serctl_peek(const lynx__uart_state *uart)
{
    uint8_t value = 0u;
    if ((uart->tx_flags & UART_TX_HOLD_VALID) == 0u) value |= 0x80u;
    if ((uart->rx_flags & UART_RX_READY) != 0u) value |= 0x40u;
    if ((uart->tx_flags & (UART_TX_HOLD_VALID | UART_TX_ACTIVE_VALID)) == 0u) value |= 0x20u;
    if ((uart->errors & UART_ERROR_PARITY) != 0u) value |= 0x10u;
    if ((uart->errors & UART_ERROR_OVERRUN) != 0u) value |= 0x08u;
    if ((uart->errors & UART_ERROR_FRAMING) != 0u) value |= 0x04u;
    if ((uart->rx_flags & UART_RX_BREAK) != 0u) value |= 0x02u;
    if ((uart->rx_flags & UART_RX_NINTH) != 0u) value |= 0x01u;
    return value;
}

uint8_t lynx__uart_peek(const lynx_machine *m, uint16_t addr)
{
    if (addr == UART_SERCTL) return uart_serctl_peek(&m->uart);
    if (addr == UART_SERDAT) return m->uart.rx_byte;
    return 0u;
}

static void uart_serctl_write(lynx__uart_state *uart, uint8_t value)
{
    /* RESETERR is a write strobe; bit 5 is ignored, and status bits never
       overwrite the independently stored write configuration. */
    uart->control = (uint8_t)(value & UART_CONTROL_BITS);
    if ((value & 0x08u) != 0u) uart->errors = 0u;
    if ((uart->control & 0x02u) != 0u &&
        (uart->tx_flags & UART_TX_BREAK_ACTIVE) == 0u) {
        if ((uart->tx_flags & UART_TX_ACTIVE_VALID) == 0u) {
            uart->tx_active = 0u;
            uart->tx_phase = 2u;
            uart->tx_divider = 0u;
        }
        uart->tx_active = 0u;
        uart->tx_flags = (uint8_t)((uart->tx_flags | UART_TX_ACTIVE_VALID |
                                    UART_TX_BREAK_ACTIVE) &
                                   (uint8_t)~UART_TX_NINTH_LATCHED);
    }
}

static void uart_serdat_write(lynx__uart_state *uart, uint8_t value)
{
    /* A second holding-register write replaces the pending byte. */
    if ((uart->tx_flags & (UART_TX_HOLD_VALID | UART_TX_ACTIVE_VALID)) == 0u) {
        uart->tx_phase = 1u;
        uart->tx_divider = 0u;
    }
    uart->tx_holding = value;
    uart->tx_flags = (uint8_t)(uart->tx_flags | UART_TX_HOLD_VALID);
}

static bool uart_ranges_overlap(const void *a, size_t a_len,
                                const void *b, size_t b_len)
{
    if (a_len == 0u || b_len == 0u) return false;
    const uintptr_t a_addr = (uintptr_t)a;
    const uintptr_t b_addr = (uintptr_t)b;
    if (a_addr <= b_addr) return b_addr - a_addr < a_len;
    return a_addr - b_addr < b_len;
}

static bool uart_span_wraps(const void *pointer, size_t len)
{
    return len != 0u && (uintptr_t)pointer > UINTPTR_MAX - (uintptr_t)len;
}

void lynx__uart_clear_tx_ring(lynx_machine *m)
{
    memset(m->host_observation.uart_tx, 0, sizeof m->host_observation.uart_tx);
    m->host_observation.uart_tx_head = 0u;
    m->host_observation.uart_tx_count = 0u;
}

bool lynx__uart_tx_completion_pending(const lynx_machine *m)
{
    if ((m->feature_flags & (uint32_t)LYNX_MACHINE_UART) == 0u ||
        m->host_observation.uart_tx_count != LYNX_UART_TX_CAPACITY ||
        (m->uart.tx_flags & UART_TX_ACTIVE_VALID) == 0u || m->uart.tx_divider != 7u) {
        return false;
    }
    if ((m->uart.tx_flags & UART_TX_BREAK_ACTIVE) != 0u) {
        return (m->uart.control & 0x02u) == 0u;
    }
    return m->uart.tx_phase == 12u;
}

lynx_status lynx_uart_drain_tx(lynx_machine *m, lynx_uart_tx_row *out,
                               size_t capacity, size_t *count)
{
    if (m == NULL || count == NULL) return LYNX_ERR_ARGUMENT;
    if (m->magic != LYNX__MAGIC) return LYNX_ERR_STATE;
    if ((m->feature_flags & (uint32_t)LYNX_MACHINE_UART) == 0u) {
        return LYNX_ERR_UNAVAILABLE;
    }
    if (m->host_observation.uart_tx_head >= LYNX_UART_TX_CAPACITY ||
        m->host_observation.uart_tx_count > LYNX_UART_TX_CAPACITY) {
        return LYNX_ERR_STATE;
    }
    if (capacity > SIZE_MAX / sizeof *out) return LYNX_ERR_ARGUMENT;
    const size_t out_bytes = capacity * sizeof *out;
    if ((capacity != 0u && out == NULL) || uart_span_wraps(count, sizeof *count) ||
        uart_span_wraps(out, out_bytes) ||
        uart_ranges_overlap(count, sizeof *count, m, sizeof *m) ||
        uart_ranges_overlap(out, out_bytes, m, sizeof *m) ||
        uart_ranges_overlap(count, sizeof *count, out, out_bytes)) {
        return LYNX_ERR_ARGUMENT;
    }

    const uint32_t available = m->host_observation.uart_tx_count;
    const size_t copied = available < capacity ? (size_t)available : capacity;
    for (size_t i = 0u; i < copied; i++) {
        const uint32_t index = (m->host_observation.uart_tx_head + (uint32_t)i) %
                               LYNX_UART_TX_CAPACITY;
        out[i] = m->host_observation.uart_tx[index];
    }
    for (size_t i = 0u; i < copied; i++) {
        const uint32_t index = m->host_observation.uart_tx_head;
        memset(&m->host_observation.uart_tx[index], 0,
               sizeof m->host_observation.uart_tx[index]);
        m->host_observation.uart_tx_head =
            (m->host_observation.uart_tx_head + 1u) % LYNX_UART_TX_CAPACITY;
        m->host_observation.uart_tx_count--;
    }
    *count = copied;
    return LYNX_OK;
}

void lynx__uart_write(lynx_machine *m, uint16_t addr, uint8_t value)
{
    if (addr == UART_SERCTL) uart_serctl_write(&m->uart, value);
    else if (addr == UART_SERDAT) uart_serdat_write(&m->uart, value);
}

static uint8_t uart_ninth_bit(const lynx__uart_state *uart, uint8_t byte)
{
    if ((uart->control & 0x10u) == 0u) return (uint8_t)(uart->control & 0x01u);
    uint8_t parity = 0u;
    for (uint8_t bit = 0u; bit < 8u; bit++) {
        parity ^= (uint8_t)(((uint32_t)byte >> bit) & 0x01u);
    }
    return (uint8_t)(parity ^ ((uart->control & 0x01u) == 0u ? 1u : 0u));
}

static void uart_handoff(lynx__uart_state *uart)
{
    uart->tx_active = uart->tx_holding;
    uart->tx_holding = 0u;
    uart->tx_flags = UART_TX_ACTIVE_VALID;
    if (uart_ninth_bit(uart, uart->tx_active) != 0u) {
        uart->tx_flags = (uint8_t)(uart->tx_flags | UART_TX_NINTH_LATCHED);
    } else {
        uart->tx_flags = (uint8_t)(uart->tx_flags & (uint8_t)~UART_TX_NINTH_LATCHED);
    }
    uart->tx_phase = 2u;
    uart->tx_divider = 0u;
}

static bool uart_enqueue_tx(lynx_machine *m, uint64_t tick)
{
    if (m->host_observation.uart_tx_count >= LYNX_UART_TX_CAPACITY) return false;
    const uint32_t index = (m->host_observation.uart_tx_head +
                            m->host_observation.uart_tx_count) % LYNX_UART_TX_CAPACITY;
    lynx_uart_tx_row *row = &m->host_observation.uart_tx[index];
    memset(row, 0, sizeof *row);
    row->tick = tick;
    row->byte = m->uart.tx_active;
    if ((m->uart.tx_flags & UART_TX_BREAK_ACTIVE) != 0u) {
        row->flags = LYNX_UART_TX_FLAG_BREAK;
    } else if ((m->uart.tx_flags & UART_TX_NINTH_LATCHED) != 0u) {
        row->flags = (uint8_t)(row->flags | LYNX_UART_TX_FLAG_NINTH);
    }
    m->host_observation.uart_tx_count++;
    return true;
}

void lynx__uart_apply_timer_borrows(lynx_machine *m, uint64_t tick,
                                    uint8_t borrow_mask)
{
    (void)tick;
    if ((m->feature_flags & (uint32_t)LYNX_MACHINE_UART) == 0u ||
        (borrow_mask & UART_TIMER4_BORROW) == 0u) return;

    lynx__uart_state *uart = &m->uart;
    if ((uart->tx_flags & UART_TX_ACTIVE_VALID) == 0u &&
        (uart->tx_flags & UART_TX_HOLD_VALID) == 0u) return;

    if (uart->tx_divider < 7u) {
        uart->tx_divider++;
        return;
    }
    uart->tx_divider = 0u;

    if ((uart->tx_flags & UART_TX_ACTIVE_VALID) == 0u) {
        if (uart->tx_phase < 2u) {
            uart->tx_phase++;
        } else {
            uart_handoff(uart);
        }
        return;
    }

    const bool break_active = (uart->tx_flags & UART_TX_BREAK_ACTIVE) != 0u;
    if (break_active && (uart->control & 0x02u) != 0u) {
        uart->tx_phase = uart->tx_phase < 12u ? (uint8_t)(uart->tx_phase + 1u) : 2u;
        return;
    }
    if (!break_active && uart->tx_phase < 12u) {
        uart->tx_phase++;
        return;
    }

    if (!uart_enqueue_tx(m, tick)) {
        uart->tx_divider = 7u;
        return; /* scheduler preflight makes this unreachable */
    }

    if ((uart->tx_flags & UART_TX_HOLD_VALID) != 0u) {
        uart_handoff(uart);
    } else {
        uart->tx_active = 0u;
        uart->tx_flags = 0u;
        uart->tx_phase = 0u;
        uart->tx_divider = 0u;
    }
}
