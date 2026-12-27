#!/usr/bin/env python3
"""生成 docs/specs/SYSCALL_ABI.md —— 从源码解析真实号表与处理器语义

事实源（按优先级）：
  1. kernel/include/syscall.h        —— SYS_xxx 数字定义（原生号空间）
  2. kernel/arch/x86_64/syscall64_full.c
       - #define SYSCALL_xxx N         —— 直接数字（多为 Linux 号直取）
       - #define SYSCALL_xxx SYS_yyy   —— 引用原生号
       - 表格 [SYSCALL_xxx] = wrap_yyy —— 运行时入口

与旧版的关键区别：
  **“注册”不等于“实现”。** 本脚本会读取处理器函数体，把
  `return 0` / `return fd` 这类纯返回桩显式标成 `纯桩`；
  `return -ENOSYS` 标成 `明确 ENOSYS`；只有真正含有调用、赋值、
  分支或循环的函数体才标成 `语义实现`。包装函数会自动沿
  `wrap_x -> sys_x` / `wrap_x -> 外部函数` 追一层，避免把
  `wrap_dup -> sys_dup { return fd; }` 误判成已实现。
"""

import argparse
import datetime
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SYS_H = ROOT / 'kernel/include/syscall.h'
FULL_C = ROOT / 'kernel/arch/x86_64/syscall64_full.c'


def current_version():
    """从 VERSIONING.md 的 frontmatter 读取当前版本，避免生成文档硬编码版本号。"""
    p = ROOT / 'docs/status/VERSIONING.md'
    try:
        s = p.read_text(errors='replace')
    except OSError:
        return 'unknown'
    m = re.search(r'^---\n(.*?)\n---', s, re.S)
    if not m:
        return 'unknown'
    vm = re.search(r'^sys_version:\s*(\S+)', m.group(1), re.M)
    return vm.group(1) if vm else 'unknown'


def mask_c(text):
    """把注释和字符串替换为空格，保留换行和字符位置，便于做括号匹配。"""
    out = list(text)
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '/' and i + 1 < n and text[i + 1] == '/':
            j = i
            while j < n and text[j] != '\n':
                out[j] = ' '
                j += 1
            i = j
        elif c == '/' and i + 1 < n and text[i + 1] == '*':
            j = i
            while j + 1 < n and not (text[j] == '*' and text[j + 1] == '/'):
                if text[j] != '\n':
                    out[j] = ' '
                j += 1
            if j + 1 < n:
                out[j] = out[j + 1] = ' '
                j += 2
            i = j
        elif c in ('"', "'"):
            q = c
            out[i] = ' '
            i += 1
            while i < n:
                if text[i] == '\\':
                    out[i] = ' '
                    if i + 1 < n:
                        out[i + 1] = ' '
                    i += 2
                    continue
                if text[i] == q:
                    out[i] = ' '
                    i += 1
                    break
                if text[i] != '\n':
                    out[i] = ' '
                i += 1
        else:
            i += 1
    return ''.join(out)


def parse_sys_h(path):
    """原生号空间：SYS_xxx = 数字"""
    text = path.read_text(encoding='utf-8', errors='ignore')
    out = {}
    for m in re.finditer(r'^\s*#define\s+(SYS_[A-Z0-9_]+)\s+(\d+)\b', text, re.M):
        out[m.group(1)] = int(m.group(2))
    return out


