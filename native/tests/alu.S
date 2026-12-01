.section .text
.global _start
_start:
    # 32-bit compares ignore stale upper bits in the physical register.
    mov $0xffffffff, %eax
    cmp $0xffffffff, %eax
    jne fail1
    mov $0xc000000001, %rax
    mov $1, %edx
    cmp %edx, %eax
    jne fail2

    # Without REX, DH is bits 8..15 of RDX, not the low byte of RSI.
    mov $0x123456789abcdef0, %rsi
    xor %edx, %edx
    or $0x80, %dh
    mov $0x123456789abcdef0, %rax
    cmp %rax, %rsi
    jne fail3
    cmp $0x8000, %edx
    jne fail4

    # A byte destination preserves every other byte in its register.
    mov $0x11223344556677ff, %rdx
    xor %dl, %dl
    mov $0x1122334455667700, %rax
    cmp %rax, %rdx
    jne fail5

    mov $0x100, %eax
    bsf %eax, %ecx
    cmp $8, %ecx
    jne fail6
    bsr %eax, %ecx
    cmp $8, %ecx
    jne fail7

    # 32-bit CMPXCHG writes exactly four bytes and zero-extends EAX on failure.
    mov $0x11223344, %eax
    mov $0x99, %ecx
    cmpxchg %ecx, cas_slot(%rip)
    jne fail8
    cmpl $0x99, cas_slot(%rip)
    jne fail9
    cmpl $0xaabbccdd, cas_guard(%rip)
    jne fail10
    mov $0xdeadbeef, %eax
    cmpxchg %ecx, cas_slot(%rip)
    je fail11
    cmp $0x99, %eax
    jne fail12
    mov %rax, %rdx
    shr $32, %rdx
    jne fail13

    xor %edi, %edi
    jmp out
fail1: mov $1, %edi; jmp out
fail2: mov $2, %edi; jmp out
fail3: mov $3, %edi; jmp out
fail4: mov $4, %edi; jmp out
fail5: mov $5, %edi; jmp out
fail6: mov $6, %edi; jmp out
fail7: mov $7, %edi; jmp out
fail8: mov $8, %edi; jmp out
fail9: mov $9, %edi; jmp out
fail10: mov $10, %edi; jmp out
fail11: mov $11, %edi; jmp out
fail12: mov $12, %edi; jmp out
fail13: mov $13, %edi
out:
    mov $60, %eax
    syscall

.section .data
.align 8
cas_slot: .long 0x11223344
cas_guard: .long 0xaabbccdd
