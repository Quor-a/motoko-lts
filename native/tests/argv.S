/* Read argc from the Linux initial stack and exit with argc. */
.global _start
_start:
    mov (%rsp), %edi      /* argc */
    mov $60, %eax         /* SYS_exit */
    syscall
