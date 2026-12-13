#!/usr/bin/env python3
"""Unit and contract tests for tools/snes_budget.py."""

from __future__ import annotations

import shutil
import struct
import sys
import tempfile
import tomllib
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import snes_budget  # noqa: E402

FAILURES: list[str] = []


def expect(condition: bool, message: str) -> None:
    if not condition:
        FAILURES.append(message)


def _png_chunk(ctype: bytes, payload: bytes) -> bytes:
    crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", crc)


def make_png(width: int, height: int, color_type: int, scanlines: list[bytes],
             bit_depth: int = 8, plte: bytes = b"", trns: bytes = b"") -> bytes:
    ihdr = struct.pack(">IIBBBBB", width, height, bit_depth, color_type, 0, 0, 0)
    chunks = [_png_chunk(b"IHDR", ihdr)]
    if plte:
        chunks.append(_png_chunk(b"PLTE", plte))
    if trns:
        chunks.append(_png_chunk(b"tRNS", trns))
    chunks.append(_png_chunk(b"IDAT", zlib.compress(b"".join(scanlines))))
    chunks.append(_png_chunk(b"IEND", b""))
    return b"\x89PNG\r\n\x1a\n" + b"".join(chunks)


def make_qoa_header(total_samples: int, sample_rate: int = 16000, channels: int = 1) -> bytes:
    frame_hdr = struct.pack(">IHH", (channels << 24) | sample_rate, 0, 0)
    return b"qoaf" + struct.pack(">I", total_samples) + frame_hdr + b"\x00" * 16


def test_png_filters_and_color_types() -> None:
    # 2x2 RGBA test using filters 1 (Sub), 2 (Up), 3 (Average), and 4 (Paeth).
    p00 = (10, 20, 30, 255)
    p10 = (50, 70, 90, 255)
    p01 = (40, 80, 120, 255)
    p11 = (100, 150, 200, 255)

    # Filter 0 on row 0, Filter 2 (Up) on row 1
    row0 = bytes([0, *p00, *p10])
    row1_up = bytes([2] + [(b - a) & 0xFF for a, b in zip(p00 + p10, p01 + p11)])
    _, _, px = snes_budget.decode_png_bytes(make_png(2, 2, 6, [row0, row1_up]))
    expect(px == [p00, p10, p01, p11], f"PNG Up filter failed: {px}")

    # Filter 1 (Sub) on row 0, Filter 3 (Average) on row 1
    row0_sub = bytes([1, *p00] + [(b - a) & 0xFF for a, b in zip(p00, p10)])
    # Row 1: left starts at 0 for col 0, then p01 for col 1; up is p00, p10.
    r1_c0 = [(p01[i] - (p00[i] >> 1)) & 0xFF for i in range(4)]
    r1_c1 = [(p11[i] - ((p01[i] + p10[i]) >> 1)) & 0xFF for i in range(4)]
    row1_avg = bytes([3] + r1_c0 + r1_c1)
    _, _, px = snes_budget.decode_png_bytes(make_png(2, 2, 6, [row0_sub, row1_avg]))
    expect(px == [p00, p10, p01, p11], f"PNG Sub/Avg filter failed: {px}")

    # Filter 4 (Paeth) on row 1
    r1_p0 = [(p01[i] - snes_budget._paeth(0, p00[i], 0)) & 0xFF for i in range(4)]
    r1_p1 = [(p11[i] - snes_budget._paeth(p01[i], p10[i], p00[i])) & 0xFF for i in range(4)]
    row1_paeth = bytes([4] + r1_p0 + r1_p1)
    _, _, px = snes_budget.decode_png_bytes(make_png(2, 2, 6, [row0, row1_paeth]))
    expect(px == [p00, p10, p01, p11], f"PNG Paeth filter failed: {px}")

    # Color type 3 (Indexed PLTE + tRNS), 8-bit
    plte = bytes([0, 0, 0, 248, 0, 0])
    trns = bytes([0, 255])
    idx_rows = [bytes([0, 0, 1]), bytes([0, 1, 0])]
    _, _, px = snes_budget.decode_png_bytes(make_png(2, 2, 3, idx_rows, plte=plte, trns=trns))
    expect(px == [(0, 0, 0, 0), (248, 0, 0, 255), (248, 0, 0, 255), (0, 0, 0, 0)],
           f"PNG indexed PLTE+tRNS failed: {px}")

    # Color type 2 (RGB + tRNS key) and Color type 0 (Grayscale) + Color type 4 (Gray+Alpha)
    rgb_rows = [bytes([0, 1, 2, 3, 4, 5, 6])]
    _, _, px = snes_budget.decode_png_bytes(
        make_png(2, 1, 2, rgb_rows, trns=struct.pack(">HHH", 1, 2, 3))
    )
    expect(px == [(1, 2, 3, 0), (4, 5, 6, 255)], f"PNG RGB+tRNS failed: {px}")

    gray_rows = [bytes([0, 0, 128])]
    _, _, px = snes_budget.decode_png_bytes(
        make_png(2, 1, 0, gray_rows, trns=struct.pack(">H", 0))
    )
    expect(px == [(0, 0, 0, 0), (128, 128, 128, 255)], f"PNG Gray+tRNS failed: {px}")

    ga_rows = [bytes([0, 200, 128])]
    _, _, px = snes_budget.decode_png_bytes(make_png(1, 1, 4, ga_rows))
    expect(px == [(200, 200, 200, 128)], f"PNG Gray+Alpha failed: {px}")


