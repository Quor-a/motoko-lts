/* AArch64 decoder smoke: stack, ldr/str immediate, and, add extended, cmp. */
.section .text
.global _start
_start:
    sub sp, sp, #32
    mov x0, #0x1234
    str x0, [sp, #8]
    ldr x1, [sp, #8]
    mov w2, #3
    add x1, x1, w2, sxtw #3
    and x1, x1, #0xfff
    cmp x1, #0x24c
    b.ne fail
    mov x0, #1
    adrp x1, msg
    add x1, x1, :lo12:msg
    mov x2, #11
    mov x8, #64
    svc #0
    add sp, sp, #32
    mov x0, #0
    mov x8, #93
    svc #0
fail:
    mov x0, #1
    mov x8, #93
    svc #0
.section .rodata
msg:
    .ascii "a64 ops ok\n"
