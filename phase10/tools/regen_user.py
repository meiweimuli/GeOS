#!/usr/bin/env python3
"""tools/regen_user.py — 把 user/ 下编译出的演示 ELF 转成 C 数组，嵌入内核。

用法：在 phase7 目录下运行 `make regen-user`（或本脚本）。
输出：user_elf.h（声明）、user_elf.c（字节数组）。
Phase 7 起演示程序全部由 libmini 编译；数组名即内核 proc.c find_prog 的查找键。"""

import pathlib

# (C 数组变量名, ELF 路径, execve 查找名)
ENTRIES = [
    ("hello",       "user/hello.elf",       "hello"),
    ("args",        "user/args.elf",        "args"),
    ("cat",         "user/cat.elf",         "cat"),
    ("ls",          "user/ls.elf",          "ls"),
    ("exec",        "user/exec.elf",        "exec"),
    ("malloc_test", "user/malloc-test.elf", "malloc-test"),
    ("crash",       "user/crash.elf",       "crash"),
    ("float",       "user/float.elf",       "float"),
    ("handler_segv","user/handler-sigsegv.elf","handler-sigsegv"),
    ("kill_demo",   "user/kill-demo.elf",   "kill-demo"),
    ("mask_demo",   "user/mask-demo.elf",   "mask-demo"),
    ("cow_demo",    "user/cow-demo.elf",    "cow-demo"),
]

h_lines = [
    "#pragma once",
    "    /* user_elf.h — 五个演示程序的 ELF 镜像声明，由 tools/regen_user.py 生成 */",
    "    /* 每次修改 user 目录下的源码后执行 `make regen-user` 重新生成 */",
]
c_lines = [
    "    /* user_elf.c — 五个演示程序的 ELF 镜像（字节数组），由 tools/regen_user.py 生成 */",
]

for cname, path, _exec_name in ENTRIES:
    data = pathlib.Path(path).read_bytes()
    h_lines.append(f"extern unsigned char prog_{cname}[];")
    h_lines.append(f"extern unsigned int prog_{cname}_len;")
    c_lines.append(f"unsigned char prog_{cname}[] = {{{','.join(hex(b) for b in data)}}};")
    c_lines.append(f"unsigned int prog_{cname}_len = {len(data)};")
    print(f"regen-user: {path} -> {len(data)} bytes")

pathlib.Path("user_elf.h").write_text("\n".join(h_lines) + "\n")
pathlib.Path("user_elf.c").write_text("\n".join(c_lines) + "\n")
print("regen-user: user_elf.h / user_elf.c regenerated")
