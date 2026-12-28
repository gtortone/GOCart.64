; C64 clean start (Ultimax program at $E000, ROMH of the GOCart.64), see
; run_c64_clean() in src/cartridge.cpp: the assembled bytes are the array
; c64_clean_code there, irq must stay at $E03D (C64_CLEAN_IRQ).
;
;   ca65 c64_clean.s -o c64_clean.o
;   ld65 -C c64_clean.cfg -o c64_clean.bin c64_clean.o
;
; c64_clean.cfg:
;   MEMORY { ROM: start=$E000, size=$1000, file=%O; }
;   SEGMENTS { CODE: load=ROM, type=ro; }
        .setcpu "6502"
        .segment "CODE"
        .org $E000
reset:  sei
        ldx #$FF
        txs
        cld
        lda #$2F
        sta $00
        lda #$37
        sta $01
        lda #$00
        sta $D011               ; screen off
        sta $D015               ; sprites off
        sta $D01A               ; no VIC-II interrupts
        ldx #$2E
vic:    sta $D000,x
        dex
        bpl vic
        lda #$FF
        sta $D019
        lda #$00
        ldx #$18
sid:    sta $D400,x
        dex
        bpl sid
        ldx #ram_size - 1
copy:   lda ram_code,x
        sta $0200,x
        dex
        bpl copy
        jmp $0200
irq:    rti

; runs at $0200, cartridge off, all RAM visible: RAM filled with the power-on
; pattern of the C64 (64 bytes $00, 64 bytes $FF), as VICE does: some programs
; read memory they never wrote (e.g. Q*bert needs a $FF in the page $C800)
ram_code:
        .org $0200
        lda #$04
        sta $DE02               ; cartridge off
        lda #$34
        sta $01                 ; all RAM
        ldx #$03
page:   stx f00 + 2             ; high bytes of the four stores below
        stx f40 + 2
        stx f80 + 2
        stx fc0 + 2
        ldy #$3F
pat:    lda #$00
f00:    sta $0300,y             ; $00-$3F: $00
f80:    sta $0380,y             ; $80-$BF: $00
        lda #$FF
f40:    sta $0340,y             ; $40-$7F: $FF
fc0:    sta $03C0,y             ; $C0-$FF: $FF
        dey
        bpl pat
        inx
        bne page
        lda #$00
        ldx #$02                ; zero page from $02
zp:     txa
        and #$40
        beq zps
        lda #$FF
zps:    sta $00,x
        inx
        bne zp
stk:    txa                     ; stack (X = 0)
        and #$40
        beq stks
        lda #$FF
stks:   sta $0100,x
        inx
        bne stk
        ldx #$35
        stx $01                 ; I/O visible
        lda #$00
        ldx #$00
col:    sta $D800,x             ; color RAM
        sta $D900,x
        sta $DA00,x
        sta $DB00,x
        inx
        bne col
        sta $DE01               ; clean done
done:   jmp done
ram_end:
ram_size = ram_end - $0200
        .reloc
