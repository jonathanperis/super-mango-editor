# Tasks: Visual Level Editor

## Status

Baseline editor is shipped. TOML is the only level workflow; no C exporter remains. Current work should be grouped into fewer PRs around validation polish, metadata UX, playtest feedback, regression fixtures, and session recovery.

## Completed Baseline

| Area | Status | Verification |
|------|--------|--------------|
| Standalone editor executable | Complete | `make editor`, `make run-editor` |
| raylib UI shell (originally SDL2/SDL2_ttf) | Complete | `src/shared/ui.*`, `src/editor/editor.*` |
| Canvas/palette/properties/tools | Complete baseline | `src/editor/canvas.*`, `palette.*`, `properties.*`, `tools.*` |
| Undo/redo | Complete baseline | `src/editor/undo.*` |
| Copy/paste | Complete baseline | `src/editor/tools.*`, `src/editor/undo.*` |
| TOML serializer | Complete baseline | `src/shared/serializer*.c` and `src/shared/serializer*.h` (moved from `src/editor/`; the game and editor share them), `vendor/tomlc17/` |
| Runtime TOML levels | Complete | `levels/*.toml`, `make run-level LEVEL=...` |
| Authored checkpoints | Complete | `[[checkpoints]]`, runtime respawn resolution, palette/canvas/properties/undo/playtest support |
| Level validation tool | Complete baseline | `make validate-levels` (`out/level-check` and `tools/validate_levels.py`), CI |
| C validation tests | Complete baseline | `make test` runs 18 native binaries plus Python and Node host checks |
| Editor trust safeguards | Complete (`N-001` shipped) | Validation blocks save/playtest; clickable diagnostics jump to entity/field (`LevelIssueLocation`), list all runtime errors, and report load failures with lines |
| Metadata editor | Complete baseline | Level Config edits current top-level TOML metadata, layers, and physics overrides |
| Playtest launch | Complete (`N-003` start-here shipped) | Editor validates, writes a private TOML snapshot, and launches game with `--level`, plus `Shift+F5` / checkpoint `--start-x` and `--start-checkpoint` |
| Recent files + recovery | Complete baseline | Recent paths and valid dirty-level recovery snapshots under the per-user preference directory |
| Smoke gates | Complete baseline | Game/editor native smoke and WebAssembly artifact smoke in CI |
| Docs checks | Complete baseline | `docs.yml` runs docs lint/build on site pull requests; build.yml's `Docs drift` job runs `make docs-drift` on every pull request |

## Next Task Groups

### G-001: Editor Validation Panel Polish (Mostly shipped: `N-001`)

**Goal:** make validation visible and actionable before playtest.

**Work:**
- **Done:** shipped `editor_validate_level` status/blocking, error/warning classification, and full parse/schema/count/path/next-phase checks.
- **Done:** every runtime error of the open level is listed (`level_validate_runtime_each`), up to 16 rows plus a "... and N more" line; a file that fails to load lists its syntax, schema or runtime problems with line numbers (`level_load_toml_explained`).
- **Done:** rows and the status-bar summary are clickable; entities are selected and centred, Level Config fields focused (`LevelIssueLocation` in `level_validate.h`).
- **Remaining:** optional `info`-level severity grouping beyond error/warning.

**Verify:** malformed TOML, missing asset path, over-MAX entity count, bad `next_phase`, and valid shipped levels produce expected panel states.

### G-002: Metadata Editor UX

**Goal:** improve use of the shipped full top-level TOML schema editor.

**Work:**
- Improve discoverability of `name`, `description`, `generated_by`, `screen_count`, `next_phase`, player spawn, music/floor paths, game rules, physics overrides, and background/foreground/fog layer fields.

**Verify:** editing metadata, saving, reloading, and running validation preserves all fields.

### G-003: Playtest UX Polish (`N-003` start-here shipped; output capture remaining)

**Goal:** reduce editor-to-game loop to one action.

**Work:**
- **Done:** shipped validation + private snapshot + game launch with current TOML level (`--level <path>` semantics).
- **Done:** Playtest from a point — Shift+F5 (mouse x, or the selected checkpoint) and the checkpoint panel's **Playtest from here** pass the game's `--start-x` / `--start-checkpoint` flags; the editor checks the point with the game's `level_start_resolve` first.
- **Remaining:** show richer stderr/stdout launch output and failure recovery in status/panel.

**Verify:** valid level launches; invalid level blocks with actionable error list.

### G-004: TOML Serializer Regression Coverage

**Goal:** prevent schema drift in saved TOML.

**Work:**
- Add fixtures for current shipped levels and edge-case level data.
- Round-trip TOML through `LevelDef` and compare metadata, counts, arrays, paths, enum values.
- Include checks in `make test` where practical.

**Verify:** intentional schema mismatch fails tests; current shipped levels pass.

### G-005: Recent Files + Autosave Recovery

**Goal:** safer editor sessions.

**Work:**
- Build on shipped recent-files list, dirty indicator, recovery snapshots, and recovery choice UI.
- Improve recovery presentation and cleanup feedback.
- Preserve confirmation for unsaved changes on new/open/quit.

**Verify:** crash/reopen path offers recovery; clean close removes stale recovery file.

## Contributor Checks for Editor/Level Changes

Run targeted checks before PR:

```sh
make test
make validate-levels
make editor
cd docs && bun run lint && bun run build   # when docs changed
```
