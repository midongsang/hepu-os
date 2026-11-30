#!/usr/bin/env python3
"""生成赫普OS 32 位 UI 字体：DejaVu ASCII + M5 中文轮廓.

32 位 kernel_init 只加载一份 TTF（直接编译 64 位 ttf64.c），而 M5 的 Droid 字体不含拉丁。
这里把 DejaVuSans 的 ASCII 子集与 M5 已生成的 779 个中文码点合并成一份
TrueType glyf 字体；两边 unitsPerEm 不同（2048 / 256），先把中文缩放到 2048。
内核 ttf64 只处理简单字形，所以最后统一展开 composite。

用法:
    python3 tools/gen_ui_font32.py

输出:
    kernel/arch/x86/ui_font32_data.c

依赖: fontTools / pyftsubset（与 M5 生成器一致）。
"""
import os
import re
import subprocess
import tempfile
from pathlib import Path

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from fontTools.ttLib.scaleUpem import scale_upem

ROOT = Path(__file__).resolve().parent.parent
CJK_C = ROOT / "kernel/arch/x86_64/cjk_font_data.c"
OUT_C = ROOT / "kernel/arch/x86/ui_font32_data.c"
DEJAVU = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
FIXED_TIME = 1795910400  # 2026-11-29 00:00 UTC


def cjk_ttf(path: Path) -> None:
    text = CJK_C.read_text()
    body = text.split(" = {", 1)[1].split("};", 1)[0]
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]{2})", body))
    path.write_bytes(data)


def subset(src: str, cps: set[int], out: Path) -> None:
    with tempfile.NamedTemporaryFile("w", suffix=".txt") as tmp:
        tmp.write(",".join("U+%04X" % cp for cp in sorted(cps)))
        tmp.flush()
        subprocess.run(
            ["pyftsubset", src, "--unicodes-file=" + tmp.name,
             "--output-file=" + str(out), "--no-hinting",
             "--layout-features="],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )


def flatten(font: TTFont) -> int:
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
        glyphs.glyphs[name] = pen.glyph()
        count += 1
    return count


def merge(ascii_ttf: Path, cjk_ttf: Path, out: Path) -> tuple[int, int]:
    base = TTFont(ascii_ttf)
    cjk = TTFont(cjk_ttf)
    scale_upem(cjk, 2048)
    cjk_cmap = cjk.getBestCmap()
    base_cmap = base.getBestCmap()
    order = base.getGlyphOrder()
    added = []
    for cp, gname in sorted(cjk_cmap.items()):
        if cp in base_cmap:
            continue
        new_name = "cjk_%04X" % cp
        base["glyf"].glyphs[new_name] = cjk["glyf"].glyphs[gname]
        base["hmtx"].metrics[new_name] = cjk["hmtx"].metrics[gname]
        base_cmap[cp] = new_name
        added.append(new_name)
    base.setGlyphOrder(order + added)
    # 只让 Unicode BMP format 4 子表带上中文；32 位 ttf64 优先取这张。
    for table in base["cmap"].tables:
        if table.format == 4 and table.platformID == 3:
            for cp in cjk_cmap:
                if cp in base_cmap:
                    table.cmap[cp] = base_cmap[cp]
    # 内核只需要 glyf/loca/cmap/hmtx/head/hhea/maxp，去掉无关表以控制体积。
    for tag in ("GSUB", "GPOS", "GDEF", "kern", "DSIG", "hdmx", "VDMX",
                "LTSH", "gasp", "prep", "fpgm", "cvt ", "name", "FFTM"):
        if tag in base:
            del base[tag]
    base["post"].formatType = 3.0
    base["head"].created = FIXED_TIME
    base["head"].modified = FIXED_TIME
    base.save(out)
    return len(added), len(base_cmap)


def render_c(path: Path, meta: str) -> None:
    data = path.read_bytes()
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        tail = ",\n" if i + 16 < len(data) else "\n"
        lines.append("    " + ", ".join("0x%02X" % b for b in chunk) + tail)
    OUT_C.write_text(
        "/* ============================================================================\n"
        " * 赫普OS - 32 位 UI 字体 (DejaVu ASCII + M5 中文轮廓)\n"
        " * 由 tools/gen_ui_font32.py 生成，勿手改。\n"
        " * %s\n"
        " * ========================================================================== */\n"
        "#include <stdint.h>\n\n"
        "const unsigned char hepu_ui_font32_data[%d] = {\n%s};\n\n"
        "const unsigned int hepu_ui_font32_data_len = %d;\n"
        % (meta, len(data), "".join(lines), len(data))
    )


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        cjk_raw = td / "cjk.ttf"
        ascii_sub = td / "ascii.ttf"
        merged = td / "merged.ttf"
        cjk_ttf(cjk_raw)
        subset(DEJAVU, set(range(0x20, 0x7F)), ascii_sub)
        added, cmap_n = merge(ascii_sub, cjk_raw, merged)
        font = TTFont(merged, recalcTimestamp=False)
        composites = flatten(font)
        for tag in ("GSUB", "GPOS", "GDEF", "kern", "DSIG", "hdmx", "VDMX",
                    "LTSH", "gasp", "prep", "fpgm", "cvt ", "name", "FFTM"):
            if tag in font:
                del font[tag]
        font["post"].formatType = 3.0
        font["head"].created = FIXED_TIME
        font["head"].modified = FIXED_TIME
        final = td / "final.ttf"
        font.save(final)
        if any(font["glyf"][n].isComposite() for n in font.getGlyphOrder()):
            print("仍有复合字形", file=__import__("sys").stderr)
            return 1
        render_c(final, "码点 %d（ASCII 95 + 中文 %d），展开 %d 个复合字形，%d 字节。"
                % (cmap_n, added, composites, final.stat().st_size))
        print("32 位 UI 字体: 码点 %d, 中文 %d, 展开 %d, 输出 %d 字节"
              % (cmap_n, added, composites, final.stat().st_size))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
