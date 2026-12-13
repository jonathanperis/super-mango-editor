#!/usr/bin/env python3
"""Cross-file checks for the repository's levels.

`make validate-levels` first loads every level through the game's own C loader
and validator (tools/level_check.c), which owns the per-level rules: schema,
counts, geometry, rails, checkpoints and path shapes. This script adds only
what one level file cannot show on its own: referenced assets and next_phase
targets exist on disk, checked-in levels state format_version and screen_count,
the campaign manifest lists real levels in a linear chain, and C source asset
literals exist. If this fails in CI, a level is wrong. Fix the level, not the
validator.

validate_schema() stays as a type-shape mirror of serializer_schema.c for one
job: `make docs-drift` checks partial TOML snippets in the manual with it,
without a C compiler. Levels themselves never rely on it.
"""

from __future__ import annotations

import math
import re
import sys
from pathlib import Path

try:
    import tomllib
except ModuleNotFoundError:  # pragma: no cover - CI uses Python 3.11+
    sys.stderr.write("validate_levels: Python 3.11+ required for tomllib\n")
    sys.exit(2)


ROOT = Path(__file__).resolve().parents[1]
LEVEL_DIR = ROOT / "levels"
ASSET_DIR = ROOT / "assets"
CAMPAIGN_MANIFEST = LEVEL_DIR / "campaigns" / "main.toml"
CURRENT_FORMAT_VERSION = 1
CAMPAIGN_MANIFEST_VERSION = 1
CAMPAIGN_MANIFEST_FIELDS = {"format_version", "levels"}
# Mirrors CAMPAIGN_LEVEL_PATH_SIZE in src/levels/campaign_catalog.h: the game
# keeps each entry in a 256-byte C buffer, so 255 UTF-8 bytes plus the NUL.
CAMPAIGN_LEVEL_PATH_SIZE = 256
# Mirrors CAMPAIGN_MAX_LEVELS in the same header: the most levels one
# campaign may list.
CAMPAIGN_MAX_LEVELS = 128

COUNT_LIMITS = {
    "floor_gaps": "MAX_FLOOR_GAPS",
    "checkpoints": "MAX_CHECKPOINTS",
    "rails": "MAX_RAILS",
    "platforms": "MAX_PLATFORMS",
    "coins": "MAX_COINS",
    "star_yellows": "MAX_STAR_YELLOWS",
    "star_greens": "MAX_STAR_GREENS",
    "star_reds": "MAX_STAR_REDS",
    "spiders": "MAX_SPIDERS",
    "jumping_spiders": "MAX_JUMPING_SPIDERS",
    "birds": "MAX_BIRDS",
    "faster_birds": "MAX_FASTER_BIRDS",
    "fish": "MAX_FISH",
    "faster_fish": "MAX_FASTER_FISH",
    "axe_traps": "MAX_AXE_TRAPS",
    "circular_saws": "MAX_CIRCULAR_SAWS",
    "spike_rows": "MAX_SPIKE_ROWS",
    "spike_platforms": "MAX_SPIKE_PLATFORMS",
    "spike_blocks": "MAX_SPIKE_BLOCKS",
    "blue_flames": "MAX_BLUE_FLAMES",
    "fire_flames": "MAX_FIRE_FLAMES",
    "float_platforms": "MAX_FLOAT_PLATFORMS",
    "bridges": "MAX_BRIDGES",
    "bouncepads_small": "MAX_BOUNCEPADS_SMALL",
    "bouncepads_medium": "MAX_BOUNCEPADS_MEDIUM",
    "bouncepads_high": "MAX_BOUNCEPADS_HIGH",
    "vines": "MAX_VINES",
    "ladders": "MAX_LADDERS",
    "ropes": "MAX_ROPES",
    "background_layers": "MAX_BACKGROUND_LAYERS",
    "foreground_layers": "MAX_BACKGROUND_LAYERS",
    "fog_layers": "MAX_FOG_TEXTURES",
}

PATH_KEYS = {"music_path", "floor_tile_path", "tile_path", "path", "next_phase"}

ASSET_LITERAL_RE = re.compile(r'"(assets/[^"\n]+\.(?:png|qoa|wav|ttf))"')

