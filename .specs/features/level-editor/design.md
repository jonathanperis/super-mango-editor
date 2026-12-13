# Design: Visual Level Editor

## Current Design

`super-mango-editor` is a standalone C11/raylib application under `src/editor/`. It shares `LevelDef` and game constants with runtime code, but owns its own window, renderer, UI state, canvas, palette, properties, tools, undo stack, TOML serializer, validation, recent-file/autosave state, playtest launcher, and file-dialog helpers.

```text
super-mango-editor (73 files under `src/editor/`)
├── editor_main.c                         raylib window/audio init, entry point
├── editor.c/.h                           lifecycle, loop, global EditorState
├── editor_frame/events/chrome/panels/layout.c/.h  per-frame UI, shortcuts and input routing
├── canvas.c/.h                           world viewport, camera (x and y), render preview
├── hit_test.c/.h                         entity bounds and click priority (reverse draw order)
├── palette.c/.h                          placeable entity palette
├── properties.c/.h, properties_config/entities.c, properties_internal.h  selected entity & config fields
├── tools.c/.h, tools_bounds/drag/nudge/place.c, tools_internal.h  select/place/delete/drag/nudge interactions
├── entity_meta.c/.h                      per-type names, capacities, shared read/insert/remove
├── editor_clipboard.c/.h                 copy/paste (rail riders keep their rail)
├── undo.c/.h, editor_undo_apply.c/.h, snapshot_equal.c/.h  undo/redo command stack & snapshot equality
├── editor_files/session/playtest/textures.c/.h, editor_files_internal.h  save/load, session state, playtest, tile texture cache
├── editor_validation.c/.h                in-memory validation report and clickable issue locations
├── editor_handles/entity_list/minimap.c/.h  canvas handles, Entities list, minimap
├── editor_campaign/recovery/shortcuts.c/.h, editor_*_internal.h  Campaign view, autosave recovery, key bindings
├── asset_choices.c/.h, widget_ids.h      categorized asset pickers, fixed widget IDs
├── file_dialog.c/.h, dialog_choice.c/.h  native pickers and decision dialogs
└── ../shared/ui*.c/.h, serializer*.c/.h  immediate-mode widgets; LevelDef <-> TOML
```

## Build Integration

| Target | Purpose |
|--------|---------|
| `make editor` | Build `out/super-mango-editor`. |
| `make run-editor` | Build and run editor. |
| `make test` | Run 18 native regression binaries plus the Python and Node host checks. |
| `make validate-levels` | Load every level through the game's own loader (`out/level-check`), then run `tools/validate_levels.py` and the schema parity test. |

`make test` currently runs 18 native binaries: level-serializer, level-validate, runtime-load, rail, entity-utils, collision, phase-transition, editor-validation, editor-undo-recovery, gameplay-damage, gameplay-config, gameplay-score, game-overlay, game-events, session, game-checkpoint, gameplay-mechanics, and editor-ui. The Python tests of the build and docs tools (`PYTHON_TESTS` in the Makefile), the Node host-contract tests and `tools/check_web_boot_contract.py` run in the same target.

CI also builds the editor natively, runs game/editor smoke tests, checks WebAssembly artifacts, and runs docs lint/build for docs PRs.

Editor links the pinned static raylib 6.2 build, `tomlc17`, and `src/surfaces/rail.c`. Text uses raylib's built-in font.

## Data Model

TOML files in `levels/` are source of truth for shipped editable levels. `LevelDef` remains in-memory schema shared by runtime loader and editor.

Current level files:

- `levels/00_sandbox_01.toml`
- `levels/01_lugio_01.toml`
- `levels/02_lugio_02.toml`

Top-level TOML data includes metadata, screen count, player spawn, music, floor tile, game rules, physics overrides, background/foreground/fog layers, floor gaps, optional authored `[[checkpoints]]`, and entity array tables. Checkpoint records require finite numeric `x` and `y`; runtime resolves the furthest crossed record as respawn state, while levels without records keep legacy screen-boundary respawns.

## Editor Inventory

`ENT_COUNT` currently covers 31 placeable types:

