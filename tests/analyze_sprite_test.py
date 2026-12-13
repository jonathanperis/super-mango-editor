#!/usr/bin/env python3
"""Unit tests for tools/analyze_sprite.py (TW-08 / TW-20)."""

from __future__ import annotations

import contextlib
import io
import importlib.util
import struct
import sys
import tempfile
import types
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import snes_budget  # noqa: E402

HAS_PILLOW = importlib.util.find_spec("PIL") is not None
if not HAS_PILLOW:
    # CI's Python environment has stdlib only; back Image.open with snes_budget.decode_png.
    class _FakeImageObj:
        def __init__(self, width: int, height: int, grid: list[list[tuple[int, int, int, int]]]) -> None:
            self.size = (width, height)
            self._grid = grid

        def convert(self, _mode: str) -> "_FakeImageObj":
            return self

        def load(self):
            grid = self._grid

            class _PixelAccess:
                def __getitem__(self, pos: tuple[int, int]) -> tuple[int, int, int, int]:
                    x, y = pos
                    return grid[y][x]

            return _PixelAccess()

    pil_pkg = types.ModuleType("PIL")
    image_mod = types.ModuleType("PIL.Image")

    def _open(path) -> _FakeImageObj:
        w, h, raw_rows = snes_budget.decode_png(Path(path))
        grid = [
            [(row[4 * x], row[4 * x + 1], row[4 * x + 2], row[4 * x + 3]) for x in range(w)]
            for row in raw_rows
        ]
        return _FakeImageObj(w, h, grid)

    image_mod.open = _open  # type: ignore[attr-defined]
    pil_pkg.Image = image_mod  # type: ignore[attr-defined]
    sys.modules["PIL"] = pil_pkg
    sys.modules["PIL.Image"] = image_mod

import analyze_sprite  # noqa: E402


def _make_rgba_png(width: int, height: int, pixels: dict[tuple[int, int], tuple[int, int, int, int]]) -> bytes:
    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            rows.extend(pixels.get((x, y), (0, 0, 0, 0)))
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(rows)))
        + chunk(b"IEND", b"")
    )


class _PixelGrid(dict):
    def __missing__(self, key):
        return (0, 0, 0, 0)


def test_dead_helper_removed() -> None:
    assert not hasattr(analyze_sprite, "find_gutter_period"), "dead find_gutter_period must be removed"


def test_bounds_clamping_and_helpers() -> None:
    grid = _PixelGrid({(1, 2): (10, 20, 30, 255), (9, 9): (40, 50, 60, 255)})
    # Frame extends past 10x10 image (fw=16, fh=16): must clamp cleanly to (w=10, h=10).
    assert analyze_sprite.get_art_bbox(grid, 0, 0, 16, 16, img_w=10, img_h=10) == (1, 2, 9, 8)
    assert analyze_sprite.get_frame_colors(grid, 0, 0, 16, 16, img_w=10, img_h=10) == {
        (10, 20, 30, 255),
        (40, 50, 60, 255),
    }
    # Second frame starting at x=8 in a 10px-wide image has 2 valid columns only.
    assert analyze_sprite.get_art_bbox(grid, 8, 8, 8, 8, img_w=10, img_h=10) == (1, 1, 1, 1)
    assert analyze_sprite.count_used_frames_in_row(grid, 0, 2, 8, 12, img_h=10, img_w=10) == [True, True]

    pad_style, pad_vals = analyze_sprite.suggest_hitbox_style(16, 16, 4, 2, 8, 12)
    assert pad_style == "PAD" and pad_vals["pad_x"] == 4 and pad_vals["result_w"] == 8
    art_style, art_vals = analyze_sprite.suggest_hitbox_style(16, 16, 1, 2, 8, 10)
    assert art_style == "ART" and art_vals["art_x"] == 1


def test_analyze_rejects_non_positive_and_clamps_non_divisible() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        png = Path(tmp) / "odd.png"
        png.write_bytes(_make_rgba_png(10, 10, {(1, 1): (255, 0, 0, 255), (9, 9): (0, 255, 0, 255)}))
        for bad_w, bad_h in ((0, 8), (8, 0), (-4, 8), (0, None)):
            try:
                analyze_sprite.analyze(png, bad_w, bad_h)
            except ValueError:
                pass
            else:
                raise AssertionError(f"analyze accepted non-positive frame size {bad_w}x{bad_h}")

        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            analyze_sprite.analyze(png, 8, 8)
            analyze_sprite.analyze(png, 16, 16)
        text = out.getvalue()
        assert "WARNING: 10x10 is not evenly divisible by 8x8" in text
        assert "Sprite Sheet: odd.png" in text


def main() -> int:
    test_dead_helper_removed()
    test_bounds_clamping_and_helpers()
    test_analyze_rejects_non_positive_and_clamps_non_divisible()
    print("analyze_sprite_test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