# Mirrors rename_shipped_wav_loop() in src/shared/serializer_load.c:
# the ambient loops shipped as WAV before they became QOA, and the loader
# reads those three old names as the QOA files.  The shipped levels keep the
# old names on purpose (their bytes key players' ghosts and Continue points),
# so the checks follow the file the game actually loads.
SHIPPED_WAV_LOOPS = {
    f"assets/sounds/levels/{name}.wav": f"assets/sounds/levels/{name}.qoa"
    for name in ("water", "lava", "winds")
}


def loaded_music_path(value: str) -> str:
    """The music file the game loads for a level's music_path."""
    return SHIPPED_WAV_LOOPS.get(value, value)


# These schemas mirror serializer_schema.c for docs-drift's TOML snippet check
# (see the module docstring); levels are validated by the C loader.  Fields
# remain optional because the C loader supplies LevelDef defaults for absent
# values; present v1 values must still use the exact compatible TOML type.
#
# They are a second copy of facts the C schema table states, so
# tests/schema_parity_test.py compares every key, type, enum value, capacity
# and array limit here with `level-check --dump-schema`: a field added to
# the C table without its line here fails `make validate-levels`.

# Bytes a string value may occupy, including the final NUL: the size of the
# C char array it is copied into.  Keys not listed use the default.
# The largest finite C float (FLT_MAX in <float.h>).
FLT_MAX = 3.4028234663852886e38

STRING_CAPACITY_DEFAULT = 64
STRING_CAPACITIES = {"description": 4096, "generated_by": 128, "next_phase": 256}


def string_capacity(key: str) -> int:
    return STRING_CAPACITIES.get(key, STRING_CAPACITY_DEFAULT)


# Mirrors validate_physics_value in src/levels/level_validate.c and the caps
# in src/levels/level.h: a [physics] override is exactly -1 (keep the engine
# value) or a number from 0 to its cap.  The two top speeds stop at
# MAX_PLAYER_SPEED, 16 px per 1/60 s step, so the player cannot pass through
# a 16 px solid in one step (there is no substepping); the accelerations and
# frictions at MAX_PLAYER_ACCEL; the camera keys at MAX_LEVEL_MOTION.
PHYSICS_ENGINE_DEFAULT = -1.0
MAX_LEVEL_MOTION = 10000
MAX_PLAYER_SPEED = 16 * 60
MAX_PLAYER_ACCEL = MAX_LEVEL_MOTION
PHYSICS_MAX = {
    "walk_max_speed": MAX_PLAYER_SPEED,
    "run_max_speed": MAX_PLAYER_SPEED,
    "walk_ground_accel": MAX_PLAYER_ACCEL,
    "run_ground_accel": MAX_PLAYER_ACCEL,
    "ground_friction": MAX_PLAYER_ACCEL,
    "ground_counter_accel": MAX_PLAYER_ACCEL,
    "air_accel_walk": MAX_PLAYER_ACCEL,
    "air_accel_run": MAX_PLAYER_ACCEL,
    "air_friction": MAX_PLAYER_ACCEL,
    "cam_lookahead_vx_factor": MAX_LEVEL_MOTION,
    "cam_lookahead_max": MAX_LEVEL_MOTION,
}


def physics_errors(physics) -> list[str]:
    """The [physics] values the game would refuse (finite numbers only;
    the type check reports the rest)."""
    errors: list[str] = []
    if not isinstance(physics, dict):
        return errors
    for key, value in physics.items():
        cap = PHYSICS_MAX.get(key)
        if cap is None or not _is_finite_number(value):
            continue
        if value != PHYSICS_ENGINE_DEFAULT and not 0 <= value <= cap:
            errors.append(
                f"physics.{key} is {float(value):.2f} (must be -1 for the engine "
                f"default, or 0 to {cap})"
            )
    return errors


