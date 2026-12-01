"""Windows標準の Noto Sans JP から、LVGL 8用の日本語フォントを作る。

追加ライブラリは不要(WindowsのGDIで文字を描く)。使い方:
    python tools/gen_jp_font.py <出力.c> [文字を集めるテキストファイル ...]

収録する文字: ASCII、かな、記号、JIS第1水準の漢字、EXTRA_CHARS、
引数のファイルに出てくる文字(一度追加した文字は jp_font_chars.txt に残る)。
"""
import ctypes
import os
import sys
from ctypes import wintypes as w

NAME = "ui_font_jp24"
FACE = "Noto Sans JP"
WEIGHT = 700
SIZE = 24
BPP = 4
EXTRA_CHARS = "霙霰雹靄颪濤〜～−－―…‥°²³"
CHARS_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "jp_font_chars.txt")

GGO_METRICS = 0
GGO_GRAY8_BITMAP = 6
GDI_ERROR = 0xFFFFFFFF

gdi = ctypes.WinDLL("gdi32")


class POINT(ctypes.Structure):
    _fields_ = [("x", w.LONG), ("y", w.LONG)]


class GLYPHMETRICS(ctypes.Structure):
    _fields_ = [("box_x", w.UINT), ("box_y", w.UINT), ("origin", POINT),
                ("inc_x", ctypes.c_short), ("inc_y", ctypes.c_short)]


class MAT2(ctypes.Structure):
    _fields_ = [(n, ctypes.c_ushort * 2) for n in ("m11", "m12", "m21", "m22")]


gdi.CreateCompatibleDC.restype = w.HDC
gdi.CreateCompatibleDC.argtypes = [w.HDC]
gdi.CreateFontW.restype = w.HFONT
gdi.CreateFontW.argtypes = [ctypes.c_int] * 5 + [w.DWORD] * 8 + [w.LPCWSTR]
gdi.SelectObject.restype = w.HGDIOBJ
gdi.SelectObject.argtypes = [w.HDC, w.HGDIOBJ]
gdi.GetTextFaceW.argtypes = [w.HDC, ctypes.c_int, w.LPWSTR]
gdi.GetGlyphIndicesW.argtypes = [w.HDC, w.LPCWSTR, ctypes.c_int, ctypes.POINTER(w.WORD), w.DWORD]
gdi.GetGlyphOutlineW.restype = w.DWORD
gdi.GetGlyphOutlineW.argtypes = [w.HDC, w.UINT, w.UINT, ctypes.POINTER(GLYPHMETRICS),
                                 w.DWORD, ctypes.c_void_p, ctypes.POINTER(MAT2)]

# 2x2の単位行列。各要素はFIXED(小数部, 整数部)
IDENTITY = MAT2((0, 1), (0, 0), (0, 0), (0, 1))


def read_text(path):
    with open(path, encoding="utf-8") as fp:
        return fp.read()


def charset(files):
    chars = {chr(c) for c in range(0x20, 0x7F)}
    rows = [1, 2, 3, 4, 5, 6] + list(range(16, 48))
    for row in rows:
        for cell in range(1, 95):
            try:
                chars.add(bytes([0xA0 + row, 0xA0 + cell]).decode("euc_jp"))
            except UnicodeDecodeError:
                pass
    chars |= set(EXTRA_CHARS)

    saved = set(read_text(CHARS_FILE)) - {"\n"} if os.path.exists(CHARS_FILE) else set()
    found = set()
    for path in files:
        found |= set(read_text(path))
    extra = saved | {c for c in found if 0x2000 <= ord(c) <= 0xFFFF and c not in chars}
    if extra != saved:
        with open(CHARS_FILE, "w", encoding="utf-8", newline="\n") as fp:
            fp.write("".join(sorted(extra)) + "\n")
    return sorted(c for c in chars | extra if 0x20 <= ord(c) <= 0xFFFF)


