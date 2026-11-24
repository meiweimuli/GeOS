    /* user/cat.c — 演示：open/read/write/fstat/close 读 initramfs 文件
       用法：cat（默认 /motd.txt）；文件内容来自构建期 cpio 归档。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    const char *path = (argc > 1) ? argv[1] : "/motd.txt";

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("cat: open %s failed errno=%d\n", path, errno);
        for (;;) { for (volatile long i = 0; i < 50000000; i++) {} }
    }

    struct stat st;
    if (fstat(fd, &st) == 0)
        printf("cat: %s size=%u mode=0x%x isatty=%d\n",
               path, (unsigned)st.st_size, (unsigned)st.st_mode, isatty(fd));

    char buf[64];
    long n;
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        write(1, buf, (size_t)n);          /* 原样写到 stdout */
    close(fd);
    printf("cat: done\n");

    for (;;) {                              /* 心跳，保持进程存活便于观察 */
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[cat] alive pid=%d\n", getpid());
    }
    return 0;
}