XY_FIELDS = {"x": "number", "y": "number"}
SCHEMA_TABLE_FIELDS = {
    "last_star": {**XY_FIELDS, "next_phase": "string"},
    "physics": {
        "walk_max_speed": "number",
        "run_max_speed": "number",
        "walk_ground_accel": "number",
        "run_ground_accel": "number",
        "ground_friction": "number",
        "ground_counter_accel": "number",
        "air_accel_walk": "number",
        "air_accel_run": "number",
        "air_friction": "number",
        "cam_lookahead_vx_factor": "number",
        "cam_lookahead_max": "number",
    },
}
SCHEMA_ARRAY_FIELDS = {
    "rails": {
        "layout": ("enum", ("RECT", "HORIZ")),
        "x": "integer", "y": "integer", "w": "integer", "h": "integer",
        "end_cap": "integer",
    },
    "platforms": {
        "x": "number", "tile_height": "integer", "tile_width": "integer",
        "tile_path": "string",
    },
    "coins": XY_FIELDS,
    "star_yellows": XY_FIELDS,
    "star_greens": XY_FIELDS,
    "star_reds": XY_FIELDS,
    "spiders": {
        "x": "number", "vx": "number", "patrol_x0": "number",
        "patrol_x1": "number", "frame_index": "integer",
    },
    "jumping_spiders": {
        "x": "number", "vx": "number", "patrol_x0": "number",
        "patrol_x1": "number",
    },
    "birds": {
        "x": "number", "base_y": "number", "vx": "number",
        "patrol_x0": "number", "patrol_x1": "number", "frame_index": "integer",
    },
    "faster_birds": {
        "x": "number", "base_y": "number", "vx": "number",
        "patrol_x0": "number", "patrol_x1": "number", "frame_index": "integer",
    },
    "fish": {
        "x": "number", "vx": "number", "patrol_x0": "number",
        "patrol_x1": "number",
    },
    "faster_fish": {
        "x": "number", "vx": "number", "patrol_x0": "number",
        "patrol_x1": "number",
    },
    "axe_traps": {
        "pillar_x": "number", "y": "number",
        "mode": ("enum", ("PENDULUM", "SPIN")),
    },
    "circular_saws": {
        "x": "number", "y": "number", "patrol_x0": "number",
        "patrol_x1": "number", "direction": "integer",
    },
    "spike_rows": {"x": "number", "count": "integer"},
    "spike_platforms": {
        "x": "number", "y": "number", "tile_count": "integer",
    },
    "spike_blocks": {
        "rail_index": "integer", "t_offset": "number", "speed": "number",
    },
    "blue_flames": {"x": "number"},
    "fire_flames": {"x": "number"},
    "float_platforms": {
        "mode": ("enum", ("STATIC", "CRUMBLE", "RAIL")),
        "x": "number", "y": "number", "tile_count": "integer",
        "rail_index": "integer", "t_offset": "number", "speed": "number",
    },
    "bridges": {
        "x": "number", "y": "number", "brick_count": "integer",
    },
    "bouncepads_small": {
        "x": "number", "launch_vy": "number",
        "pad_type": ("enum", ("GREEN", "WOOD", "RED")),
    },
    "bouncepads_medium": {
        "x": "number", "launch_vy": "number",
        "pad_type": ("enum", ("GREEN", "WOOD", "RED")),
    },
    "bouncepads_high": {
        "x": "number", "launch_vy": "number",
        "pad_type": ("enum", ("GREEN", "WOOD", "RED")),
    },
    "vines": {
        "x": "number", "y": "number", "tile_count": "integer",
        "vine_type": "integer",
    },
    "ladders": {"x": "number", "y": "number", "tile_count": "integer"},
    "ropes": {"x": "number", "y": "number", "tile_count": "integer"},
    "checkpoints": XY_FIELDS,
    "background_layers": {"path": "string", "speed": "number"},
    "foreground_layers": {"path": "string", "speed": "number"},
    "fog_layers": {"path": "string", "speed": "number"},
}
REQUIRED_ARRAY_FIELDS = {
    "checkpoints": {"x", "y"},
}
SCHEMA_SCALAR_FIELDS = {
    "format_version": "integer",
    "name": "string",
    "description": "string",
    "generated_by": "string",
    "screen_count": "integer",
    "player_start_x": "number",
    "player_start_y": "number",
    "music_path": "string",
    "music_volume": "integer",
    "floor_tile_path": "string",
    "initial_hearts": "integer",
    "initial_lives": "integer",
    "score_per_life": "integer",
    "coin_score": "integer",
}


def _schema_type(value) -> str:
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int):
        return "integer"
    if isinstance(value, float):
        return "float"
    if isinstance(value, str):
        return "string"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "table"
    return type(value).__name__


