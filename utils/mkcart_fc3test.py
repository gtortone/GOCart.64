#!/usr/bin/env python3

# Build a test CRT for the Final Cartridge III emulation (type 3), no disk
# drive needed. The program runs from RAM and checks:
#
#   BANKS      ROML and ROMH of the 4 banks (16K mode)
#   IO PAGES   $DE00-$DFFF: last two pages of the ROML half, cartridge off
#   8K MODE    ROML visible, BASIC at $A000
#   OFF        RAM at $8000, BASIC at $A000
#   ULTIMAX    ROMH at $E000
#   NMI        $DFFF bit 6 = 0: one NMI (do not press RESTORE)
#   HIDDEN     $DFFF bit 7 = 1: the register does not change any more (checked
#              once, after 256 passes)
#   FREEZE     then the test waits for the freezer button (or the shell command
#              "freeze"): every press must be counted once in FREEZES. Error:
#              NMI without Ultimax mode, or register still hidden
#
# Errors are hexadecimal, the border is red after an error. Errors only in
# NMI: the line is not connected to the GPIO of the board.
#
# usage: mkcart_fc3test.py [file.crt]
import random, struct, sys

from mkcart_buscal import Assembler, image
from mkcart_epyxtest import data, screen

CHECKS = ['BANKS', 'IO PAGES', '8K MODE', 'OFF', 'ULTIMAX', 'NMI', 'HIDDEN', 'FREEZE']
RAM_BYTE = 0xA7         # RAM at TAG_ROML, not a tag

SRC = r'''
        .org $8000
        .word cold, cold
        .byte $C3, $C2, $CD, $38, $30   ; CBM80
cold:   sei
        ldx #$FF
        txs
        cld
        ldx #0
cp:
COPY
        inx
        bne cp
        jmp $C000
'''

PROG = r'''
SCREEN  = $0400
passes  = $0340         ; 16 bit
nmis    = $0342
bank    = $0343
errs    = $0344         ; NCHECKS * 8 bit
REG     = $DFFF
frz     = $0350         ; freezes
wait    = $0351         ; 1: waiting for the button
UMAX    = $0900         ; only $0000-$0FFF is RAM in Ultimax mode
; register: bit 4 EXROM, bit 5 GAME, bit 6 NMI (lines: 1 = high)
R16K    = $40
RULTI   = $50
R8K     = $60
ROFF    = $70
; tag of every bank: $40 + bank (ROML), $80 + bank (ROMH)
TAGL    = $9DFF
TAGH    = $BFFF

        .org $C000
        lda #ROFF
        sta REG
        jsr $FDA3       ; IOINIT
        jsr $FD50       ; RAMTAS
        jsr $FD15       ; RESTOR
        jsr $FF5B       ; CINT
        sei
        lda #<nmi
        sta $0318
        lda #>nmi
        sta $0319
        ldx #0
tx:     lda text,x
        sta SCREEN,x
        lda text+$100,x
        sta SCREEN+$100,x
        lda ucode,x
        sta UMAX,x
        lda #1
        sta $D800,x
        sta $D900,x
        inx
        bne tx
        stx passes
        stx passes+1
        stx frz
        stx wait
        ldx #NCHECKS-1
        lda #0
ce:     sta errs,x
        dex
        bpl ce
        lda #RAMBYTE    ; RAM under the ROM
        sta TAGL

loop:   lda #3
        sta bank
nextb:  ; BANKS
        ldx #0
        lda bank
        ora #R16K
        sta REG
        lda TAGL
        sec
        sbc bank
        cmp #$40
        bne b1
        lda TAGH
        sec
        sbc bank
        cmp #$80
        beq b2
b1:     jsr error
b2:     ; IO PAGES: copied with the cartridge off, then compared
        lda bank
        ora #ROFF
        sta REG
        ldy #0
i1:     lda $DE00,y
        sta $2000,y
        lda $DF00,y
        sta $2100,y
        iny
        bne i1
        ldx #1
        lda bank
        ora #R16K
        sta REG
i2:     lda $2000,y
        cmp $9E00,y
        bne i3
        lda $2100,y
        cmp $9F00,y
        bne i3
        iny
        bne i2
        beq i4
i3:     jsr error
i4:     ; 8K MODE
        ldx #2
        lda bank
        ora #R8K
        sta REG
        lda TAGL
        sec
        sbc bank
        cmp #$40
        bne e1
        lda $A000       ; BASIC: $E394
        cmp #$94
        beq e2
e1:     jsr error
e2:     ; OFF
        ldx #3
        lda bank
        ora #ROFF
        sta REG
        lda TAGL
        cmp #RAMBYTE
        bne o1
        lda $A000
        cmp #$94
        beq o2
o1:     jsr error
o2:     ; ULTIMAX, in the lower border
        jsr border
        lda bank
        ora #RULTI
        ldx bank
        jsr UMAX
        ldx #4
        sec
        sbc bank
        cmp #$80
        beq u1
        jsr error
u1:     dec bank
        bmi n0
        jmp nextb
n0:     ; NMI
        ldx #0
        stx nmis
        lda #$30        ; off, NMI low
        sta REG
        nop
        nop
        nop
        lda #ROFF
        sta REG
        nop
        nop
        ldx #5
        lda nmis
        cmp #1
        beq show
        jsr error

show:   inc passes
        bne sh1
        inc passes+1
sh1:    jsr display
        lda passes+1
        bne hide
        jmp loop

hide:   ; HIDDEN
        lda #$F0        ; off, register hidden
        sta REG
        ldx #6
        lda #R16K
        sta REG
        lda TAGL
        cmp #RAMBYTE
        beq h1
        jsr error
h1:     lda #1
        sta wait
        jsr display
        ldx #119
h2:     lda ftext,x
        sta SCREEN+520,x
        dex
        bpl h2
        ; some writes, one and two in a row
end:    inc $2200
        jsr sub
        sta $2201
        jmp end
sub:    rts

display: lda passes+1
        jsr hex
        stx SCREEN+95
        sta SCREEN+96
        lda passes
        jsr hex
        stx SCREEN+97
        sta SCREEN+98
SHOWERRS
        rts

nmi:    inc nmis
        pha
        lda wait        ; button: the vector of the cartridge must be used
        beq nm1
        txa
        pha
        ldx #7
        jsr error
        jsr display
        pla
        tax
nm1:    pla
        rti

        ; from fcode, A, X, Y saved, cartridge off, register visible
frozen: inc frz
        lda #R16K       ; bank 0
        sta REG
        lda TAGL
        cmp #$40
        beq fr1
        ldx #7
        jsr error
fr1:    jsr display
        lda frz
        jsr hex
        stx SCREEN+575
        sta SCREEN+576
        lda #$F0        ; off, hidden again
        sta REG
        pla
        tay
        pla
        tax
        pla
        rti

error:  inc errs,x
        bne er1
        dec errs,x      ; max $FF
er1:    lda #2
        sta $D020
        rts

        ; wait for the beginning of the lower border (raster line 256)
border: lda $D011
        bmi border
bo1:    lda $D011
        bpl bo1
        rts

        ; A -> X, A: screen codes
hex:    pha
        lsr a
        lsr a
        lsr a
        lsr a
        jsr dig
        tax
        pla
        and #$0F
dig:    cmp #10
        bcc di1
        sbc #9
        rts
di1:    ora #$30
        rts

        ; copied to UMAX. A: register, returns the tag of the ROMH half
ucode:  sta REG
        ldy $FFFF
        lda #ROFF
        sta REG
        tya
        rts
        ; NMI vector of the cartridge, Ultimax mode
fcode:  pha
        txa
        pha
        tya
        pha
        lda #ROFF
        sta REG
        jmp frozen
'''

