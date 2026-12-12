; Original direct-load wrapper for the pinned UART and timers2 inputs.
; SERIAL_SUITE is set by build-serial-suites.sh: 1=uart, 2=uart2,
; 3=uart3, 4=timers2. The selected upstream tests.s remains unchanged.
.setcpu "65C02"

.if !.defined(SERIAL_SUITE)
  .error "SERIAL_SUITE must select uart, uart2, uart3, or timers2"
.endif

.if (SERIAL_SUITE < 1) .or (SERIAL_SUITE > 4)
  .error "unknown SERIAL_SUITE"
.endif

.include "tests.s"

.segment "ZEROPAGE"
suite_probe_result: .res 1

.segment "BLL"
.import __RODATA_RUN__, __RODATA_SIZE__
.export suite_end
; RODATA follows all linked CODE, including the optional IRQ bridge.
suite_end = __RODATA_RUN__ + __RODATA_SIZE__
bll_header:
        .byte $80, $08, $02, $00
        .byte >(suite_end - bll_header), <(suite_end - bll_header)
        .byte "BS93"

.export suite_entry, suite_test_entry, suite_test_return, suite_after_tests
.export suite_result_begin, suite_result_end
.export suite_progress, suite_model, suite_done, suite_probe_result
.export suite_first_test, suite_first_mapped
suite_test_entry = _run_tests
suite_result_begin = _g_results
.if SERIAL_SUITE = 4
  .export suite_debug_begin, suite_debug_end
  suite_debug_begin = _g_debug_results
  suite_debug_end = _g_debug_results + 10
  suite_result_end = _g_results + 10
  suite_test_return = _run_tests + 41
  suite_first_test = TestOrder36
  suite_first_mapped = DisableNoise
.elseif SERIAL_SUITE = 1
  suite_result_end = _g_results + 27
  ; The runner waits for vertical blank before each of its six tests.
  suite_test_return = _run_tests + 44
  suite_first_test = Test1
  suite_first_mapped = ResetTimers
.elseif SERIAL_SUITE = 2
  suite_result_end = _g_results + 27
  suite_test_return = _run_tests + 23
  suite_first_test = Test1
  suite_first_mapped = ResetTimers
.else
  suite_result_end = _g_results + 27
  suite_test_return = _run_tests + 32
  suite_first_test = Test1
  suite_first_mapped = ResetTimers
.endif

.segment "STARTUP"
suite_entry:
        sei
        ldx #$FF
        txs

        ; Establish deterministic zero-page scratch and result buffers before
        ; the original source entry point starts touching hardware.
        lda #$00
        ldx #$00
@clear_zp:
        sta $00,x
        inx
        bne @clear_zp
.if SERIAL_SUITE = 4
        ldx #9
@clear_status:
        sta _g_results,x
        sta _g_debug_results,x
        dex
        bpl @clear_status
.else
        ldx #26
@clear_results:
        sta _g_results,x
        dex
        bpl @clear_results
.endif
        stz suite_progress
        stz suite_model
        stz suite_done

        ; RMB0 is a Lynx I / Lynx II discriminator independent of the host's
        ; selected profile. Lynx I treats the opcode as a two-byte NOP.
        lda #$01
        sta suite_probe_result
        .byte $07, <suite_probe_result
        lda suite_probe_result
        bne @probe_lynx1
        lda #$A2
        bra @store_model
@probe_lynx1:
        lda #$A1
@store_model:
        sta suite_model

        lda #$0C
        sta MAPCTL
        lda #<suite_default_irq
        sta INTVECTL
        lda #>suite_default_irq
        sta INTVECTH

.if SERIAL_SUITE = 1
        ; Direct load bypasses the display initialization normally provided by
        ; the C runner. Give WaitVBlank the usual Timer 0 to Timer 2 cascade
        ; while leaving display DMA and interrupt enables off.
        lda #$9E
        sta TIM0BKUP
        sta TIM0CNT
        lda #$68
        sta TIM2BKUP
        sta TIM2CNT
        lda #$18
        sta TIM0CTLA
        lda #$1F
        sta TIM2CTLA
.endif

        lda #$01
        sta suite_progress
        jsr _run_tests
suite_after_tests:
        lda #$08
        sta suite_progress
        lda #$A5
        sta suite_done
suite_idle:
        jmp suite_idle

        .segment "CODE"
suite_default_irq:
        ; Preserve the source's status for in-suite interrupts. If a pending
        ; timer interrupt arrives only after _run_tests has resumed its
        ; caller, mask that frame so the wrapper's completion witness remains
        ; stable while retaining the original status otherwise.
        pha
        txa
        pha
        tsx
        lda $0104,x
        cmp #<suite_after_tests
        bne @irq_done
        lda $0105,x
        cmp #>suite_after_tests
        bne @irq_done
        lda $0103,x
        ora #$04
        sta $0103,x
@irq_done:
        pla
        tax
        pla
        rti

        .segment "BSS"
suite_progress: .res 1
suite_model:    .res 1
suite_done:     .res 1
