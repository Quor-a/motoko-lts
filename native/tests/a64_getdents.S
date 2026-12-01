/* AArch64 getdents64 through the mk fd table and root gate. */
.section .text
.global _start
_start:
    mov x0, #-100
    adrp x1, root
    add x1, x1, :lo12:root
    mov x2, #0x10000            /* O_DIRECTORY */
    mov x8, #56                 /* openat */
    svc #0
    cmp x0, #0
    b.lt fail
    mov x3, x0

    mov x0, x3
    adrp x1, buf
    add x1, x1, :lo12:buf
    mov x2, #256
    mov x8, #61                 /* getdents64 */
    svc #0
    cmp x0, #0
    b.le fail

    mov x0, #0
    mov x8, #93
    svc #0
fail:
    mov x0, #1
    mov x8, #93
    svc #0
.section .rodata
root:
    .asciz "/"
.section .bss
.align 3
buf:
    .skip 256
