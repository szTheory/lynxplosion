; Direct-load wrapper for the pinned sprite suites. It returns from
; _run_tests before the upstream C/TGI presentation path.
.setcpu "65C02"

.include "tests.s"

.segment "ZEROPAGE"
suite_probe_result: .res 1

.segment "BLL"
.import __DATA_RUN__, __DATA_SIZE__
.export suite_end
suite_end = __DATA_RUN__ + __DATA_SIZE__
bll_header:
        .byte $80, $08, $02, $00
        .byte >(suite_end - bll_header), <(suite_end - bll_header)
        .byte "BS93"

.export suite_entry, suite_test_entry, suite_test_return, suite_after_tests
.export suite_result_begin, suite_result_end, suite_result_storage_end
.export suite_descriptor_begin, suite_descriptor_end
.export suite_test_count, suite_progress, suite_model, suite_done, suite_probe_result
suite_test_entry = _run_tests
suite_result_begin = _g_results
suite_result_end = _g_results + TEST_COUNT * 4
suite_descriptor_begin = TestDescriptors
suite_descriptor_end = TestDescriptors + TEST_COUNT * 4
suite_test_count = TEST_COUNT

.segment "STARTUP"
suite_entry:
        sei
        ldx #$FF
        txs

        ; Direct-load starts with unspecified zero page and BSS contents.
        lda #$00
        ldx #$00
@clear_zp:
        sta $00,x
        inx
        bne @clear_zp

        ldx #(TEST_COUNT * 4) - 1
@clear_results:
        sta _g_results,x
        dex
        bpl @clear_results
        stz suite_progress
        stz suite_model
        stz suite_done
        stz suite_probe_result

        ; RMB0 distinguishes Lynx I from Lynx II without trusting the host.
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

        ; A tier-A direct load skips the boot ROM, which normally leaves the
        ; documented display line and frame timers running. The shared runner
        ; synchronizes on TIM2CNT, so reproduce that documented boot state:
        ; Timer 0 at a 1 us source with backup 158 (159 us lines) clocks the
        ; linked Timer 2 with backup 104 (105 lines per frame).
        stz TIM0CTLA
        stz TIM2CTLA
        stz TIM0CTLB
        stz TIM2CTLB
        lda #158
        sta TIM0BKUP
        sta TIM0CNT
        lda #104
        sta TIM2BKUP
        sta TIM2CNT
        lda #$18
        sta TIM0CTLA
        lda #$1F
        sta TIM2CTLA

        lda #$01
        sta suite_progress
        jsr _run_tests
suite_test_return:
suite_after_tests:
        lda #TEST_COUNT
        sta suite_progress
        lda #$A7
        sta suite_done
suite_idle:
        jmp suite_idle

.segment "CODE"
suite_default_irq:
        rti

.segment "BSS"
suite_result_storage_end = suite_progress
suite_progress: .res 1
suite_model:    .res 1
suite_done:     .res 1
