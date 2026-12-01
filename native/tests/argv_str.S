/* argv[1] must be on the guest stack; write five bytes from it. */
.global _start
_start:
    mov 0x10(%rsp), %rsi   /* argv[1] */
    mov $5, %edx
    mov $1, %edi
    mov $1, %eax
    syscall
    mov (%rsp), %edi       /* argc as exit code */
    mov $60, %eax
    syscall
