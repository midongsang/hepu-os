#!/usr/bin/env python3
"""Build kernel/fonts/HepuCJK.ttf (S3b-5): ring3 CJK fallback font.

Why this script exists
----------------------
S3b-4 shipped a 829-glyph UI-only subset.  The ring3 IME reuses hpdesk's
lexicon (kernel/shared/ime/ime_data*.c), whose phrases need ~3.8k distinct
CJK characters; candidates such as "你好吗" rendered as tofu ("吗" missing).
This script builds a deterministic subset from DroidSansFallbackFull.ttf
(TrueType glyf, 256 upem) covering:
  * every non-ASCII character in C string literals under user/ and
    kernel/shared/{ime,desktop}/ (UI, IME lexicon, app messages);
  * punctuation present in the S3b-4 subset / needed by the catalog.
Missing non-ASCII punctuation (curly quotes, ellipsis, degree, box drawing,
arrows, ...) come from the repo's DejaVuSans.ttf, scaled to Droid's upem.
All composite glyphs are decomposed because the ring3 TrueType rasterizer in
user/libhepuui/src/ui_draw.c intentionally supports simple glyphs only.
Only the 7 tables the rasterizer uses are kept: cmap glyf head hhea hmtx
loca maxp.

Prerequisites (host build-time only, never shipped):
  python3 -m pip install fonttools
  DroidSansFallbackFull.ttf (Debian fonts-droid-fallback, Apache-2.0):
    /usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf

Usage: python3 tools/fonts/build_hepu_cjk.py
"""
import glob
import os
import re
import sys
import tempfile

from fontTools.ttLib import TTFont
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DROID = os.environ.get(
    "DROID_FALLBACK_TTF",
    "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
)
DEJAVU = os.path.join(REPO, "kernel", "fonts", "DejaVuSans.ttf")
OUT = os.path.join(REPO, "kernel", "fonts", "HepuCJK.ttf")
EXTRA = "“”《》「」°·—…‘’"
# Must stay <= HUI_CJK_BUF_SIZE in user/libhepuui/src/ui_draw.c.
MAX_BYTES = 760 * 1024

PATTERNS = [
    "user/**/*.c", "user/**/*.h",
    "kernel/shared/ime/*.c", "kernel/shared/ime/*.h",
    "kernel/shared/desktop/*.c", "kernel/shared/desktop/*.h",
]
STR_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')


def collect_chars():
    chars = set()
    for pat in PATTERNS:
        for fn in glob.glob(os.path.join(REPO, pat), recursive=True):
            try:
                src = open(fn, encoding="utf-8", errors="ignore").read()
            except OSError:
                continue
            for m in STR_RE.finditer(src):
                for ch in m.group(1):
                    if ord(ch) >= 128:
                        chars.add(ord(ch))
    for ch in EXTRA:
        chars.add(ord(ch))
    return chars


def subset_droid(chars):
    from fontTools import subset
    text = "".join(chr(c) for c in sorted(chars))
    with tempfile.TemporaryDirectory() as td:
        txt = os.path.join(td, "chars.txt")
        out = os.path.join(td, "droid.ttf")
        open(txt, "w", encoding="utf-8").write(text)
        opts = subset.Options()
        opts.layout_features = []
        opts.hinting = False
        opts.drop_tables += ["GDEF", "GPOS", "GSUB", "gasp", "name", "post",
                             "vhea", "vmtx", "OS/2"]
        opts.name_IDs = []
        font = TTFont(DROID)
        subsetter = subset.Subsetter(options=opts)
        subsetter.populate(text=text)
        subsetter.subset(font)
        # Normalize to the 7 tables the ring3 parser reads.
        for tag in ("GDEF", "GPOS", "GSUB", "gasp", "name", "post", "vhea",
                    "vmtx", "OS/2"):
            if tag in font:
                del font[tag]
        font.save(out)
        return TTFont(out)