| Category | Editor types |
|----------|--------------|
| World/static | `ENT_PLAYER_SPAWN`, `ENT_FLOOR_GAP`, `ENT_CHECKPOINT`, `ENT_RAIL`, `ENT_PLATFORM` |
| Collectibles | `ENT_COIN`, `ENT_STAR_YELLOW`, `ENT_STAR_GREEN`, `ENT_STAR_RED`, `ENT_LAST_STAR` |
| Enemies | `ENT_SPIDER`, `ENT_JUMPING_SPIDER`, `ENT_BIRD`, `ENT_FASTER_BIRD`, `ENT_FISH`, `ENT_FASTER_FISH` |
| Hazards | `ENT_AXE_TRAP`, `ENT_CIRCULAR_SAW`, `ENT_SPIKE_ROW`, `ENT_SPIKE_PLATFORM`, `ENT_SPIKE_BLOCK`, `ENT_BLUE_FLAME`, `ENT_FIRE_FLAME` |
| Surfaces | `ENT_FLOAT_PLATFORM`, `ENT_BRIDGE`, `ENT_BOUNCEPAD_SMALL`, `ENT_BOUNCEPAD_MEDIUM`, `ENT_BOUNCEPAD_HIGH` |
| Climbables/decor | `ENT_VINE`, `ENT_LADDER`, `ENT_ROPE` |

## Asset Path Rules

Use categorized asset paths. Bare legacy paths such as `assets/<sprite>.png` are stale.

| Category | Example path |
|----------|--------------|
| Collectibles | `assets/sprites/collectibles/coin.png` |
| Entities | `assets/sprites/entities/spider.png` |
| Hazards | `assets/sprites/hazards/blue_flame.png` |
| Level tiles | `assets/sprites/levels/grass_tileset.png` |
| Surfaces | `assets/sprites/surfaces/bouncepad_medium.png` |
| Foregrounds | `assets/sprites/foregrounds/water.png` |
| Backgrounds | `assets/sprites/backgrounds/sky_blue.png` |
| Fonts | raylib built-in default font (no file) |
| Sounds | `assets/sounds/<category>/<file>.qoa` |

## Validation Flow

Current validation exists in both CLI/CI and editor UI/status:

```text
TOML file → out/level-check (level_load_toml) + tools/validate_levels.py → parse/schema/count/path checks → CI / make validate-levels
LevelDef validation C tests → make test
EditorState.level → editor_validate_level → status/panel summary + save/autosave/playtest blocking
```

Shipped diagnostics (`N-001`): clickable rows in the Level Config panel and status-bar summary use `LevelIssueLocation` to select the offending entity or focus the Level Config field, list every runtime error (`level_validate_runtime_each`), and show load failures with line numbers (`level_load_toml_explained`).

## Next Enhancement Designs

### Validation Panel Polish (Shipped: `N-001`; `info` severity open)

- Shipped: runs validation against the open document or loaded file, lists all runtime/parse/schema errors, links issue rows to entity/property selection, and blocks unsafe save/autosave/playtest.
- Remaining: optional `info`-level severity grouping beyond error/warning.

### Metadata Editor UX

- Preserve the shipped top-level TOML fields in the dense Level Config panel.
- Validates asset paths using categorized `assets/` roots.
- Preserves multiline `description` and author credit.
- Edits arrays for backgrounds, foregrounds, fog layers.

### Playtest UX Polish (`N-003` partially shipped)

- Shipped: validation → private TOML snapshot → `out/super-mango --level <path>` launch flow, plus "Playtest from here" (`Shift+F5` / checkpoint button passing `--start-x` or `--start-checkpoint` validated by `level_start_resolve`).
- Remaining: show richer stderr/stdout summary and failure recovery in the editor when launch fails.

### TOML Serializer Regression

- Add representative fixture levels.
- Assert serializer round-trip preserves metadata, arrays, counts, paths, and enum strings.

### Recent Files + Autosave

- Build on the current recent-file list and recovery snapshots in the per-user preference directory.
- Preserve the shipped recovery choice and improve its presentation when snapshots are available.
