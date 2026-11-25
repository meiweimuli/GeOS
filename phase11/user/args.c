    /* user/args.c — 演示 2：启动参数与字符串工具
       打印 argc/argv，再用 strcmp/strncmp/memmove 做几组自检。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    printf("args: argc=%d\n", argc);
    for (int i = 0; i < argc; i++)
        printf("args: argv[%d]=%s (len=%u)\n", i, argv[i], (unsigned)strlen(argv[i]));

    int c1 = strcmp("geos", "geos");          /* 期待 0 */
    int c2 = strncmp("phase7", "phase6", 6);  /* 前 5 字符相同，第 6 个 '7' > '6'，期待 1 */
    printf("args: strcmp=%d strncmp=%d\n", c1, c2);

    char buf[16];
    strcpy(buf, "abcdef");                    /* 含 NUL 的整串复制 */
    memmove(buf + 2, buf, 4);                 /* 重叠搬移：把 "abcd" 后移 2 字节 */
    printf("args: memmove result=%s\n", buf); /* 期待 "ababcd" */

    /* errno 契约：坏指针 write 走 wrapper → 返回 -1、errno=EFAULT(14)。
       通用 syscall() 是裸封装，直接返回内核负值（-ENOSYS），不改 errno。 */
    long br = write(1, (void *)0xffff0000UL, 10);
    printf("args: bad write ret=%d errno=%d (expect -1/14)\n", (int)br, errno);
    long ur = syscall(999, 0, 0, 0, 0);
    printf("args: unknown syscall ret=%d (raw syscall, no errno)\n", (int)ur);

    /* printf 子集与 snprintf 截断/补零：%d %u %x %p %c %% + 宽度 */
    printf("args: fmt d=%d u=%u x=%x p=%p c=%c %%\n",
           -42, 3000000000u, 0xBEEF, (void *)0x1234UL, 'Z');
    char sb[16];
    int sn = snprintf(sb, sizeof(sb), "%08x-%s", 0xabc, "toolong");
    printf("args: snprintf n=%d s=%s (n 为未截断长度)\n", sn, sb);

    /* fstat/isatty：fd1 是 console 字符设备，isatty 应为 1；普通文件为 0 */
    printf("args: isatty(1)=%d (expect 1)\n", isatty(1));

    /* fork 的 fd 视图：父子共享同一 file 对象（引用计数），但 fd 表各自一份。
       子进程 close(fd) 只减引用，父进程的 fd 仍可继续 read。 */
    int fd = open("/motd.txt", O_RDONLY);
    if (fd >= 0) {
        long p = fork();
        if (p == 0) {                        /* 子进程：读 4 字节后 close */
            char b[8];
            long n = read(fd, b, 4);
            printf("args: child read n=%d\n", (int)n);
            close(fd);
            exit(0);
        } else {                             /* 父进程：wait 后 fd 仍有效 */
            int st = 0;
            wait(&st);
            char b[8];
            long n = read(fd, b, 4);
            printf("args: parent fd after child close n=%d (expect 4)\n", (int)n);
            close(fd);
        }
    }

    for (;;) {                                /* 低频心跳，避免刷屏 */
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[args] alive pid=%d\n", getpid());
    }
    return 0;
}
