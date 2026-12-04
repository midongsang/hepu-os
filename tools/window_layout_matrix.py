#!/usr/bin/env python3
"""HepuOS 窗口布局矩阵 (L7).

覆盖 1080p / 1440p / 4K × UI 100/125/150/200% ×
默认 / 最小 / 加宽 / 最大化 / 全屏 × 策略表内全部应用。
无全屏位的应用跳过全屏格，因此每个分辨率/缩放组合是 51 格。

说明：这是几何模型检查，不是把每种分辨率都真正启动一遍。当前 64 位内核
的显示模式固定为 1920x1080，1440p/4K 暂时只能做 DIP/尺寸约束与布局探针的
静态矩阵；1080p 另有 L6/L7 的 QEMU 运行时截图取证。模型直接使用策略表与
各应用渲染函数的同一组 DIP 常数，因此能在改默认/最小尺寸或缩放公式时
立刻发现溢出、低于最小尺寸、行列为 0 等问题。
"""
import argparse
import csv
import json
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
sys.path.insert(0, str(TOOLS))
from audit_ui_layout import parse_specs, parse_app_ids  # noqa: E402

PANEL = 28          # HS_PANEL_HEIGHT，物理像素，不随 UI scale 缩放
CREATE_MARGIN_X = 40
CREATE_MARGIN_Y = 80
RESOLUTIONS = [("1080p", 1920, 1080), ("1440p", 2560, 1440), ("4K", 3840, 2160)]
SCALES = [100, 125, 150, 200]
MODES = ["default", "min", "wide", "max", "fullscreen"]


def phys(dip: int, scale: int) -> int:
    return dip * scale // 100


def dip(px: int, scale: int) -> int:
    return px * 100 // scale


