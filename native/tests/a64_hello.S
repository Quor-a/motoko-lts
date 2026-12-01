/* Minimal AArch64 ET_EXEC: write(1, msg, len); exit(0). */
.section .text
.global _start
_start:
    mov x0, #1
    adrp x1, msg
    add x1, x1, :lo12:msg
    mov x2, #26
    mov x8, #64
    svc #0
    mov x0, #0
    mov x8, #93
    svc #0
.section .rodata
msg:
    .ascii "aarch64 hello from Motoko\n"
