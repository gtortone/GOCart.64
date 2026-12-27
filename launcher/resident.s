; Copyright (c) 2026 Gennaro Tortone
; SPDX-License-Identifier: MIT

; Fast LOAD with JiffyDOS that stays in memory, from the Meatloaf launcher
; mll64 (github.com/gtortone/meatloaf-launcher, resident.s): the KERNAL LOAD
; vector goes to it, so the boot command and the programs that load other
; files use JiffyDOS.
;
; Only in the memory that the KERNAL does not use without a cassette: $02A7 and
; the cassette buffer. A program that writes there cannot be used with it.
;
; It does what the KERNAL does (error codes, status, end address, secondary
; address) but for the STOP key and the messages. A verify, a directory and the
; other devices are left to the KERNAL. Sprites are off while it loads, because
; they stop the CPU; the screen stays on.
;
; Here the parts are in the cartridge ROM: resident_install copies them and
; then sets the drive number in the copy. jiffy_probe tells if the drive knows
; the protocol, before installing it.

        .export         resident_install, jiffy_probe

        .include        "fastio.inc"

ILOAD   = $0330                 ; vector
VERCK   = $93                   ; 0 for a load: then it is free
C3PO    = $94                   ; a byte waits to be sent under ATN
BSOUR   = $95                   ; byte to send, free while receiving
TSFCNT  = $A5                   ; the same for these
TBTCNT  = $A4
EAL     = $AE                   ; load address
FNLEN   = $B7
SA      = $B9
FA      = $BA
FNADR   = $BB
MEMUSS  = $C3                   ; address given to LOAD

CTRL1   = $D011
SPENA   = $D015

TKSA    = $EDC7                 ; secondary address after a TALK
UNTALK  = $EDEF
CLKHI   = $EE85                 ; serial lines, one at a time
CLKLO   = $EE8E
DATAHI  = $EE97
DATALO  = $EEA0
WAIT1MS = $EEB3                 ; X does not change
OPENI   = $F3D5                 ; send the name with OPEN
NLOAD   = $F4A5                 ; the LOAD of the KERNAL, after the vector
LOADEND = $F5A9                 ; C = 0, X, Y = end address
CLOSEI  = $F642                 ; send CLOSE
NOTFND  = $F704                 ; error 4, file not found

PART1   = $0334
PART1_MAX = $0400 - PART1
PART2   = $02A7
PART2_MAX = $0300 - PART2

        .code

; resident_install: copy the fast LOAD for the drive in A (it must have
; JiffyDOS, see jiffy_probe) and set the LOAD vector. Interrupts off.
resident_install:
        pha
        ldx     #part1_size
@copy1: lda     part1-1,x
        sta     PART1-1,x
        dex
        bne     @copy1
        ldx     #part2_size
@copy2: lda     part2-1,x
        sta     PART2-1,x
        dex
        bne     @copy2
        pla
        sta     r_dev+1         ; in the copy
        ora     #$40
        sta     r_talk+1
        lda     #<r_run
        sta     ILOAD
        lda     #>r_run
        sta     ILOAD+1
        rts

; jiffy_probe: C = 1 if the drive in A answers with JiffyDOS. A TALK with the
; pause before the last bit that asks for JiffyDOS (as _io_talk in the
; fastio.s of mll64), then UNTALK. Interrupts off, they stay off.
jiffy_probe:
        ora     #$40
        sta     BSOUR           ; TALK, sent from bit 0
        lda     #0
        sta     STATUS
        sta     C3PO
        sta     TBTCNT          ; JiffyDOS not found

        lda     PORT
        and     #$07
        sta     TSFCNT          ; PORT with the bus lines released
        ora     #ATN_LOW | CLK_LOW
        sta     PORT
        jsr     WAIT1MS
        bit     PORT
        bmi     @absent         ; nobody pulls DATA low

        lda     TSFCNT          ; ready to send
        ora     #ATN_LOW
        sta     PORT
@ready: bit     PORT
        bpl     @ready

        ldy     #7
@bit:   jsr     p_clk_low
        jsr     p_send_bit
        dey
        bne     @bit

        ; Before the last bit, wait: a drive with JiffyDOS pulls DATA low for a
        ; moment after 200 us
        jsr     p_clk_low
        ldx     #80
@ask:   bit     PORT
        bpl     @found
        dex
        bne     @ask
        beq     @last
@found: lda     #$80
        sta     TBTCNT
@done:  bit     PORT
        bpl     @done
@last:  jsr     p_send_bit
        jsr     p_clk_low

        ldx     #100            ; the drive has 1 ms to accept the byte
@ack:   bit     PORT
        bpl     @taken
        dex
        bne     @ack
@absent:
        lda     TSFCNT          ; release the lines
        sta     PORT
        clc
        bcc     @end