def glyph(dc, ch):
    """(送り幅, 幅, 高さ, x位置, y位置, ビットマップ) を返す"""
    gm = GLYPHMETRICS()
    code = ord(ch)
    size = gdi.GetGlyphOutlineW(dc, code, GGO_GRAY8_BITMAP, ctypes.byref(gm), 0, None, ctypes.byref(IDENTITY))
    if size == GDI_ERROR:
        raise RuntimeError(f"U+{code:04X}")
    if size == 0:
        # 空白。枠のないときは送り幅だけを使う
        if gdi.GetGlyphOutlineW(dc, code, GGO_METRICS, ctypes.byref(gm), 0, None, ctypes.byref(IDENTITY)) == GDI_ERROR:
            raise RuntimeError(f"U+{code:04X}")
        return gm.inc_x, 0, 0, 0, 0, b""
    buf = ctypes.create_string_buffer(size)
    if gdi.GetGlyphOutlineW(dc, code, GGO_GRAY8_BITMAP, ctypes.byref(gm), size, buf,
                            ctypes.byref(IDENTITY)) == GDI_ERROR:
        raise RuntimeError(f"U+{code:04X}")

    raw = buf.raw
    pitch = (gm.box_x + 3) & ~3
    level = (1 << BPP) - 1
    rows = [[(raw[y * pitch + x] * level + 32) // 64 for x in range(gm.box_x)] for y in range(gm.box_y)]

    # 余白を削る
    ys = [y for y, row in enumerate(rows) if any(row)]
    if not ys:
        return gm.inc_x, 0, 0, 0, 0, b""
    xs = [x for x in range(gm.box_x) if any(row[x] for row in rows)]
    rows = [row[xs[0]:xs[-1] + 1] for row in rows[ys[0]:ys[-1] + 1]]
    box_w, box_h = len(rows[0]), len(rows)

    flat = [v for row in rows for v in row]
    if len(flat) % 2:
        flat.append(0)
    data = bytes((flat[i] << 4) | flat[i + 1] for i in range(0, len(flat), 2))
    # LVGLのofs_yは、ベースラインから枠の下端までの高さ
    return gm.inc_x, box_w, box_h, gm.origin.x + xs[0], gm.origin.y - ys[0] - box_h, data


def main():
    out_path, files = sys.argv[1], sys.argv[2:]
    sys.stdout.reconfigure(encoding="utf-8")

    dc = gdi.CreateCompatibleDC(None)
    font = gdi.CreateFontW(-SIZE, 0, 0, 0, WEIGHT, 0, 0, 0, 1, 4, 0, 4, 0, FACE)
    gdi.SelectObject(dc, font)
    name = ctypes.create_unicode_buffer(64)
    gdi.GetTextFaceW(dc, 64, name)
    if name.value != FACE:
        sys.exit(f"フォントが見つからない: {FACE} (代わりに {name.value} が選ばれた)")

    chars, glyphs, missing = [], [], []
    for ch in charset(files):
        index = w.WORD()
        gdi.GetGlyphIndicesW(dc, ch, 1, ctypes.byref(index), 1)  # 1: ない文字は0xFFFF
        if index.value == 0xFFFF:
            missing.append(ch)
            continue
        chars.append(ch)
        glyphs.append(glyph(dc, ch))

    bitmap = bytearray()
    dsc = ["    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0}"]
    for adv, box_w, box_h, ofs_x, ofs_y, data in glyphs:
        dsc.append(f"    {{.bitmap_index = {len(bitmap)}, .adv_w = {adv * 16}, .box_w = {box_w}, "
                   f".box_h = {box_h}, .ofs_x = {ofs_x}, .ofs_y = {ofs_y}}}")
        bitmap += data
    # LV_FONT_FMT_TXT_LARGEが無効のときの上限
    if len(bitmap) >= 1 << 20:
        sys.exit(f"ビットマップが1MBを超えた: {len(bitmap)}")

    start = ord(chars[0])
    rcps = [ord(c) - start for c in chars]
    top = max(g[4] + g[2] for g in glyphs)
    bottom = min(g[4] for g in glyphs)

    lines = [
        "/*******************************************************************************",
        f" * {FACE} (weight {WEIGHT}), {SIZE} px, {BPP} bpp, {len(chars)} glyphs",
        " * tools/gen_jp_font.pyで生成。直接編集しない",
        " * Copyright 2014-2021 Adobe (http://www.adobe.com/), with Reserved Font Name 'Source'.",
        " * Licensed under the SIL Open Font License, Version 1.1 (ui_font_jp24_OFL.txt)",
        " ******************************************************************************/",
        "",
        '#include "ui.h"',
        "",
        "static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {",
    ]
    for i in range(0, len(bitmap), 32):
        lines.append("    " + "".join(f"{b}," for b in bitmap[i:i + 32]))
    lines += ["};", "", "static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {", ",\n".join(dsc), "};", "",
              "static const uint16_t unicode_list[] = {"]
    for i in range(0, len(rcps), 16):
        lines.append("    " + "".join(f"0x{r:x}," for r in rcps[i:i + 16]))
    lines += [
        "};",
        "",
        "static const lv_font_fmt_txt_cmap_t cmaps[] = {",
        "    {",
        f"        .range_start = {start}, .range_length = {rcps[-1] + 1}, .glyph_id_start = 1,",
        f"        .unicode_list = unicode_list, .glyph_id_ofs_list = NULL, .list_length = {len(rcps)},",
        "        .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY",
        "    }",
        "};",
        "",
        "static lv_font_fmt_txt_glyph_cache_t cache;",
        "static const lv_font_fmt_txt_dsc_t font_dsc = {",
        "    .glyph_bitmap = glyph_bitmap,",
        "    .glyph_dsc = glyph_dsc,",
        "    .cmaps = cmaps,",
        "    .kern_dsc = NULL,",
        "    .kern_scale = 0,",
        "    .cmap_num = 1,",
        f"    .bpp = {BPP},",
        "    .kern_classes = 0,",
        "    .bitmap_format = 0,",
        "    .cache = &cache",
        "};",
        "",
        f"const lv_font_t {NAME} = {{",
        "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,",
        "    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
        f"    .line_height = {top - bottom},",
        f"    .base_line = {-bottom},",
        "    .subpx = LV_FONT_SUBPX_NONE,",
        "    .underline_position = -2,",
        "    .underline_thickness = 1,",
        "    .dsc = &font_dsc",
        "};",
        "",
    ]
    with open(out_path, "w", encoding="utf-8", newline="\n") as fp:
        fp.write("\n".join(lines))

    total = len(bitmap) + len(dsc) * 8 + len(rcps) * 2
    print(f"glyphs:{len(chars)} bitmap:{len(bitmap)} total:{total} "
          f"line_height:{top - bottom} base_line:{-bottom}")
    print("missing:", "".join(missing))

    # 目で確かめるため、いくつかの文字を描いて見せる
    for ch in "気g":
        _, box_w, box_h, ofs_x, ofs_y, data = glyphs[chars.index(ch)]
        print(f"{ch} box:{box_w}x{box_h} ofs:{ofs_x},{ofs_y}")
        for y in range(box_h):
            values = [(data[i // 2] >> (0 if i % 2 else 4)) & 15 for i in range(y * box_w, (y + 1) * box_w)]
            print("".join(" .:-=+*#%@"[v * 9 // 15] * 2 for v in values))


main()
