# Roadmap

## Recently Shipped: Audit Remediation (2026-10-06 – 2026-10-07)

Work lands on `main` through short-lived `feat/` branches, deleted after they merge (rebase merges only; see [CONTRIBUTING.md](../../CONTRIBUTING.md)).

Resolved both codebase audit rounds (#306), then cleared every open
code-scanning alert (#308, #309). Goal was to resolve both codebase audit rounds (security, runtime, editor, build/CI, assets) while keeping specs and contributor docs aligned with TOML-only runtime loading, fixed-step simulation, authored checkpoints, the sandbox-first campaign, the native test inventory, validation tooling, and CI smoke/docs gates.

## Shipped Baseline

| Area | Status | Verification |
|------|--------|--------------|
| Game build | Shipped | `make` |
| Campaign selector + direct TOML load | Shipped | bare launch reads `levels/campaigns/main.toml` in Creator's Playground (sandbox) → Volcanic Depths 1 → 2 order; `make run-level LEVEL=levels/labs/01_collision.toml` bypasses it |
| Authored checkpoints | Shipped | Optional `[[checkpoints]]` use exact x/y respawns; records disable legacy screen-boundary fallback |
| Standalone editor | Shipped | `make editor`, `make run-editor`; palette/canvas/properties/undo/playtest support checkpoints |
| Clickable validation diagnostics (`N-001`) | Shipped | Validation panel and status bar list all runtime/load errors with line numbers and click-to-select entities/fields (`LevelIssueLocation`); only `info` severity remains open |
| Playtest from here (`N-003`) | Shipped | `Shift+F5` / checkpoint button launches `--start-x` / `--start-checkpoint` validated with `level_start_resolve`; richer stderr/stdout capture remains open |
| Campaign editing | Shipped | Editor Campaign view (`Ctrl+M`) reorders, adds, removes, renames and relinks manifest entries with the game's campaign rules (`src/levels/campaign_catalog.c`), with its own undo/redo history; `editor_validation_test` / `editor_ui_test` cover it |
| Tests | Shipped | `make test` runs 18 native binaries, a parser allocation probe, and Python/Node host checks (levels, sounds, parser encoding, web host, packaging, SARIF filter) |
| Level validation | Shipped | `make validate-levels` |
| CI smoke gates | Shipped | Native game/editor smoke, scripted replay smoke and WebAssembly artifact smoke in `build.yml` |
| Docs checks | Shipped | Always-on `Docs drift` job in `build.yml` runs `make docs-drift`; `docs.yml` lints, audits, builds and site-checks the website on pull requests that touch it, weekly and on demand |
| Pages publishing | Shipped | `pages-build` → `pages-deploy` in `build.yml` |
| Browser touch controls | Shipped | `web/touch-controls.js`; `tests/touch_controls_test.cjs` |
| Mid-level Continue | Shipped | `[resume]` Continue point in the profile; menu **Continue** / `--continue`; `continue_round_trip` and `continue_point_must_fit_the_level` tests |
| Time-trial ghost | Shipped | best-run ghost per level, Settings toggle; `ghost_records_and_races_the_best_run`, `ghost_session_keeps_the_fastest_run`, ghost codec fuzz seeds and the browser storage contract |
| Web build | Shipped target | `make web` |

## Near-Term Work Groups

| Group | Scope | Deliverable |
|-------|-------|-------------|
| Validation UX | Remaining: `info`-level severity grouping beyond shipped `N-001` error/warning clickable diagnostics. | Optional informational hints alongside shipped error/warning jumps. |
| Metadata Editing | Polish shipped metadata/layer/physics editing ergonomics. | Editor can maintain full TOML schema comfortably. |
| Playtest Flow | Remaining: richer stderr/stdout output and failure recovery on top of shipped Play and `N-003` Playtest from here. | Informative failure diagnostics when launching the game. |
| Serializer Regression | Expand TOML serializer coverage with representative level fixtures. | Future schema edits fail tests when saved TOML drifts. |
| Recent Files + Recovery | Improve recovery presentation and cleanup around shipped MRU/recovery baseline. | Safer long editing sessions. |

## Specs

- [Level editor spec](../features/level-editor/spec.md)
- [Level editor design](../features/level-editor/design.md)
- [Level editor tasks](../features/level-editor/tasks.md)

## Backlog

- Boss encounters.
- Power-up system.
