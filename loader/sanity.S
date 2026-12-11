.section .text
.global _start
_head:
    b _start
    .long 0
    .quad 0x80000
    .quad 0x10000
    .quad 0xa
    .quad 0
    .quad 0
    .quad 0
    .ascii "ARM\x64"
    .long 0
_start:
    msr daifset, #0xf
    movz x0, #0x9e00, lsl #16
    movz w1, #0x00ff
    movk w1, #0xffff, lsl #16
    movz x2, #0x2f00
    movk x2, #0x000d, lsl #16
1:
    str w1, [x0], #4
    subs x2, x2, #1
    b.ne 1b
    dsb sy
2:
    b 2b
