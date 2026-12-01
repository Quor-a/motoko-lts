/* Minimal AArch64 ET_EXEC: openat/read/write a guest file. */
.section .text
.global _start
_start:
    mov x0, #-100
    adrp x1, path
    add x1, x1, :lo12:path
    mov x2, #0
    mov x8, #56
    svc #0
    mov x3, x0
    adrp x1, buf
    add x1, x1, :lo12:buf
    mov x0, x3
    mov x2, #64
    mov x8, #63
    svc #0
    mov x2, x0
    mov x0, #1
    adrp x1, buf
    add x1, x1, :lo12:buf
    mov x8, #64
    svc #0
    mov x0, #0
    mov x8, #93
    svc #0
.section .rodata
path:
    .asciz "/hello.txt"
.section .bss
.align 4
buf:
    .skip 64