def parse_full_c(path, sysnums=None):
    """SYSCALL_xxx 定义（按出现顺序覆盖）+ 注册表（含直接派发的 SYS_xxx）。"""
    text = path.read_text(encoding='utf-8', errors='ignore')
    defs = {}
    for m in re.finditer(r'^\s*#define\s+(SYSCALL_[A-Z0-9_]+)\s+([A-Za-z0-9_]+)\b(.*)$', text, re.M):
        name, tok, tail = m.group(1), m.group(2), m.group(3)
        line = text[:m.start()].count('\n') + 1
        kind = 'num' if tok.isdigit() else 'ref'
        if 'Linux' in tail and tok.isdigit():
            kind = 'linux_direct'
        defs[name] = (tok, kind, line)

    regs = {}
    for m in re.finditer(r'\[\s*(SYSCALL_[A-Z0-9_]+)\s*\]\s*=\s*(\w+)', text):
        regs[m.group(1)] = m.group(2)
    # P1-4: 新一代原生 syscall 直接用 [SYS_xxx] 派发，不走 SYSCALL_ 别名；
    # 旧脚本只扫 SYSCALL_*，会把 45/226/236/261–269 等漏出 ABI 文档。
    if sysnums is not None:
        for m in re.finditer(r'\[\s*(SYS_[A-Z0-9_]+)\s*\]\s*=\s*(\w+)', text):
            macro = m.group(1)
            if macro in sysnums and macro not in regs:
                line = text[:m.start()].count('\n') + 1
                defs.setdefault(macro, (str(sysnums[macro]), 'native_direct', line))
                regs[macro] = m.group(2)
    return defs, regs


def resolve(defs, sysnums):
    rows, unresolved = [], []
    for name, (tok, kind, line) in defs.items():
        if tok.isdigit():
            val = int(tok)
            if kind == 'linux_direct':
                origin = 'Linux 号直取'
            elif kind == 'native_direct':
                origin = '原生 SYS 直派'
            else:
                origin = '源码数字'
        else:
            if tok not in sysnums:
                unresolved.append((name, tok, line))
                continue
            val, origin = sysnums[tok], f'原生 {tok}'
        rows.append({'name': name.replace('SYSCALL_', '').replace('SYS_', '') if name.startswith('SYS_') else name.replace('SYSCALL_', ''), 'macro': name,
                     'num': val, 'origin': origin, 'line': line})
    return rows, unresolved


FUNC_RE = re.compile(
    r'^[ \t]*(?:static[ \t]+)?(?:inline[ \t]+)?'
    r'(?P<ret>[A-Za-z_][A-Za-z0-9_ \t\*]*?)'
    r'[ \t]+(?P<name>[A-Za-z_][A-Za-z0-9_]*)[ \t]*'
    r'\([^;{}]*\)\s*\{',
    re.M)


def find_matching_brace(masked, brace_pos):
    depth = 0
    for i in range(brace_pos, len(masked)):
        if masked[i] == '{':
            depth += 1
        elif masked[i] == '}':
            depth -= 1
            if depth == 0:
                return i
    return -1


def parse_functions(text):
    """解析本文件里的 sys_* / wrap_* 函数体。"""
    masked = mask_c(text)
    funcs = {}
    for m in FUNC_RE.finditer(masked):
        name = m.group('name')
        brace = masked.find('{', m.start(), m.end())
        if brace < 0:
            continue
        end = find_matching_brace(masked, brace)
        if end < 0:
            continue
        body = masked[brace + 1:end]
        line = text[:m.start()].count('\n') + 1
        funcs[name] = {'name': name, 'body': body, 'line': line}
    return funcs


VOID_STMT_RE = re.compile(r'\(\s*void\s*\)\s*[^;]*;')
RETURN_RE = re.compile(r'return\s+([^;]*);')
CALL_RE = re.compile(r'([A-Za-z_][A-Za-z0-9_]*)\s*\(')


