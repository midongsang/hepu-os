#!/bin/bash
# ============================================================================
# VFS ops 契约静态门禁 —— docs/design/UNIX_LESSONS.md 第一节
#
# 规则:
#   1. 所有 vfs_file_ops_t 表必须是编译期常量 (const), 不得运行时替换。
#   2. 注册到 ops 表的 open/close/read/write/ioctl 函数体, 不得直接解引用
#      ubuf (用户指针)。允许的形态: 把 ubuf 传给 vfs_op_read_user /
#      vfs_op_write_user 包装, 由 VFS 层经 copy_from_user/copy_to_user 搬运。
#      被禁止的形态:
#        - ubuf[i] / ubuf->field
#        - *(uint32_t*)ubuf 等强制转换后解引用
#        - (uint8_t *)ubuf / (const char *)ubuf 等取别名
#        - memcpy/memmove/memset 以 ubuf 为源或目的
#        - ubuf + off 指针算术
#   3. *_core 函数是内核内部通道实现, kbuf 为内核缓冲, 不在本门禁扫描范围。
#
# 用法:
#   ./tools/check_vfs_ops.sh            # 扫描仓库, 违规退出 1
#   ./tools/check_vfs_ops.sh --selftest # 造临时反例确认门禁能抓到, 再清理
#
# 退出码: 0 = 通过; 1 = 发现违规; 2 = selftest 未能抓到反例 (门禁自身失效)
# ============================================================================
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1

FAIL=0
VIOLATIONS=0
SCAN_DIRS="kernel services"

# 违规模式 (在注册函数体的单行内匹配)
BAD_RE='ubuf\[|ubuf->|\*\(\s*(uint32_t|u32_t|uint8_t|u8_t|char|const char|void)[[:space:]]*\*[[:space:]]*\)[[:space:]]*ubuf|\([[:space:]]*(uint8_t|u8_t|char|const char|uint32_t|u32_t|void)[[:space:]]*\*[[:space:]]*\)[[:space:]]*ubuf|\b(memcpy|memmove|memset)\b[^;]*ubuf|ubuf[[:space:]]\+'

report() {
    echo "[VFS-OPS] FAIL: $1"
    FAIL=1
    VIOLATIONS=$((VIOLATIONS + 1))
}

# 提取某个函数定义体 (从定义行起, 大括号配平为止), 输出 行号: 行内容
extract_body() {
    local file="$1" start="$2"
    awk -v start="$start" '
        NR >= start {
            line = $0
            sub(/^[[:space:]]*/, "", line)
            printf "%d: %s\n", NR, line
            for (i = 1; i <= length($0); i++) {
                c = substr($0, i, 1)
                if (c == "{") brace++
                else if (c == "}") brace--
            }
            if (NR > start && brace <= 0) exit
        }
    ' "$file"
}

# 扫描单个注册函数: 定位定义 -> 提取函数体 -> 匹配违规模式
# 优先在注册点所在文件内解析 (避免与 64 位同名 devfs 函数串台)
check_op_func() {
    local name="$1"
    local prefer_file="${2:-}"
    [ -z "$name" ] && return
    [ "$name" = "NULL" ] && return

    local def=""
    if [ -n "$prefer_file" ] && [ -f "$prefer_file" ]; then
        def=$(grep -nE "^(static[[:space:]]+)?(int|long)[[:space:]]+${name}[[:space:]]*\(" \
                "$prefer_file" 2>/dev/null | head -1)
        [ -n "$def" ] && def="$prefer_file:$def"
    fi
    if [ -z "$def" ]; then
        def=$(grep -rnE "^(static[[:space:]]+)?(int|long)[[:space:]]+${name}[[:space:]]*\(" \
                $SCAN_DIRS --include='*.c' 2>/dev/null | head -1)
    fi
    if [ -z "$def" ]; then
        echo "[VFS-OPS] WARN: 未找到注册函数 $name 的定义"
        return
    fi

    local file="${def%%:*}"
    local rest="${def#*:}"
    local lineno="${rest%%:*}"

    local body
    body=$(extract_body "$file" "$lineno")

    while IFS= read -r entry; do
        [ -z "$entry" ] && continue
        local bline="${entry%%: *}"
        local text="${entry#*: }"
        # 跳过整行注释
        case "$text" in
            //*|/\**|\**) continue ;;
        esac
        # 去掉行尾 // 注释
        text="${text%%//*}"
        if echo "$text" | grep -qE "$BAD_RE"; then
            report "$file:$bline: 注册函数 $name 直接解引用 ubuf: $text"
        fi
    done <<< "$body"
}