def _embedded_nul_errors(value, path: str = "root") -> list[str]:
    errors: list[str] = []

    if isinstance(value, dict):
        for key, child in value.items():
            if isinstance(key, str) and "\x00" in key:
                errors.append(f"{path}: key {key!r} contains an embedded NUL")
                child_path = f"{path}[key]"
            else:
                child_path = f"{path}.{key}"
            errors.extend(_embedded_nul_errors(child, child_path))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            errors.extend(_embedded_nul_errors(child, f"{path}[{index}]"))
    elif isinstance(value, str) and "\x00" in value:
        errors.append(f"{path}: string value contains an embedded NUL")

    return errors


def _is_finite_number(value) -> bool:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return False
    try:
        numeric = float(value)
        # The C loader refuses fabs(v) > FLT_MAX before narrowing to float
        # (serializer_schema.c). Rounding to a C float first, as this used
        # to, accepts a double slightly above FLT_MAX that rounds down to
        # it, which the game then rejects.
        return math.isfinite(numeric) and abs(numeric) <= FLT_MAX
    except (OverflowError, ValueError):
        return False


def _validate_schema_value(value, expected, path: str) -> list[str]:
    if expected == "integer":
        if isinstance(value, bool) or not isinstance(value, int):
            return [f"{path} has type {_schema_type(value)}, expected integer"]
        if value < -(2**31) or value > (2**31 - 1):
            return [f"{path} integer is outside C int range"]
        return []
    if expected == "number":
        if not _is_finite_number(value):
            return [f"{path} must be a finite number"]
        return []
    if expected == "string":
        if not isinstance(value, str):
            return [f"{path} has type {_schema_type(value)}, expected string"]
        key = path.rsplit(".", 1)[-1]
        capacity = string_capacity(key)
        if len(value.encode("utf-8")) >= capacity:
            return [f"{path} exceeds its {capacity - 1}-byte storage"]
        return []

    enum_values = expected[1]
    if not isinstance(value, str):
        return [f"{path} has type {_schema_type(value)}, expected enum string"]
    if value not in enum_values:
        return [f"{path} has unknown enum value {value!r}"]
    return []


