#!/usr/bin/env python3
"""Audit Super Mango assets, memory budgets, and levels against 1990 SNES limits.

Pure Python 3 standard library (no Pillow or third-party packages required), so it
runs identically on developer machines and CI runners.

Enforced ceilings (`--check` / `make snes-budget SNES_CHECK=1`):
  - WRAM budgets parsed from C (`GameState` + `LevelDef` + `s_events`) <= 128 KiB
  - S-DSP voices parsed from C (`EFFECT_VOICES` + 1 music stream) <= 8
  - Cartridge ROM: raw playable assets and deduped 4bpp tiles <= 512 KiB
  - Per-level CGRAM: 0 semi-transparent pixels, <= 256 RGB555 colors,
    <= 15 colors per asset sheet, <= 8 BG + <= 8 OBJ 15-color subpalettes
  - Per-level 4bpp VRAM: OBJ unique shape tiles <= 16 KiB;
    BG + OBJ unique 8x8 tiles + 12 KiB Mode 1 tilemaps <= 64 KiB
  - Per-level OAM (static terrain & intact bridges on BG1):
    <= 128 sprites and <= 32 sprites/scanline at 400 px logical canvas,
    and <= 272 sprite px/scanline at SNES 256 px viewport width
  - Per-level SPC700 ARAM: 8 gameplay SFX + level music in SNES BRR
    plus 6 KiB driver/echo allowance <= 64 KiB
"""

from __future__ import annotations

import argparse
import json
import re
import struct
import sys
import tomllib
import zlib
from pathlib import Path

from validate_levels import active_asset_paths, loaded_music_path

ROOT = Path(__file__).resolve().parents[1]
KIB = 1024

# ── 1990 SNES hardware ceilings ──────────────────────────────────────────────

SNES_ROM_LIMIT = 512 * KIB        # 4 Mbit LoROM (e.g. Super Mario World)
SNES_WRAM_LIMIT = 128 * KIB       # 128 KiB main CPU work RAM
SNES_VRAM_LIMIT = 64 * KIB        # 64 KiB PPU video RAM
SNES_OBJ_VRAM_LIMIT = 16 * KIB    # 16 KiB OBJ character window (256-tile x 2 banks)
SNES_MODE1_TILEMAP_BYTES = 12 * KIB  # BG1 + BG2 (4 KiB each) + BG3 (4 KiB)
SNES_CGRAM_COLORS = 256
SNES_SUBPALETTE_COLORS = 15       # 16 minus transparent index 0
SNES_BG_SUBPALETTES = 8
SNES_OBJ_SUBPALETTES = 8
SNES_OAM_SPRITES = 128
SNES_OAM_LINE_SPRITES = 32
SNES_OAM_LINE_PIXELS = 272        # 34 x 8 px sprite slivers per scanline
SNES_DSP_VOICES = 8
SNES_ARAM_LIMIT = 64 * KIB        # 64 KiB SPC700 audio RAM
SNES_ARAM_DRIVER_RESERVE = 6 * KIB  # SPC700 driver code + echo ring buffer

DEFAULT_FLOOR_TILE = "assets/sprites/levels/grass_tileset.png"
DEFAULT_PLATFORM_TILE = "assets/sprites/levels/grass_platform.png"
DEFAULT_FOREGROUND_LAYER = "assets/sprites/foregrounds/water.png"
DEFAULT_PARALLAX_LAYERS = [
    "assets/sprites/backgrounds/sky_blue.png",
    "assets/sprites/backgrounds/clouds_bg.png",
    "assets/sprites/backgrounds/glacial_mountains.png",
    "assets/sprites/backgrounds/clouds_mg_3.png",
    "assets/sprites/backgrounds/clouds_mg_2.png",
    "assets/sprites/backgrounds/clouds_lonely.png",
    "assets/sprites/backgrounds/clouds_mg_1.png",
]
STATIC_BG_PROPS = {
    "rails": "assets/sprites/surfaces/rail.png",
    "ladders": "assets/sprites/surfaces/ladder.png",
    "ropes": "assets/sprites/surfaces/rope.png",
    "spike_rows": "assets/sprites/hazards/spike.png",
    "spike_platforms": "assets/sprites/hazards/spike_platform.png",
}
DYNAMIC_SPRITE_KEYS = {
    "spiders": "assets/sprites/entities/spider.png",
    "jumping_spiders": "assets/sprites/entities/jumping_spider.png",
    "birds": "assets/sprites/entities/bird.png",
    "faster_birds": "assets/sprites/entities/faster_bird.png",
    "fish": "assets/sprites/entities/fish.png",
    "faster_fish": "assets/sprites/entities/faster_fish.png",
    "coins": "assets/sprites/collectibles/coin.png",
    "star_yellows": "assets/sprites/collectibles/star_yellow.png",
    "star_greens": "assets/sprites/collectibles/star_green.png",
    "star_reds": "assets/sprites/collectibles/star_red.png",
    "axe_traps": "assets/sprites/hazards/axe_trap.png",
    "circular_saws": "assets/sprites/hazards/circular_saw.png",
    "spike_blocks": "assets/sprites/hazards/spike_block.png",
    "blue_flames": "assets/sprites/hazards/blue_flame.png",
    "fire_flames": "assets/sprites/hazards/fire_flame.png",
    "float_platforms": "assets/sprites/surfaces/float_platform.png",
    "bridges": "assets/sprites/surfaces/bridge.png",
    "bouncepads_small": "assets/sprites/surfaces/bouncepad_small.png",
    "bouncepads_medium": "assets/sprites/surfaces/bouncepad_medium.png",
    "bouncepads_high": "assets/sprites/surfaces/bouncepad_high.png",
}
GAMEPLAY_SFX_PATHS = [
    "assets/sounds/surfaces/bouncepad.qoa",
    "assets/sounds/hazards/axe_trap.qoa",
    "assets/sounds/entities/bird.qoa",
    "assets/sounds/entities/spider.qoa",
    "assets/sounds/entities/fish.qoa",
    "assets/sounds/player/player_jump.qoa",
    "assets/sounds/collectibles/coin.qoa",
    "assets/sounds/player/player_hit.qoa",
]


