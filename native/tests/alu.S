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

    xor %edi, %edi
    jmp out
fail1: mov $1, %edi; jmp out
fail2: mov $2, %edi; jmp out
fail3: mov $3, %edi; jmp out
fail4: mov $4, %edi; jmp out
fail5: mov $5, %edi; jmp out
fail6: mov $6, %edi; jmp out
fail7: mov $7, %edi
out:
    mov $60, %eax
    syscall
