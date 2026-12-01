.text
.globl mmk_enter
.type mmk_enter,%function
mmk_enter:
    mov sp, x0
    mov x0, #0
    br x1
.size mmk_enter, .-mmk_enter
