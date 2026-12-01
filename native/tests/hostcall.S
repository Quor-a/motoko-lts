/* Guest-side ABI probe for mk host calls (syscall 500).
 * op 0 = info, op 1 = clock, op 2 = random(16), op 3 = android probe.
 * Writes the returned key=value text to stdout, then exits 0 on success. */
.section .rodata
req16: .asciz "16"
reqb:  .asciz "battery"
.section .bss
.align 16
out:   .skip 512
.section .text
.globl _start
_start:
    /* info */
    mov $500, %rax
    xor %rdi, %rdi
    lea req16(%rip), %rsi
    lea out(%rip), %rdx
    mov $512, %r10
    syscall
    test %rax, %rax
    js fail
    mov %rax, %r12
    mov $1, %rax
    mov $1, %rdi
    lea out(%rip), %rsi
    mov %r12, %rdx
    syscall
    /* clock */
    mov $500, %rax
    mov $1, %rdi
    lea req16(%rip), %rsi
    lea out(%rip), %rdx
    mov $512, %r10
    syscall
    test %rax, %rax
    js fail
    mov %rax, %r12
    mov $1, %rax
    mov $1, %rdi
    lea out(%rip), %rsi
    mov %r12, %rdx
    syscall
    /* random 16 bytes */
    mov $500, %rax
    mov $2, %rdi
    lea req16(%rip), %rsi
    lea out(%rip), %rdx
    mov $512, %r10
    syscall
    test %rax, %rax
    js fail
    mov %rax, %r12
    mov $1, %rax
    mov $1, %rdi
    lea out(%rip), %rsi
    mov %r12, %rdx
    syscall
    /* android probe: no provider on build host, expected negative */
    mov $500, %rax
    mov $3, %rdi
    lea reqb(%rip), %rsi
    lea out(%rip), %rdx
    mov $512, %r10
    syscall
    test %rax, %rax
    jns fail
    mov $60, %rax
    xor %rdi, %rdi
    syscall
fail:
    mov $60, %rax
    mov $1, %rdi
    syscall
