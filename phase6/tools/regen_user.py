#!/usr/bin/env python3
"""tools/regen_user.py — 把 user/ 下编译出的三个演示 ELF 转成 C 数组，嵌入内核。

用法：在 phase6 目录下运行 `make regen-user`（或本脚本）。
输出：user_elf.h（声明）、user_elf.c（字节数组）。"""

import pathlib

# (C 数组变量名, ELF 路径)
ENTRIES = [
    ("hello", "user/hello-args.elf"),
    ("crash", "user/crash.elf"),
    ("float", "user/float.elf"),
]

h_lines = [
    "#pragma once",
    "    /* user_elf.h — 三个演示程序的 ELF 镜像声明，由 tools/regen_user.py 生成 */",
    "    /* 每次修改 user 目录下的 .c 文件后执行 `make regen-user` 重新生成 */",
]
c_lines = [
    "    /* user_elf.c — 三个演示程序的 ELF 镜像（字节数组），由 tools/regen_user.py 生成 */",
]

for name, path in ENTRIES:
    data = pathlib.Path(path).read_bytes()
    h_lines.append(f"extern unsigned char prog_{name}[];")
    h_lines.append(f"extern unsigned int prog_{name}_len;")
    c_lines.append(f"unsigned char prog_{name}[] = {{{','.join(hex(b) for b in data)}}};")
    c_lines.append(f"unsigned int prog_{name}_len = {len(data)};")
    print(f"regen-user: {path} -> {len(data)} bytes")

pathlib.Path("user_elf.h").write_text("\n".join(h_lines) + "\n")
pathlib.Path("user_elf.c").write_text("\n".join(c_lines) + "\n")
print("regen-user: user_elf.h / user_elf.c regenerated")
