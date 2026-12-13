#!/usr/bin/env python3
"""Unit and contract tests for tools/optimize_pngs.py."""

from __future__ import annotations

import random
import struct
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import optimize_pngs  # noqa: E402
import render_snapshots  # noqa: E402
import snes_budget  # noqa: E402

FAILURES: list[str] = []


def expect(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def _make_rgba_png(width: int, height: int, pixels: list[tuple[int, int, int, int]]) -> bytes:
    def chunk(ctype: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", crc)

    raw = bytearray()
    for y in range(height):
        raw.append(0)
        for x in range(width):
            raw.extend(pixels[y * width + x])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw)))
        + chunk(b"IEND", b"")
    )


def test_bit_depths_and_round_trip() -> None:
    # 1-bit opaque (2 colors, no tRNS chunk)
    px_1 = [(10, 20, 30, 255), (200, 210, 220, 255)] * 4
    enc_1 = optimize_pngs.encode_indexed_png(4, 2, px_1)
    expect(enc_1 is not None, "1-bit indexed encode returned None")
    if enc_1 is not None:
        _, _, bd, ct = optimize_pngs._read_ihdr(enc_1)
        expect(ct == 3 and bd == 1, f"expected 1-bit indexed, got ct={ct} bd={bd}")
        expect(b"tRNS" not in enc_1, "opaque PNG should not carry tRNS")
        expect(snes_budget.decode_png_bytes(enc_1) == (4, 2, px_1), "1-bit pixel mismatch")

    # 2-bit with transparency (transparent + 3 opaque colors -> 4 entries)
    px_2 = [(0, 0, 0, 0), (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255)] * 2
    enc_2 = optimize_pngs.encode_indexed_png(4, 2, px_2)
    expect(enc_2 is not None, "2-bit indexed encode returned None")
    if enc_2 is not None:
        _, _, bd, ct = optimize_pngs._read_ihdr(enc_2)
        expect(ct == 3 and bd == 2, f"expected 2-bit indexed, got ct={ct} bd={bd}")
        expect(b"tRNS" in enc_2, "transparent PNG missing tRNS")
        expect(snes_budget.decode_png_bytes(enc_2) == (4, 2, px_2), "2-bit pixel mismatch")

    # 4-bit (10 distinct colors -> bd = 4)
    px_4 = [(i * 20, i * 10, 50, 255) for i in range(10)]
    enc_4 = optimize_pngs.encode_indexed_png(5, 2, px_4)
    expect(enc_4 is not None, "4-bit indexed encode returned None")
    if enc_4 is not None:
        _, _, bd, ct = optimize_pngs._read_ihdr(enc_4)
        expect(ct == 3 and bd == 4, f"expected 4-bit indexed, got ct={ct} bd={bd}")
        expect(snes_budget.decode_png_bytes(enc_4) == (5, 2, px_4), "4-bit pixel mismatch")

    # 8-bit (20 distinct colors -> bd = 8)
    px_8 = [(i * 10, 255 - i * 10, i * 5, 255) for i in range(20)]
    enc_8 = optimize_pngs.encode_indexed_png(10, 2, px_8)
    expect(enc_8 is not None, "8-bit indexed encode returned None")
    if enc_8 is not None:
        _, _, bd, ct = optimize_pngs._read_ihdr(enc_8)
        expect(ct == 3 and bd == 8, f"expected 8-bit indexed, got ct={ct} bd={bd}")
        expect(snes_budget.decode_png_bytes(enc_8) == (10, 2, px_8), "8-bit pixel mismatch")


