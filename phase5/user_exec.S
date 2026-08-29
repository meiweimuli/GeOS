    /* user_exec.S — exec 的目标用户程序（编译为 53 字节扁平二进制嵌入 user_elf.h/c）
   位置无关：只用 PC 相对寻址（adr）与寄存器传参，无链接重定位，
   因此能被逐字节复制到用户页后原样运行 */
    .section .text
    .global _start
_start:
    mov x8, #64        /* 系统调用号 64 = write */
    mov x0, #1         /* fd = 1（stdout） */
    adr x1, msg        /* buf = msg 地址（PC 相对，位置无关） */
    mov x2, #17        /* len = 17（"Hello from exec!\n" 长度） */
    svc #0             /* 陷入内核执行 write */
    mov x8, #93        /* 系统调用号 93 = exit */
    mov x0, #5         /* exit code = 5 */
    svc #0             /* 陷入内核退出 */
    b .                /* 不应到达，保险死循环 */
msg:
    .ascii "Hello from exec!\n"