def classify_function(name, funcs, stack=None):
    """返回 (status, evidence, chain, return_text)。

    status:
      semantic   有调用/赋值/分支/循环（语义实现）
      external   只有一次外部函数调用（本文件无实现，不能验证）
      stub       纯返回桩；evidence 区分 fake_success / fixed_fail
      enotsup    明确 return -ENOSYS
      missing    没有函数体
    """
    stack = stack or []
    if name not in funcs:
        return 'missing', '本文件没有找到处理器函数', name, ''
    if name in stack:
        return 'missing', '包装链出现循环', name, ''

    body = VOID_STMT_RE.sub(' ', funcs[name]['body'])
    returns = [m.group(1).strip() for m in RETURN_RE.finditer(body)]
    rest = RETURN_RE.sub(' ', body)
    rest = re.sub(r'[{}; \t\r\n]', '', rest)

    # 至少有一个分支/循环/赋值/函数调用，说明不是纯返回桩。
    # 注意：rest 里只剩函数的参数类型声明等也算“有代码”，但本文件处理器
    # 签名已被 FUNC_RE 截掉，不会留下参数列表。
    if rest:
        return 'semantic', '函数体含调用/赋值/分支', name, ''

    if not returns:
        return 'stub', '无 return 的纯空体', name, ''

    # 明确 ENOSYS 是诚实失败，不是“假成功桩”。
    if any(re.search(r'[A-Za-z0-9_]*ENOSYS', r) or re.fullmatch(r'-?\s*38', r) for r in returns):
        return 'enotsup', '返回 ENOSYS', name, ' / '.join(returns)

    # 只有一个调用表达式，且该调用不是本文件里的处理器 -> 包装/外部实现。
    if len(returns) == 1:
        calls = [c for c in CALL_RE.findall(returns[0]) if c not in ('if', 'for', 'while', 'switch')]
        if len(calls) == 1:
            target = calls[0]
            if target in funcs:
                sub, ev, schain, sret = classify_function(target, funcs, stack + [name])
                return sub, ev, f'{name} → {schain}', sret
            return 'external', f'委托到外部符号 {target}()', f'{name} → {target}', ''

    values = ' / '.join(returns) if returns else ''
    # 固定负值（-1 / -EINVAL / -ENOSYS 已单独处理）保留，不能冒充可用。
    if all(re.fullmatch(r'-?\d+', r) or re.fullmatch(r'-(?:0x)?[0-9A-Fa-f]+', r) for r in returns):
        negatives = [r for r in returns if re.fullmatch(r'-?\d+', r) and int(r) < 0]
        if negatives:
            return 'stub', '固定失败', name, values
        return 'stub', '假成功', name, values

    # 返回参数本身 / 固定 fd / 常量：都是假成功；返回局部变量也算纯桩。
    return 'stub', '假成功', name, values