def test_refuses_semi_alpha_and_checks_repo_drift() -> None:
    expect(optimize_pngs.encode_indexed_png(1, 1, [(255, 0, 0, 128)]) is None,
           "semi-transparent PNG should return None")

    with tempfile.TemporaryDirectory() as tmp:
        fake = Path(tmp)
        (fake / "assets/sprites").mkdir(parents=True)
        # 64x32 deterministic 8-color sprite compresses far smaller at 4bpp indexed vs 32bpp RGBA
        rng = random.Random(42)
        palette = [(0, 0, 0, 0)] + [
            ((i * 37) % 256, (i * 73) % 256, (i * 151) % 256, 255) for i in range(1, 8)
        ]
        pattern = [palette[rng.randrange(len(palette))] for _ in range(64 * 32)]
        target = fake / "assets/sprites/test.png"
        target.write_bytes(_make_rgba_png(64, 32, pattern))

        before = optimize_pngs.optimize_repository(fake, write=False)
        expect(len(before["violations"]) > 0, "expected --check violation on RGBA PNG")

        applied = optimize_pngs.optimize_repository(fake, write=True)
        expect(applied["updated"] == 1 and applied["new_bytes"] < applied["orig_bytes"],
               f"expected file shrink, got {applied}")

        after = optimize_pngs.optimize_repository(fake, write=False)
        expect(not after["violations"], f"unexpected violation after optimize: {after['violations']}")

    # Missing or empty assets/ must fail --check instead of silently passing.
    with tempfile.TemporaryDirectory() as empty_tmp:
        empty_root = Path(empty_tmp)
        missing_check = optimize_pngs.optimize_repository(empty_root, write=False)
        expect(any("no active PNGs" in v for v in missing_check["violations"]),
               f"missing assets/ should fail check: {missing_check['violations']}")
        (empty_root / "assets/sprites").mkdir(parents=True)
        empty_check = optimize_pngs.optimize_repository(empty_root, write=False)
        expect(any("no active PNGs" in v for v in empty_check["violations"]),
               f"empty assets/ should fail check: {empty_check['violations']}")

    # Non-indexed RGBA PNG whose indexed encoding would grow must be skipped by optimize
    # AND accepted by --check so --check never reports an unfixable error.
    with tempfile.TemporaryDirectory() as grow_tmp:
        grow_root = Path(grow_tmp)
        (grow_root / "assets/sprites").mkdir(parents=True)
        # Sub-filtered 200-step RGBA gradient deflates to ~80 B, far smaller than a 200-entry PLTE.
        grad_px = [(i, i, i, 255) for i in range(200)]
        sub_row = bytes([1, 0, 0, 0, 255] + [1, 1, 1, 0] * 199)
        raw_rgba = (
            b"\x89PNG\r\n\x1a\n"
            + optimize_pngs._png_chunk(b"IHDR", struct.pack(">IIBBBBB", 200, 1, 8, 6, 0, 0, 0))
            + optimize_pngs._png_chunk(b"IDAT", zlib.compress(sub_row, 9))
            + optimize_pngs._png_chunk(b"IEND", b"")
        )
        enc_idx = optimize_pngs.encode_indexed_png(200, 1, grad_px)
        expect(enc_idx is not None and len(enc_idx) > len(raw_rgba),
               f"fixture expected indexed > rgba, got {len(enc_idx or b'')} vs {len(raw_rgba)}")
        grow_path = grow_root / "assets/sprites/grad.png"
        grow_path.write_bytes(raw_rgba)

        kept = optimize_pngs.optimize_repository(grow_root, write=True)
        expect(kept["updated"] == 0 and grow_path.read_bytes() == raw_rgba,
               f"optimize should keep smaller RGBA PNG untouched: {kept}")
        kept_check = optimize_pngs.optimize_repository(grow_root, write=False)
        expect(not kept_check["violations"],
               f"--check must agree when indexed would grow: {kept_check['violations']}")


def test_real_repository_passes() -> None:
    expected = sum(
        1 for p in (ROOT / "assets").rglob("*.png")
        if p.is_file() and "unused" not in p.parts and not any(part.startswith(".") for part in p.relative_to(ROOT).parts)
    )
    summary = optimize_pngs.optimize_repository(ROOT, write=False)
    expect(not summary["violations"], f"repository has unoptimized PNGs: {summary['violations']}")
    expect(summary["count"] == expected, f"expected {expected} active PNGs, got {summary['count']}")


def test_render_snapshots_bounds_and_plte() -> None:
    # Indexed PNG recompression preserves PLTE + tRNS (TW-16).
    plte = bytes([0, 0, 0, 255, 0, 0])
    trns = bytes([0, 255])
    idat = zlib.compress(bytes([0, 1]), 0)
    def ck(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    indexed_png = (
        render_snapshots.SIGNATURE
        + ck(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 3, 0, 0, 0))
        + ck(b"PLTE", plte)
        + ck(b"tRNS", trns)
        + ck(b"IDAT", idat)
        + ck(b"IEND", b"")
    )
    out_png = render_snapshots.recompress(indexed_png)
    chunks = list(render_snapshots.chunks(out_png))
    kinds = [k for k, _ in chunks]
    expect(kinds == [b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND"], f"lost PLTE/tRNS in recompress: {kinds}")

    no_plte = (
        render_snapshots.SIGNATURE
        + ck(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 3, 0, 0, 0))
        + ck(b"IDAT", idat)
        + ck(b"IEND", b"")
    )
    for label, bad in (
        ("bad sig", b"notpng"),
        ("truncated chunk", indexed_png[:-3]),
        ("missing IEND", indexed_png[:-12]),
        ("indexed without PLTE", no_plte),
    ):
        try:
            render_snapshots.recompress(bad)
        except ValueError:
            pass
        else:
            FAILURES.append(f"render_snapshots.recompress accepted {label}")


def main() -> int:
    test_bit_depths_and_round_trip()
    test_refuses_semi_alpha_and_checks_repo_drift()
    test_render_snapshots_bounds_and_plte()
    test_real_repository_passes()
    for failure in FAILURES:
        print(f"optimize_pngs_test: {failure}", file=sys.stderr)
    if FAILURES:
        return 1
    print("optimize_pngs_test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