# ── Pure-stdlib PNG decoder ──────────────────────────────────────────────────

def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def _unfilter_scanlines(raw: bytes, width: int, height: int,
                        channels: int, bit_depth: int) -> list[bytes]:
    bits_per_pixel = channels * bit_depth
    row_bytes = (width * bits_per_pixel + 7) // 8
    filter_bpp = max(1, (bits_per_pixel + 7) // 8)
    stride = row_bytes + 1
    if len(raw) < stride * height:
        raise ValueError(f"truncated PNG IDAT data: expected {stride * height}, got {len(raw)}")

    rows: list[bytes] = []
    prev = bytes(row_bytes)
    mv = memoryview(raw)
    for y in range(height):
        start = y * stride
        ftype = raw[start]
        scan = mv[start + 1:start + stride]
        if ftype == 0:
            out = bytes(scan)
        elif ftype == 1:
            cur = bytearray(scan)
            for i in range(filter_bpp, row_bytes):
                cur[i] = (cur[i] + cur[i - filter_bpp]) & 0xFF
            out = bytes(cur)
        elif ftype == 2:
            cur = bytearray(scan)
            for i in range(row_bytes):
                cur[i] = (cur[i] + prev[i]) & 0xFF
            out = bytes(cur)
        elif ftype == 3:
            cur = bytearray(scan)
            for i in range(filter_bpp):
                cur[i] = (cur[i] + (prev[i] >> 1)) & 0xFF
            for i in range(filter_bpp, row_bytes):
                cur[i] = (cur[i] + ((cur[i - filter_bpp] + prev[i]) >> 1)) & 0xFF
            out = bytes(cur)
        elif ftype == 4:
            cur = bytearray(scan)
            for i in range(filter_bpp):
                cur[i] = (cur[i] + prev[i]) & 0xFF
            for i in range(filter_bpp, row_bytes):
                a = cur[i - filter_bpp]
                b = prev[i]
                c = prev[i - filter_bpp]
                p = a + b - c
                pa = p - a if p >= a else a - p
                pb = p - b if p >= b else b - p
                pc = p - c if p >= c else c - p
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                cur[i] = (cur[i] + pr) & 0xFF
            out = bytes(cur)
        else:
            raise ValueError(f"unsupported PNG scanline filter {ftype}")
        rows.append(out)
        prev = out
    return rows


def _decode_indexed_pixels(rows: list[bytes], width: int, bit_depth: int,
                           plte: bytes, trns: bytes) -> list[tuple[int, int, int, int]]:
    n_pal = len(plte) // 3
    trns_len = len(trns)
    pal = [
        (plte[i * 3], plte[i * 3 + 1], plte[i * 3 + 2], trns[i] if i < trns_len else 255)
        for i in range(n_pal)
    ]
    if bit_depth == 8:
        try:
            return [pal[b] for row in rows for b in row[:width]]
        except IndexError as exc:
            raise ValueError("PNG palette index out of range") from exc
    if bit_depth == 4:
        lut = [
            (pal[b >> 4], pal[b & 15]) if (b >> 4) < n_pal and (b & 15) < n_pal else None
            for b in range(256)
        ]
        pixels: list[tuple[int, int, int, int]] = []
        full = width // 2
        odd = width & 1
        for row in rows:
            for i in range(full):
                pair = lut[row[i]]
                if pair is None:
                    raise ValueError("PNG palette index out of range")
                pixels.append(pair[0])
                pixels.append(pair[1])
            if odd:
                idx = row[full] >> 4
                if idx >= n_pal:
                    raise ValueError("PNG palette index out of range")
                pixels.append(pal[idx])
        return pixels
    if bit_depth == 2:
        lut2 = [
            (pal[(b >> 6) & 3], pal[(b >> 4) & 3], pal[(b >> 2) & 3], pal[b & 3])
            if ((b >> 6) & 3) < n_pal and ((b >> 4) & 3) < n_pal and ((b >> 2) & 3) < n_pal and (b & 3) < n_pal
            else None
            for b in range(256)
        ]
        pixels = []
        full = width // 4
        rem = width & 3
        for row in rows:
            for i in range(full):
                quad = lut2[row[i]]
                if quad is None:
                    raise ValueError("PNG palette index out of range")
                pixels.extend(quad)
            if rem:
                b = row[full]
                for k in range(rem):
                    idx = (b >> (6 - 2 * k)) & 3
                    if idx >= n_pal:
                        raise ValueError("PNG palette index out of range")
                    pixels.append(pal[idx])
        return pixels
    # bit_depth == 1
    if n_pal >= 2:
        p0, p1 = pal[0], pal[1]
        lut1 = [tuple(p1 if (b >> (7 - k)) & 1 else p0 for k in range(8)) for b in range(256)]
    else:
        lut1 = [
            tuple(pal[(b >> (7 - k)) & 1] for k in range(8))
            if (b == 0 and n_pal >= 1) else None
            for b in range(256)
        ]
    pixels = []
    full = width // 8
    rem = width & 7
    for row in rows:
        for i in range(full):
            octuple = lut1[row[i]]
            if octuple is None:
                raise ValueError("PNG palette index out of range")
            pixels.extend(octuple)
        if rem:
            b = row[full]
            for k in range(rem):
                idx = (b >> (7 - k)) & 1
                if idx >= n_pal:
                    raise ValueError("PNG palette index out of range")
                pixels.append(pal[idx])
    return pixels


def decode_png_bytes(data: bytes) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    """Decode a non-interlaced PNG to (width, height, list of (r, g, b, a))."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")

    pos = 8
    data_len = len(data)
    ihdr: tuple[int, int, int, int, int, int, int] | None = None
    plte = b""
    trns = b""
    idat_parts: list[bytes] = []
    saw_iend = False

    while pos + 8 <= data_len:
        length, ctype = struct.unpack_from(">I4s", data, pos)
        pos += 8
        if pos + length + 4 > data_len:
            raise ValueError("truncated PNG chunk")
        chunk = data[pos:pos + length]
        pos += length + 4  # skip chunk payload + CRC

        if ctype == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", chunk)
        elif ctype == b"PLTE":
            plte = chunk
        elif ctype == b"tRNS":
            trns = chunk
        elif ctype == b"IDAT":
            idat_parts.append(chunk)
        elif ctype == b"IEND":
            saw_iend = True
            break

    if ihdr is None or not saw_iend:
        raise ValueError("missing PNG IHDR or IEND chunk")

    width, height, bit_depth, color_type, comp, filt, interlace = ihdr
    if comp != 0 or filt != 0 or interlace != 0:
        raise ValueError(f"unsupported PNG flags (comp={comp}, filt={filt}, interlace={interlace})")

    channels_by_type = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in channels_by_type:
        raise ValueError(f"unsupported PNG color type {color_type}")
    if bit_depth != 8 and not (color_type in (0, 3) and bit_depth in (1, 2, 4)):
        raise ValueError(f"unsupported PNG bit depth {bit_depth} for color type {color_type}")

    channels = channels_by_type[color_type]
    raw = zlib.decompress(b"".join(idat_parts))
    rows = _unfilter_scanlines(raw, width, height, channels, bit_depth)

    if color_type == 3:
        return width, height, _decode_indexed_pixels(rows, width, bit_depth, plte, trns)
    pixels: list[tuple[int, int, int, int]] = []
    if color_type == 6:
        for row in rows:
            for x in range(0, width * 4, 4):
                pixels.append((row[x], row[x + 1], row[x + 2], row[x + 3]))
    elif color_type == 2:
        key = struct.unpack(">HHH", trns[:6]) if len(trns) >= 6 else None
        for row in rows:
            for x in range(0, width * 3, 3):
                r, g, b = row[x], row[x + 1], row[x + 2]
                a = 0 if key == (r, g, b) else 255
                pixels.append((r, g, b, a))
    elif color_type == 4:
        for row in rows:
            for x in range(0, width * 2, 2):
                g, a = row[x], row[x + 1]
                pixels.append((g, g, g, a))
    else:
        mask = (1 << bit_depth) - 1
        per_byte = 8 // bit_depth
        max_val = (1 << bit_depth) - 1
        gray_key = struct.unpack(">H", trns[:2])[0] if len(trns) >= 2 else None
        for row in rows:
            for x in range(width):
                byte_val = row[x // per_byte]
                shift = 8 - bit_depth * ((x % per_byte) + 1)
                idx = (byte_val >> shift) & mask
                g = round(idx * 255 / max_val)
                a = 0 if gray_key == idx else 255
                pixels.append((g, g, g, a))
    return width, height, pixels


def decode_png(path: Path) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    return decode_png_bytes(path.read_bytes())


# ── Sprite, tile, and palette analysis ───────────────────────────────────────

def canonical_8x8_tile(grid: list[list[object]]) -> tuple[tuple[object, ...], ...]:
    """Return canonical representation invariant under H and V hardware flips."""
    t0 = tuple(tuple(row) for row in grid)
    th = tuple(tuple(reversed(row)) for row in grid)
    tv = tuple(reversed(t0))
    thv = tuple(reversed(th))
    return min(t0, th, tv, thv)


def analyze_png(path: Path) -> dict:
    """Measure SNES PPU properties (RGB555 colors, alpha, 8x8 tiles, shape)."""
    w, h, pixels = decode_png(path)
    semi_alpha = 0
    rgb555_colors: set[tuple[int, int, int]] = set()
    color_pack_cache: dict[tuple[int, int, int], int] = {}
    shape_map: dict[tuple[int, int, int], int] = {}
    n_px = len(pixels)
    shape_idx = [0] * n_px
    rgb555_grid = [-1] * n_px

    for i, (r, g, b, a) in enumerate(pixels):
        if a == 0:
            continue
        if a < 255:
            semi_alpha += 1
        rgb = (r, g, b)
        packed = color_pack_cache.get(rgb)
        if packed is None:
            c555 = (r >> 3, g >> 3, b >> 3)
            rgb555_colors.add(c555)
            packed = (c555[0] << 10) | (c555[1] << 5) | c555[2]
            color_pack_cache[rgb] = packed
        rgb555_grid[i] = packed
        sid = shape_map.get(rgb)
        if sid is None:
            sid = len(shape_map) + 1
            shape_map[rgb] = sid
        shape_idx[i] = sid

    color_tiles: set[tuple[tuple[object, ...], ...]] = set()
    shape_tiles: set[tuple[tuple[object, ...], ...]] = set()
    pad_c = (-1,)
    pad_s = (0,)
    for ty in range(0, h, 8):
        full_y = ty + 8 <= h
        for tx in range(0, w, 8):
            full_x = tx + 8 <= w
            if full_x and full_y:
                base = ty * w + tx
                s_t0 = tuple(tuple(shape_idx[base + dy * w:base + dy * w + 8]) for dy in range(8))
                if not any(any(row) for row in s_t0):
                    continue
                c_t0 = tuple(tuple(rgb555_grid[base + dy * w:base + dy * w + 8]) for dy in range(8))
            else:
                cw = w - tx if tx + 8 > w else 8
                pad_n = 8 - cw
                c_list = []
                s_list = []
                has_vis = False
                for dy in range(8):
                    ry = ty + dy
                    if ry < h:
                        start = ry * w + tx
                        sr = tuple(shape_idx[start:start + cw]) + pad_s * pad_n
                        if not has_vis and any(sr):
                            has_vis = True
                        cr = tuple(rgb555_grid[start:start + cw]) + pad_c * pad_n
                    else:
                        cr = pad_c * 8
                        sr = pad_s * 8
                    c_list.append(cr)
                    s_list.append(sr)
                if not has_vis:
                    continue
                c_t0 = tuple(c_list)
                s_t0 = tuple(s_list)
            c_th = tuple(row[::-1] for row in c_t0)
            color_tiles.add(min(c_t0, c_th, c_t0[::-1], c_th[::-1]))
            s_th = tuple(row[::-1] for row in s_t0)
            shape_tiles.add(min(s_t0, s_th, s_t0[::-1], s_th[::-1]))

    return {
        "width": w,
        "height": h,
        "semi_alpha": semi_alpha,
        "rgb555_colors": rgb555_colors,
        "color_tiles": color_tiles,
        "shape_tiles": shape_tiles,
        "shape_sig": (w, h, tuple(shape_idx)),
    }


def pack_subpalettes(named_colors: list[tuple[str, set[tuple[int, int, int]]]],
                    max_colors: int = SNES_SUBPALETTE_COLORS) -> tuple[list[tuple[set, list[str]]], list[str]]:
    """Pack per-sheet color sets into 15-color SNES CGRAM subpalettes."""
    bins: list[tuple[set[tuple[int, int, int]], list[str]]] = []
    oversized: list[str] = []
    for name, cols in sorted(named_colors, key=lambda item: (-len(item[1]), item[0])):
        if len(cols) > max_colors:
            oversized.append(f"{name} ({len(cols)} > {max_colors} colors)")
            continue
        best: tuple[int, int] | None = None
        for idx, (bcols, _) in enumerate(bins):
            merged = bcols | cols
            if len(merged) <= max_colors:
                added = len(merged) - len(bcols)
                if best is None or added < best[0]:
                    best = (added, idx)
        if best is not None:
            idx = best[1]
            bins[idx][0].update(cols)
            bins[idx][1].append(name)
        else:
            bins.append((set(cols), [name]))
    return bins, oversized


# ── QOA & BRR audio helpers ──────────────────────────────────────────────────

def read_qoa_info(path: Path) -> dict:
    """Parse QOA header to extract sample count, sample rate, and BRR size."""
    data = path.read_bytes()
    if len(data) < 16 or data[:4] != b"qoaf":
        raise ValueError(f"{path}: invalid QOA header")
    total_samples = struct.unpack(">I", data[4:8])[0]
    channels = data[8]
    sample_rate = (data[9] << 16) | (data[10] << 8) | data[11]
    brr_bytes = ((total_samples + 15) // 16) * 9
    return {
        "disk_bytes": len(data),
        "samples": total_samples,
        "channels": channels,
        "sample_rate": sample_rate,
        "duration_s": (total_samples / sample_rate) if sample_rate else 0.0,
        "brr_bytes": brr_bytes,
    }


# ── C compile-time budget parser ─────────────────────────────────────────────

def _eval_int_expr(expr: str) -> int:
    expr = expr.strip().strip("()")
    if "*" in expr:
        prod = 1
        for part in expr.split("*"):
            prod *= int(part.strip(), 0)
        return prod
    return int(expr, 0)


def read_c_budget_macros(root: Path = ROOT) -> dict[str, int]:
    """Read compile-time WRAM and audio voice constants from C sources."""
    specs = [
        ("src/game.h", "GAME_STATE_SIZE_BUDGET"),
        ("src/levels/level.h", "LEVEL_DEF_SIZE_BUDGET"),
        ("src/input/input_backend.c", "INPUT_QUEUE_SIZE_BUDGET"),
        ("src/shared/audio.c", "EFFECT_VOICES"),
        ("src/game_constants.h", "GAME_W"),
        ("src/game_constants.h", "GAME_H"),
        ("src/game_constants.h", "TARGET_FPS"),
    ]
    out: dict[str, int] = {}
    for rel, name in specs:
        text = (root / rel).read_text(encoding="utf-8")
        match = re.search(rf"^\s*#\s*define\s+{name}\s+([^\n/]+)", text, re.M)
        if not match:
            raise ValueError(f"missing `#define {name}` in {rel}")
        out[name] = _eval_int_expr(match.group(1))
    return out


# ── Per-level audit ──────────────────────────────────────────────────────────

def level_asset_lists(data: dict) -> tuple[list[str], list[str]]:
    """Return (bg_tile_paths, obj_sprite_paths) used by a parsed level TOML."""
    bg_paths: list[str] = []
    if data.get("background_layers"):
        bg_paths.extend(
            layer["path"] for layer in data["background_layers"] if layer.get("path")
        )
    else:
        bg_paths.extend(DEFAULT_PARALLAX_LAYERS)
    fg_paths = [
        layer["path"] for layer in data.get("foreground_layers", []) if layer.get("path")
    ]
    if fg_paths:
        bg_paths.extend(fg_paths)
    else:
        bg_paths.append(DEFAULT_FOREGROUND_LAYER)
    for layer in data.get("fog_layers", []):
        if layer.get("path"):
            bg_paths.append(layer["path"])

    bg_paths.append(data.get("floor_tile_path") or DEFAULT_FLOOR_TILE)
    for plat in data.get("platforms", []):
        bg_paths.append(plat.get("tile_path") or DEFAULT_PLATFORM_TILE)
    for key, sprite_path in STATIC_BG_PROPS.items():
        if data.get(key):
            bg_paths.append(sprite_path)
    for vine in data.get("vines", []):
        vt = vine.get("vine_type", 0)
        bg_paths.append("assets/sprites/surfaces/vine_brown.png" if vt == 1
                        else "assets/sprites/surfaces/vine_green.png")

    obj_paths = [
        "assets/sprites/player/player.png",
        "assets/sprites/collectibles/last_star.png",
        "assets/sprites/screens/hud_coins.png",
    ]
    for key, sprite_path in DYNAMIC_SPRITE_KEYS.items():
        if data.get(key):
            obj_paths.append(sprite_path)

    return list(dict.fromkeys(bg_paths)), list(dict.fromkeys(obj_paths))


def measure_level_oam(data: dict, vp_w: int, game_w: int = 400) -> dict[str, int]:
    """Compute worst-case OAM sprites and scanline load across camera X positions."""
    screens = data.get("screen_count", 0) or 4
    world_w = screens * game_w

    objs: list[tuple[float, float, float, float, int, int]] = []
    for key, h, oam, sw in [
        ("spiders", 16, 2, 32), ("jumping_spiders", 16, 2, 32),
        ("birds", 16, 1, 16), ("faster_birds", 16, 1, 16),
        ("fish", 32, 2, 16), ("faster_fish", 32, 2, 16),
        ("coins", 16, 1, 16), ("star_yellows", 16, 1, 16),
        ("star_greens", 16, 1, 16), ("star_reds", 16, 1, 16),
        ("circular_saws", 32, 1, 32), ("blue_flames", 16, 1, 16),
        ("fire_flames", 16, 1, 16),
    ]:
        for ent in data.get(key, []):
            x = float(ent.get("x", 0))
            y = float(ent.get("y", ent.get("base_y", 220)))
            x0 = float(ent.get("patrol_x0", x))
            x1 = float(ent.get("patrol_x1", x))
            objs.append((min(x, x0), max(x, x1), y, h, oam, sw))

    last_star = data.get("last_star", {})
    objs.append((float(last_star.get("x", 145.0)), float(last_star.get("x", 145.0)),
                 float(last_star.get("y", 167.0)), 16, 1, 16))

    for trap in data.get("axe_traps", []):
        x = float(trap.get("pillar_x", 0))
        raw_y = trap.get("y")
        y = float(raw_y if raw_y is not None else 124)
        objs.append((x - 32, x + 64, y - 48, 96, 4, 48))

    rails = data.get("rails", [])
    for sb in data.get("spike_blocks", []):
        ri = sb.get("rail_index", 0)
        if 0 <= ri < len(rails):
            r = rails[ri]
            rx = float(r.get("x", 0))
            ry = float(r.get("y", 0))
            rw = float(r.get("w", 0))
            rh = float(r.get("h", 0))
            objs.append((rx, rx + rw * 16, ry, max(32, rh * 16), 1, 32))

    for fp in data.get("float_platforms", []):
        mode = fp.get("mode", "STATIC")
        tc = int(fp.get("tile_count", 3))
        if mode == "RAIL":
            ri = fp.get("rail_index", 0)
            if 0 <= ri < len(rails):
                r = rails[ri]
                rx = float(r.get("x", 0))
                ry = float(r.get("y", 0))
                rw = float(r.get("w", 0))
                rh = float(r.get("h", 0))
                objs.append((rx, rx + rw * 16, ry, max(16, rh * 16), tc, tc * 16))
        elif mode == "CRUMBLE":
            x, y = float(fp.get("x", 0)), float(fp.get("y", 150))
            objs.append((x, x + tc * 16, y, 16, tc, tc * 16))

    for key in ("bouncepads_small", "bouncepads_medium", "bouncepads_high"):
        for bp in data.get(key, []):
            x = float(bp.get("x", 0))
            objs.append((x, x + 16, 234, 32, 2, 16))

    max_oam = 0
    max_line_sprites = 0
    max_line_px = 0
    for cam_x in range(0, max(1, world_w - vp_w + 1), 8):
        vis = [o for o in objs if o[1] + 32 >= cam_x and o[0] <= cam_x + vp_w]
        # Add player (2 OAM) + ghost (2 OAM)
        max_oam = max(max_oam, sum(v[4] for v in vis) + 4)
        for sy in range(0, 300, 4):
            lc = 4
            lpx = 48
            for _, _, y, h, oam, sw in vis:
                if y <= sy < y + h:
                    lc += oam
                    lpx += sw
            max_line_sprites = max(max_line_sprites, lc)
            max_line_px = max(max_line_px, lpx)

    return {
        "max_oam": max_oam,
        "max_line_sprites": max_line_sprites,
        "max_line_px": max_line_px,
    }


def audit_repository(root: Path = ROOT, level_paths: list[Path] | None = None) -> dict:
    """Run full SNES hardware audit across assets, C budgets, and levels."""
    macros = read_c_budget_macros(root)

    active_assets = active_asset_paths(root)
    raw_asset_bytes = sum(p.stat().st_size for p in active_assets)

    png_cache: dict[str, dict] = {}
    rom_shapes: dict[tuple, set] = {}
    semi_alpha_files: list[str] = []

    for p in active_assets:
        if p.suffix.lower() != ".png":
            continue
        rel = p.relative_to(root).as_posix()
        info = analyze_png(p)
        png_cache[rel] = info
        if info["semi_alpha"] > 0:
            semi_alpha_files.append(f"{rel} ({info['semi_alpha']} semi-alpha px)")
        if info["shape_sig"] not in rom_shapes:
            rom_shapes[info["shape_sig"]] = info["shape_tiles"]

    rom_tile_count = sum(len(t) for t in rom_shapes.values())
    rom_tile_bytes = rom_tile_count * 32

    sfx_brr_bytes = sum(read_qoa_info(root / rel)["brr_bytes"] for rel in GAMEPLAY_SFX_PATHS)

    if level_paths is None:
        manifest = tomllib.loads((root / "levels/campaigns/main.toml").read_text(encoding="utf-8"))
        level_paths = [root / entry for entry in manifest["levels"]]
        level_paths.extend(sorted((root / "levels/labs").glob("*.toml")))

    levels_report: list[dict] = []
    violations: list[str] = []

    wram_budget_bytes = (
        macros["GAME_STATE_SIZE_BUDGET"]
        + macros["LEVEL_DEF_SIZE_BUDGET"]
        + macros["INPUT_QUEUE_SIZE_BUDGET"]
    )
    total_voices = macros["EFFECT_VOICES"] + 1

    if raw_asset_bytes > SNES_ROM_LIMIT:
        violations.append(f"raw playable assets {raw_asset_bytes} B > {SNES_ROM_LIMIT} B")
    if rom_tile_bytes > SNES_ROM_LIMIT:
        violations.append(f"ROM 4bpp tile data {rom_tile_bytes} B > {SNES_ROM_LIMIT} B")
    if semi_alpha_files:
        violations.append("semi-transparent pixels found: " + ", ".join(semi_alpha_files))
    if wram_budget_bytes > SNES_WRAM_LIMIT:
        violations.append(f"WRAM budget {wram_budget_bytes} B > {SNES_WRAM_LIMIT} B")
    if total_voices > SNES_DSP_VOICES:
        violations.append(f"audio voices {total_voices} ({macros['EFFECT_VOICES']}+1) > {SNES_DSP_VOICES}")

    for lvl_path in level_paths:
        rel_lvl = lvl_path.relative_to(root).as_posix()
        data = tomllib.loads(lvl_path.read_text(encoding="utf-8"))
        bg_paths, obj_paths = level_asset_lists(data)

        bg_tiles: set = set()
        bg_colors: set = set()
        bg_pal_input: list[tuple[str, set]] = []
        for rel in bg_paths:
            info = png_cache.get(rel) or analyze_png(root / rel)
            bg_tiles |= info["color_tiles"]
            bg_colors |= info["rgb555_colors"]
            bg_pal_input.append((Path(rel).name, info["rgb555_colors"]))

        obj_shapes: set = set()
        obj_tile_count = 0
        obj_colors: set = set()
        obj_pal_input: list[tuple[str, set]] = []
        for rel in obj_paths:
            info = png_cache.get(rel) or analyze_png(root / rel)
            if info["shape_sig"] not in obj_shapes:
                obj_shapes.add(info["shape_sig"])
                obj_tile_count += len(info["shape_tiles"])
            obj_colors |= info["rgb555_colors"]
            obj_pal_input.append((Path(rel).name, info["rgb555_colors"]))

        all_colors = bg_colors | obj_colors
        bg_bins, bg_over = pack_subpalettes(bg_pal_input)
        obj_bins, obj_over = pack_subpalettes(obj_pal_input)

        bg_vram = len(bg_tiles) * 32
        obj_vram = obj_tile_count * 32
        total_vram = bg_vram + obj_vram + SNES_MODE1_TILEMAP_BYTES

        oam_400 = measure_level_oam(data, 400, macros["GAME_W"])
        oam_256 = measure_level_oam(data, 256, macros["GAME_W"])

        music_rel = loaded_music_path(data.get("music_path", "")) if data.get("music_path") else ""
        music_brr = read_qoa_info(root / music_rel)["brr_bytes"] if music_rel else 0
        aram_bytes = sfx_brr_bytes + music_brr + SNES_ARAM_DRIVER_RESERVE

        lvl_entry = {
            "level": rel_lvl,
            "colors": len(all_colors),
            "bg_subpalettes": len(bg_bins),
            "obj_subpalettes": len(obj_bins),
            "bg_vram_bytes": bg_vram,
            "obj_vram_bytes": obj_vram,
            "total_vram_bytes": total_vram,
            "max_oam": oam_400["max_oam"],
            "max_line_sprites": oam_400["max_line_sprites"],
            "max_line_px_400": oam_400["max_line_px"],
            "max_line_px_256": oam_256["max_line_px"],
            "aram_bytes": aram_bytes,
        }
        levels_report.append(lvl_entry)

        if len(all_colors) > SNES_CGRAM_COLORS:
            violations.append(f"{rel_lvl}: {len(all_colors)} RGB555 colors > {SNES_CGRAM_COLORS}")
        if bg_over or len(bg_bins) > SNES_BG_SUBPALETTES:
            violations.append(f"{rel_lvl}: BG subpalettes {len(bg_bins)} > {SNES_BG_SUBPALETTES} ({bg_over})")
        if obj_over or len(obj_bins) > SNES_OBJ_SUBPALETTES:
            violations.append(f"{rel_lvl}: OBJ subpalettes {len(obj_bins)} > {SNES_OBJ_SUBPALETTES} ({obj_over})")
        if obj_vram > SNES_OBJ_VRAM_LIMIT:
            violations.append(f"{rel_lvl}: OBJ VRAM {obj_vram} B > {SNES_OBJ_VRAM_LIMIT} B")
        if total_vram > SNES_VRAM_LIMIT:
            violations.append(f"{rel_lvl}: total 4bpp VRAM {total_vram} B > {SNES_VRAM_LIMIT} B")
        if oam_400["max_oam"] > SNES_OAM_SPRITES:
            violations.append(f"{rel_lvl}: max OAM {oam_400['max_oam']} > {SNES_OAM_SPRITES}")
        if oam_400["max_line_sprites"] > SNES_OAM_LINE_SPRITES:
            violations.append(f"{rel_lvl}: scanline sprites {oam_400['max_line_sprites']} > {SNES_OAM_LINE_SPRITES}")
        if oam_256["max_line_px"] > SNES_OAM_LINE_PIXELS:
            violations.append(f"{rel_lvl}: 256 px scanline sprites {oam_256['max_line_px']} px > {SNES_OAM_LINE_PIXELS} px")
        if aram_bytes > SNES_ARAM_LIMIT:
            violations.append(f"{rel_lvl}: BRR ARAM {aram_bytes} B > {SNES_ARAM_LIMIT} B")

    return {
        "macros": macros,
        "rom": {
            "raw_asset_bytes": raw_asset_bytes,
            "rom_tile_count": rom_tile_count,
            "rom_tile_bytes": rom_tile_bytes,
            "limit_bytes": SNES_ROM_LIMIT,
        },
        "wram": {
            "game_state_budget": macros["GAME_STATE_SIZE_BUDGET"],
            "level_def_budget": macros["LEVEL_DEF_SIZE_BUDGET"],
            "input_queue_budget": macros["INPUT_QUEUE_SIZE_BUDGET"],
            "total_budget": wram_budget_bytes,
            "limit_bytes": SNES_WRAM_LIMIT,
        },
        "audio": {
            "effect_voices": macros["EFFECT_VOICES"],
            "total_voices": total_voices,
            "voice_limit": SNES_DSP_VOICES,
            "sfx_brr_bytes": sfx_brr_bytes,
            "aram_reserve_bytes": SNES_ARAM_DRIVER_RESERVE,
            "aram_limit_bytes": SNES_ARAM_LIMIT,
        },
        "levels": levels_report,
        "violations": violations,
    }


def format_report(report: dict) -> str:
    r = report["rom"]
    w = report["wram"]
    a = report["audio"]
    lines = [
        "snes-budget: global ceilings:",
        f"  ROM raw assets : {r['raw_asset_bytes'] / KIB:6.1f} / {r['limit_bytes'] // KIB} KiB"
        f"  (4bpp deduped tiles: {r['rom_tile_bytes'] / KIB:.1f} KiB, {r['rom_tile_count']} tiles)",
        f"  WRAM budgets   : {w['total_budget'] / KIB:6.1f} / {w['limit_bytes'] // KIB} KiB"
        f"  (GameState {w['game_state_budget'] // KIB} + LevelDef {w['level_def_budget'] // KIB}"
        f" + Input {w['input_queue_budget'] // KIB} KiB)",
        f"  S-DSP voices   : {a['total_voices']:6d} / {a['voice_limit']}   "
        f"  ({a['effect_voices']} SFX + 1 stream; 8 SFX BRR = {a['sfx_brr_bytes'] / KIB:.1f} KiB)",
        "",
        f"{'level':36} {'cols':>5} {'pals':>5} {'VRAM KiB':>9} {'OAM':>4} {'line':>5} {'px256':>6} {'ARAM KiB':>9}",
    ]
    for lv in report["levels"]:
        pals = f"{lv['bg_subpalettes']}+{lv['obj_subpalettes']}"
        lines.append(
            f"{lv['level']:36} {lv['colors']:5d} {pals:>5} "
            f"{lv['total_vram_bytes'] / KIB:9.1f} {lv['max_oam']:4d} "
            f"{lv['max_line_sprites']:5d} {lv['max_line_px_256']:6d} "
            f"{lv['aram_bytes'] / KIB:9.1f}"
        )
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="exit 1 if any SNES ceiling is exceeded")
    parser.add_argument("--json", type=Path, help="write full audit JSON to this path")
    parser.add_argument("--levels", nargs="*", type=Path, help="specific level TOMLs to audit")
    args = parser.parse_args(argv)

    level_paths = [(ROOT / p if not p.is_absolute() else p) for p in args.levels] if args.levels else None
    report = audit_repository(ROOT, level_paths)
    print(format_report(report))

    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.check:
        if report["violations"]:
            for v in report["violations"]:
                print(f"snes-budget: FAIL: {v}", file=sys.stderr)
            return 1
        print("snes-budget: ok (every level and C ceiling fits SNES limits)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
