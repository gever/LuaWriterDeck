#!/usr/bin/env python3
"""Render a pixel-accurate visual comparison chart of current and candidate bitmap fonts."""

import gzip
import os
import struct
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
OUT_PNG = ROOT / "docs" / "font_comparison.png"


def load_psf(path: str):
    data = gzip.open(path, "rb").read()
    magic = data[:2]
    if magic == b"\x36\x04":
        mode, cs = data[2], data[3]
        hdr, w, h = 4, 8, cs
        n = 512 if (mode & 1) else 256
        has_u = bool(mode & 2)
    elif data[:4] == b"\x72\xb5\x4a\x86":
        _v, hdr, flags, n, cs, h, w = struct.unpack("<7I", data[4:32])
        has_u = bool(flags & 1)
    else:
        raise ValueError(f"Unsupported PSF: {path}")

    gb = data[hdr : hdr + n * cs]
    rb = (w + 7) // 8
    umap: dict[int, int] = {}
    if has_u:
        tbl = data[hdr + n * cs :]
        if magic == b"\x36\x04":
            pos, idx = 0, 0
            while pos + 1 < len(tbl) and idx < n:
                u = struct.unpack("<H", tbl[pos : pos + 2])[0]
                pos += 2
                if u == 0xFFFF:
                    idx += 1
                elif u != 0xFFFE:
                    umap.setdefault(u, idx)
        else:
            idx = 0
            for part in tbl.split(b"\xff"):
                if idx >= n:
                    break
                for ch in part.split(b"\xfe")[0].decode("utf-8", "ignore"):
                    umap.setdefault(ord(ch), idx)
                idx += 1

    glyphs = {}
    for code in range(0x20, 0x7F):
        idx = umap.get(code, code)
        raw = gb[idx * cs : (idx + 1) * cs]
        out = bytearray()
        for r in range(h):
            for bx in range(rb):
                out.append(raw[r * rb + bx])
        glyphs[code] = (w, h, 0, h, w, bytes(out))
    return w, h, glyphs