def decompose_all(font):
    glyf = font["glyf"]
    gs = font.getGlyphSet()
    comp = [n for n in font.getGlyphOrder() if glyf[n].isComposite()]
    for name in comp:
        rec = DecomposingRecordingPen(gs)
        gs[name].draw(rec)
        pen = TTGlyphPen(None)
        rec.replay(pen)
        glyf[name] = pen.glyph()
    return len(comp)


def merge_missing(font, chars):
    cmap = font.getBestCmap()
    missing = sorted(c for c in chars if c not in cmap)
    if not missing:
        return 0
    src = TTFont(DEJAVU)
    sg = src["glyf"]
    sgs = src.getGlyphSet()
    scmap = src.getBestCmap()
    scale = float(font["head"].unitsPerEm) / float(src["head"].unitsPerEm)
    order = list(font.getGlyphOrder())
    glyf = font["glyf"]
    hmtx = font["hmtx"]
    added = 0
    for cp in missing:
        if cp not in scmap:
            print("WARN: no glyph for U+%04X in DejaVuSans; left as tofu" % cp)
            continue
        sname = scmap[cp]
        name = "uni%04X" % cp if cp <= 0xFFFF else "u%06X" % cp
        rec = DecomposingRecordingPen(sgs)
        sgs[sname].draw(rec)
        pen = TTGlyphPen(None)
        rec.replay(TransformPen(pen, (scale, 0, 0, scale, 0, 0)))
        g = pen.glyph()
        glyf.glyphs[name] = g
        order.append(name)
        adv, _lsb = src["hmtx"][sname]
        hmtx[name] = (int(round(adv * scale)), 0)
        for t in font["cmap"].tables:
            if t.isUnicode():
                t.cmap[cp] = name
        added += 1
    font.setGlyphOrder(order)
    font["maxp"].numGlyphs = len(order)
    return added


def prune_unmapped(font):
    used = set(font.getBestCmap().values()) | {font.getGlyphOrder()[0]}
    order = [n for n in font.getGlyphOrder() if n in used]
    for n in list(font["glyf"].glyphs):
        if n not in used:
            del font["glyf"].glyphs[n]
    for n in list(font["hmtx"].metrics):
        if n not in used:
            del font["hmtx"].metrics[n]
    font.setGlyphOrder(order)
    font["maxp"].numGlyphs = len(order)


def main():
    chars = collect_chars()
    print("charset: %d non-ASCII code points" % len(chars))
    font = subset_droid(chars)
    ncomp = decompose_all(font)
    print("decomposed composite glyphs:", ncomp)
    nadd = merge_missing(font, chars)
    print("merged from DejaVuSans:", nadd)
    prune_unmapped(font)
    # Drop everything except the tables the ring3 rasterizer uses.
    for tag in list(font.keys()):
        if tag not in ("GlyphOrder", "cmap", "glyf", "head", "hhea", "hmtx",
                       "loca", "maxp"):
            try:
                del font[tag]
            except KeyError:
                pass
    out = OUT + ".tmp"
    font.save(out)
    f = TTFont(out)
    cmap = f.getBestCmap()
    left = [n for n in f.getGlyphOrder() if f["glyf"][n].isComposite()]
    not_covered = [c for c in chars if c not in cmap]
    max_pts = max((f["glyf"][g].endPtsOfContours[-1] + 1)
                  for cp, g in cmap.items()
                  if f["glyf"][g].numberOfContours > 0)
    max_nc = max(f["glyf"][g].numberOfContours for g in cmap.values())
    size = os.path.getsize(out)
    print("glyphs=%d cmap=%d size=%d bytes (limit %d)" %
          (len(f.getGlyphOrder()), len(cmap), size, MAX_BYTES))
    print("composites=%d uncovered=%d max_points=%d max_contours=%d" %
          (len(left), len(not_covered), max_pts, max_nc))
    assert not left, "composite glyphs unsupported by ring3 rasterizer"
    assert not not_covered, "uncovered chars: " + repr(not_covered[:20])
    assert max_pts <= 512 and max_nc <= 64, "glyph exceeds rasterizer limits"
    assert size <= MAX_BYTES, "font exceeds HUI_CJK_BUF_SIZE budget"
    os.replace(out, OUT)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
