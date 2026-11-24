    /* user/hello.c — 演示 1：全部走 libmini（printf/strlen/getpid），无裸 syscall。
       验证 crt0 传入的 argc/argv 正确、printf 基本格式化可用。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    printf("hello: argc=%d\n", argc);
    for (int i = 0; i < argc; i++)
        printf("hello: argv[%d]=%s\n", i, argv[i]);
    printf("hello: strlen(\"GeOS\")=%u\n", (unsigned)strlen("GeOS"));

    for (;;) {                                   /* 周期打印，证明进程持续存活 */
        printf("[hello] alive pid=%d\n", getpid());
        for (volatile long i = 0; i < 3000000; i++) {}   /* 忙等降频，避免刷屏 */
    }
    return 0;                                    /* 理论到不了 */
}