# 扫描一个源文件: const 表检查 + 收集注册的函数名
check_file() {
    local file="$1"

    # 规则1: ops 表定义必须带 const
    while IFS= read -r defline; do
        [ -z "$defline" ] && continue
        local lineno="${defline%%:*}"
        local text="${defline#*:}"
        if ! echo "$text" | grep -qE 'const[[:space:]]+vfs_file_ops_t|vfs_file_ops_t[[:space:]]+const'; then
            report "$file:$lineno: ops 表未声明为 const: $text"
        fi
    done < <(grep -nE 'vfs_file_ops_t[[:space:]]+[A-Za-z_][A-Za-z0-9_]*[[:space:]]*=' "$file")

    # 收集注册到表中的函数指针 (NULL/0 跳过)
    local names
    names=$(grep -oE '\.(read|write|open|close|ioctl)[[:space:]]*=[[:space:]]*[A-Za-z_][A-Za-z0-9_]*' "$file" \
            | sed -E 's/.*=[[:space:]]*//')
    for n in $names; do
        check_op_func "$n" "$file"
    done
}

# ------------------------------ 正式扫描 ------------------------------
if [ "${1:-}" != "--selftest" ]; then
    mapfile -t TABLE_FILES < <(grep -rl "vfs_file_ops_t" kernel services --include='*.c' 2>/dev/null || true)
    if [ "${#TABLE_FILES[@]}" -eq 0 ]; then
        echo "[VFS-OPS] 未发现 vfs_file_ops_t 注册点"
        exit 1
    fi
    for f in "${TABLE_FILES[@]}"; do
        check_file "$f"
    done

    if [ "$FAIL" -ne 0 ]; then
        echo "[VFS-OPS] 违规 $VIOLATIONS 处, 门禁失败"
        exit 1
    fi
    echo "[VFS-OPS] OK: 0 处违规, ops 表均为编译期 const"
    exit 0
fi

# ------------------------------ 内置反例自测 ------------------------------
# 造一个含两类违规的临时文件, 门禁必须抓到; 抓不到说明门禁自身失效。
TMPDIR_SEL=$(mktemp -d)
trap 'rm -rf "$TMPDIR_SEL"' EXIT
BAD="$TMPDIR_SEL/bad_ops.c"
cat > "$BAD" <<'EOF'
#include <stdint.h>
#include "vfs.h"

static int bad_read(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size)
{
    uint32_t x = *(uint32_t *)ubuf;
    memcpy(ubuf, ubuf + offset, size);
    return (int)x;
}

static const vfs_file_ops_t bad_ops = {
    .read = bad_read,
};
EOF

# 临时把扫描范围指向反例文件: 复用 check_file, 但定义检索路径改为临时目录
SCAN_DIRS="$TMPDIR_SEL"
VIOLATIONS=0; FAIL=0
check_file "$BAD"

if [ "$FAIL" -ne 0 ]; then
    echo "[VFS-OPS] selftest OK: 反例被门禁捕获 ($VIOLATIONS 处)"
    exit 0
fi
echo "[VFS-OPS] selftest FAIL: 反例未被抓到, 门禁自身失效"
exit 2
