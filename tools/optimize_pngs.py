#!/usr/bin/env python3
"""Losslessly encode active sprite PNGs as indexed palettes (1/2/4/8-bit PLTE).

Pure Python 3 standard library (no Pillow required), reusing the PNG decoder
from tools/snes_budget.py and asserting a pixel-for-pixel lossless round-trip
on every encoded image.

Usage:
    python3 tools/optimize_pngs.py           # optimize active PNGs in place
    python3 tools/optimize_pngs.py --check   # exit 1 if any active PNG is unoptimized
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

from snes_budget import decode_png_bytes
from validate_levels import active_asset_paths

ROOT = Path(__file__).resolve().parents[1]


def _png_chunk(ctype: bytes, payload: bytes) -> bytes:
    crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", crc)


def _read_ihdr(data: bytes) -> tuple[int, int, int, int]:
    """Return (width, height, bit_depth, color_type) from PNG bytes."""
    if data[:8] != b"\x89PNG\r\n\x1a\n" or len(data) < 33 or data[12:16] != b"IHDR":
        raise ValueError("invalid PNG IHDR")
    width, height, bit_depth, color_type, _, _, _ = struct.unpack(">IIBBBBB", data[16:29])
    return width, height, bit_depth, color_type


_ABS_BYTE_SCORE = tuple(b if b < 128 else 256 - b for b in range(256))


def _apply_filter_row(row: bytes, prev: bytes, ftype: int) -> bytes:
    """Apply PNG scanline filter 0..4 to one packed 1-byte-per-unit row."""
    if ftype == 0:
        return row
    row_len = len(row)
    out = bytearray(row_len)
    if ftype == 1:
        if row_len:
            out[0] = row[0]
            for i in range(1, row_len):
                out[i] = (row[i] - row[i - 1]) & 0xFF
    elif ftype == 2:
        for i in range(row_len):
            out[i] = (row[i] - prev[i]) & 0xFF
    elif ftype == 3:
        if row_len:
            out[0] = (row[0] - (prev[0] >> 1)) & 0xFF
            for i in range(1, row_len):
                out[i] = (row[i] - ((row[i - 1] + prev[i]) >> 1)) & 0xFF
    elif ftype == 4:
        if row_len:
            out[0] = (row[0] - prev[0]) & 0xFF
            for i in range(1, row_len):
                a = row[i - 1]
                b = prev[i]
                c = prev[i - 1]
                p = a + b - c
                pa = p - a if p >= a else a - p
                pb = p - b if p >= b else b - p
                pc = p - c if p >= c else c - p
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                out[i] = (row[i] - pr) & 0xFF
    else:
        raise ValueError(f"unsupported PNG filter type {ftype}")
    return bytes(out)


def _best_idat(raw_rows: list[bytes]) -> bytes:
    """Pick the smallest zlib-9 stream across uniform filters and adaptive rows."""
    row_len = len(raw_rows[0]) if raw_rows else 0
    uniform = [bytearray() for _ in range(5)]
    adaptive = bytearray()
    prev = bytes(row_len)
    score_lut = _ABS_BYTE_SCORE

    for row in raw_rows:
        best_score: int | None = None
        best_ftype = 0
        best_filtered = row
        for ftype in range(5):
            filtered = _apply_filter_row(row, prev, ftype)
            buf = uniform[ftype]
            buf.append(ftype)
            buf.extend(filtered)
            score = sum(map(score_lut.__getitem__, filtered))
            if best_score is None or score < best_score:
                best_score = score
                best_ftype = ftype
                best_filtered = filtered
        adaptive.append(best_ftype)
        adaptive.extend(best_filtered)
        prev = row

    candidates = [zlib.compress(bytes(buf), 9) for buf in uniform]
    candidates.append(zlib.compress(bytes(adaptive), 9))
    return min(candidates, key=len)


def encode_indexed_png(
    width: int,
    height: int,
    pixels: list[tuple[int, int, int, int]],
) -> bytes | None:
    """Losslessly encode RGBA pixels as a minimal indexed (color_type=3) PNG.

    Returns None if any pixel has partial alpha (0 < a < 255) or if the image
    uses more than 256 palette entries. Raises ValueError if a lossless
    decode check fails.
    """
    if width <= 0 or height <= 0 or len(pixels) != width * height:
        return None

    has_transparent = False
    opaque_colors: set[tuple[int, int, int]] = set()
    for r, g, b, a in pixels:
        if a == 0:
            has_transparent = True
        elif a == 255:
            opaque_colors.add((r, g, b))
        else:
            return None

    palette: list[tuple[int, int, int]] = []
    index_of: dict[tuple[int, int, int], int] = {}
    if has_transparent:
        palette.append((0, 0, 0))
    for rgb in sorted(opaque_colors):
        if rgb not in index_of:
            index_of[rgb] = len(palette)
            palette.append(rgb)

    pal_len = len(palette)
    if pal_len == 0 or pal_len > 256:
        return None

    bit_depth = 1 if pal_len <= 2 else (2 if pal_len <= 4 else (4 if pal_len <= 16 else 8))
    per_byte = 8 // bit_depth

    indices = [0 if a == 0 else index_of[(r, g, b)] for r, g, b, a in pixels]
    raw_rows: list[bytes] = []
    if bit_depth == 8:
        for y in range(height):
            base = y * width
            raw_rows.append(bytes(indices[base:base + width]))
    elif bit_depth == 4:
        full = width // 2
        odd = width & 1
        for y in range(height):
            base = y * width
            row = bytearray(full + odd)
            for i in range(full):
                j = base + i * 2
                row[i] = (indices[j] << 4) | indices[j + 1]
            if odd:
                row[full] = indices[base + full * 2] << 4
            raw_rows.append(bytes(row))
    else:
        for y in range(height):
            row = bytearray()
            base = y * width
            for x in range(0, width, per_byte):
                packed = 0
                for k in range(per_byte):
                    if x + k < width:
                        packed |= indices[base + x + k] << (8 - bit_depth * (k + 1))
                row.append(packed)
            raw_rows.append(bytes(row))

    ihdr = struct.pack(">IIBBBBB", width, height, bit_depth, 3, 0, 0, 0)
    plte = b"".join(bytes(rgb) for rgb in palette)
    chunks = [_png_chunk(b"IHDR", ihdr), _png_chunk(b"PLTE", plte)]
    if has_transparent:
        chunks.append(_png_chunk(b"tRNS", b"\x00"))
    chunks.append(_png_chunk(b"IDAT", _best_idat(raw_rows)))
    chunks.append(_png_chunk(b"IEND", b""))
    encoded = b"\x89PNG\r\n\x1a\n" + b"".join(chunks)

    dw, dh, decoded = decode_png_bytes(encoded)
    if (dw, dh) != (width, height) or len(decoded) != len(pixels):
        raise ValueError("indexed PNG round-trip dimension mismatch")
    for (r1, g1, b1, a1), (r2, g2, b2, a2) in zip(pixels, decoded):
        if a1 == 0:
            if a2 != 0:
                raise ValueError("indexed PNG round-trip lost transparency")
        elif (r1, g1, b1, 255) != (r2, g2, b2, a2):
            raise ValueError("indexed PNG round-trip color mismatch")
    return encoded


def active_png_paths(root: Path = ROOT) -> list[Path]:
    """Return sorted active PNG files under assets/ (excluding unused/ and dotfiles)."""
    return [p for p in active_asset_paths(root) if p.suffix == ".png"]


def optimize_png_file(path: Path, write: bool = True, root: Path = ROOT) -> dict:
    """Measure and optionally rewrite one PNG as an optimal indexed palette."""
    original = path.read_bytes()
    orig_len = len(original)
    _, _, bit_depth, color_type = _read_ihdr(original)
    w, h, pixels = decode_png_bytes(original)
    encoded = encode_indexed_png(w, h, pixels)

    rel = path.relative_to(root).as_posix() if path.is_relative_to(root) else str(path)
    if encoded is None:
        return {
            "path": rel,
            "orig_bytes": orig_len,
            "new_bytes": orig_len,
            "bit_depth": bit_depth,
            "is_indexed": color_type == 3,
            "changed": False,
            "eligible": False,
        }

    enc_len = len(encoded)
    _, _, enc_bd, _ = _read_ihdr(encoded)
    should_replace = (enc_len < orig_len) or (color_type != 3 and enc_len <= orig_len)
    if should_replace and write:
        path.write_bytes(encoded)

    return {
        "path": rel,
        "orig_bytes": orig_len,
        "new_bytes": enc_len if should_replace else orig_len,
        "bit_depth": enc_bd if should_replace else bit_depth,
        "is_indexed": True if (should_replace and write) else (color_type == 3),
        "needs_update": should_replace,
        "changed": should_replace and write,
        "eligible": True,
    }


def optimize_repository(root: Path = ROOT, write: bool = True) -> dict:
    """Optimize or audit all active sprite PNGs under root."""
    results = [optimize_png_file(p, write=write, root=root) for p in active_png_paths(root)]
    violations: list[str] = []
    if not results:
        violations.append("no active PNGs found under assets/")
    for item in results:
        if not item["eligible"]:
            violations.append(f"{item['path']}: cannot be encoded cleanly as indexed <=256-color PNG")
        elif item.get("needs_update"):
            violations.append(
                f"{item['path']}: {item['orig_bytes']} B -> {item['new_bytes']} B (run make optimize-pngs)"
            )
    return {
        "count": len(results),
        "orig_bytes": sum(r["orig_bytes"] for r in results),
        "new_bytes": sum(r["new_bytes"] for r in results),
        "updated": sum(1 for r in results if r["changed"]),
        "results": results,
        "violations": violations,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="exit 1 if any active PNG can be optimized")
    args = parser.parse_args(argv)

    summary = optimize_repository(ROOT, write=not args.check)
    if args.check:
        if summary["violations"]:
            for v in summary["violations"]:
                print(f"optimize-pngs: FAIL: {v}", file=sys.stderr)
            return 1
        print(f"optimize-pngs: ok ({summary['count']} PNGs, {summary['orig_bytes']} bytes)")
        return 0

    if summary["count"] == 0:
        print("optimize-pngs: FAIL: no active PNGs found under assets/", file=sys.stderr)
        return 1

    saved = summary["orig_bytes"] - summary["new_bytes"]
    pct = (saved / summary["orig_bytes"] * 100.0) if summary["orig_bytes"] else 0.0
    print(
        f"optimize-pngs: {summary['updated']} / {summary['count']} files updated, "
        f"{summary['orig_bytes']:,} -> {summary['new_bytes']:,} bytes "
        f"(-{saved:,} B / -{pct:.1f}%)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
