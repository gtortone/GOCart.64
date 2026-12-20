#!/usr/bin/env python3

# Build a test CRT for the Super Snapshot 5 emulation (type 20), no disk drive
# needed. The program runs from RAM and checks:
#
#   BANKS      ROML and ROMH of the 4 banks (16K mode), ROML in 8K mode too
#   IO1 PAGE   $DE00-$DEFF: page $9E00 of the bank
#   OFF        EXROM and GAME high: RAM at $8000, BASIC at $A000
#   ULTIMAX    ROMH at $E000
#   RAM 32K    the 4 banks of the cartridge RAM, written and read in Ultimax
#              mode (first pass only, the screen is disturbed for a moment)
#   DISABLED   bit 3: the register does not answer any more (after 256 passes)
#   FREEZE     then the test waits for the freezer button (or the shell command
#              "freeze"). Every press must be counted once: the odd ones in BY
#              NMI, the even ones in BY IRQ (the test keeps the NMI line low
#              with the CIA 2). Error: interrupt without Ultimax mode, wrong
#              interrupt, or cartridge still disabled
#
# Errors are hexadecimal, the border is red after an error. Do not press
# RESTORE.
#
# usage: mkcart_ss5test.py [file.crt]
import random, struct, sys

from mkcart_buscal import Assembler, image
from mkcart_epyxtest import data, screen

CHECKS = ['BANKS', 'IO1 PAGE', 'OFF', 'ULTIMAX', 'RAM 32K', 'DISABLED', 'FREEZE']
RAM_BYTE = 0xA7         # C64 RAM at TAG, not a tag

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

        ; reset, Ultimax mode: 16K mode from the RAM, then cold
        .org $BE00
reset:  sei
        ldx #$FF
        txs
        cld
        ldx #7
re1:    lda $FE00+stub-reset,x
        sta $0200,x
        dex
        bpl re1
        jmp $0200
stub:   lda #$02
        sta $DE00
        jmp cold
'''

PROG = r'''
SCREEN  = $0400
passes  = $0340         ; 16 bit
bank    = $0342         ; 0-3
bits    = $0343         ; bank in the register bits
errs    = $0344         ; NCHECKS * 8 bit
wait    = $0350         ; 1: waiting for the button
byirq   = $0351         ; 1: the next freeze must use the IRQ
frn     = $0352         ; freezes by NMI
fri     = $0353         ; freezes by IRQ
UMAX    = $0900         ; only $0000-$0FFF is RAM in Ultimax mode
REG     = $DE00
RULTI   = $00           ; with the RAM at ROML
ROFF    = $01           ; end of the freeze, too
R16K    = $02
R8K     = $03
RKILL   = $09
TAG     = $9DFF         ; tag of every bank: $40 + bank (ROML), $80 (ROMH)
TAGH    = $BDFF

        .org $C000
        lda #ROFF
        sta REG
        jsr $FDA3       ; IOINIT
        jsr $FD50       ; RAMTAS
        jsr $FD15       ; RESTOR
        jsr $FF5B       ; CINT
        sei
        lda #$7F        ; no CIA interrupts
        sta $DC0D
        sta $DD0D
        lda $DC0D
        lda $DD0D
        lda #<nmi
        sta $0318
        lda #>nmi
        sta $0319
        lda #<irq
        sta $0314
        lda #>irq
        sta $0315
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
        stx wait
        stx byirq
        stx frn
        stx fri
        ldx #NCHECKS-1
        lda #0
ce:     sta errs,x
        dex
        bpl ce
        lda #RAMBYTE    ; C64 RAM under the ROM
        sta TAG

        ; RAM 8K
        ldx #3
ra1:    lda banktab,x
        jsr UMAX+UFILL
        dex
        bpl ra1
        ldx #3
ra2:    lda banktab,x
        jsr UMAX+UCHECK
        bcs ra3
        dex
        bpl ra2
        bmi loop
ra3:    ldx #4
        jsr error

loop:   lda #3
        sta bank
nextb:  ; BANKS
        ldx #0
        ldy bank
        lda banktab,y
        sta bits
        ora #R8K
        sta REG
        lda TAG
        sec
        sbc bank
        cmp #$40
        bne b1
        lda bits
        ora #R16K
        sta REG
        lda TAG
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
b2:     ; IO1 PAGE, 16K mode
        inx
        ldy #0
