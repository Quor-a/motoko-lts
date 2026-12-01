/* AArch64 root escape denial: openat(/outside/passwd) must return negative. */
.section .text
.global _start
_start:
    mov x0, #-100
    adrp x1, path
    add x1, x1, :lo12:path
    mov x2, #0
    mov x8, #56
    svc #0
    cmp x0, #0
    b.ge fail
    mov x0, #0
    mov x8, #93
    svc #0
fail:
    mov x0, #1
    mov x8, #93
    svc #0
.section .rodata
path:
    .asciz "/outside/passwd"