def validate_schema(
    data: dict,
    *,
    require_explicit_version: bool = False,
    constants: dict[str, int] | None = None,
) -> list[str]:
    """Validate explicit v1 TOML shape before LevelDef normalization.

    Missing format_version is accepted only when callers request legacy
    compatibility. Checked-in level validation passes require_explicit_version.
    """
    errors: list[str] = []
    if not isinstance(data, dict):
        return [f"root has type {_schema_type(data)}, expected table"]

    nul_errors = _embedded_nul_errors(data)
    if nul_errors:
        return nul_errors

    if "format_version" not in data:
        if require_explicit_version:
            errors.append("format_version must be explicit integer 1")
        # Legacy readers accept fractional integers, but never unsafe casts.
        def check_legacy(value, expected, path):
            if expected == "integer" and isinstance(value, (int, float)) and not isinstance(value, bool):
                if not math.isfinite(value) or not -(2**31) <= math.trunc(value) <= 2**31 - 1:
                    errors.append(f"{path} is outside C int range")
            elif expected == "number" and isinstance(value, (int, float)):
                if not _is_finite_number(value):
                    errors.append(f"{path} must be finite")
            elif expected == "string" and isinstance(value, str):
                errors.extend(_validate_schema_value(value, expected, path))
        for key, value in data.items():
            if key in SCHEMA_SCALAR_FIELDS:
                check_legacy(value, SCHEMA_SCALAR_FIELDS[key], key)
            elif key in SCHEMA_TABLE_FIELDS or key in SCHEMA_ARRAY_FIELDS:
                fields = SCHEMA_TABLE_FIELDS[key] if key in SCHEMA_TABLE_FIELDS else SCHEMA_ARRAY_FIELDS[key]
                items = [value] if key in SCHEMA_TABLE_FIELDS else value if isinstance(value, list) else []
                for item in items:
                    if isinstance(item, dict):
                        for child, supplied in item.items():
                            if child in fields:
                                check_legacy(supplied, fields[child], f"{key}.{child}")
            elif key == "floor_gaps" and isinstance(value, list):
                for item in value:
                    check_legacy(item, "integer", key)
        errors.extend(physics_errors(data.get("physics")))
        return errors

    version_errors = _validate_schema_value(data["format_version"], "integer", "root.format_version")
    if version_errors:
        return version_errors
    if data["format_version"] != CURRENT_FORMAT_VERSION:
        return [
            f"root.format_version is {data['format_version']} (expected "
            f"{CURRENT_FORMAT_VERSION})"
        ]

    known_root = set(SCHEMA_SCALAR_FIELDS) | set(SCHEMA_TABLE_FIELDS) | set(SCHEMA_ARRAY_FIELDS)
    known_root.add("floor_gaps")
    for key in data:
        if key not in known_root:
            errors.append(f"root has unknown key {key!r}")
            continue
        path = f"root.{key}"
        value = data[key]
        if key in SCHEMA_SCALAR_FIELDS:
            errors.extend(_validate_schema_value(value, SCHEMA_SCALAR_FIELDS[key], path))
        elif key in SCHEMA_TABLE_FIELDS:
            if not isinstance(value, dict):
                errors.append(f"{path} has type {_schema_type(value)}, expected table")
                continue
            fields = SCHEMA_TABLE_FIELDS[key]
            for child_key, child_value in value.items():
                expected = fields.get(child_key)
                child_path = f"{path}.{child_key}"
                if expected is None:
                    errors.append(f"{path} has unknown key {child_key!r}")
                else:
                    errors.extend(_validate_schema_value(child_value, expected, child_path))
        elif key == "floor_gaps":
            if not isinstance(value, list):
                errors.append(f"{path} has type {_schema_type(value)}, expected array")
                continue
            if constants and len(value) > constants.get("MAX_FLOOR_GAPS", 16):
                errors.append(f"{path} has {len(value)} items (max {constants['MAX_FLOOR_GAPS']})")
            for index, item in enumerate(value):
                errors.extend(_validate_schema_value(item, "integer", f"{path}[{index}]"))
        else:
            if not isinstance(value, list):
                errors.append(f"{path} has type {_schema_type(value)}, expected array")
                continue
            if constants:
                max_name = COUNT_LIMITS[key]
                max_count = constants.get(max_name)
                if max_count is not None and len(value) > max_count:
                    errors.append(f"{path} has {len(value)} items (max {max_count})")
            fields = SCHEMA_ARRAY_FIELDS[key]
            for index, item in enumerate(value):
                item_path = f"{path}[{index}]"
                if not isinstance(item, dict):
                    errors.append(
                        f"{item_path} has type {_schema_type(item)}, expected table"
                    )
                    continue
                for child_key, child_value in item.items():
                    expected = fields.get(child_key)
                    child_path = f"{item_path}.{child_key}"
                    if expected is None:
                        errors.append(f"{item_path} has unknown key {child_key!r}")
                    else:
                        errors.extend(_validate_schema_value(child_value, expected, child_path))
                for required_key in REQUIRED_ARRAY_FIELDS.get(key, set()):
                    if required_key not in item:
                        errors.append(f"{item_path} missing required key {required_key!r}")

    errors.extend(physics_errors(data.get("physics")))
    return errors


def is_exported_level_artifact(path: Path, src_root: Path) -> bool:
    """True for gitignored src/levels/exported/*.{c,h} leftovers."""
    return path.relative_to(src_root).parts[:2] == ("levels", "exported")


def load_max_constants() -> dict[str, int]:
    """MAX_* limits plus the shared world/climbable sizes from the C headers."""
    constants: dict[str, int] = {}
    define_re = re.compile(
        r"^\s*#define\s+([A-Z][A-Z0-9_]*)\s+([0-9]+)\b"
    )
    shared_names = {"GAME_W", "GAME_H", "TILE_SIZE"} | {
        f"{kind}_{dimension}" for kind in ("VINE", "LADDER", "ROPE")
        for dimension in ("W", "H", "STEP")
    }

    src_root = ROOT / "src"
    for header in sorted(src_root.rglob("*.h")):
        if is_exported_level_artifact(header, src_root):
            continue
        for line in header.read_text(encoding="utf-8").splitlines():
            match = define_re.match(line)
            if match and (match.group(1).startswith("MAX_") or
                          match.group(1) in shared_names):
                constants[match.group(1)] = int(match.group(2))

    return constants


