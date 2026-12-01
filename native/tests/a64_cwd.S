/* AArch64 cwd/relative-open test through the mk VFS. */
.section .text
.global _start
_start:
    adrp x0, dir
    add x0, x0, :lo12:dir
    mov x8, #49                 /* chdir */
    svc #0
    cmp x0, #0
    b.ne fail

    adrp x0, cwdbuf
    add x0, x0, :lo12:cwdbuf
    mov x1, #128
    mov x8, #17                 /* getcwd */
    svc #0
    cmp x0, #0
    b.lt fail
    mov x2, x0
    mov x0, #1
    adrp x1, cwdbuf
    add x1, x1, :lo12:cwdbuf
    mov x8, #64                 /* write */
    svc #0

    mov x0, #1
    adrp x1, nl
    add x1, x1, :lo12:nl
    mov x2, #1
    mov x8, #64                 /* write newline */
    svc #0

    mov x0, #-100
    adrp x1, rel
    add x1, x1, :lo12:rel
    mov x2, #0
    mov x8, #56                 /* openat */
    svc #0
    cmp x0, #0
    b.lt fail
    mov x3, x0

    mov x0, x3
    adrp x1, buf
    add x1, x1, :lo12:buf
    mov x2, #64
    mov x8, #63                 /* read */
    svc #0
    cmp x0, #0
    b.lt fail
    mov x2, x0
    mov x0, #1
    adrp x1, buf
    add x1, x1, :lo12:buf
    mov x8, #64                 /* write */
    svc #0

    mov x0, #0
    mov x8, #93
    svc #0
fail:
    mov x0, #1
    mov x8, #93
    svc #0
.section .rodata
dir:
    .asciz "/dir1"
rel:
    .asciz "nested.txt"
nl:
    .asciz "\n"
.section .bss
.align 3
cwdbuf:
    .skip 128
buf:
    .skip 64
