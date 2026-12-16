#!/usr/bin/env python3

# Build "REU TEST" PRG: checks the REU emulation of GOCart.64 (or any REU).
# Start it from the launcher like any program: the REU is on by default (if it
# was turned off with "reu off": SHIFT+RETURN, "Run with REU support").
#
# The tests are repeated forever with a different data pattern, with the
# screen and 8 sprites on (the VIC-II stops the transfers all the time):
#
#   REGISTERS    read back of the address, length and control registers, INC
#   SIZE         64K banks found
#   STASH        4K blocks over the whole REU, each one verified by the REU
#   FETCH        every block copied back; the last one compared by the 6510
#   SWAP         4K, both sides compared by the 6510
#   VERIFY       equal block, then one byte changed: status and address
#   FF00 START   transfer armed by the command, started by a write to $FF00
#   FIXED ADDR   memory filled from one REU byte
#   I/O          REU -> VIC-II registers and color RAM -> REU
#   IRQ          one interrupt at the end of a transfer
#   TIMING       duration of the transfers (CIA 2 timer, screen off): start in
#                the cycle after the command, 1 cycle per byte (swap: 2)
#
# For every test: OK, or the number of failed passes and, for the data
# comparisons, the last wrong byte: address, expected, read. TIMING shows the
# cycles in excess (low digit) of every transfer of TIMINGS: all 0 if right.
# The VERIFY test makes one verify error per pass on purpose: the "verify
# errors" of the shell command "reu" count them, they are not failures.
#
# usage: mkprg_reutest.py [file.prg]
import struct, sys

ORG = 0x0801
SRC, DST = 0x4000, 0x5000        # 4K buffers
SCREEN = 0x0400
REU = 0xDF00

# zero page (free with BASIC stopped)
SEED, PTR, PTRH, BLK, BLKH, EXP, FAIL, TEST, TMP, BANKS, SCR, SCRH = range(0x02, 0x0E)
PAGE = 0x0F                       # pattern: page term, 0 between the calls

OPS = {
    'lda': {'#': 0xA9, 'z': 0xA5, 'a': 0xAD, 'ax': 0xBD, 'ay': 0xB9, 'iy': 0xB1},
    'ldx': {'#': 0xA2, 'z': 0xA6, 'a': 0xAE}, 'ldy': {'#': 0xA0, 'z': 0xA4, 'a': 0xAC},
    'sta': {'z': 0x85, 'a': 0x8D, 'ax': 0x9D, 'ay': 0x99, 'iy': 0x91},
    'stx': {'z': 0x86, 'a': 0x8E}, 'sty': {'z': 0x84, 'a': 0x8C},
    'adc': {'#': 0x69, 'z': 0x65}, 'sbc': {'#': 0xE9, 'z': 0xE5, 'a': 0xED, 'ay': 0xF9},
    'eor': {'#': 0x49, 'z': 0x45, 'a': 0x4D, 'ax': 0x5D, 'iy': 0x51}, 'and': {'#': 0x29, 'a': 0x2D},
    'ora': {'#': 0x09, 'z': 0x05}, 'cmp': {'#': 0xC9, 'z': 0xC5, 'a': 0xCD, 'ax': 0xDD, 'iy': 0xD1},
    'cpx': {'#': 0xE0, 'z': 0xE4, 'a': 0xEC}, 'cpy': {'#': 0xC0},
    'inc': {'z': 0xE6, 'a': 0xEE, 'ax': 0xFE}, 'dec': {'z': 0xC6, 'a': 0xCE},
    'jmp': {'a': 0x4C}, 'jsr': {'a': 0x20},
}
IMP = {'inx': 0xE8, 'dex': 0xCA, 'iny': 0xC8, 'dey': 0x88, 'tax': 0xAA, 'txa': 0x8A,
       'tay': 0xA8, 'tya': 0x98, 'pha': 0x48, 'pla': 0x68, 'clc': 0x18, 'sec': 0x38,
       'sei': 0x78, 'cli': 0x58, 'nop': 0xEA, 'tsx': 0xBA, 'rts': 0x60, 'lsr': 0x4A, 'asl': 0x0A}
