#!/usr/bin/env python3
"""生成赫普OS 64 位 UI 轮廓字体 (TrueType glyf, 仅简单字形).

内核 ttf64 只解析 numberOfContours >= 0 的简单字形，不处理 composite。
Droid Sans Fallback 的许多汉字是复合字形，直接子集嵌入会在大字号下错形，
所以这里在两次子集之间把复合字形全部展开。

用法:
    python3 tools/gen_ui_cjk_font.py

输出:
    kernel/arch/x86_64/cjk_font_data.c

字体来源可用 HEPU_CJK_SRC 指定；默认使用系统的 DroidSansFallbackFull.ttf。
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
C_FILE = ROOT / "kernel/arch/x86_64/cjk_font_data.c"
DEFAULT_SRC = "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf"
UI_FILES = [
    ROOT / "kernel/arch/x86_64/l10n64.c",
    ROOT / "kernel/arch/x86_64/hpdesk.c",
    ROOT / "kernel/arch/x86_64/hs_apps.c",
    ROOT / "kernel/arch/x86_64/gfx64.c",
]


def current_cmap() -> set[int]:
    """从当前 cjk_font_data.c 提取已嵌入字体的 cmap，保证并集不回退。"""
    text = C_FILE.read_text()
    body = text.split(" = {", 1)[1].split("};", 1)[0]
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", body))
    with tempfile.NamedTemporaryFile(suffix=".ttf") as tmp:
        tmp.write(data)
        tmp.flush()
        font = TTFont(tmp.name)
        return {cp for table in font["cmap"].tables for cp in table.cmap}


def ui_chars() -> set[str]:
    chars = set()
    for path in UI_FILES:
        text = path.read_text(errors="ignore")
        text = re.sub(r"//[^\n]*", "", text)
        text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
        for literal in re.findall(r'"([^"\\]*(?:\\.[^"\\]*)*)"', text):
            chars.update(ch for ch in literal if "\u4e00" <= ch <= "\u9fff")
    return chars


def subset(src: Path, cps: set[int], out: Path) -> None:
    unicodes = ",".join("U+%04X" % cp for cp in sorted(cps))
    with tempfile.NamedTemporaryFile("w", suffix=".txt") as tmp:
        tmp.write(unicodes)
        tmp.flush()
        subprocess.run(
            [
                "pyftsubset", str(src),
                "--unicodes-file=" + tmp.name,
                "--output-file=" + str(out),
                "--no-hinting",
                "--desubroutinize",
                "--layout-features=",
            ],
            check=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )


def flatten(path: Path) -> int:
    font = TTFont(path)
    glyphs = font["glyf"]
    glyph_set = font.getGlyphSet()
    count = 0
    for name in list(font.getGlyphOrder()):
        if not glyphs[name].isComposite():
            continue
        recording = DecomposingRecordingPen(glyph_set)
        glyph_set[name].draw(recording)
        pen = TTGlyphPen(None)
        recording.replay(pen)
        glyphs[name] = pen.glyph()
        count += 1
    font.save(path)
    return count


def render_c(path: Path) -> None:
    data = path.read_bytes()
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        tail = ",\n" if i + 16 < len(data) else "\n"
        lines.append("    " + ", ".join("0x%02X" % b for b in chunk) + tail)
    C_FILE.write_text(
        "/* ============================================================================\n"
        " * 赫普OS - CJK 字库数据 (TrueType glyf)\n"
        " * 由 DroidSansFallbackFull.ttf 经 pyftsubset 提取并展开复合字形\n"
        " * M5: 在 M4 的 724 字基础上并入本轮 UI 用字；64 位 UI 汉字走轮廓渲染，\n"
        " *     点阵 3,789 字仍保留给输入法词库兜底。\n"
        " * 生成: tools/gen_ui_cjk_font.py  勿手改!\n"
        " * ========================================================================== */\n"
        "#include <stdint.h>\n\n"
        "const uint8_t hepu_cjk_font_data[%d] = {\n%s};\n\n"
        "const uint32_t hepu_cjk_font_data_len = %d;\n" % (len(data), "".join(lines), len(data))
    )


def main() -> int:
    src = Path(os.environ.get("HEPU_CJK_SRC", DEFAULT_SRC))
    if not src.exists():
        print("字体不存在:", src, file=sys.stderr)
        return 1
    cps = current_cmap() | {ord(ch) for ch in ui_chars()}
    with tempfile.TemporaryDirectory() as td:
        first = Path(td) / "subset.ttf"
        flat = Path(td) / "flat.ttf"
        final = Path(td) / "final.ttf"
        subset(src, cps, first)
        flattened = flatten(first)
        subset(first, cps, final)
        font = TTFont(final, recalcTimestamp=False)
        # 固定 head 时间戳，保证重复生成得到同一字节流。
        font["head"].created = 1795910400  # 2026-11-29 00:00 UTC
        font["head"].modified = 1795910400
        font.save(final)
        composites = sum(1 for name in font.getGlyphOrder() if font["glyf"][name].isComposite())
        if composites:
            print("仍有复合字形:", composites, file=sys.stderr)
            return 1
        render_c(final)
        print("码点 %d, 展开 %d 个复合字形, 输出 %d 字节" % (len(cps), flattened, final.stat().st_size))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
