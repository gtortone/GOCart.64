#!/usr/bin/env python3

# Build a test CRT for the Epyx FastLoad emulation (type 10), no disk drive
# needed. The program runs from RAM and checks forever:
#
#   ROM ON     $DE00 read: the ROM is visible at $8000 in the next read
#   ROM KEPT   ROM reads every ~100 cycles: still on after ~2000 cycles
#   ON  AT 300 300 cycles after the last access: still on
#   OFF AT 700 700 cycles after the last access: off, $8000 reads the RAM
#   IO2 PAGE   cartridge off: $DF00-$DFFF is the last page of the ROM
#
# Shown on the screen: passes and errors of every check (hexadecimal, border
# red after an error). The timing checks start in the lower border, where the
# VIC-II does not stop the 6510.
#
# usage: mkcart_epyxtest.py [file.crt]
import random, struct, sys

from mkcart_buscal import Assembler, image

CHECKS = ['ROM ON', 'ROM KEPT', 'ON  AT 300', 'OFF AT 700', 'IO2 PAGE']

SRC = r'''
        .org $8000
        .word cold, cold
        .byte $C3, $C2, $CD, $38, $30   ; CBM80
        ; the KERNAL calls are too long for a program in this ROM: from RAM
cold:   sei
        ldx #$FF
        txs
        cld
        ldx #0
cp:
COPY        inx
        bne cp
        jmp $C000
'''

PROG = r'''
SCREEN  = $0400
passes  = $0340         ; 16 bit
errs    = $0342         ; NCHECKS * 8 bit

        .org $C000
        jsr $FDA3       ; IOINIT
        jsr $FD50       ; RAMTAS
        jsr $FD15       ; RESTOR
        jsr $FF5B       ; CINT
        sei
        ldx #0
tx:     lda text,x
        sta SCREEN,x
        lda text+$100,x
        sta SCREEN+$100,x
        lda #1
        sta $D800,x
        sta $D900,x
        inx
        bne tx
        stx passes
        stx passes+1
        ldx #NCHECKS-1
        lda #0
ce:     sta errs,x
        dex
        bpl ce
        lda #RAMBYTE    ; RAM under the ROM
        sta $8000

loop:   ; ROM ON
        jsr border
        ldx #0
        lda $DE00
        lda $8000
        cmp #ROMBYTE
        beq t1
        jsr error
t1:     ; ROM KEPT: 20 reads, the last one is checked
        ldx #1
        ldy #20
t1a:    lda #18
        jsr delay
        lda $8000
        dey
        bne t1a
        cmp #ROMBYTE
        beq t2
        jsr error
t2:     ; ON AT 300
        jsr border
        ldx #2
        lda $DE00
        lda #56
        jsr delay
        lda $8000
        cmp #ROMBYTE
        beq t3
        jsr error
t3:     ; OFF AT 700
        jsr border
        ldx #3
        lda $DE00
        lda #136
        jsr delay
        lda $8000
        cmp #RAMBYTE
        beq t4
        jsr error
t4:     ; IO2 PAGE, cartridge off
        ldx #4
        ldy #0
t4a:    lda $DF00,y
        cmp page,y
        bne t4e
        iny
        bne t4a
        beq show
t4e:    jsr error

show:   inc passes
        bne sh1
        inc passes+1
sh1:    lda passes+1
        jsr hex
        stx SCREEN+95
        sta SCREEN+96
        lda passes
        jsr hex
        stx SCREEN+97
        sta SCREEN+98
SHOWERRS
        jmp loop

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

        ; 5 * A + 13 cycles, jsr included
delay:  sec
de1:    sbc #1
        bne de1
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
'''

def screen(text):
    return bytes(ord(c) - 64 if 'A' <= c <= 'Z' else ord(c) for c in text)

def data(label, values):
    return '%s:\n%s\n' % (label, '\n'.join('.byte %d' % v for v in values))

def build():
    rnd = random.Random(10)
    page = bytes(rnd.randrange(256) for _ in range(256))      # last page of the ROM
    lines = ['EPYX FASTLOAD TEST', '', 'PASSES         0000', '', 'CHECK          ERRORS']
    lines += ['%-15s00' % c for c in CHECKS]
    text = screen(''.join(line.ljust(40) for line in lines).ljust(512))

    show = ''
    for i in range(len(CHECKS)):
        pos = (5 + i) * 40 + 15
        show += ('        lda errs+%d\n        jsr hex\n        stx SCREEN+%d\n'
                 '        sta SCREEN+%d\n') % (i, pos, pos + 1)

    rom_byte = 0x09                       # $8000: low byte of cold
    syms = {'NCHECKS': len(CHECKS), 'ROMBYTE': rom_byte, 'RAMBYTE': rom_byte ^ 0xFF}
    src = PROG.replace('SHOWERRS\n', show) + data('text', text) + data('page', page)
    prog = Assembler(src, syms).assemble()
    pages = (max(prog) - 0xC000) // 256 + 1

    copy = ''.join('        lda progimg+%d,x\n        sta $C000+%d,x\n' % (n * 256, n * 256)
                   for n in range(pages))
    boot = Assembler(SRC.replace('COPY', copy) + data('progimg', image(prog, 0xC000, pages * 256))).assemble()
    assert max(boot) < 0x9F00, 'ROM full'
    rom = image(boot, 0x8000, 0x2000, 0xFF)
    assert rom[0] == rom_byte
    rom[0x1F00:] = page
    return bytes(rom)

def write_crt(path, rom):
    out = b'C64 CARTRIDGE   ' + struct.pack('>IHHBB', 0x40, 0x0100, 10, 0, 1) + bytes(6)
    out += b'EPYX FASTLOAD TEST'.ljust(32, b'\0')
    out += b'CHIP' + struct.pack('>IHHHH', 0x10 + len(rom), 0, 0, 0x8000, len(rom)) + rom
    with open(path, 'wb') as f:
        f.write(out)

if __name__ == '__main__':
    path = sys.argv[1] if len(sys.argv) > 1 else 'epyx_test.crt'
    write_crt(path, build())
    print(path)
