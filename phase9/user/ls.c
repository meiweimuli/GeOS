    /* user/ls.c — 演示：枚举 initramfs 条目
       P8 没有 readdir/getdents 系统调用（不在本 phase 六 syscall 范围），
       构建脚本会生成伪文件 /INDEX，内容是归档内所有路径；ls 读它即可展示目录视图。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    int fd = open("/INDEX", O_RDONLY);
    if (fd < 0) {
        printf("ls: open /INDEX failed errno=%d\n", errno);
        for (;;) { for (volatile long i = 0; i < 50000000; i++) {} }
    }

    printf("ls: initramfs entries\n");
    char buf[128];
    long n;
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        write(1, buf, (size_t)n);
    close(fd);
    printf("ls: done\n");

    for (;;) {
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[ls] alive pid=%d\n", getpid());
    }
    return 0;
}
