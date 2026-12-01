/* AArch64 fstat/newfstatat through the mk VFS, generic stat ABI. */
.section .text
.global _start
_start:
    mov x0, #-100
    adrp x1, path
    add x1, x1, :lo12:path
    mov x2, #0
    mov x8, #56                 /* openat */
    svc #0
    cmp x0, #0
    b.lt fail
    mov x3, x0

    mov x0, x3
    adrp x1, stbuf
    add x1, x1, :lo12:stbuf
    mov x8, #80                 /* fstat */
    svc #0
    cmp x0, #0
    b.ne fail
    adrp x1, stbuf
    add x1, x1, :lo12:stbuf
    ldr x2, [x1, #48]           /* st_size */
    cmp x2, #24
    b.ne fail
    ldr w2, [x1, #16]           /* st_mode */
    and w2, w2, #0xf000
    cmp w2, #0x8000
    b.ne fail

    mov x0, #-100
    adrp x1, path
    add x1, x1, :lo12:path
    adrp x2, stbuf
    add x2, x2, :lo12:stbuf
    mov x3, #0
    mov x8, #79                 /* newfstatat */
    svc #0
    cmp x0, #0
    b.ne fail
    adrp x1, stbuf
    add x1, x1, :lo12:stbuf
    ldr x2, [x1, #48]
    cmp x2, #24
    b.ne fail

    mov x0, #0
    mov x8, #93
    svc #0
fail:
    mov x0, #1
    mov x8, #93
    svc #0
.section .rodata
path:
    .asciz "/hello.txt"
.section .bss
.align 3
stbuf:
    .skip 160
