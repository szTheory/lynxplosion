; Project-authored 512-byte shim image for pinned-cc65 .lnx cartridges.
;
; The shim is installed into the top 512 bytes of the cartridge image, which
; the MAPCTL ROM/vector overlay serves at $FE00-$FFF7 and $FFFA-$FFFF. It is a
; signature-based stage-1 substitute, never a decrypt: it compares each of the
; first 52 cart bytes with the pinned cc65 stage-1 signature, copies the
; documented 50 plaintext bytes (47 instruction bytes plus 3 zeros) to $0200,
; and jumps to $0200. Every granted RCART0 read advances the cart offset
; counter, so exactly 52 reads leave the counter at 52 when stage 1 runs.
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
        .export shim_plaintext

        .segment "SHIM"
        ldx #0
loop:   lda RCART0
        cmp shim_signature,x
        bne fail
        cpx #50
        bcs nosave
        lda shim_plaintext,x
        sta $0200,x
nosave: inx
        cpx #52
        bne loop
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
