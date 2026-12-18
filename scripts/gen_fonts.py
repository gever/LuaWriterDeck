#!/usr/bin/env python3
"""Extract 1-bit packed C bitmap font headers from pre-rendered PSF and PCF bitmap fonts."""

import gzip
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "components" / "board_rlcd42" / "fonts"

FONTS = [
    {
        "id": "mono-16b",
        "c_sym": "font_mono_16b",
        "display_name": "Terminus Bold 8x16",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-TerminusBold16.psf.gz",
        "line_height": 18,
    },
    {
        "id": "mono-16",
        "c_sym": "font_mono_16",
        "display_name": "Terminus 8x16",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-Terminus16.psf.gz",
        "line_height": 18,
    },
    {
        "id": "fixed-18",
        "c_sym": "font_fixed_18",
        "display_name": "Fixed 8x18",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-Fixed18.psf.gz",
        "line_height": 20,
    },
    {
        "id": "x11-9x18",
        "c_sym": "font_x11_9x18",
        "display_name": "X11 Misc 9x18",
        "kind": "pcf",
        "path": "/usr/share/fonts/X11/misc/9x18.pcf.gz",
        "line_height": 20,
    },
    {
        "id": "mono-18",
        "c_sym": "font_mono_18",
        "display_name": "Terminus 10x18",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-Terminus18x10.psf.gz",
        "line_height": 20,
    },
    {
        "id": "mono-20b",
        "c_sym": "font_mono_20b",
        "display_name": "Terminus Bold 10x20",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-TerminusBold20x10.psf.gz",
        "line_height": 22,
    },
    {
        "id": "x11-10x20",
        "c_sym": "font_x11_10x20",
        "display_name": "X11 Misc 10x20",
        "kind": "pcf",
        "path": "/usr/share/fonts/X11/misc/10x20.pcf.gz",
        "line_height": 22,
    },
    {
        "id": "mono-22",
        "c_sym": "font_mono_22",
        "display_name": "Terminus 11x22",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-Terminus22x11.psf.gz",
        "line_height": 24,
    },
    {
        "id": "mono-22b",
        "c_sym": "font_mono_22b",
        "display_name": "Terminus Bold 11x22",
        "kind": "psf",
        "path": "/usr/share/consolefonts/Lat15-TerminusBold22x11.psf.gz",
        "line_height": 24,
    },
]

FIRST_CHAR = 0x20
LAST_CHAR = 0x7E


