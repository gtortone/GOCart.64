; Copyright (c) 2026 Gennaro Tortone
; SPDX-License-Identifier: MIT

; JiffyDOS receiver, shared by fastio.s and by the loader in launch.s

PORT     = $DD00                ; bits 7, 6: DATA and CLK as they are
ATN_LOW  = $08                  ; written: 1 pulls the line low
CLK_LOW  = $10
DATA_LOW = $20
RASTER   = $D012
STATUS   = $90

; Wait until the drive has a byte (CLK high) and there is time to read it: a
; line with the VIC fetching characters is every 8, when the last bits are 3
.macro  WAIT_BYTE
        .local  clk, line
clk:    bit     PORT
        bvc     clk
line:   lda     RASTER
        sec
        sbc     #1
        and     #7
        cmp     #3
        bcc     line            ; lines 1, 2, 3
.endmacro

; 12 cycles after DATA is released: read the bits at 16, 26, 37 and 48. The
; lower bits of PORT get mixed in: a final EOR with a constant removes them
.macro  READ_BITS
        lda     PORT            ; 16: bits 1, 0
        nop
        lsr
        lsr
        eor     PORT            ; 26: bits 3, 2
        bit     $00
        lsr
        lsr
        eor     PORT            ; 37: bits 5, 4
        bit     $00
        lsr
        lsr
        eor     PORT            ; 48: bits 7, 6
.endmacro