def rect_for(spec, mode, res_w, res_h, scale):
    """返回窗口物理矩形与 DIP 尺寸；模型与 hs_window_create/inner 同源。"""
    max_w = res_w - phys(CREATE_MARGIN_X, scale)
    max_h = res_h - phys(CREATE_MARGIN_Y, scale)
    default_w = min(phys(spec["default_w"], scale), max(0, max_w))
    default_h = min(phys(spec["default_h"], scale), max(0, max_h))
    # hs_window_create 先夹到屏幕，再由 hs_window_set_app_layout 抬到最小尺寸。
    default_w = max(default_w, phys(spec["min_w"], scale))
    default_h = max(default_h, phys(spec["min_h"], scale))
    if mode == "default":
        return default_w, default_h
    if mode == "min":
        return phys(spec["min_w"], scale), phys(spec["min_h"], scale)
    if mode == "wide":
        work_w = res_w
        wide_w = min(work_w, max(default_w, work_w * 3 // 4))
        wide_w = max(wide_w, phys(spec["min_w"], scale))
        return wide_w, default_h
    if mode == "max":
        return res_w, res_h - PANEL * 2
    if mode == "fullscreen":
        return res_w, res_h
    raise ValueError(mode)


def probe(spec, mode, pw, ph, scale, res_w, res_h):
    """应用级布局探针；失败返回 (False, 原因)，通过返回 (True, 摘要)。"""
    app = spec["app"]
    wd, hd = dip(pw, scale), dip(ph, scale)
    if wd < spec["min_w"] or hd < spec["min_h"]:
        return False, f"DIP {wd}x{hd} 小于最小 {spec['min_w']}x{spec['min_h']}"
    if pw > res_w or ph > res_h:
        return False, f"物理 {pw}x{ph} 超出屏幕 {res_w}x{res_h}"
    if mode == "fullscreen" and spec["fullscreen_expr"] == "0":
        return False, "策略表无全屏位"
    if mode == "max" and not spec["maximizable"]:
        return False, "策略表不可最大化"

    summary = f"DIP {wd}x{hd}"
    if app == "HS_APP_SETTINGS":
        content_w = wd - 160
        if content_w < 300:
            return False, f"Settings 内容宽 {content_w} < 300"
        summary += f", content_w={content_w}"
    elif app == "HS_APP_FILES":
        list_w = wd - 140
        if list_w < 300:
            return False, f"Files 文件区宽 {list_w} < 300"
        summary += f", list_w={list_w}"
    elif app == "HS_APP_TERMINAL":
        rows = (hd - 26 - 24 - 20) // (16 + 4)
        if rows < 8:
            return False, f"Terminal 可见行 {rows} < 8"
        summary += f", rows={rows}"
    elif app == "HS_APP_EDITOR":
        rows = (hd - 82) // 16
        cols = (wd - 42 - 16) // 7
        if rows < 8 or cols < 40:
            return False, f"Editor rows={rows}, cols={cols} 不足"
        summary += f", rows={rows}, cols={cols}"
    elif app == "HS_APP_TASK":
        compact = wd < 600
        cols = 5 if compact else 8
        table_w = wd - 12
        if table_w < 400:
            return False, f"Task 表宽 {table_w} < 400"
        summary += f", cols={cols}, table_w={table_w}"
    elif app == "HS_APP_VIEWER":
        rows = (hd - 26 - 28) // 16
        if rows < 8:
            return False, f"Viewer 可见行 {rows} < 8"
        summary += f", rows={rows}"
    elif app in ("HS_APP_DEVMGR", "HS_APP_DISKMGR", "HS_APP_LOGVIEW"):
        content_w, content_h = wd - 16, hd - 34
        if content_w < 400 or content_h < 300:
            return False, f"系统工具内容区 {content_w}x{content_h} 不足"
        summary += f", content={content_w}x{content_h}"
    elif app == "HS_APP_IMAGE":
        if wd < 400 or hd < 300:
            return False, "Image 显示区不足"
        summary += ", FIT canvas"
    return True, summary


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out-dir", help="输出 CSV/Markdown/JSON 的目录")
    ap.add_argument("--json", action="store_true", help="stdout 输出 JSON")
    args = ap.parse_args()

    specs = parse_specs()
    app_ids = parse_app_ids()
    if not specs:
        print("MATRIX: FAIL (无法解析策略表)")
        return 1

    rows = []
    failures = []
    for res_name, res_w, res_h in RESOLUTIONS:
        for scale in SCALES:
            for mode in MODES:
                for app in sorted(specs, key=lambda a: app_ids.get(a, 999)):
                    spec = specs[app]
                    if mode == "fullscreen" and spec["fullscreen_expr"] == "0":
                        continue
                    pw, ph = rect_for(spec, mode, res_w, res_h, scale)
                    ok, detail = probe(spec, mode, pw, ph, scale, res_w, res_h)
                    row = {
                        "resolution": res_name,
                        "res_w": res_w,
                        "res_h": res_h,
                        "scale_pct": scale,
                        "mode": mode,
                        "app": spec["title"],
                        "app_id": app,
                        "phys_w": pw,
                        "phys_h": ph,
                        "dip_w": dip(pw, scale),
                        "dip_h": dip(ph, scale),
                        "min_w": spec["min_w"],
                        "min_h": spec["min_h"],
                        "result": "PASS" if ok else "FAIL",
                        "detail": detail,
                        "source": "dip-model",
                    }
                    rows.append(row)
                    if not ok:
                        failures.append(row)

    total = len(rows)
    by_res_scale = {}
    for r in rows:
        key = (r["resolution"], r["scale_pct"])
        s = by_res_scale.setdefault(key, {"total": 0, "fail": 0})
        s["total"] += 1
        s["fail"] += 1 if r["result"] == "FAIL" else 0

    report = {
        "tool": "window_layout_matrix",
        "layer": "L7",
        "total": total,
        "failures": len(failures),
        "scales": SCALES,
        "resolutions": [{"name": n, "w": w, "h": h} for n, w, h in RESOLUTIONS],
        "by_resolution_scale": [
            {"resolution": k[0], "scale_pct": k[1], "total": v["total"], "fail": v["fail"]}
            for k, v in sorted(by_res_scale.items())
        ],
        "rows": rows,
    }

    if args.out_dir:
        out = Path(args.out_dir)
        out.mkdir(parents=True, exist_ok=True)
        with (out / "window_layout_matrix.csv").open("w", newline="", encoding="utf-8") as f:
            wr = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
            wr.writeheader()
            wr.writerows(rows)
        (out / "window_layout_matrix.json").write_text(
            json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        lines = [
            "# HepuOS 窗口布局矩阵（L7）",
            "",
            f"- 覆盖：{len(RESOLUTIONS)} 分辨率 × {len(SCALES)} 缩放 × {len(MODES)} 模式 × {len(specs)} 应用",
            f"- 单元格：{total}，失败：{len(failures)}",
            "- 性质：DIP 几何模型；1440p/4K 为静态矩阵，1080p 另有 QEMU 运行时截图。",
            "",
            "| 分辨率 | 缩放 | 单元格 | 失败 |",
            "|---|---:|---:|---:|",
        ]
        for item in report["by_resolution_scale"]:
            lines.append(
                f"| {item['resolution']} | {item['scale_pct']}% | {item['total']} | {item['fail']} |")
        if failures:
            lines += ["", "## 失败项", "", "| 分辨率 | 缩放 | 模式 | 应用 | 原因 |", "|---|---:|---|---|---|"]
            for r in failures[:120]:
                lines.append(
                    f"| {r['resolution']} | {r['scale_pct']}% | {r['mode']} | {r['app']} | {r['detail']} |")
        (out / "window_layout_matrix.md").write_text("\n".join(lines) + "\n", encoding="utf-8")

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print(f"窗口布局矩阵：{total} 单元格，{len(failures)} 失败")
        for item in report["by_resolution_scale"]:
            mark = "✓" if item["fail"] == 0 else "✗"
            print(f"  {mark} {item['resolution']} @ {item['scale_pct']}%："
                  f"{item['total'] - item['fail']}/{item['total']}")
        for r in failures[:20]:
            print(f"  ✗ {r['resolution']}@{r['scale_pct']}% {r['mode']} {r['app']}: {r['detail']}")
        print(f"MATRIX: {'PASS' if not failures else 'FAIL'}")

    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