def load_psf_cells(path: str):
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
        raise ValueError(f"Unsupported PSF format: {path}")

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

    cells = {}
    for code in range(FIRST_CHAR, LAST_CHAR + 1):
        idx = umap.get(code, code)
        raw = gb[idx * cs : (idx + 1) * cs]
        rows = []
        for r in range(h):
            row_bits = [
                bool(raw[r * rb + (c // 8)] & (0x80 >> (c % 8)))
                for c in range(w)
            ]
            rows.append(row_bits)
        cells[code] = (0, 0, w, rows)
    return w, h, h - 3, cells


def load_pcf_cells(path: str):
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

    raw_glyphs = {}
    font_asc = 0
    cell_w = 0
    cell_h = 0
    for code in range(FIRST_CHAR, LAST_CHAR + 1):
        if code < min_c2 or code > max_c2:
            continue
        idx = u16(efmt, enc, (code - min_c2) * 2)
        if idx == 0xFFFF or idx >= bc:
            continue
        lb, rb, adv, asc, desc = metrics[idx]
        font_asc = max(font_asc, asc)
        cell_w = max(cell_w, adv)
        cell_h = max(cell_h, asc + desc)
        raw_glyphs[code] = (idx, lb, rb, adv, asc, desc)

    cells = {}
    for code in range(FIRST_CHAR, LAST_CHAR + 1):
        info = raw_glyphs.get(code)
        if info is None:
            cells[code] = (0, 0, cell_w, [])
            continue
        idx, lb, rb, adv, asc, desc = info
        gw, gh = rb - lb, asc + desc
        if gw <= 0 or gh <= 0:
            cells[code] = (0, 0, adv, [])
            continue

        row_bytes = ((gw + 7) // 8 + pad - 1) // pad * pad
        raw = bmp_data[offsets[idx] : offsets[idx] + row_bytes * gh]
        rows = []
        for r in range(gh):
            row_raw = bytearray(raw[r * row_bytes : (r + 1) * row_bytes])
            if byte_msb != bit_msb and scan_unit > 1:
                for k in range(0, len(row_raw), scan_unit):
                    row_raw[k : k + scan_unit] = row_raw[k : k + scan_unit][::-1]
            rows.append([
                bool(row_raw[c // 8] & (1 << ((7 - (c % 8)) if bit_msb else (c % 8))))
                for c in range(gw)
            ])
        cells[code] = (lb, font_asc - asc, adv, rows)

    return cell_w, cell_h, font_asc, cells


def generate_font(spec: dict) -> None:
    if spec["kind"] == "psf":
        cell_w, cell_h, baseline, cells = load_psf_cells(spec["path"])
    else:
        cell_w, cell_h, baseline, cells = load_pcf_cells(spec["path"])

    c_sym = spec["c_sym"]
    glyphs = []
    bitmap_bytes = bytearray()

    for code in range(FIRST_CHAR, LAST_CHAR + 1):
        base_x, base_y, adv, rows = cells[code]
        gh = len(rows)
        gw = len(rows[0]) if gh > 0 else 0

        min_x, min_y = gw, gh
        max_x, max_y = -1, -1
        for r in range(gh):
            for c in range(gw):
                if rows[r][c]:
                    min_x = min(min_x, c)
                    max_x = max(max_x, c)
                    min_y = min(min_y, r)
                    max_y = max(max_y, r)

        if max_x < min_x or max_y < min_y:
            glyphs.append((0, 0, 0, 0, 0, adv))
            continue

        w = max_x - min_x + 1
        h = max_y - min_y + 1
        data_offset = len(bitmap_bytes)
        dst_rb = (w + 7) // 8

        for r in range(min_y, max_y + 1):
            for bx in range(dst_rb):
                out_b = 0
                for bit in range(8):
                    col = min_x + bx * 8 + bit
                    if col <= max_x and rows[r][col]:
                        out_b |= 1 << (7 - bit)
                bitmap_bytes.append(out_b)

        glyphs.append((data_offset, w, h, base_x + min_x, base_y + min_y, adv))

    out_path = OUT_DIR / f"{c_sym}.h"
    lines = [
        "#pragma once",
        "",
        '#include "rlcd_font.h"',
        "",
        f"static const rlcd_glyph_t {c_sym}_glyphs[] = {{",
    ]
    for i, g in enumerate(glyphs):
        code = FIRST_CHAR + i
        ch_label = chr(code).replace("\\", "\\\\").replace("*/", "* /")
        lines.append(
            f"    {{ {g[0]:5d}, {g[1]:2d}, {g[2]:2d}, {g[3]:3d}, {g[4]:3d}, {g[5]:2d} }}, /* 0x{code:02X} '{ch_label}' */"
        )
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint8_t {c_sym}_bitmap[] = {{")
    for i in range(0, len(bitmap_bytes), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in bitmap_bytes[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")
    lines.extend([
        f"const rlcd_font_t {c_sym} = {{",
        f'    .name = "{spec["id"]}",',
        f'    .display_name = "{spec["display_name"]}",',
        f'    .line_height = {spec["line_height"]},',
        f"    .baseline = {baseline},",
        f"    .first_char = 0x{FIRST_CHAR:02X},",
        f"    .last_char = 0x{LAST_CHAR:02X},",
        "    .monospace = true,",
        f"    .glyphs = {c_sym}_glyphs,",
        f"    .bitmap = {c_sym}_bitmap,",
        "};",
        "",
    ])

    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Generated {out_path.name} ({cell_w}x{cell_h}): {len(bitmap_bytes)} bitmap bytes")


def main() -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for spec in FONTS:
        generate_font(spec)


if __name__ == "__main__":
    main()
