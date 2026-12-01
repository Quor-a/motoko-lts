/* AArch64 guest probe for Motoko host syscall 500. */
.section .rodata
req16: .asciz "16"
reqb:  .asciz "battery"
.section .bss
.align 4
out:   .skip 512
.section .text
.globl _start
_start:
    /* info */
    mov x8, #500
    mov x0, #0
    adrp x1, req16
    add x1, x1, :lo12:req16
    adrp x2, out
    add x2, x2, :lo12:out
    mov x3, #512
    svc #0
    cmp x0, #0
    b.lt fail
    mov x19, x0
    bl emit
    /* clock */
    mov x8, #500
    mov x0, #1
    adrp x1, req16
    add x1, x1, :lo12:req16
    adrp x2, out
    add x2, x2, :lo12:out
    mov x3, #512
    svc #0
    cmp x0, #0
    b.lt fail
    mov x19, x0
    bl emit
    /* random */
    mov x8, #500
    mov x0, #2
    adrp x1, req16
    add x1, x1, :lo12:req16
    adrp x2, out
    add x2, x2, :lo12:out
    mov x3, #512
    svc #0
    cmp x0, #0
    b.lt fail
    mov x19, x0
    bl emit
    /* android: no provider on build host, must be negative */
    mov x8, #500
    mov x0, #3
    adrp x1, reqb
    add x1, x1, :lo12:reqb
    adrp x2, out
    add x2, x2, :lo12:out
    mov x3, #512
    svc #0
    cmp x0, #0
    b.ge fail
    mov x8, #93
    mov x0, #0
    svc #0
emit:
    mov x8, #64
    mov x0, #1
    adrp x1, out
    add x1, x1, :lo12:out
    mov x2, x19
    svc #0
    ret
fail:
    mov x8, #93
    mov x0, #1
    svc #0