i1:     lda $DE00,y
        cmp $9E00,y
        bne i2
        iny
        bne i1
        beq i3
i2:     jsr error
i3:     ; OFF
        ldx #2
        lda bits
        ora #ROFF
        sta REG
        lda TAG
        cmp #RAMBYTE
        bne o1
        lda $A000       ; BASIC: $E394
        cmp #$94
        beq o2
o1:     jsr error
o2:     ; ULTIMAX, in the lower border
        jsr border
        lda bits
        ora #RULTI
        jsr UMAX
        ldx #3
        sec
        sbc bank
        cmp #$80
        beq u1
        jsr error
u1:     dec bank
        bmi show
        jmp nextb

show:   lda #ROFF
        sta REG
        inc passes
        bne sh1
        inc passes+1
sh1:    jsr display
        lda passes+1
        bne kill
        jmp loop

kill:   ; DISABLED
        lda #RKILL
        sta REG
        ldx #5
        lda #R8K
        sta REG
        lda TAG
        cmp #RAMBYTE
        beq k1
        jsr error
k1:     jsr display
        ldx #119
k2:     lda ftext,x
        sta SCREEN+520,x
        dex
        bpl k2
        lda #1
        sta wait

        ; FREEZE: some writes, one and two in a row
arm:    sei
        lda byirq
        beq end
        lda #16         ; CIA 2, timer A: NMI line low until $DD0D is read
        sta $DD04
        lda #0
        sta $DD05
        sta wait        ; this NMI is not an error
        lda #$81
        sta $DD0D
        lda #$19
        sta $DD0E
        ldy #20
ar1:    dey
        bne ar1
        lda #1
        sta wait
        cli
end:    inc $2200
        jsr sub
        sta $2201
        lda wait
        bne end
        lda #1          ; a freeze is over
        sta wait
        jmp arm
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

        ; interrupts taken without the cartridge
nmi:    pha
        lda wait
        beq nm1
        txa
        pha
        jsr ferr
        pla
        tax
nm1:    pla
        rti
irq:    jsr ferr        ; $0314: A, X, Y saved by the KERNAL
        pla
        tay
        pla
        tax
        pla
        rti
ferr:   ldx #6
        jsr error
        jmp display

        ; from the vectors of the cartridge: A, X, Y saved, X = 0 NMI, 1 IRQ
frozen: lda #ROFF
        sta REG
        lda #$7F        ; NMI line of the CIA 2 released
        sta $DD0D
        lda $DD0D
        cpx byirq
        beq fr1
        jsr ferr
        jmp fr2
fr1:    inc frn,x
fr2:    lda #R8K        ; the register must answer
        sta REG
        lda TAG
        cmp #$40
        beq fr3
        jsr ferr
fr3:    lda #RKILL
        sta REG
        lda frn
        jsr hex
        stx SCREEN+575
        sta SCREEN+576
        lda fri
        jsr hex
        stx SCREEN+615
        sta SCREEN+616
        lda byirq
        eor #1
        sta byirq
        lda #0
        sta wait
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

        ; register bits of every bank
banktab: .byte $00, $04, $10, $14

        ; copied to UMAX (position independent). A: register, returns the tag
ucode:  sta REG
        ldy $FDFF
        lda #ROFF
        sta REG
        tya
        rts

        ; NMI and IRQ vectors of the cartridge, Ultimax mode
ncode:  pha
        txa
        pha
        tya
        pha
        ldx #0
        jmp frozen2
icode:  pha
        txa
        pha
        tya
        pha
        ldx #1
        ; the jump to $C000 needs the cartridge off: frozen2 in this page
        jmp frozen2
fcode:  lda #ROFF
        sta REG
        jmp frozen

        ; a bank of the cartridge RAM, A: register.
        ; value = low ^ high address ^ register. UCHECK: C = 1: error
wcode:  sta REG
        sta $FD
        ldy #0
        sty $FB
        lda #$80
        sta $FC
rc1:    tya
        eor $FC
        eor $FD
        sta ($FB),y
        iny
        bne rc1
        inc $FC
        lda $FC
        cmp #$A0
        bne rc1
        beq rc4
