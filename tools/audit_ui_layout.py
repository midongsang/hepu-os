#!/usr/bin/env python3
"""HepuOS 窗口布局静态审计 (L7).

检查目标：
1. 应用代码里不再存在按窗口宽度缩放内容的 hs_win_k 调用。
2. 每个通过 hs_window_create_app() 创建的应用，都在策略表里有条目。
3. 策略表的默认/最小尺寸合法（正数、min <= default、全屏位合法）。
4. 应用代码不出现“字体/行高/列宽 = 窗口宽高比例”的旧式写法。
5. 全屏内容布局按可见屏幕尺寸计算，而不是按窗口自身尺寸。

输出：
  python3 tools/audit_ui_layout.py            # 人类可读摘要
  python3 tools/audit_ui_layout.py --json     # 机器可读 JSON
  python3 tools/audit_ui_layout.py --strict   # 警告也当失败

退出码：0 通过，1 有 ERROR（或 --strict 下有 WARN）。
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KERNEL = ROOT / "kernel"
HP_H = KERNEL / "shared/desktop/hpdesk.h"
HP_C = KERNEL / "shared/desktop/hpdesk.c"
APP_DIRS = [KERNEL / "shared/desktop", KERNEL / "arch/x86_64", KERNEL / "arch/x86"]
APP_SUFFIXES = (".c",)

# 明确废弃的旧布局入口。hs_win_k 是唯一“按窗口宽度缩放所有尺寸”的实现，
# L7 退出条件要求应用代码 0 调用。
FORBIDDEN = {
    "hs_win_k": "按窗口宽度缩放内容的旧入口",
}

# 旧式“字体/行高/列宽 = f(窗口宽高)”模式。允许用窗口宽高算可见行列数，
# 但不允许把结果直接当字号/间距/单元格尺寸。
LEGACY_SIZE_PATTERN = re.compile(
    r"\b(font|fs|size|row_h|line_h|cell|char_w|char_h|pad|gap)\s*=\s*"
    r"[^;\n]*(?:w->width|w->height|foc->width|foc->height)"
)
LEGACY_DIVISOR_PATTERN = re.compile(
    r"(w->width|w->height|foc->width|foc->height)[^;\n]*/\s*(340|520|560|600|620|680|720|780|820)\b"
)

SPEC_RE = re.compile(
    r'\{\s*(HS_APP_[A-Z0-9_]+)\s*,\s*"([^"]+)"\s*,\s*'
    r"(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*([^,]+)\s*,\s*(\d+)\s*\}"
)
APP_DEF_RE = re.compile(r"^#define\s+(HS_APP_[A-Z0-9_]+)\s+([0-9]+)", re.M)
CREATE_RE = re.compile(r"hs_window_create_app\s*\(\s*(HS_APP_[A-Z0-9_]+)")


def parse_app_list_entries():
    """P2-7: 解析 hpdesk.h 的 HEPU_APP_LIST(X) 单一应用清单。

    每行一条 X(...)，字段:
      id, command, title, glyph, icon_bmp, dw, dh, mw, mh,
      fullscreen_bits, maximizable, launcher_rank, dock_rank
    """
    text = read(HP_H)
    lines = text.splitlines()
    start = next((i for i, l in enumerate(lines) if "#define HEPU_APP_LIST(X)" in l), None)
    if start is None:
        return []
    joined = []
    for l in lines[start:]:
        joined.append(l.rstrip().removesuffix("\\"))
        if not l.rstrip().endswith("\\"):
            break
    body = "\n".join(joined)
    entries = []
    for m in re.finditer(r"\bX\s*\(([^)]*)\)", body):
        parts = [p.strip() for p in m.group(1).split(",")]
        if len(parts) != 13:
            continue
        entries.append(parts)
    return entries


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def strip_comments(src: str) -> str:
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"//[^\n]*", "", src)
    return src


def iter_app_sources():
    seen = set()
    for base in APP_DIRS:
        if not base.exists():
            continue
        for p in sorted(base.rglob("*.c")):
            if p in seen:
                continue
            seen.add(p)
            yield p


def parse_specs():
    # P2-7: 策略表由 HEPU_APP_LIST(X) 生成；同时兼容旧字面量表格式。
    entries = parse_app_list_entries()
    specs = {}
    for p in entries:
        app, title = p[0], p[2]
        try:
            dw, dh, mw, mh = int(p[5]), int(p[6]), int(p[7]), int(p[8])
            maximizable = int(p[10])
        except ValueError:
            continue
        specs[app] = {
            "app": app,
            "title": title,
            "default_w": dw,
            "default_h": dh,
            "min_w": mw,
            "min_h": mh,
            "fullscreen_expr": p[9].strip(),
            "maximizable": maximizable,
        }
    if specs:
        return specs
    src = read(HP_C)
    pos = src.find("g_app_layout_specs[]")
    if pos < 0:
        return {}
    block = src[pos:]
    for m in SPEC_RE.finditer(block):
        app, title, dw, dh, mw, mh, fs_expr, maximizable = m.groups()
        specs[app] = {
            "app": app,
            "title": title,
            "default_w": int(dw),
            "default_h": int(dh),
            "min_w": int(mw),
            "min_h": int(mh),
            "fullscreen_expr": fs_expr.strip(),
            "maximizable": int(maximizable),
        }
    return specs


def parse_app_ids():
    ids = {"HS_APP_NONE": 0}
    entries = parse_app_list_entries()
    if entries:
        for idx, p in enumerate(entries, start=1):
            ids[p[0]] = idx
        return ids
    for m in APP_DEF_RE.finditer(read(HP_H)):
        ids[m.group(1)] = int(m.group(2))
    return ids


def add(errors, warnings, level, check, message, path=None, line=None):
    item = {
        "level": level,
        "check": check,
        "message": message,
        "file": str(path.relative_to(ROOT)) if path else None,
        "line": line,
    }
    (errors if level == "ERROR" else warnings).append(item)


def find_line(src: str, needle: str) -> int:
    i = src.find(needle)
    return src.count("\n", 0, i) + 1 if i >= 0 else 0


def check_forbidden(errors):
    for name, why in FORBIDDEN.items():
        hits = []
        for p in iter_app_sources():
            src = read(p)
            for m in re.finditer(rf"\b{name}\b", src):
                hits.append((p, src.count("\n", 0, m.start()) + 1))
        if hits:
            locs = ", ".join(f"{p.relative_to(ROOT)}:{ln}" for p, ln in hits[:6])
            more = f" (+{len(hits) - 6})" if len(hits) > 6 else ""
            add(errors, None, "ERROR", "forbidden-api",
                f"{name} 仍有 {len(hits)} 处调用：{why}；{locs}{more}")


def check_specs(errors, warnings, specs, app_ids):
    referenced = {}
    for p in iter_app_sources():
        for m in CREATE_RE.finditer(read(p)):
            referenced.setdefault(m.group(1), []).append(p)

    for app in sorted(referenced, key=lambda a: app_ids.get(a, 999)):
        if app not in specs:
            p = referenced[app][0]
            add(errors, None, "ERROR", "spec-coverage",
                f"{app} 通过 hs_window_create_app() 创建，但策略表没有条目", p)

    if not specs:
        add(errors, None, "ERROR", "spec-parse", "无法解析 g_app_layout_specs 策略表", HP_C)
        return

    for app, s in specs.items():
        if app not in app_ids:
            add(errors, None, "ERROR", "spec-id", f"{app} 未在 hpdesk.h 定义", HP_C)
        if s["default_w"] <= 0 or s["default_h"] <= 0:
            add(errors, None, "ERROR", "spec-size", f"{s['title']} 默认尺寸必须为正", HP_C)
        if s["min_w"] <= 0 or s["min_h"] <= 0:
            add(errors, None, "ERROR", "spec-size", f"{s['title']} 最小尺寸必须为正", HP_C)
        if s["min_w"] > s["default_w"] or s["min_h"] > s["default_h"]:
            add(errors, None, "ERROR", "spec-size",
                f"{s['title']} 最小尺寸 {s['min_w']}x{s['min_h']} 大于默认 "
                f"{s['default_w']}x{s['default_h']}")
        if s["maximizable"] not in (0, 1):
            add(errors, None, "ERROR", "spec-flag", f"{s['title']} maximizable 必须是 0/1", HP_C)
        expr = s["fullscreen_expr"]
        if expr not in ("0", "HS_FS_BIT_IMMERSIVE", "HS_FS_BIT_CONTENT",
                        "HS_FS_BIT_IMMERSIVE | HS_FS_BIT_CONTENT"):
            add(errors, None, "ERROR", "spec-fullscreen",
                f"{s['title']} 全屏位表达式不认识：{expr}", HP_C)

    # 允许没有策略表的占位应用：它们没有真实窗口，只有菜单/关于页。
    placeholders = {"HS_APP_BROWSER", "HS_APP_CALCULATOR", "HS_APP_NOTES", "HS_APP_ABOUT"}
    missing = [a for a in app_ids if a not in specs and a not in placeholders
               and a != "HS_APP_NONE"]
    if missing:
        add(errors, warnings, "WARN", "spec-coverage",
            "以下应用 ID 没有策略表条目（若已有真实窗口需补条目）：" + ", ".join(sorted(missing)))

    # 策略表条目数不能超过窗口槽位上限，否则部分应用永远开不出第二窗。
    hm = re.search(r"#define\s+HS_MAX_WINDOWS\s+(\d+)", read(HP_H))
    if hm and len(specs) > int(hm.group(1)):
        add(errors, None, "ERROR", "spec-capacity",
            f"策略表 {len(specs)} 条超过 HS_MAX_WINDOWS={hm.group(1)}")

    if referenced and len(specs) < len(referenced):
        add(errors, None, "ERROR", "spec-coverage", "策略表条目少于实际创建的应用")


def check_legacy_sizes(errors, warnings):
    for p in iter_app_sources():
        if p.name not in ("hs_apps.c", "hs_systools64.c", "hpdesk.c"):
            # 只看桌面/应用渲染代码；内核其他目录可能合理使用窗口尺寸。
            continue
        src = strip_comments(read(p))
        for pattern, label in ((LEGACY_SIZE_PATTERN, "尺寸字段"), (LEGACY_DIVISOR_PATTERN, "比例除数")):
            for m in pattern.finditer(src):
                ln = src.count("\n", 0, m.start()) + 1
                snippet = m.group(0).strip().replace("\n", " ")[:100]
                add(errors, warnings, "WARN", "legacy-size",
                    f"{label}仍按窗口宽高计算：{snippet}", p, ln)


def check_content_fullscreen(errors):
    src = read(KERNEL / "shared/desktop/hs_apps.c")
    m = re.search(r"(?:static\s+)?void hs_viewer_render\s*\(hs_window_t\s*\*w\)\s*\{", src)
    if not m:
        add(errors, None, "ERROR", "content-fullscreen", "找不到 hs_viewer_render", KERNEL / "shared/desktop/hs_apps.c")
        return
    body = src[m.end():]
    end = min([x for x in (body.find("\nstatic "), body.find("\nvoid "), body.find("\nint ")) if x >= 0] or [-1])
    if end > 0:
        body = body[:end]
    if "fs_content" not in body:
        add(errors, None, "ERROR", "content-fullscreen", "Viewer 内容全屏没有 fs_content 分支")
        return
    if not re.search(r"fs_content\s*\?\s*W\s*:", body):
        add(errors, None, "ERROR", "content-fullscreen",
            "Viewer 内容全屏宽度没有使用可见屏幕 W（可能仍用 w->width）")
    if not re.search(r"fs_content\s*\?\s*H\s*:", body):
        add(errors, None, "ERROR", "content-fullscreen",
            "Viewer 内容全屏高度没有使用可见屏幕 H（可能仍用 w->height）")


def check_caret(errors):
    src = read(KERNEL / "shared/desktop/hs_apps.c")
    m = re.search(r"int hs_apps_text_caret\s*\(.*?\)\s*\{", src, re.S)
    if not m:
        add(errors, None, "ERROR", "terminal-caret", "找不到 hs_apps_text_caret", KERNEL / "shared/desktop/hs_apps.c")
        return
    depth = 1
    i = m.end()
    while i < len(src) and depth:
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
        i += 1
    body = src[m.end():i - 1]
    if "hs_ui_sx(16)" not in body:
        add(errors, None, "ERROR", "terminal-caret",
            "Terminal caret 没有使用 hs_ui_sx(16) 作为字号", KERNEL / "shared/desktop/hs_apps.c",
            src.count("\n", 0, m.start()) + 1)
    if re.search(r"foc->height\s*\)\s*/\s*340", body):
        add(errors, None, "ERROR", "terminal-caret",
            "Terminal caret 仍用窗口高度 / 340 的比例公式", KERNEL / "shared/desktop/hs_apps.c")


def check_files_pathbar(errors):
    """Files 路径栏的按钮必须渲染/点击共用几何，且不能写死 20px 高度。"""
    path = KERNEL / "shared/desktop/hs_apps.c"
    code = strip_comments(read(path))
    if "static void f_pathbar_geom(" not in code:
        add(errors, None, "ERROR", "files-pathbar",
            "Files 路径栏没有统一的 f_pathbar_geom()", path)
        return
    if "f_pathbar_geom(f_win" not in code:
        add(errors, None, "ERROR", "files-pathbar",
            "hs_files_click 没有使用 f_pathbar_geom(f_win)", path)
    if "f_ellipsize(" not in code:
        add(errors, None, "ERROR", "files-pathbar",
            "Files 路径文本没有按可用宽度省略，长路径会压到按钮", path)
    for pat, msg in (
        (r"y\s*>=\s*cy0\s*&&\s*y\s*<=\s*cy0\s*\+\s*20",
         "路径栏 Search/USB 点击高度仍写死 20px"),
        (r"FS\(12\)\s*\*\s*\(\s*hs_strlen",
         "USB 按钮宽度仍按字符数估宽，没有用实际字宽"),
    ):
        m = re.search(pat, code)
        if m:
            add(errors, None, "ERROR", "files-pathbar", msg, path,
                code.count("\n", 0, m.start()) + 1)


def check_settings_compact(errors):
    """Settings COMPACT 导航必须用统一 DIP 分级、几何同源、双架构接入。"""
    path = KERNEL / "shared/desktop/hpdesk.c"
    code = strip_comments(read(path))
    required = {
        "hs_settings_is_compact(": "缺少 COMPACT 判定",
        "hs_settings_menu_geom(": "缺少菜单按钮几何",
        "hs_settings_drawer_geom(": "缺少抽屉几何",
        "hs_settings_compact_nav_click(": "缺少 COMPACT 导航命中",
    }
    for needle, msg in required.items():
        if needle not in code:
            add(errors, None, "ERROR", "settings-compact", msg, path)
    if "hs_ui_classify_width_px" not in code:
        add(errors, None, "ERROR", "settings-compact",
            "COMPACT 判定没有使用 hs_ui_classify_width_px（必须按 DIP 而非物理像素）", path)
    if code.count("hs_settings_compact_nav_click(w, x, y)") < 2:
        add(errors, None, "ERROR", "settings-compact",
            "64/32 位点击入口没有同时接入 COMPACT 导航", path)
    if re.search(r"SETK\([0-9]+\)\s*\*\s*SETK\(", code):
        add(errors, None, "ERROR", "scale-product",
            "存在 SETK(a) * SETK(b)，缩放会被平方", path)


def check_settings_display_controls(errors):
    """P1: 下拉/折叠/开关必须共用几何与状态，Esc 必须先于 shell。"""
    path = KERNEL / "shared/desktop/hpdesk.c"
    code = strip_comments(read(path))
    required = {
        "static int g_disp_scale_open": "缺少下拉打开状态",
        "static int g_disp_adv_open": "缺少高级缩放折叠状态",
        "hs_disp_scale_geom(": "缺少下拉几何单一来源",
        "hs_disp_apply_scale(": "缺少缩放应用函数",
        "hpdesk_settings_display_key(": "缺少下拉键盘处理",
        "!w->focus": "下拉键盘模态没有校验 Settings 焦点",
        "hs_disp_switch(": "缺少开关控件",
    }
    for needle, msg in required.items():
        if needle not in code:
            add(errors, None, "ERROR", "settings-display-controls", msg, path)
    m = re.search(r"hs_clip_set\(w->x, w->y, w->width, w->height\);"
                  r"[\s\S]{0,1400}if \(g_disp_scale_open\) \{", code)
    if not m:
        add(errors, None, "ERROR", "settings-display-controls",
            "下拉浮层没有画在恢复整窗裁剪之后，会被内容视口裁掉", path)
    if "g_nav_win->x + g_nav_win->width" not in code:
        add(errors, None, "ERROR", "settings-display-controls",
            "下拉打开时点 Settings 窗口外没有收起", path)
    # M70-5: 口径改为“默认 100%，仅 DPI>200 自动 150%”
    if "默认 100%" not in code or "DPI>200" not in code:
        add(errors, None, "ERROR", "settings-display-controls",
            "缺少“默认 100% / 仅 DPI>200 自动 150%”的口径说明", path)
    ins = strip_comments(read(KERNEL / "arch/x86_64/hsinput.c"))
    m = re.search(r"hpdesk_settings_display_key\(key\)[\s\S]{0,240}"
                  r"if \(key == 27 && !hpdesk_fullscreen_active\(\)\)", ins)
    if not m:
        add(errors, None, "ERROR", "settings-display-controls",
            "Esc 没有在下拉打开时先于 shell64_run 消费", KERNEL / "arch/x86_64/hsinput.c")


def check_settings_display_live_mode(errors):
    """P2: 运行时切分辨率必须有能力探测、回滚、清屏与桌面尺寸同步。"""
    gfx = strip_comments(read(KERNEL / "arch/x86_64/gfx64.c"))
    desk = strip_comments(read(KERNEL / "shared/desktop/hpdesk.c"))
    for needle, msg in {
        "int gfx64_runtime_mode_count(void)": "缺少运行时模式能力探测",
        "id < 0xB0C0 || id > 0xB0C5": "只有 Bochs dispi 才允许报告运行时模式",
        "gfx64_dispi_apply(": "缺少 dispi 应用函数",
        "int gfx64_switch_runtime_mode(": "缺少运行时模式切换入口",
        "gfx64_dispi_apply((uint16_t)old_w, (uint16_t)old_h)": "切模式失败没有恢复旧模式",
        "gfx64_clear_all(": "缺少切换后的整屏清缓冲",
        "static int back_buf_reserve_locked(": "缺少后台缓冲按需扩容",
        "if (back_buf_plan_prepare(w, h, &plan) != 0) return -5;": "切模式前没有按新模式准备后台缓冲",
    }.items():
        if needle not in gfx:
            add(errors, None, "ERROR", "settings-display-live-mode", msg,
                KERNEL / "arch/x86_64/gfx64.c")
    for needle, msg in {
        "g_disp_res_live": "缺少运行时模式开关",
        "hs_disp_refresh_modes(": "启动时没有探测运行时模式表",
        "hs_display_apply_res(": "分辨率点击没有统一应用入口",
        "gfx64_switch_runtime_mode(": "UI 没有调用运行时模式切换",
        "gfx64_clear_all(": "切换后没有清掉旧 pitch 画面",
        "hpdesk_apply_screen_size(": "切换后没有同步桌面 screen_width/height",
        "hs_input_set_screen(": "切换后没有同步输入层屏幕边界",
        "desk_surface_get(s, (uint32_t)g_ui_scale_pct)": "切换后没有重同步桌面表面宽度",
        "运行时可用": "live 模式缺少真实模式文案",
        "Applies now (Bochs VBE)": "live 模式缺少立即切换说明",
    }.items():
        if needle not in desk:
            add(errors, None, "ERROR", "settings-display-live-mode", msg,
                KERNEL / "shared/desktop/hpdesk.c")
    m = re.search(r"int rc = gfx64_switch_runtime_mode\(ww, hh\);[\s\S]{0,900}"
                  r"gfx64_clear_all\([\s\S]{0,500}"
                  r"hpdesk_apply_screen_size\([\s\S]{0,300}"
                  r"hs_input_set_screen\(", desk)
    if not m:
        add(errors, None, "ERROR", "settings-display-live-mode",
            "切模式后没有按“清屏→桌面尺寸→输入边界”顺序同步",
            KERNEL / "shared/desktop/hpdesk.c")


def check_settings_display_scroll(errors):
    """屏幕页必须：内容滚动状态 + 视口裁剪 + 恢复整窗裁剪 + 滚轮先于应用。"""
    path = KERNEL / "shared/desktop/hpdesk.c"
    code = strip_comments(read(path))
    required = {
        "static int g_disp_scroll": "缺少屏幕页滚动状态 g_disp_scroll",
        "hs_settings_display_handle_wheel(": "缺少屏幕页滚轮处理",
        "int disp_hit = (g_settings_page == 4)": "屏幕页点击缺少视口命中守卫",
        "hs_clip_set(rx, view_top, cw, view_h);": "屏幕页内容没有裁到视口",
        "hs_clip_set(w->x, w->y, w->width, w->height);": "屏幕页渲染后没有恢复整窗裁剪",
    }
    for needle, msg in required.items():
        if needle not in code:
            add(errors, None, "ERROR", "settings-display-scroll", msg, path)
    m = re.search(r"void hpdesk_update_wheel\(int wheel\)\s*\{\s*"
                  r"if \(hs_settings_display_handle_wheel\(wheel\)\) return;", code)
    if not m:
        add(errors, None, "ERROR", "settings-display-scroll",
            "Settings 滚轮没有在 hs_systools/hs_apps 之前消费", path)


def parse_ring3_specs():
    """P3 OPEN-DESK-SHELL-02: 解析 ring3 desk_shell 内置应用规格表。"""
    path = ROOT / "user/apps/desk_shell/desk_shell.c"
    src = read(path)
    m = re.search(r"g_app_specs\[N_BUILTIN_APPS\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not m:
        return path, [], []
    block = m.group(1)
    item_re = re.compile(
        r'\{\s*(\d+)\s*,\s*"([^"]+)"\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*'
        r'(\d+)\s*,\s*(\d+)\s*,\s*([^,]+?)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}'
    )
    specs = []
    for mm in item_re.finditer(block):
        g = mm.groups()
        specs.append({
            "app_idx": int(g[0]), "title": g[1],
            "default_w": int(g[2]), "default_h": int(g[3]),
            "min_w": int(g[4]), "min_h": int(g[5]),
            "fullscreen_expr": g[6].strip(),
            "maximizable": int(g[7]),
            "launcher_rank": int(g[8]), "dock_rank": int(g[9]),
        })
    lm = re.search(r"g_app_labels\[N_BUILTIN_APPS\]\s*=\s*\{(.*?)\n\};", src, re.S)
    labels = re.findall(r'"([^"]+)"', lm.group(1)) if lm else []
    return path, specs, labels


def check_ring3_specs(errors):
    path, specs, labels = parse_ring3_specs()
    if len(specs) != 9 or len(labels) != 9:
        add(errors, None, "ERROR", "ring3-spec-parse",
            f"无法解析 ring3 应用规格/标签表 (specs={len(specs)} labels={len(labels)})", path)
        return
    lranks, dranks, titles = set(), set(), set()
    valid_fs = {"0", "DESK_FS_BIT_IMMERSIVE", "DESK_FS_BIT_CONTENT",
                "DESK_FS_BIT_IMMERSIVE | DESK_FS_BIT_CONTENT"}
    for i, sp in enumerate(specs):
        t = sp["title"]
        if sp["app_idx"] != i:
            add(errors, None, "ERROR", "ring3-spec-order",
                f"{t} app_idx={sp['app_idx']} 与表槽位 {i} 不一致", path)
        if i < len(labels) and labels[i].upper() != t.upper():
            add(errors, None, "ERROR", "ring3-spec-label",
                f"{t} 与 g_app_labels[{i}]={labels[i]!r} 不一致", path)
        if t in titles:
            add(errors, None, "ERROR", "ring3-spec-title", f"标题 {t} 重复", path)
        titles.add(t)
        if sp["default_w"] <= 0 or sp["default_h"] <= 0 or sp["min_w"] <= 0 or sp["min_h"] <= 0:
            add(errors, None, "ERROR", "ring3-spec-size", f"{t} 默认/最小尺寸必须为正", path)
        if sp["min_w"] > sp["default_w"] or sp["min_h"] > sp["default_h"]:
            add(errors, None, "ERROR", "ring3-spec-size",
                f"{t} 最小尺寸 {sp['min_w']}x{sp['min_h']} 大于默认 {sp['default_w']}x{sp['default_h']}", path)
        if sp["fullscreen_expr"] not in valid_fs:
            add(errors, None, "ERROR", "ring3-spec-fullscreen",
                f"{t} 全屏位表达式不认识：{sp['fullscreen_expr']}", path)
        if sp["maximizable"] not in (0, 1):
            add(errors, None, "ERROR", "ring3-spec-flag", f"{t} maximizable 必须是 0/1", path)
        if sp["launcher_rank"] <= 0 or sp["launcher_rank"] in lranks:
            add(errors, None, "ERROR", "ring3-spec-rank",
                f"{t} launcher_rank={sp['launcher_rank']} 必须为正且唯一", path)
        lranks.add(sp["launcher_rank"])
        if sp["dock_rank"] < 0 or (sp["dock_rank"] > 0 and sp["dock_rank"] in dranks):
            add(errors, None, "ERROR", "ring3-spec-rank",
                f"{t} dock_rank={sp['dock_rank']} 必须 >=0 且非零唯一", path)
        if sp["dock_rank"] > 0:
            dranks.add(sp["dock_rank"])
    if len(lranks) != 9:
        add(errors, None, "ERROR", "ring3-spec-rank", "内置应用 launcher_rank 未覆盖 9 个应用", path)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    ap.add_argument("--strict", action="store_true", help="WARN 也导致失败")
    args = ap.parse_args()

    errors, warnings = [], []
    specs = parse_specs()
    app_ids = parse_app_ids()

    check_forbidden(errors)
    check_specs(errors, warnings, specs, app_ids)
    check_legacy_sizes(errors, warnings)
    check_ring3_specs(errors)
    check_content_fullscreen(errors)
    check_caret(errors)
    check_files_pathbar(errors)
    check_settings_compact(errors)
    check_settings_display_scroll(errors)
    check_settings_display_controls(errors)
    check_settings_display_live_mode(errors)

    result = {
        "tool": "audit_ui_layout",
        "layer": "L7",
        "root": str(ROOT),
        "specs": len(specs),
        "created_apps": len({m.group(1) for p in iter_app_sources() for m in CREATE_RE.finditer(read(p))}),
        "errors": errors,
        "warnings": warnings,
        "pass": not errors and (not args.strict or not warnings),
    }

    if args.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        print(f"布局审计：策略表 {result['specs']} 条，实际创建应用 {result['created_apps']} 个")
        for e in errors:
            loc = f" [{e['file']}:{e['line']}]" if e.get("file") else ""
            print(f"  ✗ ERROR {e['check']}: {e['message']}{loc}")
        for w in warnings:
            loc = f" [{w['file']}:{w['line']}]" if w.get("file") else ""
            print(f"  ! WARN  {w['check']}: {w['message']}{loc}")
        print(f"AUDIT: {'PASS' if result['pass'] else 'FAIL'} "
              f"({len(errors)} error, {len(warnings)} warning)")

    return 0 if result["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
