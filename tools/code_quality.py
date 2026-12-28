#!/usr/bin/env python3
"""赫普OS 64 位编入源码质量检查工具。

数据源固定为 kernel/arch/x86_64/Makefile 的 C_SOURCES（解析变量与 vpath），
不再遍历未编入 64 位的 32 位/历史源码。检查拆成两类：
  - 硬规则（可阻断，默认发现即返回 1）：禁止的新增无条件不安全函数调用
    （gets / sprintf / vsprintf；当前 64 位源码 0 命中）。
  - 趋势参考（不阻断）：逻辑表达式中的十六进制魔法数字候选（过滤注释/
    字符串/宏/声明/数组下标/全 F 掩码/二次幂掩码）、危险字符串族调用
    （strcpy/strcat 等 legacy 写法）、注释中的 TODO/FIXME/XXX。

用法：python3 tools/code_quality.py [-v]
"""
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAKEFILE = ROOT / "kernel/arch/x86_64/Makefile"

UNSAFE_CALL_RE = re.compile(r"\b(strcpy|strcat|sprintf|vsprintf|gets)\s*\(")
HARD_FUNCS = {"gets", "sprintf", "vsprintf"}
DECL_PREFIX_RE = re.compile(
    r"\b(?:extern\s+)?(?:static\s+)?(?:const\s+)?(?:unsigned\s+)?"
    r"(?:char|void|int|long|size_t|u?int\d+_t|uint\w*|int\w*)\s*\*?\s*$"
)
HEX_RE = re.compile(r"\b0x[0-9a-fA-F]{4,}\b")
CTRL_RE = re.compile(r"\b(if|while|for|switch|case)\s*\(|\bcase\s+|==|!=|<=|>=|&&|\|\|")
TODO_RE = re.compile(r"\b(TODO|FIXME|XXX)\b")
CONST_DECL_RE = re.compile(r"^(?:static\s+)?const\b")
TYPE_DECL_RE = re.compile(
    r"^(?:static\s+)?(?:const\s+)?"
    r"(?:u?int\d+_t|int|uint|long|char|unsigned|size_t|bool|void)\b"
)


def _expand_vars(value, variables):
    for _ in range(8):
        new = re.sub(
            r"\$\(([A-Za-z_][A-Za-z0-9_]*)\)",
            lambda m: variables.get(m.group(1), m.group(0)),
            value,
        )
        if new == value:
            break
        value = new
    return value


def load_c_sources():
    """解析 64 位 Makefile 的 C_SOURCES，并用 vpath %.c 解析无路径 basename。"""
    lines = MAKEFILE.read_text(encoding="utf-8", errors="ignore").splitlines()
    variables = {
        "PROJECT_ROOT": str(ROOT),
        "KERNEL_DIR": str(ROOT / "kernel"),
        "ARCH_DIR": str(ROOT / "kernel/arch/x86_64"),
    }
    for line in lines:
        m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*(?::|\?|:=)?=\s*(.*)$", line)
        if not m or m.group(1) in ("C_SOURCES", "ASM_SOURCES"):
            continue
        name = m.group(1)
        if name in variables:
            continue
        val = m.group(2).split("#", 1)[0].strip()
        if val.endswith("\\") or "$(abspath" in val or "$(lastword" in val:
            continue
        variables[name] = _expand_vars(val, variables)

    vpath_dirs = []
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("vpath %.c"):
            tail = _expand_vars(stripped.split("vpath %.c", 1)[1].strip(), variables)
            vpath_dirs.extend(Path(d) for d in tail.split() if d)

    tokens = []
    in_sources = False
    for line in lines:
        if not in_sources:
            if re.match(r"^C_SOURCES\s*[:?]?=", line):
                in_sources = True
                rest = line.split("=", 1)[1]
            else:
                continue
        else:
            rest = line
        rest = rest.split("#", 1)[0].strip()
        cont = rest.endswith("\\")
        if cont:
            rest = rest[:-1].strip()
        tokens.extend(t for t in rest.split() if t)
        if not cont:
            break

    sources = []
    missing = []
    for token in tokens:
        if not token.endswith(".c"):
            continue
        expanded = _expand_vars(token, variables)
        path = Path(expanded)
        if not path.is_absolute():
            path = ROOT / path
        if not path.is_file():
            found = None
            for d in vpath_dirs:
                cand = d / Path(expanded).name if Path(expanded).is_absolute() is False else d / path.name
                if cand.is_file():
                    found = cand
                    break
            if found is None:
                missing.append(expanded)
                continue
            path = found
        sources.append(path.resolve())
    if missing:
        raise RuntimeError("C_SOURCES 路径无法解析: " + ", ".join(missing))
    # 去重保序
    seen = set()
    unique = []
    for path in sources:
        if path in seen:
            continue
        seen.add(path)
        unique.append(path)
    return unique


