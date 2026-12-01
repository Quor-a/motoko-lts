.text
.globl mmk_enter
.type mmk_enter,@function
mmk_enter:
    mov %rdi, %rsp
    xor %rbp, %rbp
    xor %edx, %edx
    xor %eax, %eax
    jmp *%rsi
.size mmk_enter, .-mmk_enter