def test_tile_dedup_and_semi_alpha() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        # 16x8 image: left 8x8 tile has a diagonal line, right 8x8 tile is its H+V flip
        # with a different palette color (tests both flip dedup and shape dedup).
        rows_a = []
        for y in range(8):
            row = bytearray([0])
            for x in range(8):
                row.extend((248, 0, 0, 255) if x == y else (0, 0, 0, 0))
            for x in range(8):
                row.extend((248, 0, 0, 255) if (7 - x) == (7 - y) else (0, 0, 0, 0))
            rows_a.append(bytes(row))
        path_a = root / "a.png"
        path_a.write_bytes(make_png(16, 8, 6, rows_a))
        info_a = snes_budget.analyze_png(path_a)
        expect(len(info_a["color_tiles"]) == 1,
               f"flip dedup expected 1 color tile, got {len(info_a['color_tiles'])}")
        expect(info_a["semi_alpha"] == 0, "expected 0 semi-alpha pixels")

        # Palette-swapped variant: same shape, green instead of red
        rows_b = [
            bytes([0]) + b"".join(
                bytes((0, 248, 0, 255) if r[1 + 4 * x + 3] else (0, 0, 0, 0))
                for x in range(16)
            )
            for r in rows_a
        ]
        path_b = root / "b.png"
        path_b.write_bytes(make_png(16, 8, 6, rows_b))
        info_b = snes_budget.analyze_png(path_b)
        expect(info_a["shape_sig"] == info_b["shape_sig"],
               "palette-swapped sheets should share identical shape_sig")

        # Semi-transparent pixel detection
        semi = root / "semi.png"
        semi.write_bytes(make_png(1, 1, 6, [bytes([0, 255, 255, 255, 120])]))
        expect(snes_budget.analyze_png(semi)["semi_alpha"] == 1,
               "semi-transparent pixel was not flagged")


def test_subpalette_packing() -> None:
    # 8 disjoint 15-color sets pack cleanly into 8 bins
    ok_sets = [(f"s{i}", {(i, j, 0) for j in range(15)}) for i in range(8)]
    bins, over = snes_budget.pack_subpalettes(ok_sets)
    expect(len(bins) == 8 and not over, f"expected 8 valid bins, got {len(bins)}, {over}")

    # 9 disjoint 15-color sets overflow SNES 8-subpalette limit
    too_many = ok_sets + [("s8", {(8, j, 0) for j in range(15)})]
    bins, over = snes_budget.pack_subpalettes(too_many)
    expect(len(bins) == 9 and not over, f"expected 9 bins, got {len(bins)}")

    # A single sheet with 16 colors exceeds one 4bpp subpalette (15 colors + transparent)
    bins, over = snes_budget.pack_subpalettes([("big", {(0, j, 0) for j in range(16)})])
    expect(len(over) == 1, f"expected oversized sheet error, got {over}")


