#!/usr/bin/env python3
"""tools/mkinitramfs.py — 用真实 cpio(newc) 打包用户程序与数据，再转成 C 数组嵌入内核。

输入（相对 phase8/）：
  user/*.elf        七个演示程序（libmini 编译）
  user/motd.txt     演示数据文件
输出：
  .initramfs_root/  临时打包目录（构建后删除）
  initramfs_data.c  归档字节数组
  initramfs_data.h  数组声明与长度

同时生成伪文件 /INDEX：P8 没有 readdir，ls 通过读取它枚举归档条目。
"""

import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(".")
BUILD = ROOT / ".initramfs_root"

# (归档内程序名, 本地 ELF 路径)
PROGRAMS = [
    ("hello", "user/hello.elf"),
    ("args",  "user/args.elf"),
    ("cat",   "user/cat.elf"),
    ("ls",    "user/ls.elf"),
    ("exec",  "user/exec.elf"),
    ("crash", "user/crash.elf"),
    ("float", "user/float.elf"),
    ("handler-sigsegv", "user/handler-sigsegv.elf"),
    ("kill-demo", "user/kill-demo.elf"),
    ("mask-demo", "user/mask-demo.elf"),
    ("cow-demo", "user/cow-demo.elf"),
]

if BUILD.exists():
    shutil.rmtree(BUILD)
(BUILD / "bin").mkdir(parents=True)

names = []   # 交给 cpio 的相对路径列表（顺序即归档顺序）
for name, elf in PROGRAMS:
    src = ROOT / elf
    if not src.exists():
        sys.exit(f"mkinitramfs: missing {elf} (先 make -C user)")
    shutil.copyfile(src, BUILD / "bin" / name)
    names.append(f"bin/{name}")

shutil.copyfile(ROOT / "user/motd.txt", BUILD / "motd.txt")
names.append("motd.txt")

# /INDEX：给 ls 用的条目清单（带前导 '/'，展示"文件系统路径"）
index_lines = ["/" + n + "\n" for n in sorted(names)]
(BUILD / "INDEX").write_text("".join(index_lines), encoding="ascii")
names.append("INDEX")

# 真实 cpio 命令：-o 输出、-H newc 指定 newc 格式；文件名从 stdin 读。
# 注意用二进制管道：归档不是文本。
proc = subprocess.run(
    ["cpio", "-o", "-H", "newc"],
    cwd=BUILD,
    input=("\n".join(names) + "\n").encode("ascii"),
    stdout=subprocess.PIPE,
    stderr=subprocess.PIPE,
)
if proc.returncode != 0:
    sys.exit("mkinitramfs: cpio failed: " + proc.stderr.decode("utf-8", "replace"))
data = proc.stdout

h_lines = [
    "#pragma once",
    "    /* initramfs_data.h — cpio newc 归档字节数组声明（tools/mkinitramfs.py 生成） */",
    "extern const unsigned char initramfs_cpio[];",
    "extern const unsigned int initramfs_cpio_len;",
]
c_lines = [
    "    /* initramfs_data.c — 由真实 cpio 命令生成的 newc 归档（字节数组） */",
    "const unsigned char initramfs_cpio[] = {"
    + ",".join(hex(b) for b in data) + "};",
    f"const unsigned int initramfs_cpio_len = {len(data)};",
]
(ROOT / "initramfs_data.h").write_text("\n".join(h_lines) + "\n")
(ROOT / "initramfs_data.c").write_text("\n".join(c_lines) + "\n")

print(f"mkinitramfs: {len(names)} entries, {len(data)} bytes -> initramfs_data.c/h")
for line in index_lines:
    print("  " + line.rstrip())

shutil.rmtree(BUILD)   # 清理临时打包目录
