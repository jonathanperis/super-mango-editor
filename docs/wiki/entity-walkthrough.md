# Entity Walkthrough: From TOML to a Collectible

Start with [Sandbox School](../learning-path/) labs 1–5. This walkthrough follows
the existing coin end-to-end, then gives the complete integration map for adding
a second coin-like collectible named **Token**. It is an exercise, not an entity
already included in the game. It is also the manual's one checklist for adding
*any* entity: [section 7](#7-entities-that-move-or-hurt) covers the extra steps
for enemies and hazards, and [the checklist](#checklist) sums everything up.

## The shape of an entity module

Every entity module works on a whole array and owns no resources:

```text
level_loader.c         -> copy validated LevelDef placements into the gs->world array
<entities>_update      -> move, animate, detect events (one fixed step of dt)
<entities>_render      -> draw every active instance with a borrowed shared texture
<entity>_get_hitbox    -> IntRect used by collision and the debug overlay
```

There is no per-entity `_init` or `_cleanup`. Placement happens in
`level_loader.c` (for example `load_coins()`, one row of its `s_level_loaders`
table), and the shared texture slot in
`gs->assets.textures` is loaded and released by `src/core/game_resources.c`,
once per session. Static
entities need even less: a coin stores only its placement state in `Coin` and
exposes just `coins_render()`, and collection is handled in `src/collision/`.
Only the player has `player_init()` and `player_cleanup()`, because it gets its
own sprite: it holds a reference to the sheet in the session's asset cache
(`src/shared/asset_cache.h`) and gives it back at cleanup.

## The four tables

The module knows *how* its kind behaves. *When* that happens in a frame is
written down in four tables, one per job. Each is a plain array of structs
whose rows hold a function pointer, and one `for` loop walks it from the top,
so the order of the rows is the order things happen in:

| Table | File | A row is | What the row order decides |
|-------|------|----------|----------------------------|
| `s_level_loaders` | `src/levels/level_loader.c` | `load_<things>()` and `LOAD_ONCE` or `LOAD_EVERY_LIFE` | what is placed first (rails before the blocks that ride them) |
| `s_update_steps` | `src/core/game_update.c` | a name and `update_<things>()` | the simulation order of one fixed step |
| `s_damage_sources` | `src/collision/game_collision.c` | a debug name, the count field and `<thing>_hitbox()` (the debug overlay draws the same box) | which hit counts when two happen in one step |
| `s_render_layers` | `src/render/game_render.c` | the layer number, a name and `render_<layer>()` | what is drawn over what |

Every row points at a small function written beside the others like it. That
function is deliberately boring: it calls the module's own function with the
arguments that kind needs. Read `update_jumping_spiders()` in
`src/core/game_update.c` to see that jumping spiders depend on the floor
gaps, a sound, the player's x and the camera, and `render_vines()` in
`src/render/game_render.c` to see that vines take two textures.

A kind does not need a row in every table. A coin never moves, so it has a
loader row and a render row and no update row; its pickup is written in
`game_collide()`, because collecting is not damage. A spider has all four.

## 1. Follow one existing coin

Open `levels/labs/01_collision.toml`. Its `[[coins]]` record contains x/y values.

1. `src/shared/serializer_schema.c` declares the schema entry
   `ROOT_TABLES("coins", XY_FIELDS, coins, coin_count)`: each element must be a
   table whose only keys are `x` and `y`, each a finite number (an omitted one
   reads as 0), and the array may not exceed the `LevelDef.coins` array
   (`MAX_COINS`). Unknown fields are rejected. The row also says where the
   values live: the `coins` array and `coin_count` in `LevelDef`, and, in
   `XY_FIELDS`, which struct member each key is (`FLOAT_AT("x", CoinPlacement, x)`).
2. `serializer_load_schema()` (`src/shared/serializer_load.c`) walks every row of the table and
   copies the values into `LevelDef.coins`. There is no coin-specific loading
   code: one loop serves every `[[array]]` of tables, and the same loop reads
   the level-wide keys (`ROOT_INT("music_volume", music_volume, 0)`),
   `[physics]`, `[last_star]` and `floor_gaps`. Only `format_version` is
   checked by hand, in `src/shared/serializer_load_header.c`.
3. `level_validate_runtime()` (`src/levels/level_validate.c`) first checks every
   count in `level_validate_counts()`, then checks that each coin lies inside
   the world.
4. `load_coins()` in `src/levels/level_loader.c` converts each immutable
   `CoinPlacement` into an active runtime `Coin`. Its row in the
   `s_level_loaders` table is marked `LOAD_ONCE`: loading a level runs it, but
   `level_reset()` (a life loss) runs only the `LOAD_EVERY_LIFE` rows, so
   collected coins stay gone, and `game_restart_after_game_over()` in
   `src/collision/collision_damage.c` reactivates them for Retry.
5. `game_collide()` in `src/collision/game_collision.c` tests the player's
   hitbox with `rect_intersects()`, deactivates the coin, calls
   `game_award_score(gs, gs->world.rules.coin_score)` and plays the pickup sound.
6. `coins_render()` in `src/collectibles/coin.c` draws only active entries,
   subtracting camera x at draw time. `render_coins()` in
   `src/render/game_render.c` calls it; that function is row 15 of the
   `s_render_layers` table, so coins are drawn over the ropes (row 14) and
   under the stars (row 16).
7. The editor saves the same `LevelDef` through `src/shared/serializer_save.c`,
   where `serializer_write_entry()` emits each `[[coins]]` table from the
   same schema row, at the place `"coins"` has in `s_table_order`. The
   level-wide keys before it are written the same way, in the order of
   `s_key_order`.

The parser does **not** live in `level_loader.c`: that module translates an
already validated model into runtime state. The shared serializer belongs to
both applications.

Compare the health stars. Yellow, green and red stars are one module,
`src/collectibles/health_star.c`: one `HealthStar` struct, one
`health_stars_render()` and one `health_star_get_hitbox()`, while the level
file keeps three arrays (`[[star_yellows]]`, `[[star_greens]]`,
`[[star_reds]]`). A single `collect_health_stars()` loop in
`game_collision.c` serves all three colours. Stars award no score, so
`level_reset()` brings them back after every life loss. Coins award score, so
they stay collected until a fresh attempt.

## 2. Define the Token contract

For this exercise, Token is a bounded x/y collectible worth 250 points. It uses
the existing coin texture with a tint and does not restore health. Put the
values in named constants. Pass the tint as the `sprite_draw()` tint argument:
raylib tints one draw call, so the shared coin texture is not recolored. Keep
sprite ownership in `TextureResources`; a Token borrows that texture and must
never free it.

```c
/* src/collectibles/token.h */
#pragma once
#include "../shared/graphics.h"
#define MAX_TOKENS 32
#define TOKEN_SCORE 250
typedef struct { float x, y; int active; } Token;
IntRect token_get_hitbox(const Token *token);
void tokens_render(const Token *items, int count, Texture2D *texture, int camera_x);
```

Implement `token_get_hitbox` (`COIN_DISPLAY_W` × `COIN_DISPLAY_H` at
`(int)token->x, (int)token->y`) and `tokens_render()` by following
`coins_render()` in `src/collectibles/coin.c`: skip inactive entries, build a
16×16 destination, subtract `camera_x` and draw the borrowed texture. The
Makefile discovers a new `.c` in `src/collectibles/` automatically.

## 3. Add data and round-trip support

| File | Required change |
|------|-----------------|
| `src/levels/level.h` | Include the Token header (for `MAX_TOKENS`); add `TokenPlacement { float x, y; }`, a bounded placement array and a count to `LevelDef` |
| `src/game.h` | Include the Token header; add the runtime array and count to `GameWorld`, the `gs->world` part of `GameState` |
| `src/shared/serializer_schema.c` | Register `ROOT_TABLES("tokens", XY_FIELDS, tokens, token_count)` and add a `SAME_LAYOUT(CoinPlacement, TokenPlacement, ...)` line for `x` and `y`, since the token shares the coin's field table. That one row is all the loading there is |
| `src/shared/serializer_save.c` | Add `"tokens"` to `s_table_order`, where the section should appear in a saved file |
| `tests/fuzz/toml.dict` | Add `"tokens"` (and any new key name); `tests/fuzz_dict_test.py` fails until it is there |
| `src/levels/level_validate.c` | Add `CHECK_COUNT(token_count, MAX_TOKENS)` to `level_validate_counts()` and a world-bounds check per placement to `level_validate_runtime()` |
| `tools/validate_levels.py` | Add `"tokens"` to `COUNT_LIMITS` (it reads `MAX_TOKENS` from the headers) and to the schema table as `XY_FIELDS`. `make validate-levels` compares this copy with the C table (`tests/schema_parity_test.py`) and fails until they agree |

Keep `format_version = 1` at the document root. Unknown fields must still be
rejected; do not loosen schema validation to make the exercise pass.

## 4. Add runtime behavior

In `level_loader.c`, add a small `load_tokens()` that copies placement
positions into `world->tokens` and sets `active = 1`, then add its row to the
`s_level_loaders` table just below the coins: `{ load_tokens, LOAD_ONCE }`.
Token awards score, so follow the coin rule: `LOAD_ONCE`, **not**
`LOAD_EVERY_LIFE`, or `level_reset()` would bring tokens back after every
lost life and a player could farm points and bonus lives by dying on purpose. Reactivate tokens
beside the coins in `game_restart_after_game_over()` so Retry starts a fresh
attempt.

Drawing is the second table. In `src/render/game_render.c`, write
`render_tokens()` beside `render_coins()`:

```c
/* Layer 16: tokens. */
static void render_tokens(GameState *gs, int cam_x)
{
    tokens_render(gs->world.tokens, gs->world.token_count,
                  gs->assets.textures.coin, cam_x);
}
```

Then give it a row in `s_render_layers` just below the coins,
`{ 16, "tokens", render_tokens },`, and add one to the number of every row
after it. The manual lists the same layers: add a `Tokens` row that names
`tokens_render` as layer 16 of the
[render order](../architecture/#render-order-back-to-front) table and
renumber the rows after it there too. `make docs-drift` compares the two
tables row by row and names each row that differs. It also checks the layer
count quoted elsewhere, for example in the README, so those need
the new number.

A Token does not move, so it has no row in `s_update_steps`.

In `game_collide()`, follow the coin collision loop. On overlap, clear `active`,
call `game_award_score(gs, TOKEN_SCORE)` and optionally play the existing pickup
sound. Use that score helper rather than adding directly: it implements bonus
lives and saturation. Keep the existing early returns after death/respawn so a
stale hitbox cannot collect an item at the previous location.

The simulation advances in fixed 1/60 s steps, so `game_collide()` runs once
per step, not once per rendered frame. Keep pickup logic free of frame timing.

Add Token hitboxes to `draw_collision_boxes()` in `src/core/debug.c`. Use
`token_get_hitbox` so the box you see is the box collision uses:

```c
for (int i = 0; i < gs->world.token_count; i++)
    if (gs->world.tokens[i].active)
        outline(token_get_hitbox(&gs->world.tokens[i]),
                cam, (Color){255, 255, 0, 255});
```

A frozen (F2) frame must draw without mutating the Token. Log significant
events with `debug_log()` in the module that owns them, as the coin pickup does
in `game_collision.c`.

If you later give Token its own sprite, add one row to a texture table in
`src/core/game_resources.c`; loading and the reverse-order release then happen
in the shared loops, with no hand-written load/free code:

```c
{ TEX_FIELD(token), "assets/sprites/collectibles/token.png", "token.png" },
```

`s_required_textures` is for sprites every level needs. A sprite only some
levels use goes in `s_optional_textures`, plus a `REQUIRE(token, def->token_count)`
line in `game_resources_missing_level_texture()` (which
`game_resources_require_level_textures()` calls), so a level that places
Tokens is rejected with the asset path when the file is missing.

## 5. Complete editor integration

Most of what the editor knows about a type is data in one table, so start
there. Add `ENT_TOKEN` to `EntityType` in `src/editor/editor.h`, just before
`ENT_COUNT`, then give it a row in `s_entity_meta` (`src/editor/entity_meta.c`)
modelled on the `ENT_COIN` row:

```c
[ENT_TOKEN] = {
    .type = ENT_TOKEN, .type_name = "Token", .palette_name = "Token",
    .category = EDITOR_ENTITY_CATEGORY_COLLECTIBLES,
    .capacity = MAX_TOKENS, STORED_IN(tokens, token_count),
    .preview = { TEXTURE(coin), .w = COIN_DISPLAY_W, .h = COIN_DISPLAY_H },
},
```

That one row gives Token its name, its palette group, its capacity, where
its placements live in `LevelDef` (`STORED_IN` records the array and count
with `offsetof`) and the sprite the Place tool shows under the cursor.
Reading, writing, inserting and removing placements, counts and capacity
checks, undo, the palette and the status-bar entity total all work from it.
Both `s_entity_meta` and the property-panel table are sized by their rows,
so until the Token row exists a `_Static_assert` stops the build with "needs
one row per EntityType".

The rest is behaviour: code that does different arithmetic on each
placement struct. Follow the existing `ENT_COIN` code in each place:

| File | Integration |
|------|-------------|
| `entity_meta.c` | Besides the row above, put `ENT_TOKEN` in `s_palette_order`, the order the palette lists types in |
| `undo.h` | Add `TokenPlacement token;` to the `PlacementData` union |
| `snapshot_equal.c` | Add an `ENT_TOKEN` case to `placement_same()` (`switch (type)` has no `default:`) so undo/redo compare Token snapshots |
| `properties_entities.c` | Follow `ENT_COIN`: register `[ENT_TOKEN] = ROWS_FOR(s_xy_rows, tokens)` in `s_row_tables` (and extend its `_Static_assert` on `TokenPlacement` layout) and point `[ENT_TOKEN]` at `draw_table_properties()` in `s_property_panels` (`properties.c`) so single and multi-selection editing work automatically |
| `hit_test.c` | Add a bounds case to `editor_entity_bounds()` and put `ENT_TOKEN` into `s_hit_order`, which is the exact reverse of the canvas draw order |
| `canvas.c` | Put `ENT_TOKEN` into `s_pickup_sprites` just after `ENT_COIN` (enemies and hazards go in `s_hazard_and_enemy_sprites`): `render_sprites()` draws each token in the box from `editor_entity_bounds()`, with the sprite from its `s_entity_meta` row |
| `tools_bounds.c`, `tools_place.c` | Clamp case in `editor_clamp_placement()` and move case in `editor_move_placement()` (drag, nudge and paste all move through it); defaults in `default_placement()` |
| `editor_handles.c` | Patrol ranges and tile resize handles (no case needed for a fixed-size Token, whose switches have `default:`, but patrolling or tile-counted enemies/hazards belong here) |
| `editor_session.c` | Add `EDITOR_HASH_ARRAY` for tokens to the document hash so the dirty marker sees Token edits |

You do not have to remember the switches: they have no `default:` case, so
with `-Wall` the compiler names every `switch` that has no `ENT_TOKEN` case
yet. The palette lists types from `entity_meta.c`, so `palette.c` needs no
change. Undo needs no new code in `editor_undo_apply.c`: commands are built
with `undo_try_push(stack, const Command *)` and store `PlacementData` snapshots
that are applied through the shared `editor_entity_*` helpers.

These editor paths all operate on `LevelDef`, not live runtime objects.
Copy/paste and undo must preserve selection indices after array
insertion/removal. Do not change fields directly from widgets without the
established change-tracking callbacks, or a visually successful edit may
disappear from undo history.

## 6. Prove the whole path

Create an editor copy of the collision lab, place two Tokens, edit one, save,
reopen, playtest and collect them. Undo/redo placement, deletion and a property
edit; save and verify that returning to the save point clears the dirty marker.

Extend the rich serializer fixture (`fill_rich_roundtrip_fixture()` in
`tests/level_serializer_test.c`) with Tokens and extend
`compare_rich_roundtrip()` to prove the round-trip.
`tests/editor_validation_test.c` already loops over every palette type for
storage and placement, and checks that every type has a complete table row
whose storage changes only its own count, so it covers `ENT_TOKEN` once it is
in the palette.
A gameplay case should prove that one pickup awards 250 points exactly once,
and `tests/runtime_load_test.c` should prove a life-loss `level_reset()` keeps
collected Tokens gone, as it does for coins. Reuse the count/bounds fixtures
for invalid data.

```sh
make builder test CC=clang
make validate-levels
make level-catalog content-inventory
make docs-drift
make sanitize CC=clang
```

Add `tokens` to the Collectibles count group in
`tools/generate_level_catalog.py`, then update the source map and relevant
manual references. You are finished when Token works through file load,
runtime, editor, undo, clipboard, validation and save/load, not merely when
the sprite appears on screen.

## 7. Entities that move or hurt

A Token sits still. An enemy or hazard adds four things:

- **An update function.** Write one that walks the whole array, in the shape
  of `circular_saws_update(CircularSaw *saws, int count, float dt)`, named
  after your new type. Then, in `src/core/game_update.c`, write a small
  `update_<things>()` beside `update_circular_saws()` that calls it with the
  inputs it needs, and add one row to the `s_update_steps` table:

  ```c
  static void update_circular_saws(GameState *gs, const StepInputs *in)
  {
      circular_saws_update(gs->world.circular_saws, gs->world.circular_saw_count, in->dt);
  }
  ```

  `StepInputs` carries what a step hands to every row: the step time
  (`in->dt`, always the fixed 1/60 s), the camera's left edge (`in->cam_x`)
  and what the player landed on (`in->support`). Everything else comes from
  `gs`. The row's place in the table is when your type moves in the step:
  above the `collision` row if it can hurt the player, so its hitbox is
  tested where this step put it. Add the row to the
  [update order](../architecture/#update-order-one-fixed-step) table in the
  manual as well; `make docs-drift` compares the two. See
  [Developer Guide](../developer-guide/#adding-physics-to-an-entity) for the
  physics pattern.
- **Damage.** In `src/collision/game_collision.c`, write a
  `<thing>_hitbox()` function beside `circular_saw_hitbox()`: return 0 for an
  inactive item, otherwise store its box (from your `_get_hitbox` helper) and
  return 1. Then add one row to the `s_damage_sources` table: the name the
  debug log prints, `WORLD_COUNT(<things>_count)`, your function and `NULL`
  (the last column is only for a kind that needs more than "the player
  overlaps the box", as a spike row does). `game_collide()` tests the player
  against that box, and the `--debug` overlay outlines the same one,
  walking this table; give the kind a colour in `damage_source_color()`
  (`src/core/debug.c`), or it is drawn plain red.
  The row's place in the table is when it is tested; the first hit in a
  step wins. `game_collide()` passes that hit to `apply_damage()` in
  `src/collision/collision_damage.c`, which handles hearts, knockback and the
  hurt-immunity timer.
- **Smooth drawing between steps.** The screen refreshes more often than the
  simulation steps, so a moving kind is drawn blended between its last two
  steps. Add a `MOVER_<THINGS>` value to `GameMoverKind`
  (`src/core/game_movers.h`), its row in `s_movers` and a `PREV_HOLDS` line
  (`src/core/game_movers.c`; the build stops when they disagree), and one
  array in `GameMoverPrev` (`src/game.h`) with one float per blended value.
  The render function then draws what `game_movers_shown()` returns. A kind
  left out of the table moves in visible 60 Hz jumps beside smooth
  neighbours.
- **Render order.** As for the Token in section 4: a `render_<things>()`
  function and a row in `s_render_layers` at the right depth. The
  [render order](../architecture/#render-order-back-to-front) table lists
  every layer. Enemies go between the moving hazards and the player.

New `.c` files in an existing `src/` subdirectory are picked up by the Makefile
automatically. A brand-new source directory needs its own wildcard line there.

## Checklist

The complete list is the comment headed "ADDING AN ENEMY — the checklist"
above `s_update_steps` in `src/core/game_update.c`. That comment is the source;
the other tables' comments point to it, and this list follows it step by step
for an enemy or hazard (a collectible such as the Token skips the update,
damage and mover steps). Each step is a place the build or a test will not
find for you unless it says so.

- [ ] **Module:** `src/<category>/<entity>.h` and `.c` with the struct, its `MAX_*`, an update function over the whole array (one fixed step), a render function and a `_get_hitbox` helper. Use `game_sinf()` / `game_cosf()` (`src/core/game_trig.h`), not `sinf` / `cosf`, for anything the step computes
- [ ] **World:** include the header in `src/game.h` and add the array and count to `GameWorld`, stored by value
- [ ] **File format:** placement struct, array and count in `LevelDef` (`src/levels/level.h`); a `ROOT_TABLES` row in `ROOT_FIELDS` (`src/shared/serializer_schema.c`); the key in `s_table_order` (`src/shared/serializer_save.c`); `CHECK_COUNT` and its checks in `src/levels/level_validate.c`; the same table in `tools/validate_levels.py` (`make validate-levels` compares the two) and the key in `tests/fuzz/toml.dict` (section 3)
- [ ] **Loading:** `load_<entities>()` and its `s_level_loaders` row in `src/levels/level_loader.c`, `LOAD_EVERY_LIFE` for an enemy (`LOAD_ONCE` for something that awards score)
- [ ] **Moving:** `update_<entities>()` and its `s_update_steps` row in `src/core/game_update.c`, above the `collision` row, and the same row in the manual's [update order](../architecture/#update-order-one-fixed-step) table (`make docs-drift` compares them)
- [ ] **Hurting:** a `_hitbox()` function and its `s_damage_sources` row in `src/collision/game_collision.c`; the `--debug` overlay outlines it from that row, so give it a colour in `damage_source_color()` (`src/core/debug.c`) or it is drawn plain red. Something collected instead gets pickup code in `game_collide()`
- [ ] **Smooth drawing:** `MOVER_<ENTITIES>` in `GameMoverKind` (`src/core/game_movers.h`), its `s_movers` row and `PREV_HOLDS` line (`src/core/game_movers.c`), and its array in `GameMoverPrev` (`src/game.h`)
- [ ] **Drawing:** `render_<entities>()`, drawing what `game_movers_shown()` returns, and its `s_render_layers` row in `src/render/game_render.c`, with the rows after it renumbered and the manual's [render order](../architecture/#render-order-back-to-front) table to match
- [ ] **Sprite:** a `Texture2D *` slot in `TextureResources` (`src/game_assets.h`) and a row in `s_required_textures` or `s_optional_textures` (`src/core/game_resources.c`); an optional one also needs its `REQUIRE(...)` row in `game_resources_missing_level_texture()`, so a level that uses it does not start without the sprite
- [ ] **Editor** (section 5): the `ENT_*` value and texture field (`src/editor/editor.h`), the `s_entity_meta` row and palette slot (`entity_meta.c`), `LOAD_TEX` / `DESTROY_TEX` (`editor_textures.c`), undo union, `placement_same()` (`snapshot_equal.c`), property panel (`s_row_tables` / `s_property_panels`), hit test, canvas (`s_hazard_and_enemy_sprites` in `canvas.c`), `editor_handles.c` (for patrolling/tile-sized types), tools (whose move case also moves pasted copies) and document hash
- [ ] **Tests and the manual** (section 6): a fixture in `tests/fixtures/runtime/` that the gameplay tests step through, and the pages that list every enemy; then `make builder test CC=clang`, `make validate-levels`, `make docs-drift`
- [ ] Add `debug_log()` calls for significant events, then play it with `make run-level-debug LEVEL=...` and check the hitboxes match the sprite