@taken: lda     TBTCNT          ; kept on the stack: the KERNAL uses
        pha                     ; these bytes
        jsr     UNTALK          ; ATN still low: the KERNAL ends it
        sei
        pla
        asl                     ; C = JiffyDOS
@end:   lda     #0
        sta     STATUS
        rts

; CLK low, DATA released
p_clk_low:
        lda     TSFCNT
        ora     #ATN_LOW | CLK_LOW
        sta     PORT
        rts

; Next bit of BSOUR: DATA first, then CLK high for some time
p_send_bit:
        lda     TSFCNT
        ora     #ATN_LOW | CLK_LOW
        lsr     BSOUR
        bcs     @one
        ora     #DATA_LOW
@one:   sta     PORT
        pha
        pla
        pha
        pla
        and     #<~CLK_LOW
        sta     PORT
        ldx     #5
@wait:  dex
        bne     @wait
        rts

; The resident code, copied by resident_install (unchanged from mll64), in
; its own segment at the end of the ROM (see ld.crt.cfg)
        .segment "RESIDENT"

part1:
        .org    PART1
r_run:  tax                     ; verify?
        bne     r_rom
        ldy     FA
r_dev:  cpy     #8
        bne     r_rom
        ldy     FNLEN
        beq     r_rom
        lda     (FNADR,x)
        cmp     #'$'
        beq     r_rom
        stx     STATUS
        lda     SA
        sta     r_sa+1
        lda     #$60
        sta     SA
        jsr     OPENI
        jsr     t_run
        sec                     ; the lines to avoid move with the vertical
        sbc     #2              ; scroll. The other bits do not count
        sta     r_line+1
        lda     SPENA
        pha
        lda     #0
        sta     SPENA

        jsr     r_get           ; the load address
        sta     EAL
        ldx     STATUS
        bne     r_end           ; no file
        jsr     r_get
        sta     EAL+1
r_sa:   lda     #0
        bne     r_loop
        lda     MEMUSS
        sta     EAL
        lda     MEMUSS+1
        sta     EAL+1

r_loop: ldx     STATUS          ; $40 after the last byte, $42 for an error
        bne     r_end
        jsr     r_get
        ldy     #0
        sta     (EAL),y
        inc     EAL
        bne     r_loop
        inc     EAL+1
        bne     r_loop

r_end:  pla
        sta     SPENA
        jsr     UNTALK
        lda     STATUS
        and     #$02
        bne     r_error
        jsr     CLOSEI
        jmp     LOADEND
r_error:
        jmp     NOTFND

r_rom:  txa
        jmp     NLOAD

; Next byte in A. As the loader in launch.s, but the interrupts are on between
; the bytes as with the KERNAL
r_get:  sei
@clk:   bit     PORT
        bvc     @clk
r_wait: lda     RASTER
        sec
r_line: sbc     #1              ; the first of the lines to avoid
        and     #7
        cmp     #3
        bcc     r_wait
        lda     TBTCNT
        sta     PORT            ; time 0
        ldx     TSFCNT          ; 3
        bit     $00             ; 6
        nop                     ; 12
        nop
        nop
        READ_BITS               ; 48
        eor     BSOUR           ; 51
        sta     a:VERCK         ; 55
        lda     PORT            ; 59
        stx     PORT            ; 63
        cli
        asl                     ; C = DATA, N = CLK
        bpl     @more
        lda     #$40
        bcc     @stat
        lda     #$42
@stat:  sta     STATUS
@more:  lda     VERCK
        rts
r_stop:
        .reloc
part1_size = r_stop - r_run
        .assert part1_size <= PART1_MAX, error, "resident part 1 too big"

; TALK, with the pause before the last bit that asks for JiffyDOS: the drive
; is known to have it. Then the constants to receive, and CTRL1 in A
part2:
        .org    PART2
t_run:  sei
r_talk: lda     #$48
        sta     BSOUR
        jsr     DATAHI
        lda     PORT
        ora     #ATN_LOW
        sta     PORT
        jsr     CLKLO
        jsr     WAIT1MS
        jsr     CLKHI
@ready: bit     PORT
        bpl     @ready
        ldx     #8
@bit:   jsr     CLKLO
        cpx     #1
        bne     @send
        jsr     WAIT1MS
@send:  jsr     DATAHI
        lsr     BSOUR
        bcs     @one
        jsr     DATALO
@one:   jsr     CLKHI
        jsr     t_rts           ; time for the drive to read it
        dex
        bne     @bit
        lda     #$60
        jsr     TKSA

        lda     PORT            ; see _io_talk in fastio.s
        and     #$07
        sta     TBTCNT
        lsr
        lsr
        eor     TBTCNT
        sta     BSOUR
        lda     TBTCNT
        ora     #DATA_LOW
        sta     TSFCNT
        lda     CTRL1
t_rts:  rts
t_stop:
        .reloc
part2_size = t_stop - t_run
        .assert part2_size <= PART2_MAX, error, "resident part 2 too big"