def test_qoa_brr_and_aram_overflow() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp) / "test.qoa"
        # 16,000 samples (1 s @ 16 kHz) -> 1000 BRR blocks * 9 = 9,000 B
        p.write_bytes(make_qoa_header(16000, 16000))
        info = snes_budget.read_qoa_info(p)
        expect(info["brr_bytes"] == 9000, f"expected 9000 BRR bytes, got {info['brr_bytes']}")

    # Create a miniature fake repo root to test --check failing on ARAM overflow & semi-alpha
    with tempfile.TemporaryDirectory() as tmp:
        fake = Path(tmp)
        for rel in (
            "src", "src/levels", "src/input", "src/shared",
            "assets/sprites/backgrounds", "assets/sprites/foregrounds",
            "assets/sprites/levels", "assets/sprites/player",
            "assets/sprites/collectibles", "assets/sprites/screens",
            "assets/sounds/surfaces", "assets/sounds/hazards",
            "assets/sounds/entities", "assets/sounds/player",
            "assets/sounds/collectibles", "assets/sounds/levels",
            "levels/campaigns", "levels/labs",
        ):
            (fake / rel).mkdir(parents=True, exist_ok=True)
        for src_rel in (
            "src/game.h", "src/levels/level.h", "src/input/input_backend.c",
            "src/shared/audio.c", "src/game_constants.h",
        ):
            shutil.copy2(ROOT / src_rel, fake / src_rel)

        # Tiny 8x8 opaque PNG for all referenced sprites
        tiny_png = make_png(8, 8, 6, [bytes([0]) + bytes([248, 0, 0, 255] * 8) for _ in range(8)])
        for sp in (
            snes_budget.DEFAULT_PARALLAX_LAYERS
            + [snes_budget.DEFAULT_FOREGROUND_LAYER,
               snes_budget.DEFAULT_FLOOR_TILE, snes_budget.DEFAULT_PLATFORM_TILE,
               "assets/sprites/player/player.png",
               "assets/sprites/collectibles/last_star.png",
               "assets/sprites/screens/hud_coins.png"]
        ):
            (fake / sp).write_bytes(tiny_png)
        # Inject one semi-transparent pixel into player.png
        semi_png = make_png(8, 8, 6, [bytes([0]) + bytes([248, 0, 0, 128] * 8) for _ in range(8)])
        (fake / "assets/sprites/player/player.png").write_bytes(semi_png)

        for sfx in snes_budget.GAMEPLAY_SFX_PATHS:
            (fake / sfx).write_bytes(make_qoa_header(16000, 16000))
        # Huge 8-second @ 22050 Hz ambient loop -> 99,225 B BRR -> overflows 64 KiB ARAM
        (fake / "assets/sounds/levels/water.qoa").write_bytes(make_qoa_header(22050 * 8, 22050))

        (fake / "levels/00_test.toml").write_text(
            'format_version = 1\nname = "Test"\nscreen_count = 1\n'
            'music_path = "assets/sounds/levels/water.wav"\n',
            encoding="utf-8",
        )
        (fake / "levels/campaigns/main.toml").write_text(
            'format_version = 1\nlevels = ["levels/00_test.toml"]\n',
            encoding="utf-8",
        )
        report = snes_budget.audit_repository(fake)
        expect(any("semi-transparent" in v for v in report["violations"]),
               f"semi-transparent failure missing: {report['violations']}")
        expect(any("BRR ARAM" in v for v in report["violations"]),
               f"ARAM overflow failure missing: {report['violations']}")


def test_level_asset_and_oam_edge_cases() -> None:
    # Default foreground water.png is always included when absent, empty, or pathless (TW-02).
    for level in ({}, {"foreground_layers": []}, {"foreground_layers": [{"path": ""}]}):
        bg, _ = snes_budget.level_asset_lists(level)
        expect(snes_budget.DEFAULT_FOREGROUND_LAYER in bg,
               f"default foreground missing for {level!r}: {bg}")
        expect("" not in bg, f"empty path leaked into bg_paths: {bg}")

    # Empty background layer path is skipped cleanly instead of raising KeyError.
    bg_custom, _ = snes_budget.level_asset_lists(
        {"background_layers": [{"scroll": 0.5}, {"path": "assets/b.png"}]}
    )
    expect(bg_custom[0] == "assets/b.png" and "" not in bg_custom, f"bad bg layer list: {bg_custom}")

    # Optional rail fields default to 0, and axe_traps y=0 uses is not None rather than `or 124`.
    rail_only = {"screen_count": 1, "rails": [{}], "spike_blocks": [{"rail_index": 0}],
                 "float_platforms": [{"mode": "RAIL", "rail_index": 0}]}
    rail_oam = snes_budget.measure_level_oam(rail_only, 400)
    expect(rail_oam["max_oam"] >= 4, f"optional rail OAM failed: {rail_oam}")

    axe_y0 = snes_budget.measure_level_oam(
        {"screen_count": 1, "coins": [{"x": 100, "y": 124}],
         "axe_traps": [{"pillar_x": 100, "y": 0}]},
        400,
    )
    axe_default = snes_budget.measure_level_oam(
        {"screen_count": 1, "coins": [{"x": 100, "y": 124}],
         "axe_traps": [{"pillar_x": 100}]},
        400,
    )
    expect(axe_y0["max_line_sprites"] == 8 and axe_default["max_line_sprites"] == 9,
           f"axe_traps y=0 fell back to 124: y0={axe_y0}, default={axe_default}")


def test_real_repository_passes() -> None:
    manifest = tomllib.loads((ROOT / "levels/campaigns/main.toml").read_text(encoding="utf-8"))
    expected_levels = len(manifest["levels"]) + len(list((ROOT / "levels/labs").glob("*.toml")))
    report = snes_budget.audit_repository(ROOT)
    expect(not report["violations"], f"repo failed SNES check: {report['violations']}")
    expect(len(report["levels"]) == expected_levels,
           f"expected {expected_levels} levels, got {len(report['levels'])}")
    expect(report["wram"]["total_budget"] <= snes_budget.SNES_WRAM_LIMIT, "WRAM > 128 KiB")
    expect(report["audio"]["total_voices"] <= snes_budget.SNES_DSP_VOICES, "voices > 8")


def main() -> int:
    test_png_filters_and_color_types()
    test_tile_dedup_and_semi_alpha()
    test_subpalette_packing()
    test_qoa_brr_and_aram_overflow()
    test_level_asset_and_oam_edge_cases()
    test_real_repository_passes()
    for failure in FAILURES:
        print(f"snes_budget_test: {failure}", file=sys.stderr)
    if FAILURES:
        return 1
    print("snes_budget_test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
