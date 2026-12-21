; Project-authored 512-byte shim image for pinned-cc65 and cc65 V2.19 .lnx
; cartridges.
;
; The shim is installed into the top 512 bytes of the cartridge image, which
; the MAPCTL ROM/vector overlay serves at $FE00-$FFF7 and $FFFA-$FFFF. It is a
; signature-based stage-1 substitute, never a decrypt: it compares each of the
; first 52 cart bytes against two named stage-1 signatures (the pinned cc65
; signature and the cc65 V2.19 signature), copies the documented 50 plaintext
; bytes (47 instruction bytes plus 3 zeros) to $0200, and jumps to $0200.
; Every granted RCART0 read advances the cart offset counter, so exactly 52
; reads leave the counter at 52 when stage 1 runs.
;
; The loop reads each cart byte once and tracks a match bit per signature in
; zero page. A sequence that matches neither named signature in full fails.
; All 52 bytes are read before the failure marker is written.
;
; On a mismatch the shim writes the failure marker $E1 to $8000 and spins.
; On success it writes the reached marker $53 to $8000 before the jump.
;
; The image is assembled only in a temporary directory by
; scripts/build-shim-image.sh; the checked-in artifact is the text header
; core/shim_image.h. A 512-byte binary is never written into the tree.

        .setcpu "65SC02"
        .include "lynx.inc"
        .export shim_signature
        .export shim_signature_v219
        .export shim_plaintext

        .segment "SHIM"
        ldx #0
        lda #1
        sta $00          ; still matches the pinned signature
        sta $01          ; still matches the V2.19 signature
loop:   lda RCART0      ; exactly one cart read per byte
        cmp shim_signature,x
        beq m1ok
        stz $00
m1ok:   cmp shim_signature_v219,x
        beq m2ok
        stz $01
m2ok:   cpx #50
        bcs nosave
        lda shim_plaintext,x
        sta $0200,x
nosave: inx
        cpx #52
        bne loop
        lda $00
        ora $01
        beq fail
        lda #$53
        sta $8000
        jmp $0200
fail:   lda #$E1
        sta $8000
spin:   jmp spin

; The pinned cc65 stage-1 region: one count byte ($FF) plus 51 encrypted bytes.
shim_signature:
        .byte $ff, $b6, $bb, $82, $d5, $9f, $48, $cf
        .byte $23, $37, $8e, $07, $38, $f5, $b6, $30
        .byte $d6, $2f, $12, $29, $9f, $43, $5b, $2e
        .byte $f5, $66, $5c, $db, $93, $1a, $78, $55
        .byte $5e, $c9, $0d, $72, $1b, $e9, $d8, $4d
        .byte $2f, $e4, $95, $c0, $4f, $7f, $1b, $66
        .byte $8b, $a7, $fc, $21

; The cc65 V2.19 stage-1 region: the same one count byte plus 51 encrypted
; bytes emitted by libsrc/lynx/bootldr.s at tag V2.19.
shim_signature_v219:
        .byte $ff, $81, $ca, $33, $be, $80, $a2, $c4
        .byte $6d, $98, $fe, $8d, $bc, $66, $c0, $7a
        .byte $09, $50, $23, $28, $18, $c8, $06, $70
        .byte $58, $4f, $1b, $e1, $c7, $90, $08, $cd
        .byte $1a, $6e, $5a, $45, $32, $d7, $6d, $c6
        .byte $8a, $e5, $d8, $5c, $a0, $e8, $4f, $7a
        .byte $5f, $73, $8d, $22

; The documented stage-1 plaintext: 47 instruction bytes plus 3 zeros.
shim_plaintext:
        .byte $9c, $f9, $ff, $a0, $1f, $a9, $00, $99
        .byte $a0, $fd, $88, $10, $fa, $a9, $04, $8d
        .byte $8c, $fd, $a9, $1a, $8d, $8a, $fd, $a9
        .byte $0b, $85, $1a, $8d, $8b, $fd, $a2, $00
        .byte $a0, $97, $ad, $b2, $fc, $9d, $68, $fb
        .byte $e8, $88, $d0, $f6, $4c, $68, $fb, $00
        .byte $00, $00

        .segment "VECTOR"
        .word $FE00
        .word $0000