vcode:  sta REG
        sta $FD
        ldy #0
        sty $FB
        lda #$80
        sta $FC
rc2:    tya
        eor $FC
        eor $FD
        cmp ($FB),y
        bne rc3
        iny
        bne rc2
        inc $FC
        lda $FC
        cmp #$A0
        bne rc2
        clc
        bcc rc4
rc3:    sec
rc4:    lda #ROFF
        sta REG
        rts
'''

def build():
    rnd = random.Random(20)
    lines = ['SUPER SNAPSHOT 5 TEST', '', 'PASSES         0000', '', 'CHECK          ERRORS']
    lines += ['%-15s00' % c for c in CHECKS]
    text = screen(''.join(line.ljust(40) for line in lines).ljust(520))[:512]
    ftext = screen(''.join(line.ljust(40) for line in
                           ['PRESS THE FREEZER BUTTON', 'BY NMI         00', 'BY IRQ         00']))

    show = ''
    for i in range(len(CHECKS)):
        pos = (5 + i) * 40 + 15
        show += ('        lda errs+%d\n        jsr hex\n        stx SCREEN+%d\n'
                 '        sta SCREEN+%d\n') % (i, pos, pos + 1)
    src = PROG.replace('SHOWERRS\n', show) + data('text', text) + data('ftext', ftext)

    # addresses of the code copied to UMAX: two passes
    syms = {'NCHECKS': len(CHECKS), 'RAMBYTE': RAM_BYTE, 'UFILL': 0, 'UCHECK': 0, 'frozen2': 0}
    asm = Assembler(src, syms)
    asm.assemble()
    syms['UFILL'] = asm.sym['wcode'] - asm.sym['ucode']
    syms['UCHECK'] = asm.sym['vcode'] - asm.sym['ucode']
    syms['frozen2'] = asm.sym['UMAX'] + asm.sym['fcode'] - asm.sym['ucode']
    asm = Assembler(src, syms)
    prog = asm.assemble()
    assert asm.sym['text'] - asm.sym['ucode'] <= 256
    vec = {v: asm.sym['UMAX'] + asm.sym[v] - asm.sym['ucode'] for v in ('ncode', 'icode')}
    pages = (max(prog) - 0xC000) // 256 + 1

    copy = ''.join('        lda progimg+%d,x\n        sta $C000+%d,x\n' % (n * 256, n * 256)
                   for n in range(pages))
    src = SRC.replace('COPY', copy).replace('        .org $BE00', data('progimg', image(prog, 0xC000, pages * 256)) +
                                            'progend:\n        .org $BE00')
    asm = Assembler(src)
    boot = asm.assemble()
    assert asm.sym['progend'] <= 0x9DFF, 'bank 0 full'

    banks = []
    for b in range(4):
        rom = image(boot, 0x8000, 0x4000, 0xFF) if b == 0 else bytearray([0xFF]) * 0x4000
        rom[0x1DFF] = 0x40 + b
        rom[0x3DFF] = 0x80 + b
        rom[0x1E00:0x1F00] = bytes(rnd.randrange(256) for _ in range(256))
        if b == 0:
            rom[0x3FFA:0x3FFC] = struct.pack('<H', vec['ncode'])
            rom[0x3FFC:0x3FFE] = struct.pack('<H', 0xFE00)
            rom[0x3FFE:0x4000] = struct.pack('<H', vec['icode'])
        banks.append(bytes(rom))
    return banks

def write_crt(path, banks):
    out = b'C64 CARTRIDGE   ' + struct.pack('>IHHBB', 0x40, 0x0100, 20, 1, 0) + bytes(6)
    out += b'SUPER SNAPSHOT 5 TEST'.ljust(32, b'\0')
    for b, rom in enumerate(banks):
        out += b'CHIP' + struct.pack('>IHHHH', 0x10 + len(rom), 0, b, 0x8000, len(rom)) + rom
    with open(path, 'wb') as f:
        f.write(out)

if __name__ == '__main__':
    path = sys.argv[1] if len(sys.argv) > 1 else 'ss5_test.crt'
    write_crt(path, build())
    print(path)