def load_level(path: Path) -> dict:
    try:
        # tomlc17 accepts one leading UTF-8 BOM. Keep CLI/campaign validation
        # consistent without stripping U+FEFF elsewhere in the document.
        return tomllib.loads(path.read_bytes().decode("utf-8-sig"))
    except UnicodeDecodeError as exc:
        # The C loader reports the same files as "<field> is not valid UTF-8".
        raise ValueError(f"{path.relative_to(ROOT)}: not valid UTF-8: {exc}") from exc
    except tomllib.TOMLDecodeError as exc:
        raise ValueError(f"{path.relative_to(ROOT)}: TOML parse failed: {exc}") from exc


WINDOWS_RESERVED_CHARS = set('<>:"|?*\\/')
WINDOWS_DEVICE_STEMS = {"CON", "PRN", "AUX", "NUL"} | {
    f"{base}{digit}" for base in ("COM", "LPT") for digit in "0123456789¹²³"
}


def level_ref_valid(value) -> bool:
    """Mirror src/levels/level_ref.c: a direct, Windows-safe levels/<name>.toml.

    next_phase, campaign entries and profile keys all use this one rule, so a
    chained phase can always be listed in a campaign and record a result.
    """
    if not isinstance(value, str) or not value.startswith("levels/") or not value.endswith(".toml"):
        return False
    name = value[len("levels/"):]
    if len(name) <= len(".toml"):
        return False
    if any(ord(ch) < 0x20 or ord(ch) == 0x7F or ch in WINDOWS_RESERVED_CHARS for ch in name):
        return False
    stem = name.split(".", 1)[0]
    # Windows ignores trailing spaces in the device-name stem; ASCII casing only.
    folded = "".join(ch.upper() if "a" <= ch <= "z" else ch for ch in stem.rstrip(" "))
    return stem != "" and folded not in WINDOWS_DEVICE_STEMS


def normalize_campaign_path(value) -> str | None:
    if not level_ref_valid(value):
        return None
    # Length is counted in UTF-8 bytes, as the C loader sees it.
    if len(value.encode("utf-8")) >= CAMPAIGN_LEVEL_PATH_SIZE:
        return None
    return value


# The C runtime's isspace() in the "C" locale: what counts as blank there.
C_SPACE_CHARS = " \t\n\v\f\r"


def campaign_display_name(campaign_path: str, data: dict) -> str:
    """Mirror campaign_derive_display_name in src/levels/campaign_catalog.c.

    The level selector shows the level's `name` when it has any non-blank
    character, otherwise the file name without `.toml`.  The game refuses a
    campaign whose entry would show nothing at all, so the validator must
    too: `levels/   .toml` with an empty `name` passes every path rule.
    """
    name = data.get("name")
    if isinstance(name, str) and name.strip(C_SPACE_CHARS):
        return name
    filename = campaign_path.rsplit("/", 1)[-1]
    if filename.endswith(".toml"):
        filename = filename[: -len(".toml")]
    return filename


