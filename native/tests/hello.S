/* Minimal x86_64 Linux guest: two syscalls, no libc, no interpreter. */
.global _start
_start:
    mov $1, %eax          /* SYS_write */
    mov $1, %edi          /* stdout */
    lea msg(%rip), %rsi
    mov $msg_len, %edx
    syscall

    mov $60, %eax         /* SYS_exit */
    xor %edi, %edi
    syscall

msg:
    .ascii "native hello from Motoko interpreter\n"
    .set msg_len, . - msg