BRANCH = {'bne': 0xD0, 'beq': 0xF0, 'bcc': 0x90, 'bcs': 0xB0, 'bpl': 0x10, 'bmi': 0x30}


class Asm:
    def __init__(self, org):
        self.org, self.b, self.labels, self.fix = org, bytearray(), {}, []

    def L(self, name):
        assert name not in self.labels, name
        self.labels[name] = self.org + len(self.b)

    # operand: number or 'label' or 'label+n'; '<label' / '>label' with mode '#'
    def __call__(self, mn, mode=None, arg=None):
        if mn in IMP:
            self.b.append(IMP[mn])
        elif mn in BRANCH:
            self.b.append(BRANCH[mn])
            self.fix.append(('rel', len(self.b), mode))
            self.b.append(0)
        else:
            self.b.append(OPS[mn][mode])
            size = 2 if mode[0] == 'a' else 1
            if isinstance(arg, str):
                self.fix.append((mode[0], len(self.b), arg))
                arg = 0
            self.b += arg.to_bytes(size, 'little')

    def value(self, text):
        name, _, add = text.lstrip('<>').partition('+')
        v = self.labels[name] + int(add or 0)
        return v & 0xFF if text[0] == '<' else v >> 8 if text[0] == '>' else v

    def resolve(self):
        for kind, pos, arg in self.fix:
            v = self.value(arg)
            if kind == 'rel':
                d = v - (self.org + pos + 1)
                assert -128 <= d <= 127, arg
                self.b[pos] = d & 0xFF
            elif kind == 'a':
                self.b[pos:pos + 2] = struct.pack('<H', v)
            else:
                self.b[pos] = v
        return bytes(self.b)


def scr(s):
    return bytes(ord(c) - 64 if 'A' <= c <= 'Z' else ord(c) for c in s)


TESTS = ['REGISTERS', 'SIZE', 'STASH', 'FETCH', 'SWAP', 'VERIFY', 'FF00 START', 'FIXED ADDR', 'I/O', 'IRQ', 'TIMING']
ROW0 = 5                          # screen row of the first test
COL = 14                          # column of the results

# commands: start now
STASH, FETCH, SWAP, VERIFY = 0x90, 0x91, 0x92, 0x93


# TIMING: command, length, expected cycles ($FF00 is written after the command)
TIMINGS = [(STASH, 1, 1), (STASH, 200, 200), (FETCH, 1, 1), (FETCH, 200, 200),
           (SWAP, 1, 2), (SWAP, 100, 200), (VERIFY, 200, 200), (FETCH & ~0x10, 200, 200)]