def load_pcf(path: str):
    data = gzip.open(path, "rb").read()
    assert data[:4] == b"\x01fcp"
    count = struct.unpack("<I", data[4:8])[0]
    tables = {}
    for i in range(count):
        ttype, fmt, size, offset = struct.unpack("<4I", data[8 + i * 16 : 24 + i * 16])
        tables[ttype] = (fmt, data[offset : offset + size])

    def u16(fmt, buf, pos):
        return struct.unpack((">" if (fmt & 4) else "<") + "H", buf[pos : pos + 2])[0]

    def u32(fmt, buf, pos):
        return struct.unpack((">" if (fmt & 4) else "<") + "I", buf[pos : pos + 4])[0]

    mfmt, mbuf = tables[4]
    mfmt = u32(0, mbuf, 0)
    comp = bool(mfmt & 0x100)
    mc = u16(mfmt, mbuf, 4) if comp else u32(mfmt, mbuf, 4)
    metrics, pos = [], (6 if comp else 8)
    for _ in range(mc):
        if comp:
            lb, rb, w, asc, desc = [b - 0x80 for b in mbuf[pos : pos + 5]]
            pos += 5
        else:
            lb, rb, w, asc, desc, _ = struct.unpack((">" if (mfmt & 4) else "<") + "5hH", mbuf[pos : pos + 12])
            pos += 12
        metrics.append((lb, rb, w, asc, desc))

    bfmt, bbuf = tables[8]
    bfmt = u32(0, bbuf, 0)
    bc = u32(bfmt, bbuf, 4)
    offsets = [u32(bfmt, bbuf, 8 + i * 4) for i in range(bc)]
    bmp_data = bbuf[8 + bc * 4 + 16 :]
    pad = 1 << (bfmt & 3)
    bit_msb = bool(bfmt & 8)
    byte_msb = bool(bfmt & 4)
    scan_unit = 1 << ((bfmt >> 4) & 3)

    efmt, ebuf = tables[32]
    efmt = u32(0, ebuf, 0)
    min_c2, max_c2 = u16(efmt, ebuf, 4), u16(efmt, ebuf, 6)
    enc = ebuf[14:]

    glyphs = {}
    max_w, max_h = 0, 0
    for code in range(0x20, 0x7F):
        if code < min_c2 or code > max_c2:
            continue
        idx = u16(efmt, enc, (code - min_c2) * 2)
        if idx == 0xFFFF or idx >= bc:
            continue
        lb, rb, adv, asc, desc = metrics[idx]
        gw, gh = rb - lb, asc + desc
        max_w = max(max_w, adv)
        max_h = max(max_h, gh)
        if gw <= 0 or gh <= 0:
            glyphs[code] = (0, 0, 0, asc, adv, b"")
            continue
        row_bytes = ((gw + 7) // 8 + pad - 1) // pad * pad
        raw = bmp_data[offsets[idx] : offsets[idx] + row_bytes * gh]
        out = bytearray()
        dst_rb = (gw + 7) // 8
        for r in range(gh):
            row_raw = bytearray(raw[r * row_bytes : (r + 1) * row_bytes])
            if byte_msb != bit_msb and scan_unit > 1:
                for k in range(0, len(row_raw), scan_unit):
                    row_raw[k : k + scan_unit] = row_raw[k : k + scan_unit][::-1]
            for bx in range(dst_rb):
                val = 0
                for bit in range(8):
                    col = bx * 8 + bit
                    if col < gw:
                        sb = row_raw[col // 8]
                        bi = (7 - (col % 8)) if bit_msb else (col % 8)
                        if sb & (1 << bi):
                            val |= 1 << (7 - bit)
                out.append(val)
        glyphs[code] = (gw, gh, lb, asc, adv, bytes(out))
    return max_w, max_h, glyphs


def draw_bitmap_text(img: Image.Image, x: int, y: int, text: str, glyphs: dict, color=(0, 0, 0), max_x: int | None = None):
    px = img.load()
    cx = x
    for ch in text:
        g = glyphs.get(ord(ch), glyphs.get(ord("?")))
        if g is None:
            continue
        gw, gh, lb, _asc, adv, buf = g
        if max_x is not None and cx + adv > max_x:
            break
        rb = (gw + 7) // 8
        for r in range(gh):
            for c in range(gw):
                if buf[r * rb + (c // 8)] & (0x80 >> (c % 8)):
                    xx, yy = cx + lb + c, y + r
                    if 0 <= xx < img.width and 0 <= yy < img.height:
                        px[xx, yy] = color
        cx += adv


SECTIONS = [
    (
        "STANDARD DEVICE FONTS (IN CYCLE ORDER)",
        [
            ("mono-16b", "Terminus Bold 8x16", "psf", "/usr/share/consolefonts/Lat15-TerminusBold16.psf.gz"),
            ("mono-16 (STATUS)", "Terminus 8x16", "psf", "/usr/share/consolefonts/Lat15-Terminus16.psf.gz"),
            ("fixed-18", "Fixed 8x18", "psf", "/usr/share/consolefonts/Lat15-Fixed18.psf.gz"),
            ("x11-9x18", "X11 Misc 9x18", "pcf", "/usr/share/fonts/X11/misc/9x18.pcf.gz"),
            ("mono-18", "Terminus 10x18", "psf", "/usr/share/consolefonts/Lat15-Terminus18x10.psf.gz"),
            ("mono-20b (DEFAULT)", "Terminus Bold 10x20", "psf", "/usr/share/consolefonts/Lat15-TerminusBold20x10.psf.gz"),
            ("x11-10x20", "X11 Misc 10x20", "pcf", "/usr/share/fonts/X11/misc/10x20.pcf.gz"),
            ("mono-22", "Terminus 11x22", "psf", "/usr/share/consolefonts/Lat15-Terminus22x11.psf.gz"),
            ("mono-22b", "Terminus Bold 11x22", "psf", "/usr/share/consolefonts/Lat15-TerminusBold22x11.psf.gz"),
        ],
    ),
]


def main():
    _lw, _lh, label_glyphs = load_psf("/usr/share/consolefonts/Lat15-Terminus16.psf.gz")
    _bw, _bh, bold_label_glyphs = load_psf("/usr/share/consolefonts/Lat15-TerminusBold16.psf.gz")

    card_w = 400  # Exact 1:1 simulation of 400px landscape RLCD width
    col_gap = 16
    pad_x = 12
    pad_y = 12
    cols = 2

    loaded = []
    for sec_title, items in SECTIONS:
        sec_cards = []
        for fid, desc, kind, path in items:
            w, h, glyphs = load_psf(path) if kind == "psf" else load_pcf(path)
            chars_land = (card_w - 12) // w
            lines_land = 252 // (h + 2)
            sec_cards.append((fid, desc, w, h, chars_land, lines_land, glyphs))
        loaded.append((sec_title, sec_cards))

    # Measure total 1x canvas height
    total_h = pad_y + 24
    for _sec_title, cards in loaded:
        total_h += 26  # section header
        rows = (len(cards) + cols - 1) // cols
        for r in range(rows):
            row_cards = cards[r * cols : (r + 1) * cols]
            max_cell_h = max(c[3] for c in row_cards)
            card_h = 24 + (max_cell_h + 2) * 3 + 10
            total_h += card_h + 10
        total_h += 8

    total_w = pad_x * 2 + card_w * cols + col_gap * (cols - 1)
    bg = (236, 240, 233)
    card_bg = (247, 249, 244)
    ink = (18, 22, 18)
    hdr_bg = (28, 32, 28)
    hdr_fg = (247, 249, 244)

    img = Image.new("RGB", (total_w, total_h), bg)
    draw = ImageDraw.Draw(img)

    y = pad_y
    draw_bitmap_text(
        img,
        pad_x,
        y,
        "LuaWriterDeck Standard Fonts (Each card = 400px RLCD width, shown 2x)",
        bold_label_glyphs,
        ink,
    )
    y += 24

    sample1 = "Chapter 1: \"Wait,\" she said--did j,h,d,m,k,f align?"
    sample2 = "The quick brown fox jumps over 12 lazy dogs. 0123456789"
    sample3 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz"

    for sec_title, cards in loaded:
        draw.rectangle([pad_x, y, total_w - pad_x - 1, y + 20], fill=hdr_bg)
        draw_bitmap_text(img, pad_x + 6, y + 2, sec_title, label_glyphs, hdr_fg)
        y += 26

        rows = (len(cards) + cols - 1) // cols
        for r in range(rows):
            row_cards = cards[r * cols : (r + 1) * cols]
            max_cell_h = max(c[3] for c in row_cards)
            card_h = 24 + (max_cell_h + 2) * 3 + 10
            for c_idx, (fid, desc, w, h, cl, ll, glyphs) in enumerate(row_cards):
                cx = pad_x + c_idx * (card_w + col_gap)
                draw.rectangle([cx, y, cx + card_w - 1, y + card_h - 1], fill=card_bg, outline=(120, 126, 118))
                draw.line([cx, y + 20, cx + card_w - 1, y + 20], fill=(180, 186, 178))
                meta = f"{fid} | {w}x{h} | {cl}ch x {ll}ln"
                draw_bitmap_text(img, cx + 6, y + 2, meta, label_glyphs, ink, cx + card_w - 4)

                ty = y + 24
                draw_bitmap_text(img, cx + 6, ty, sample1, glyphs, ink, cx + card_w - 6)
                ty += h + 2
                draw_bitmap_text(img, cx + 6, ty, sample2, glyphs, ink, cx + card_w - 6)
                ty += h + 2
                draw_bitmap_text(img, cx + 6, ty, sample3, glyphs, ink, cx + card_w - 6)
            y += card_h + 10
        y += 8

    OUT_PNG.parent.mkdir(parents=True, exist_ok=True)
    # Scale 2x with crisp nearest-neighbor so every pixel is sharp when viewing
    zoomed = img.resize((img.width * 2, img.height * 2), Image.NEAREST)
    zoomed.save(OUT_PNG)
    print(f"Saved {OUT_PNG} ({zoomed.width}x{zoomed.height})")


if __name__ == "__main__":
    main()