def campaign_manifest_entries(
    manifest_path: Path | None = None,
) -> tuple[list[tuple[str, Path, dict]], list[str]]:
    errors: list[str] = []
    entries: list[tuple[str, Path, dict]] = []
    manifest_path = manifest_path or CAMPAIGN_MANIFEST
    manifest_label = manifest_path.relative_to(ROOT)

    if not manifest_path.is_file():
        return [], [f"{manifest_label}: mandatory manifest is missing"]
    try:
        manifest = load_level(manifest_path)
    except ValueError as exc:
        return [], [str(exc)]

    nul_errors = _embedded_nul_errors(manifest, "manifest")
    if nul_errors:
        return [], [f"{manifest_label}: {error}" for error in nul_errors]

    unknown = sorted(set(manifest) - CAMPAIGN_MANIFEST_FIELDS)
    if unknown:
        errors.append(
            f"{manifest_label}: unsupported fields: {', '.join(unknown)}"
        )

    version = manifest.get("format_version")
    if isinstance(version, bool) or not isinstance(version, int) or version != CAMPAIGN_MANIFEST_VERSION:
        errors.append(
            f"{manifest_label}: format_version must be explicit integer "
            f"{CAMPAIGN_MANIFEST_VERSION}"
        )

    listed = manifest.get("levels")
    if not isinstance(listed, list) or not listed:
        errors.append(f"{manifest_label}: levels must be a nonempty array")
        return [], errors
    if len(listed) > CAMPAIGN_MAX_LEVELS:
        errors.append(
            f"{manifest_label}: lists {len(listed)} levels "
            f"(at most {CAMPAIGN_MAX_LEVELS})"
        )
        return [], errors

    seen: set[str] = set()
    for index, value in enumerate(listed):
        normalized = normalize_campaign_path(value)
        if normalized is None:
            errors.append(
                f"{manifest_label}: levels[{index}] must be a safe "
                f"levels/*.toml path of at most {CAMPAIGN_LEVEL_PATH_SIZE - 1} bytes"
            )
            continue
        if normalized in seen:
            errors.append(
                f"{manifest_label}: duplicate level path {normalized}"
            )
            continue
        seen.add(normalized)
        level_path = ROOT / normalized
        if not level_path.is_file():
            errors.append(
                f"{manifest_label}: missing level file {normalized}"
            )
            continue
        try:
            data = load_level(level_path)
        except ValueError as exc:
            errors.append(str(exc))
            continue
        if not campaign_display_name(normalized, data).strip(C_SPACE_CHARS):
            errors.append(
                f"{normalized}: campaign level has no display name; set `name` "
                f"or rename the file so it is not only spaces"
            )
        entries.append((normalized, level_path, data))

    for index, (path, _, data) in enumerate(entries):
        actual = ""
        last_star = data.get("last_star")
        if isinstance(last_star, dict):
            actual = str(last_star.get("next_phase") or "")
        if index + 1 < len(entries):
            expected = entries[index + 1][0]
            if normalize_campaign_path(actual) != expected:
                errors.append(
                    f"{path}: next_phase must reference manifest successor {expected}"
                )
        elif actual:
            errors.append(f"{path}: final campaign level must not have next_phase")

    return entries, errors


_DEFAULT_ROOT = ROOT
_DEFAULT_ASSET_DIR = ASSET_DIR


def active_asset_paths(root: Path | None = None, asset_dir: Path | None = None) -> list[Path]:
    """Return sorted active asset files under assets/ (excluding unused/ and dotfiles)."""
    base_root = ROOT if root is None else root
    base_assets = (base_root / "assets") if asset_dir is None else asset_dir
    if not base_assets.is_dir():
        return []
    assets: list[Path] = []
    for path in sorted(base_assets.rglob("*")):
        rel_parts = path.relative_to(base_assets).parts
        if (
            not path.is_file()
            or "unused" in rel_parts
            or any(part.startswith(".") for part in rel_parts)
        ):
            continue
        assets.append(path)
    return assets


def load_asset_manifest() -> set[str]:
    base_assets = (
        ROOT / "assets"
        if ASSET_DIR == _DEFAULT_ASSET_DIR and ROOT != _DEFAULT_ROOT
        else ASSET_DIR
    )
    return {
        path.relative_to(ROOT).as_posix()
        for path in active_asset_paths(ROOT, base_assets)
    }


def validate_safe_repo_path(level_path: Path, field: str, value: str) -> tuple[str | None, list[str]]:
    errors: list[str] = []
    if value == "":
        return None, errors

    if "\\" in value:
        errors.append(f"{level_path.relative_to(ROOT)}: {field} must use forward slashes: {value}")
        return None, errors

    candidate = Path(value)
    if candidate.is_absolute() or ".." in candidate.parts:
        errors.append(f"{level_path.relative_to(ROOT)}: {field} must stay inside repo: {value}")
        return None, errors

    return candidate.as_posix(), errors


def validate_asset_reference(
    level_path: Path,
    field: str,
    value: str,
    asset_manifest: set[str],
) -> list[str]:
    repo_path, errors = validate_safe_repo_path(level_path, field, value)
    if repo_path is None:
        return errors

    if field == "music_path":
        repo_path = loaded_music_path(repo_path)
    if repo_path not in asset_manifest:
        errors.append(f"{level_path.relative_to(ROOT)}: {field} not in asset manifest: {value}")

    return errors


