    .section .text
    .global _start
_start:
    mov x8, #64
    mov x0, #1
    adr x1, msg
    mov x2, #17
    svc #0
    mov x8, #93
    mov x0, #5
    svc #0
    b .
msg:
    .ascii "Hello from exec!\n"