def build():
    rnd = random.Random(3)
    lines = ['FINAL CARTRIDGE III TEST', '', 'PASSES         0000', '', 'CHECK          ERRORS']
    lines += ['%-15s00' % c for c in CHECKS]
    text = screen(''.join(line.ljust(40) for line in lines).ljust(512))

    show = ''
    for i in range(len(CHECKS)):
        pos = (5 + i) * 40 + 15
        show += ('        lda errs+%d\n        jsr hex\n        stx SCREEN+%d\n'
                 '        sta SCREEN+%d\n') % (i, pos, pos + 1)

    syms = {'NCHECKS': len(CHECKS), 'RAMBYTE': RAM_BYTE}
    src = PROG.replace('SHOWERRS\n', show) + data('text', text) + data('ftext', screen(''.join(line.ljust(40) for line in
                                                 ['PRESS THE FREEZER BUTTON', 'FREEZES        00', ''])))
    asm = Assembler(src, syms)
    prog = asm.assemble()
    vector = asm.sym['UMAX'] + asm.sym['fcode'] - asm.sym['ucode']
    pages = (max(prog) - 0xC000) // 256 + 1

    copy = ''.join('        lda progimg+%d,x\n        sta $C000+%d,x\n' % (n * 256, n * 256)
                   for n in range(pages))
    boot = Assembler(SRC.replace('COPY', copy) + data('progimg', image(prog, 0xC000, pages * 256))).assemble()
    assert max(boot) < 0x9DFF, 'bank 0 full'

    banks = []
    for b in range(4):
        rom = image(boot, 0x8000, 0x4000, 0xFF) if b == 0 else bytearray([0xFF]) * 0x4000
        rom[0x1DFF] = 0x40 + b
        rom[0x1E00:0x2000] = bytes(rnd.randrange(256) for _ in range(512))
        rom[0x3FFA:0x3FFC] = struct.pack('<H', vector)
        rom[0x3FFF] = 0x80 + b
        banks.append(bytes(rom))
    return banks

def write_crt(path, banks):
    out = b'C64 CARTRIDGE   ' + struct.pack('>IHHBB', 0x40, 0x0100, 3, 1, 1) + bytes(6)
    out += b'FINAL CARTRIDGE III TEST'.ljust(32, b'\0')
    for b, rom in enumerate(banks):
        out += b'CHIP' + struct.pack('>IHHHH', 0x10 + len(rom), 0, b, 0x8000, len(rom)) + rom
    with open(path, 'wb') as f:
        f.write(out)

if __name__ == '__main__':
    path = sys.argv[1] if len(sys.argv) > 1 else 'fc3_test.crt'
    write_crt(path, build())
    print(path)
