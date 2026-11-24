    /* user/exec.c — 演示：exec-from-path
       以路径 "/bin/hello" 调用 execve，验证内核经 VFS/initramfs 取 ELF 并加载；
       成功后本进程映像被 hello 替换（下面的失败打印不应出现）。 */
#include "mini.h"

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    printf("[exec] pid=%d about to execve(\"/bin/hello\")\n", getpid());

    char name0[] = "hello";
    char name1[] = "from-exec";
    char *newargv[] = { name0, name1, 0 };
    int r = execve("/bin/hello", newargv, 0);

    printf("[exec] execve failed r=%d errno=%d\n", r, errno);
    for (;;) {
        for (volatile long i = 0; i < 50000000; i++) {}
        printf("[exec] alive after failed exec\n");
    }
    return 0;
}