def split_code_comments(text):
    """返回两份与原文等长、换行位置一致的文本：code_only 去掉注释和字符串，
    comments_only 只保留注释文本（字符串/代码置空格）。用于按行定位。"""
    code = []
    comments = []
    state = "code"
    i = 0
    n = len(text)

    def blank(ch):
        if ch == "\n":
            code.append("\n")
            comments.append("\n")
        else:
            code.append(" ")
            comments.append(" ")

    while i < n:
        c = text[i]
        d = text[i + 1] if i + 1 < n else ""
        if state == "code":
            if c == "/" and d == "/":
                state = "line"
                blank("/")
                blank("/")
                i += 2
            elif c == "/" and d == "*":
                state = "block"
                blank("/")
                blank("*")
                i += 2
            elif c == '"':
                state = "str"
                blank(c)
                i += 1
            elif c == "'":
                state = "chr"
                blank(c)
                i += 1
            else:
                code.append(c)
                comments.append("\n" if c == "\n" else " ")
                i += 1
        elif state == "line":
            if c == "\n":
                state = "code"
                code.append("\n")
                comments.append("\n")
            else:
                code.append(" ")
                comments.append(c)
            i += 1
        elif state == "block":
            if c == "*" and d == "/":
                state = "code"
                blank("*")
                blank("/")
                i += 2
            else:
                code.append(" ")
                comments.append("\n" if c == "\n" else c)
                i += 1
        elif state in ("str", "chr"):
            quote = '"' if state == "str" else "'"
            if c == "\\" and i + 1 < n:
                blank(c)
                blank(text[i + 1])
                i += 2
            elif c == quote:
                state = "code"
                blank(c)
                i += 1
            else:
                blank(c)
                i += 1
    return "".join(code), "".join(comments)


def is_low_signal_hex(token):
    value = int(token, 16)
    if value in (0, 1, 0xFFFFFFFF):
        return True
    digits = token[2:].lower()
    if len(digits) >= 2 and set(digits) == {"f"}:
        return True
    if value and (value & (value - 1)) == 0:
        return True
    return False


def scan_source(path):
    text = path.read_text(encoding="utf-8", errors="ignore")
    code, comments = split_code_comments(text)
    orig_lines = text.splitlines()
    rel = str(path.relative_to(ROOT))

    magic = []
    in_pp = False
    for idx, line in enumerate(code.splitlines(), 1):
        stripped = line.lstrip()
        is_pp = in_pp or stripped.startswith("#")
        in_pp = stripped.endswith("\\")
        if is_pp or not CTRL_RE.search(line) or CONST_DECL_RE.match(stripped):
            continue
        for m in HEX_RE.finditer(line):
            tok = m.group(0)
            if is_low_signal_hex(tok):
                continue
            if re.search(r"\[\s*$", line[: m.start()]):
                continue
            if TYPE_DECL_RE.match(stripped) and "=" in line:
                if not CTRL_RE.search(line.split("=", 1)[0]):
                    continue
            snippet = orig_lines[idx - 1].strip()[:100] if idx - 1 < len(orig_lines) else ""
            magic.append((rel, idx, tok, snippet))

    unsafe = []
    for idx, line in enumerate(code.splitlines(), 1):
        for m in UNSAFE_CALL_RE.finditer(line):
            fn = m.group(1)
            if DECL_PREFIX_RE.search(line[: m.start()]):
                continue  # 函数声明/定义本身不是调用
            snippet = orig_lines[idx - 1].strip()[:100] if idx - 1 < len(orig_lines) else ""
            unsafe.append((rel, idx, fn, snippet))

    todo = []
    for idx, line in enumerate(comments.splitlines(), 1):
        for m in TODO_RE.finditer(line):
            snippet = orig_lines[idx - 1].strip()[:100] if idx - 1 < len(orig_lines) else ""
            todo.append((rel, idx, m.group(1), snippet))

    return magic, unsafe, todo


def top_files(items, limit=8):
    counts = {}
    for item in items:
        counts[item[0]] = counts.get(item[0], 0) + 1
    return sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))[:limit]


def print_files(title, items):
    print(f"\n{title}: {len(items)} 处")
    for name, count in top_files(items):
        print(f"  {count:4d}  {name}")


def print_details(title, items, limit=None):
    print(f"\n=== {title} ===")
    rows = items if limit is None else items[:limit]
    for rel, line, key, snippet in rows:
        print(f"  {rel}:{line}: {key} :: {snippet}")


def main():
    args = sys.argv[1:]
    verbose = False
    for arg in args:
        if arg in ("-v", "--verbose"):
            verbose = True
        elif arg in ("-h", "--help"):
            print("用法: python3 tools/code_quality.py [-v]")
            return 0
        else:
            print(f"未知参数: {arg}", file=sys.stderr)
            print("用法: python3 tools/code_quality.py [-v]", file=sys.stderr)
            return 2

    try:
        sources = load_c_sources()
    except Exception as exc:  # 源清单解析失败本身就是硬错误
        print(f"错误: {exc}", file=sys.stderr)
        return 2

    magic = []
    unsafe = []
    todo = []
    hard = []
    for path in sources:
        fm, fu, ft = scan_source(path)
        magic.extend(fm)
        unsafe.extend(fu)
        todo.extend(ft)
        for item in fu:
            if item[2] in HARD_FUNCS:
                hard.append(item)

    print("=" * 60)
    print("赫普OS 代码质量检查（64 位编入源码）")
    print("=" * 60)
    print(f"源清单: kernel/arch/x86_64/Makefile C_SOURCES = {len(sources)} 个 C 文件（含 vpath 解析）")
    print(f"\n硬规则告警（可阻断）: {len(hard)} 处")
    print_files("禁止的无条件不安全函数调用（gets/sprintf/vsprintf）", hard)
    print("\n趋势参考（不阻断）:")
    print_files("魔法数字候选（逻辑表达式中非掩码/非二次幂十六进制）", magic)
    print_files("危险字符串族调用（strcpy/strcat 等 legacy 调用）", unsafe)
    print_files("TODO/FIXME/XXX 注释标记", todo)

    if verbose:
        print_details("硬规则详情", hard)
        print_details("危险字符串族调用详情", unsafe)
        print_details("TODO/FIXME/XXX 详情", todo)
        print_details("魔法数字候选详情", magic)
    print(f"\n趋势项合计: {len(magic) + len(unsafe) + len(todo)} 个（硬规则 {len(hard)} 个）")
    return 1 if hard else 0


if __name__ == "__main__":
    sys.exit(main())