def status_label(status, evidence):
    if status == 'semantic':
        return '✅ 语义实现'
    if status == 'external':
        return '⚠️ 已接线（外部实现，未验证）'
    if status == 'enotsup':
        return '⛔ 明确 ENOSYS'
    if status == 'stub':
        return f'❌ stub（{evidence}）'
    return '❌ 未找到处理器'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--check', action='store_true',
                    help='只做假成功/缺失处理器门禁，不输出完整文档')
    args = ap.parse_args()

    sysnums = parse_sys_h(SYS_H)
    raw = FULL_C.read_text(encoding='utf-8', errors='ignore')
    defs, regs = parse_full_c(FULL_C, sysnums)
    funcs = parse_functions(raw)
    rows, unresolved = resolve(defs, sysnums)

    by_num = {}
    for r in rows:
        if r['macro'] in regs:
            by_num.setdefault(r['num'], []).append(r)
    collisions = {n: v for n, v in by_num.items() if len(v) > 1}

    rows = [r for r in rows if r['name'] != 'MAX']
    impl = [r for r in rows if r['macro'] in regs]
    unim = [r for r in rows if r['macro'] not in regs]
    impl.sort(key=lambda r: (r['num'], r['name']))

    for r in impl:
        handler = regs[r['macro']]
        status, evidence, chain, ret = classify_function(handler, funcs)
        r.update({'handler': handler, 'status': status, 'evidence': evidence,
                  'chain': chain, 'return_text': ret,
                  'label': status_label(status, evidence)})

    counts = Counter(r['status'] for r in impl)
    stubs = [r for r in impl if r['status'] == 'stub']
    enotsup = [r for r in impl if r['status'] == 'enotsup']
    externals = [r for r in impl if r['status'] == 'external']
    missing = [r for r in impl if r['status'] == 'missing']
    fake_stubs = [r for r in stubs if r['evidence'] == '假成功']

    if args.check:
        if stubs or missing:
            sys.stderr.write(
                f'SYSCALL_ABI: FAIL stub={len(stubs)} fake_stub={len(fake_stubs)} '
                f'missing={len(missing)} enotsup={len(enotsup)} total_registered={len(impl)}\n')
            for r in (stubs + missing)[:12]:
                sys.stderr.write(f'  {r["num"]:>3} {r["name"]}: {r["label"]} {r["chain"]}\n')
            return 1
        sys.stderr.write(
            f'SYSCALL_ABI: PASS registered={len(impl)} semantic={counts["semantic"]} '
            f'external={len(externals)} enotsup={len(enotsup)}\n')
        return 0

    out = []
    out.append(f'''---
title: 赫普OS 系统调用 ABI（源码自动生成）
status: active
sys_version: {current_version()}
updated: {datetime.date.today().isoformat()}
generator: tools/gen_syscall_doc.py
source_of_truth: kernel/include/syscall.h + kernel/arch/x86_64/syscall64_full.c
---

# 系统调用 ABI（SYSCALL_ABI）

> 本文件由 `tools/gen_syscall_doc.py` 自动生成，**禁止手写**。
> 重新生成：`python3 tools/gen_syscall_doc.py > docs/specs/SYSCALL_ABI.md`
> 双重事实源：`SYS_xxx` 号在 `kernel/include/syscall.h`，`SYSCALL_xxx` 映射与注册表在 `syscall64_full.c`。
> **「已注册」只表示表项存在；本表会读取处理器函数体，区分语义实现、包装/外部实现、纯返回桩和明确 ENOSYS。**
> 调用约定：`syscall64_dispatch(number, arg1..arg5)`；64 位入口 `syscall` 指令带 6 个参数寄存器（rdi/rsi/rdx/r10/r8/r9），32 位 `int 0x80` 入口只带 4 个。

## 已注册（运行时可达）

共 {len(impl)} 项已注册：
- ✅ 语义实现 {counts['semantic']} 项
- ⚠️ 已接线（外部实现，本文件无法验证） {len(externals)} 项
- ❌ 纯桩（stub） {len(stubs)} 项（其中假成功 {len(fake_stubs)} 项）
- ⛔ 明确 ENOSYS {len(enotsup)} 项
- ❌ 未找到处理器 {len(missing)} 项

| 号 | 名称 | 处理器 / 实现链 | 实现状态 | 号来源 | 宏 |
|----|------|----------------|----------|--------|-----|
''')
    for r in impl:
        chain = r['chain']
        if chain == r['handler']:
            chain = f"`{chain}`"
        else:
            chain = ' → '.join(f"`{x.strip()}`" for x in chain.split('→'))
        out.append(
            f"| {r['num']} | {r['name']} | {chain} | {r['label']} | {r['origin']} | `{r['macro']}` |\n")
    out.append('\n')

    if stubs:
        out.append('## 纯桩明细（已注册但没有语义实现）\n\n')
        out.append('| 号 | 名称 | 处理器链 | 返回 | 判定 | 行 |\n')
        out.append('|----|------|----------|------|------|----|\n')
        for r in sorted(stubs, key=lambda x: x['num']):
            ret = r['return_text']
            if not ret:
                ret = '—'
            chain = ' → '.join(f"`{x.strip()}`" for x in r['chain'].split('→'))
            leaf = r['chain'].split('→')[-1].strip()
            line = funcs.get(leaf, {}).get('line') or funcs.get(r['handler'], {}).get('line', '—')
            out.append(f"| {r['num']} | {r['name']} | {chain} | `{ret}` | stub / {r['evidence']} | {line} |\n")
        out.append('\n')

    if enotsup:
        out.append('## 明确 ENOSYS\n\n')
        out.append('这些表项是诚实的“未实现”失败，不是假成功；调用方应能收到 `-ENOSYS`。\n\n')
        out.append('| 号 | 名称 | 处理器 | 行 |\n|----|------|--------|----|\n')
        for r in sorted(enotsup, key=lambda x: x['num']):
            out.append(f"| {r['num']} | {r['name']} | `{r['handler']}` | {funcs.get(r['handler'], {}).get('line', '—')} |\n")
        out.append('\n')

    if externals:
        out.append('## 外部实现接线（本文件无法验证语义）\n\n')
        out.append('| 号 | 名称 | 处理器 / 外部符号 | 行 |\n|----|------|-------------------|----|\n')
        for r in sorted(externals, key=lambda x: x['num']):
            out.append(f"| {r['num']} | {r['name']} | {r['chain']} | {funcs.get(r['handler'], {}).get('line', '—')} |\n")
        out.append('\n')

    if unim:
        out.append('## 已定义但未注册（未实现/未接线）\n\n| 名称 | 号 | 号来源 | 宏 |\n|------|-----|--------|-----|\n')
        for r in sorted(unim, key=lambda r: (r['num'], r['name'])):
            out.append(f"| {r['name']} | {r['num']} | {r['origin']} | `{r['macro']}` |\n")
        out.append('\n')

    out.append('## 生成器自检\n\n')
    if collisions:
        out.append('⚠️ **号冲突：同一号被多个已注册宏占用**（注册表按源码顺序覆盖，必然有一个不可达）：\n\n')
        out.append('| 号 | 冲突宏 |\n|-----|--------|\n')
        for n, items in sorted(collisions.items()):
            names = '、'.join(f"`{i['macro']}`" for i in items)
            out.append(f'| {n} | {names} |\n')
    else:
        out.append('✅ 未检测到已注册宏之间的号冲突。\n')

    if unresolved:
        out.append('\n⚠️ **未解析引用**（宏引用了 `syscall.h` 中不存在的 `SYS_xxx`）：\n\n')
        for name, tok, line in unresolved:
            out.append(f'- `{name}` → `{tok}`（第 {line} 行）\n')

    out.append(f'''
## 口径说明

1. **本表按函数体语义生成，不再按“注册=实现”判断。** 处理器函数体只有 `return 常量/参数`
   时标为**纯桩（stub）**；有调用、赋值、分支或循环才标为**语义实现**；只有一次外部调用的包装
   标为**已接线（外部实现，未验证）**；`return -ENOSYS` 标为**明确 ENOSYS**。
2. 纯桩详情按返回表达式分开：`假成功` 是返回 0、fd、len、固定 10 等非负值；`固定失败`
   是返回 `-1` 一类负值。两者都不是可用实现。
3. **号空间混用**：`SYS_xxx` 原生号（0–99）、`SYS_LNX64_xxx` 自定义扩展号（100 段），
   以及少数直接采用 Linux x86_64 号（如 `SYSCALL_GETSOCKNAME=140`、`SYSCALL_SHUTDOWN=145`）。
   后者一旦与未来原生号扩张撞车，注册表会静默覆盖——新增号时必须先跑本生成器查冲突。
4. 32 位路径（`int 0x80`）与本表共用同一号空间，但入口只压 4 个参数寄存器，
   所以 `mmap(fd/offset)`、`clone(tls)`、`futex` 在 32 位路径上参数不全。
5. `python3 tools/gen_syscall_doc.py --check` 会对**任何纯桩**（含固定失败）和**缺失处理器**
   返回非零；`ENOSYS` 属于诚实未实现，不计入失败。P0-4 收口前它应保持 FAIL，不能被
   当作门禁通过。
''')
    sys.stdout.write(''.join(out))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