def build():
    a = Asm(ORG)
    # 10 SYS2061
    a.b += struct.pack('<HH', 0x080B, 10) + b'\x9e2061\0\0\0'
    assert a.org + len(a.b) == 2061

    a('sei')
    a('lda', '#', 0); a('sta', 'a', 0xD020); a('sta', 'a', 0xD021)
    a('sta', 'z', SEED); a('sta', 'z', PAGE)
    # screen: 4 pages of text
    a('ldx', '#', 0)
    a.L('cls')
    for p in range(4):
        a('lda', 'ax', 'text+%d' % (p * 256)); a('sta', 'ax', SCREEN + p * 256)
        a('lda', '#', 15); a('sta', 'ax', 0xD800 + p * 256)
    a('inx'); a('bne', 'cls')
    a('ldx', '#', len(TESTS) - 1)
    a('lda', '#', 0)
    a.L('clf'); a('sta', 'ax', 'fails'); a('dex'); a('bpl', 'clf')
    a('sta', 'a', 'passes'); a('sta', 'a', 'passes+1')

    # sprites: 8, expanded, over the display
    a('ldx', '#', 0x3F); a('lda', '#', 0x18)
    a.L('sd'); a('sta', 'ax', 0x0340); a('dex'); a('bpl', 'sd')
    a('ldx', '#', 7); a('ldy', '#', 14)
    a.L('sp')
    a('lda', '#', 0x0D); a('sta', 'ax', SCREEN + 0x3F8)
    a('lda', 'ax', 'sprx'); a('sta', 'ay', 0xD000)
    a('lda', 'ax', 'spry'); a('sta', 'ay', 0xD001)
    a('lda', '#', 11); a('sta', 'ax', 0xD027)
    a('dey'); a('dey'); a('dex'); a('bpl', 'sp')
    a('lda', '#', 0); a('sta', 'a', 0xD010); a('sta', 'a', 0xD01C)
    a('lda', '#', 0xFF)
    for r in (0xD017, 0xD01D, 0xD01B, 0xD015):
        a('sta', 'a', r)

    # ------------------------------------------------------------ main loop
    a.L('pass')
    a('lda', '#', 0); a('sta', 'z', TEST)
    for i in range(len(TESTS)):
        a('lda', '#', 0); a('sta', 'z', FAIL)
        a('jsr', 'a', 'test%d' % i)
        a('jsr', 'a', 'result')
    a('inc', 'z', SEED)
    a('inc', 'a', 'passes'); a('bne', 'nc'); a('inc', 'a', 'passes+1')
    a.L('nc')
    a('lda', '#', (SCREEN + 2 * 40 + COL) & 0xFF); a('sta', 'z', SCR)
    a('lda', '#', (SCREEN + 2 * 40 + COL) >> 8); a('sta', 'z', SCRH)
    a('ldy', '#', 0)
    a('lda', 'a', 'passes+1'); a('jsr', 'a', 'hex')
    a('lda', 'a', 'passes'); a('jsr', 'a', 'hex')
    a('jmp', 'a', 'pass')

    # ---------------------------------------------------------- test results
    a.L('result')
    a('ldx', 'z', TEST)
    a('lda', 'ax', 'rowlo'); a('sta', 'z', SCR)
    a('lda', 'ax', 'rowhi'); a('sta', 'z', SCRH)
    a('ldy', '#', 0)
    a('lda', 'z', FAIL); a('beq', 'rok')
    a('lda', 'ax', 'fails'); a('cmp', '#', 0xFF); a('beq', 'rsat'); a('inc', 'ax', 'fails')
    a.L('rsat')
    a('lda', '#', 2); a('sta', 'a', 0xD020)                       # red border
    a.L('rok')
    a('lda', 'ax', 'fails'); a('beq', 'rgood')
    a('pha')
    for c in scr('ERR '):
        a('lda', '#', c); a('sta', 'iy', SCR); a('iny')
    a('pla'); a('jsr', 'a', 'hex')
    a('jmp', 'a', 'rend')
    a.L('rgood')
    for c in scr('OK'):
        a('lda', '#', c); a('sta', 'iy', SCR); a('iny')
    a.L('rend')
    a('inc', 'z', TEST)
    a('rts')

    # A -> 2 hex digits at (SCR),Y
    a.L('hex')
    a('pha'); a('lsr'); a('lsr'); a('lsr'); a('lsr'); a('jsr', 'a', 'dig')
    a('pla'); a('and', '#', 0x0F)
    a.L('dig')
    a('cmp', '#', 10); a('bcc', 'dg')
    a('sbc', '#', 9); a('bcs', 'dp')
    a.L('dg'); a('ora', '#', 0x30)
    a.L('dp'); a('sta', 'iy', SCR); a('iny'); a('rts')

    # ------------------------------------------------------------- utilities
    # fill 16 pages from page A with the pattern EXP: every byte depends on
    # its offset in the page, on the page and on EXP
    a.L('fill')
    a('sta', 'z', PTRH); a('ldy', '#', 0); a('sty', 'z', PTR); a('ldx', '#', 16)
    a.L('f1')
    a('tya'); a('eor', 'z', EXP); a('clc'); a('adc', 'z', PAGE); a('sta', 'iy', PTR)
    a('iny'); a('bne', 'f1')
    a('lda', 'z', PAGE); a('clc'); a('adc', '#', 37); a('sta', 'z', PAGE)
    a('inc', 'z', PTRH); a('dex'); a('bne', 'f1')
    a('lda', '#', 0); a('sta', 'z', PAGE)
    a('rts')

    # compare 16 pages from page A with the pattern EXP
    a.L('check')
    a('sta', 'z', PTRH); a('ldy', '#', 0); a('sty', 'z', PTR); a('ldx', '#', 16)
    a.L('c1')
    a('tya'); a('eor', 'z', EXP); a('clc'); a('adc', 'z', PAGE)
    a('cmp', 'iy', PTR); a('bne', 'cbad')
    a.L('c2')
    a('iny'); a('bne', 'c1')
    a('lda', 'z', PAGE); a('clc'); a('adc', '#', 37); a('sta', 'z', PAGE)
    a('inc', 'z', PTRH); a('dex'); a('bne', 'c1')
    a('lda', '#', 0); a('sta', 'z', PAGE)
    a('rts')
    a.L('cbad')
    # last error: address, expected, read (the byte is read again)
    a('sta', 'a', 'eexp'); a('lda', 'iy', PTR); a('sta', 'a', 'egot')
    a('sty', 'a', 'eofs'); a('stx', 'z', TMP); a('inc', 'z', FAIL); a('bne', 'cb1'); a('dec', 'z', FAIL)
    a.L('cb1')
    a('ldx', 'z', TEST)
    a('lda', 'ax', 'rowlo'); a('clc'); a('adc', '#', 8); a('sta', 'z', SCR)
    a('lda', 'ax', 'rowhi'); a('adc', '#', 0); a('sta', 'z', SCRH)
    a('ldy', '#', 0)
    a('lda', 'z', PTRH); a('jsr', 'a', 'hex')
    a('lda', 'a', 'eofs'); a('jsr', 'a', 'hex'); a('iny')
    a('lda', 'a', 'eexp'); a('jsr', 'a', 'hex'); a('iny')
    a('lda', 'a', 'egot'); a('jsr', 'a', 'hex')
    a('lda', 'a', 'eofs'); a('tay')
    a('ldx', 'z', TMP)
    a('jmp', 'a', 'c2')

    # registers: C64 page A, REU block BLK (4K), length 4K, no interrupts
    a.L('setup')
    a('sta', 'a', REU + 3)
    a('lda', '#', 0)
    for r in (2, 4, 7, 9, 10):
        a('sta', 'a', REU + r)
    a('lda', '#', 0x10); a('sta', 'a', REU + 8)
    a('lda', 'z', BLK); a('asl'); a('asl'); a('asl'); a('asl'); a('sta', 'a', REU + 5)
    a('lda', 'z', BLK); a('lsr'); a('lsr'); a('lsr'); a('lsr'); a('sta', 'a', REU + 6)
    a('lda', 'a', REU)                                            # clear status
    a('rts')

    # start command X, the status bits 6-5 must be end of block only
    a.L('run')
    a('stx', 'a', REU + 1)
    a.L('stat')
    a('lda', 'a', REU); a('and', '#', 0x60); a('cmp', '#', 0x40); a('bne', 'bad')
    a('rts')
    a.L('bad')
    a('lda', '#', 1); a('sta', 'z', FAIL)
    a('rts')

    def dma(page, cmd):
        a('lda', '#', page >> 8); a('jsr', 'a', 'setup')
        a('ldx', '#', cmd); a('jsr', 'a', 'run')

    def pattern(page, eor, routine):
        a('lda', 'z', SEED); a('eor', '#', eor); a('sta', 'z', EXP)
        a('lda', '#', page >> 8); a('jsr', 'a', routine)

    # -------------------------------------------------------------- 0: registers
    a.L('test0')
    a('ldx', '#', 8)
    a.L('r1'); a('lda', 'ax', 'regw'); a('sta', 'ax', REU + 2); a('dex'); a('bpl', 'r1')
    a('ldx', '#', 8)
    a.L('r2'); a('lda', 'ax', REU + 2); a('cmp', 'ax', 'regr'); a('beq', 'r3'); a('jsr', 'a', 'bad')
    a.L('r3'); a('dex'); a('bpl', 'r2')
    # INC: two writes in consecutive cycles, the old value and the new one
    a('ldx', '#', 0)
    a.L('r4')
    for r in (2, 4, 5, 7):
        a('txa'); a('sta', 'a', REU + r); a('inc', 'a', REU + r)
        a('inx'); a('cpx', 'a', REU + r); a('beq', 'r5%d' % r); a('jsr', 'a', 'bad')
        a.L('r5%d' % r)
    a('cpx', '#', 0); a('bne', 'r4')
    a('rts')

    # -------------------------------------------------------------- 1: size
    # bank number written at the start of every bank, from 255 down to 0,
    # then counted until the first wrong one
    a.L('test1')
    a('lda', '#', 0); a('sta', 'z', BLK)
    a('lda', '#', 0x40); a('jsr', 'a', 'setup')
    a('lda', '#', '>cell'); a('sta', 'a', REU + 3)
    a('lda', '#', '<cell'); a('sta', 'a', REU + 2)
    a('lda', '#', 0); a('sta', 'a', REU + 8)
    a('lda', '#', 1); a('sta', 'a', REU + 7)
    a('ldy', '#', 0xFF)
    a.L('s1')
    a('tya'); a('eor', '#', 0xA5); a('sta', 'a', 'cell'); a('sty', 'a', REU + 6)
    a('lda', '#', STASH | 0x20); a('sta', 'a', REU + 1)           # autoload
    a('dey'); a('cpy', '#', 0xFF); a('bne', 's1')
    a('ldy', '#', 0)
    a.L('s2')
    a('lda', '#', 0); a('sta', 'a', 'cell')                       # no REU: not changed
    a('sty', 'a', REU + 6); a('lda', '#', FETCH | 0x20); a('sta', 'a', REU + 1)
    a('tya'); a('eor', '#', 0xA5); a('cmp', 'a', 'cell'); a('bne', 's3')
    a('iny'); a('cpy', '#', 0xFF); a('bne', 's2')
    a.L('s3')
    a('sty', 'z', BANKS); a('cpy', '#', 0); a('bne', 's4'); a('jsr', 'a', 'bad')
    a.L('s4')
    a('lda', '#', (SCREEN + 3 * 40 + COL) & 0xFF); a('sta', 'z', SCR)
    a('lda', '#', (SCREEN + 3 * 40 + COL) >> 8); a('sta', 'z', SCRH)
    a('ldy', '#', 0); a('lda', 'z', BANKS); a('jsr', 'a', 'hex')
    # blocks of 4K used by the next tests: up to 1 MB (BLK is 8 bits), 0: 256
    a('lda', 'z', BANKS); a('cmp', '#', 16); a('bcc', 's5'); a('lda', '#', 16)
    a.L('s5'); a('asl'); a('asl'); a('asl'); a('asl'); a('sta', 'a', 'blocks')
    a('rts')

    # -------------------------------------------------------------- 2: stash
    # same pattern in every block, with the block number in the first byte
    a.L('test2')
    pattern(SRC, 0, 'fill')
    a('lda', '#', 0); a('sta', 'z', BLK)
    a.L('t2')
    a('lda', 'z', BLK); a('sta', 'a', SRC)
    dma(SRC, STASH)
    a('inc', 'z', BLK); a('lda', 'z', BLK); a('cmp', 'a', 'blocks'); a('bne', 't2')
    a('lda', '#', 0); a('sta', 'z', BLK)
    a.L('t3')
    a('lda', 'z', BLK); a('sta', 'a', SRC)
    dma(SRC, VERIFY)
    a('inc', 'z', BLK); a('lda', 'z', BLK); a('cmp', 'a', 'blocks'); a('bne', 't3')
    a('rts')

    # -------------------------------------------------------------- 3: fetch
    a.L('test3')
    a('lda', '#', 0); a('sta', 'z', BLK)
    a.L('t4')
    dma(DST, FETCH)
    a('lda', 'a', DST); a('cmp', 'z', BLK); a('beq', 't5'); a('jsr', 'a', 'bad')
    a.L('t5')
    a('inc', 'z', BLK); a('lda', 'z', BLK); a('cmp', 'a', 'blocks'); a('bne', 't4')
    # last block again, over different data: a byte not written is found
    pattern(DST, 0xFF, 'fill')
    a('dec', 'z', BLK)
    dma(DST, FETCH)
    a('lda', 'z', SEED); a('sta', 'a', DST)                       # pattern at offset 0
    pattern(DST, 0, 'check')
    a('rts')

    # -------------------------------------------------------------- 4: swap
    a.L('test4')
    a('lda', 'z', SEED); a('and', '#', 0x0F); a('sta', 'z', BLK)
    pattern(DST, 0xFF, 'fill')
    dma(DST, STASH)
    pattern(SRC, 0, 'fill')
    dma(SRC, SWAP)
    pattern(SRC, 0xFF, 'check')
    dma(DST, FETCH)
    pattern(DST, 0, 'check')
    a('rts')

    # -------------------------------------------------------------- 5: verify
    a.L('test5')
    pattern(SRC, 0x55, 'fill')
    dma(SRC, STASH)
    dma(SRC, VERIFY)
    a('lda', 'a', SRC + 0x823); a('eor', '#', 0x10); a('sta', 'a', SRC + 0x823)
    a('lda', '#', SRC >> 8); a('jsr', 'a', 'setup')
    a('lda', '#', VERIFY); a('sta', 'a', REU + 1)
    a('lda', 'a', REU); a('and', '#', 0x60); a('cmp', '#', 0x20); a('beq', 'v1'); a('jsr', 'a', 'bad')
    a.L('v1')
    # the addresses point to the byte after the wrong one
    a('lda', 'a', REU + 2); a('cmp', '#', 0x24); a('beq', 'v2'); a('jsr', 'a', 'bad')
    a.L('v2')
    a('lda', 'a', REU + 3); a('cmp', '#', (SRC >> 8) + 8); a('beq', 'v3'); a('jsr', 'a', 'bad')
    a.L('v3')
    a('rts')

    # -------------------------------------------------------------- 6: $FF00
    a.L('test6')
    pattern(SRC, 0x33, 'fill')
    dma(SRC, STASH)
    pattern(DST, 0xCC, 'fill')
    a('lda', '#', DST >> 8); a('jsr', 'a', 'setup')
    a('lda', '#', FETCH & ~0x10); a('sta', 'a', REU + 1)
    pattern(DST, 0xCC, 'check')                                   # not started
    a('lda', 'a', 0xFF00); a('sta', 'a', 0xFF00)
    a('jsr', 'a', 'stat')
    pattern(DST, 0x33, 'check')
    a('rts')

    # -------------------------------------------------------------- 7: fixed address
    a.L('test7')
    a('lda', 'z', SEED); a('sta', 'a', SRC)
    dma(SRC, STASH)
    a('lda', '#', DST >> 8); a('jsr', 'a', 'setup')
    a('lda', '#', 0x40); a('sta', 'a', REU + 10)
    a('ldx', '#', FETCH); a('jsr', 'a', 'run')
    a('lda', '#', DST >> 8); a('sta', 'z', PTRH); a('ldy', '#', 0); a('sty', 'z', PTR); a('ldx', '#', 16)
    a.L('x1')
    a('lda', 'iy', PTR); a('cmp', 'z', SEED); a('beq', 'x2'); a('jsr', 'a', 'bad')
    a.L('x2')
    a('iny'); a('bne', 'x1'); a('inc', 'z', PTRH); a('dex'); a('bne', 'x1')
    a('rts')

    # -------------------------------------------------------------- 8: I/O
    # sprite colors ($D027-$D02E) and the color RAM after the screen
    # ($DBE8-$DBEF): 4 bits, written by the REU, read by the 6510, read by
    # the REU
    a.L('test8')
    pattern(SRC, 0x0F, 'fill')
    dma(SRC, STASH)
    for n, (addr, name) in enumerate(((0xDBE8, 'cr'), (0xD027, 'vr'))):
        def io(target, cmd):
            a('lda', '#', target >> 8); a('jsr', 'a', 'setup')
            a('lda', '#', target & 0xFF); a('sta', 'a', REU + 2)
            a('lda', '#', 8); a('sta', 'a', REU + 7)
            a('lda', '#', 0); a('sta', 'a', REU + 8)
            a('ldx', '#', cmd); a('jsr', 'a', 'run')
        io(addr, FETCH)
        a('ldx', '#', 7)
        a.L(name + '1')
        a('lda', 'ax', addr); a('eor', 'ax', SRC); a('and', '#', 0x0F); a('beq', name + '2'); a('jsr', 'a', 'bad')
        a.L(name + '2'); a('dex'); a('bpl', name + '1')
        a('inc', 'z', BLK)
        io(addr, STASH)
        io(DST, FETCH)
        a('dec', 'z', BLK)
        a('ldx', '#', 7)
        a.L(name + '3')
        a('lda', 'ax', DST); a('eor', 'ax', SRC); a('and', '#', 0x0F); a('beq', name + '4'); a('jsr', 'a', 'bad')
        a.L(name + '4'); a('dex'); a('bpl', name + '3')
    a('lda', '#', 11); a('ldx', '#', 7)
    a.L('sc'); a('sta', 'ax', 0xD027); a('dex'); a('bpl', 'sc')
    a('rts')

    # -------------------------------------------------------------- 9: IRQ
    # KERNAL vector $0314, CIA 1 interrupts off
    a.L('test9')
    a('lda', '#', 0x7F); a('sta', 'a', 0xDC0D); a('lda', 'a', 0xDC0D)
    a('lda', '#', '<irq'); a('sta', 'a', 0x0314)
    a('lda', '#', '>irq'); a('sta', 'a', 0x0315)
    a('lda', '#', 0); a('sta', 'a', 'irqs'); a('sta', 'a', 'irqst')
    a('lda', '#', SRC >> 8); a('jsr', 'a', 'setup')
    # interrupts off: none expected
    a('cli')
    a('lda', '#', STASH); a('sta', 'a', REU + 1)
    a('nop'); a('nop'); a('nop'); a('nop')
    a('lda', 'a', 'irqs'); a('beq', 'i1'); a('jsr', 'a', 'bad')
    a.L('i1')
    a('lda', '#', SRC >> 8); a('jsr', 'a', 'setup')
    a('lda', '#', 0xC0); a('sta', 'a', REU + 9)
    a('lda', '#', STASH); a('sta', 'a', REU + 1)
    a('nop'); a('nop'); a('nop'); a('nop')
    a('sei')
    a('lda', '#', 0); a('sta', 'a', REU + 9)
    a('lda', 'a', 'irqs'); a('cmp', '#', 1); a('beq', 'i2'); a('jsr', 'a', 'bad')
    a.L('i2')
    a('lda', 'a', 'irqst'); a('and', '#', 0xE0); a('cmp', '#', 0xC0); a('beq', 'i3'); a('jsr', 'a', 'bad')
    a.L('i3')
    a('rts')
    a.L('irq')
    a('lda', 'a', REU); a('sta', 'a', 'irqst')                    # acknowledge
    a('inc', 'a', 'irqs'); a('lda', 'a', 'irqs'); a('cmp', '#', 16); a('bcc', 'i4')
    a('tsx'); a('lda', 'ax', 0x0104); a('ora', '#', 0x04); a('sta', 'ax', 0x0104)   # line stuck: SEI
    a.L('i4')
    a('jmp', 'a', 0xEA81)

    # -------------------------------------------------------------- 10: timing
    a.L('test10')
    a('lda', '#', 0); a('sta', 'a', 0xD015)
    a('lda', '#', 0x0B); a('sta', 'a', 0xD011)
    a('ldx', '#', 2)                                              # 2 frames: no badlines
    a.L('w1'); a('lda', 'a', 0xD012); a('cmp', '#', 0x80); a('bne', 'w1')
    a.L('w2'); a('lda', 'a', 0xD012); a('cmp', '#', 0x80); a('beq', 'w2')
    a('dex'); a('bne', 'w1')
    a('lda', '#', 0); a('sta', 'a', 'tcase')
    a.L('t10')
    a('ldx', '#', 0x10); a('jsr', 'a', 'measure')                 # no transfer
    a('lda', 'a', 0xDD04); a('sta', 'a', 'tbase'); a('lda', 'a', 0xDD05); a('sta', 'a', 'tbase+1')
    a('ldy', 'a', 'tcase'); a('lda', 'ay', 'tcmd'); a('tax'); a('jsr', 'a', 'measure')
    # excess = base - time - expected
    a('lda', 'a', 'tbase'); a('sec'); a('sbc', 'a', 0xDD04); a('sta', 'z', TMP)
    a('lda', 'a', 'tbase+1'); a('sbc', 'a', 0xDD05); a('sta', 'z', EXP)
    a('ldy', 'a', 'tcase'); a('lda', 'z', TMP); a('sec'); a('sbc', 'ay', 'texp'); a('sta', 'z', TMP)
    a('lda', 'z', EXP); a('sbc', '#', 0); a('ora', 'z', TMP); a('beq', 't12')
    a('jsr', 'a', 'bad')
    a.L('t12')
    # excess of every transfer: one digit
    a('ldx', 'z', TEST)
    a('lda', 'ax', 'rowlo'); a('clc'); a('adc', '#', 8); a('sta', 'z', SCR)
    a('lda', 'ax', 'rowhi'); a('adc', '#', 0); a('sta', 'z', SCRH)
    a('ldy', 'a', 'tcase')
    a('lda', 'z', TMP); a('and', '#', 0x0F); a('jsr', 'a', 'dig')
    a('inc', 'a', 'tcase'); a('lda', 'a', 'tcase'); a('cmp', '#', len(TIMINGS)); a('bne', 't10')
    a('lda', '#', 0x1B); a('sta', 'a', 0xD011)
    a('lda', '#', 0xFF); a('sta', 'a', 0xD015)
    a('rts')

    # command X, time in $DD04/05 (down counter)
    a.L('measure')
    a('lda', '#', 0); a('sta', 'z', BLK)
    a('lda', '#', SRC >> 8); a('jsr', 'a', 'setup')
    a('ldy', 'a', 'tcase'); a('lda', 'ay', 'tlen'); a('sta', 'a', REU + 7)
    a('lda', '#', 0); a('sta', 'a', REU + 8)
    a('lda', '#', 0xFF); a('sta', 'a', 0xDD04); a('sta', 'a', 0xDD05)
    a('ldy', 'a', 0xFF00)
    a('lda', '#', 0x11); a('sta', 'a', 0xDD0E)                    # load, start
    a('stx', 'a', REU + 1)
    a('sty', 'a', 0xFF00)
    a('lda', '#', 0); a('sta', 'a', 0xDD0E)
    a('rts')

    # ---------------------------------------------------------------- data
    a.L('tcmd'); a.b += bytes(t[0] for t in TIMINGS)
    a.L('tlen'); a.b += bytes(t[1] for t in TIMINGS)
    a.L('texp'); a.b += bytes(t[2] for t in TIMINGS)
    a.L('regw'); a.b += bytes([0x34, 0x12, 0x78, 0x56, 0x02, 0xBC, 0x9A, 0x00, 0x00])
    a.L('regr'); a.b += bytes([0x34, 0x12, 0x78, 0x56, 0xFA, 0xBC, 0x9A, 0x1F, 0x3F])
    rows = [SCREEN + (ROW0 + i) * 40 + COL for i in range(len(TESTS))]
    a.L('rowlo'); a.b += bytes(r & 0xFF for r in rows)
    a.L('rowhi'); a.b += bytes(r >> 8 for r in rows)
    a.L('sprx'); a.b += bytes(24 + i * 28 for i in range(8))
    a.L('spry'); a.b += bytes(50 + i * 24 for i in range(8))
    for name, size in (('fails', len(TESTS)), ('passes', 2), ('eexp', 1), ('egot', 1), ('eofs', 1), ('cell', 1), ('blocks', 1), ('irqs', 1), ('irqst', 1), ('tcase', 1), ('tbase', 2)):
        a.L(name); a.b += bytes(size)
    lines = ['GOCART.64 REU TEST', '', 'PASSES:', '64K BANKS:', '']
    lines += TESTS
    lines += ['', 'ERROR: FAILED PASSES, LAST WRONG BYTE', '(ADDRESS, EXPECTED, READ)']
    lines += [''] * (25 - len(lines))
    a.L('text'); a.b += b''.join(scr(l.ljust(40)) for l in lines).ljust(1024, b' ')

    assert a.org + len(a.b) <= SRC
    return struct.pack('<H', ORG) + a.resolve()


if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else 'reu_test.prg'
    prg = build()
    open(out, 'wb').write(prg)
    print('%s: %d bytes' % (out, len(prg)))