def validate_phase_reference(level_path: Path, field: str, value: str) -> list[str]:
    repo_path, errors = validate_safe_repo_path(level_path, field, value)
    if repo_path is None:
        return errors

    if not level_ref_valid(value):
        errors.append(
            f"{level_path.relative_to(ROOT)}: {field} must be levels/<name>.toml without "
            f"subdirectories, Windows-reserved characters or device names: {value}"
        )
        return errors

    full_path = ROOT / repo_path
    if not full_path.is_file():
        errors.append(f"{level_path.relative_to(ROOT)}: {field} missing file: {value}")

    return errors


def validate_paths(
    level_path: Path,
    value,
    asset_manifest: set[str],
    field_path: str = "",
) -> list[str]:
    errors: list[str] = []

    if isinstance(value, dict):
        for key, child in value.items():
            child_path = f"{field_path}.{key}" if field_path else key
            if key in PATH_KEYS and isinstance(child, str):
                if key == "next_phase":
                    errors.extend(validate_phase_reference(level_path, child_path, child))
                else:
                    errors.extend(validate_asset_reference(level_path, child_path, child, asset_manifest))
            else:
                errors.extend(validate_paths(level_path, child, asset_manifest, child_path))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            errors.extend(validate_paths(level_path, child, asset_manifest, f"{field_path}[{index}]"))

    return errors


def validate_source_asset_literals(asset_manifest: set[str]) -> list[str]:
    errors: list[str] = []

    src_root = ROOT / "src"
    for source_path in sorted(src_root.rglob("*.[ch]")):
        # .gitignore lists src/levels/exported/: leftovers of an old export
        # workflow that no target builds. They are not the game's source.
        if is_exported_level_artifact(source_path, src_root):
            continue
        rel_source = source_path.relative_to(ROOT)
        for line_no, line in enumerate(source_path.read_text(encoding="utf-8").splitlines(), 1):
            for value in ASSET_LITERAL_RE.findall(line):
                if value not in asset_manifest:
                    errors.append(f"{rel_source}:{line_no}: asset literal not in manifest: {value}")

    return errors


def validate_level(level_path: Path, asset_manifest: set[str]) -> list[str]:
    """Repository policy and on-disk links for one level.

    The C loader (tools/level_check.c) has already accepted the file's shape
    and runtime rules; these checks need the rest of the repository.
    """
    data = load_level(level_path)
    label = level_path.relative_to(ROOT)
    nul_errors = _embedded_nul_errors(data)
    if nul_errors:
        return [f"{label}: {error}" for error in nul_errors]

    errors: list[str] = []
    # The loader accepts legacy files without format_version and treats a
    # missing or zero screen_count as the default; checked-in levels say both.
    version = data.get("format_version")
    if isinstance(version, bool) or version != CURRENT_FORMAT_VERSION:
        errors.append(f"{label}: format_version must be explicit integer {CURRENT_FORMAT_VERSION}")
    screen_count = data.get("screen_count")
    if isinstance(screen_count, bool) or not isinstance(screen_count, int) or screen_count <= 0:
        errors.append(f"{label}: screen_count must be a positive integer")

    errors.extend(f"{label}: {error}" for error in physics_errors(data.get("physics")))
    errors.extend(validate_paths(level_path, data, asset_manifest))
    return errors


def main() -> int:
    asset_manifest = load_asset_manifest()
    level_paths = sorted(LEVEL_DIR.glob("*.toml")) + sorted((LEVEL_DIR / "labs").glob("*.toml"))

    if not level_paths:
        sys.stderr.write("validate_levels: no levels/*.toml files found\n")
        return 1
    if not asset_manifest:
        sys.stderr.write("validate_levels: no assets found\n")
        return 1

    errors: list[str] = []
    _, campaign_errors = campaign_manifest_entries()
    errors.extend(campaign_errors)
    for level_path in level_paths:
        try:
            errors.extend(validate_level(level_path, asset_manifest))
        except ValueError as exc:
            errors.append(str(exc))

    errors.extend(validate_source_asset_literals(asset_manifest))

    if errors:
        for error in errors:
            sys.stderr.write(f"validate_levels: {error}\n")
        return 1

    print(f"validate_levels: ok ({len(level_paths)} levels, {len(asset_manifest)} assets)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
