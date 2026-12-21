#!/usr/bin/env python3
"""校验 64 位 syscall 号唯一性检查清单与真实定义保持一致。

编译期由 kernel/arch/x86_64/syscall_num_check.h 的指定初始化数组兜底
（-Werror=override-init 下重复号直接编译失败）。本脚本在编译前检查：
  1. kernel/include/syscall.h 的 SYS_* 宏无撞号；
  2. syscall64_full.c 的 SYSCALL_* 别名宏无撞号（目标为 SYS_*）；
  3. syscall_num_check.h 覆盖全部 SYS_* 与 SYSCALL_* 编号宏（防止漏检）。
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SYSCALL_H = os.path.join(ROOT, "kernel/include/syscall.h")
SYSCALL_C = os.path.join(ROOT, "kernel/arch/x86_64/syscall64_full.c")
CHECK_H = os.path.join(ROOT, "kernel/arch/x86_64/syscall_num_check.h")

DEF_RE = re.compile(r"^\s*#define\s+((?:SYS_|SYSCALL_)[A-Za-z0-9_]+)\s+([^\s/]+)")


def read_defs(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = DEF_RE.match(line)
            if m:
                out.append((m.group(1), m.group(2)))
    return out


def eval_int(text, env):
    text = text.strip()
    if text in env:
        return env[text]
    try:
        return int(text, 0)
    except ValueError:
        return None


def main():
    native = {}
    for name, val in read_defs(SYSCALL_H):
        if name in ("SYS_MAX",):
            continue
        v = eval_int(val, native)
        if v is None:
            print(f"[SYSCALL-GUARD] 无法解析 {name} = {val}")
            return 1
        native[name] = v

    aliases = {}
    for name, val in read_defs(SYSCALL_C):
        if name in ("SYSCALL_MAX",):
            continue
        v = eval_int(val, native)
        if v is None:
            print(f"[SYSCALL-GUARD] 无法解析别名 {name} = {val}")
            return 1
        aliases[name] = v

    errors = []
    for label, table in (("SYS_*", native), ("SYSCALL_*", aliases)):
        rev = {}
        for name, val in table.items():
            rev.setdefault(val, []).append(name)
        for val, names in sorted(rev.items()):
            if len(names) > 1:
                errors.append(f"{label} 撞号 {val}: {', '.join(names)}")

    with open(CHECK_H, encoding="utf-8") as f:
        check_text = f.read()
    listed = set(re.findall(r"\[((?:SYS_|SYSCALL_)[A-Za-z0-9_]+)\]\s*=\s*1", check_text))
    missing = (set(native) | set(aliases)) - listed
    extra = listed - (set(native) | set(aliases))
    if missing:
        errors.append("syscall_num_check.h 漏列: " + ", ".join(sorted(missing)))
    if extra:
        errors.append("syscall_num_check.h 多余项: " + ", ".join(sorted(extra)))

    if errors:
        for e in errors:
            print("[SYSCALL-GUARD] FAIL: " + e)
        return 1
    print(f"[SYSCALL-GUARD] OK: native={len(native)} aliases={len(aliases)} unique")
    return 0


if __name__ == "__main__":
    sys.exit(main())