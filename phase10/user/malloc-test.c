    /* user/malloc-test.c — 演示 3：libmini 的 malloc/free/calloc/realloc
       覆盖：基本分配、写入校验、free 后复用、calloc 清零、realloc 扩容保内容、
       反复分配/释放（观察地址复用与无越界）。 */
#include "mini.h"

    /* 简易断言：失败时打印并标记（不 abort，方便一次看到所有问题）。 */
static int failures;
static void check(int cond, const char *what) {
    if (!cond) { failures++; printf("malloc-test: FAIL %s\n", what); }
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    printf("malloc-test: start pid=%d\n", getpid());

    /* 1) 两次分配、写入不同模式、逐字节校验不互相踩踏 */
    unsigned char *a = malloc(64);
    unsigned char *b = malloc(128);
    check(a && b, "malloc a/b");
    memset(a, 0xA5, 64);
    memset(b, 0x5A, 128);
    for (int i = 0; i < 64; i++)  check(a[i] == 0xA5, "a pattern");
    for (int i = 0; i < 128; i++) check(b[i] == 0x5A, "b pattern");
    printf("malloc-test: a=%p b=%p\n", a, b);

    /* 2) free(a) 后再分配同等大小：首次适配应复用 a 的地址 */
    free(a);
    unsigned char *c = malloc(32);
    printf("malloc-test: c=%p (expect reuse of a)\n", c);
    check(c == a, "free block reuse");

    /* 3) calloc：必须是全零 */
    unsigned int *d = calloc(8, sizeof(unsigned int));
    check(d != 0, "calloc");
    int zero = 1;
    for (int i = 0; i < 8; i++) if (d[i] != 0) zero = 0;
    check(zero, "calloc zeroed");
    printf("malloc-test: calloc d=%p\n", d);

    /* 4) realloc 扩容：旧内容必须保留 */
    char *e = malloc(16);
    strcpy(e, "hello");
    e = realloc(e, 128);
    check(e != 0, "realloc");
    check(strcmp(e, "hello") == 0, "realloc keeps data");
    printf("malloc-test: realloc e=%p content=%s\n", e, e);

    free(b); free(c); free(d); free(e);

    /* 5) 反复分配/释放：每轮申请 16 块并填模式，释放后下一轮复用 */
    unsigned long round = 0;
    for (;;) {
        void *p[16];
        for (int i = 0; i < 16; i++) {
            p[i] = malloc((size_t)(16 + i * 8));
            check(p[i] != 0, "loop malloc");
            memset(p[i], i, 16 + i * 8);
        }
        for (int i = 0; i < 16; i++) free(p[i]);   /* 全部归还，供下一轮复用 */
        round++;
        if ((round % 10000) == 0)
            printf("[malloc-test] round=%u failures=%d\n",
                   (unsigned)round, failures);
    }
    return 0;
}
