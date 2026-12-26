#!/usr/bin/env python3
"""Unit tests of the docs gates (tools/check_docs_drift.py, check_docs_site.py).

They need no built site, so `make docs-drift` runs them after the checks
themselves. The probes that read the built site (docs/out/) stay in
tests/docs_checks_test.py, which `bun run check-site` runs after a build.
"""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import re

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import check_docs_drift as drift
import check_docs_site as site
import web_csp


class DocsDriftUnitTest(unittest.TestCase):
    def test_source_contract_regressions(self):
        cases = [
            ("collectibles-and-surfaces.md", "[[coins]]", "[coins]",
             drift.check_toml_examples, "root.coins has type table"),
            ("level-design.md", "levels/01_lugio_01.toml", "levels/02_lugio_02.toml",
             drift.check_toml_examples, "campaign example differs from the manifest"),
            ("controls.md", "--profile", "--profil",
             drift.check_input_reference, "missing runtime flag `--profile`"),
            ("player-module.md", "unsigned int physical_input_mask,", "",
             drift.check_input_reference, "player_handle_input"),
            ("learning-path.md", "`make timing-lab`", "`make timing-labs`",
             drift.check_make_targets_documented, "`make timing-labs` is not a Makefile target"),
            ("learning-path.md", "`src/core/game_timing.c`", "`src/core/game_timer.c`",
             drift.check_src_paths_exist, "`src/core/game_timer.c` does not exist"),
            ("learning-path.md", "`coins_render()`", "`coin_render()`",
             drift.check_learning_page_functions, "`coin_render()` is not defined"),
            ("constants-reference.md", "| `GRAVITY` | `800.0f` |", "| `GRAVITY` | `900.0f` |",
             drift.check_constant_values, "`GRAVITY` is documented as `900.0f`"),
            ("constants-reference.md", "| `FLOOR_Y` | `252` |", "| `FLOOR_Y` | `250` |",
             drift.check_constant_values, "`FLOOR_Y` is documented as `250`"),
            ("source-files.md", "#define TILE_SIZE     48", "#define TILE_SIZE     32",
             drift.check_constant_values, "`TILE_SIZE` is documented as `32`"),
            ("controls.md", "| F10 |", "| F11 |",
             drift.check_inspector_keys_doc, "inspector key F10 is handled"),
            ("architecture.md", "| `ladders_render` |", "| `vines_render` |",
             drift.check_render_order_doc, "missing from the render order table"),
            ("architecture.md", "| 14 | collision |", "| 14 | collisions |",
             drift.check_update_order_doc, "update row 14 is `collisions`, but row 14 of `s_update_steps`"),
            ("architecture.md", "| 5 | fish | `fish_update` |", "| 5 | fish | `fishes_update` |",
             drift.check_update_order_doc, "names `fishes_update`, which `update_fish()`"),
            ("architecture.md", "| 20 | bouncepads (high) |", "| 21 | bouncepads (high) |",
             drift.check_update_order_doc, "must number its rows 1..N"),
            ("architecture.md", "| 25 | Spiders |", "| 25 | Crabs |",
             drift.check_render_order_doc, "render layer 25 is `Crabs`, but layer 25 of `s_render_layers`"),
            ("architecture.md", "| `spike_blocks_render` |", "| `spike_block_render` |",
             drift.check_render_order_doc, "render layer 22 names `spike_block_render`, which `render_spike_blocks()`"),
            ("c-concepts.md", "`campaign_catalog_load()` in `src/levels/campaign_catalog.c`",
             "`campaign_catalog_load()` in `src/levels/level_session.c`", drift.check_function_locations,
             "`campaign_catalog_load()` is not defined in `src/levels/level_session.c`"),
            ("c-concepts.md", "`undo_group_begin()` and `undo_try_push()` in `src/editor/undo.c`",
             "`undo_group_begin()` and `editor_push()` in `src/editor/undo.c`", drift.check_function_locations,
             "`editor_push()` is not defined in `src/editor/undo.c`"),
            ("entity-walkthrough.md", "`level_validate_runtime()` (`src/levels/level_validate.c`",
             "`level_validate_runtime()` (`src/levels/level_check.c`", drift.check_function_locations,
             "`src/levels/level_check.c` does not exist"),
            ("index.md", "33 render layers drawn", "32 render layers drawn",
             drift.check_content_counts, "says 32 render layers; the render order table"),
            ("developer-guide.md", "The full 33-layer order", "The full 34-layer order",
             drift.check_content_counts, "says 34 render layers"),
            ("architecture.md", "| 33 | Debug overlay", "| 34 | Debug overlay",
             drift.check_content_counts, "must number its layers 1..N"),
            ("testing.md", "Builds and runs %d native regression binaries" % len(drift.makefile_test_targets()),
             "Builds and runs %d native regression binaries" % (len(drift.makefile_test_targets()) - 1),
             drift.check_test_count_mentions, "docs/wiki/testing.md: stale make test count"),
        ]
        original_read = drift.read
        for name, old, new, check, expected in cases:
            with self.subTest(name=name):
                target = drift.DOCS / name
                self.assertIn(old, original_read(target))

                def mutated(path):
                    text = original_read(path)
                    return text.replace(old, new) if path == target else text

                drift.FAILURES.clear()
                with patch.object(drift, "read", side_effect=mutated):
                    check()
                self.assertTrue(any(expected in error for error in drift.FAILURES), drift.FAILURES)
        drift.FAILURES.clear()

    def test_code_tables_must_match_the_manual(self):
        # The same gates from the other side: the manual stays as it is and a
        # table in the code loses a row, has two rows swapped, or is renamed.
        fish = '    { "fish",                update_fish               },\n'
        faster_fish = '    { "faster fish",         update_faster_fish        },\n'
        player_layer = '    { 30, "player",               render_player            },\n'
        cases = [
            ("src/core/game_update.c", '    { "collision",           update_collision          },\n', "",
             drift.check_update_order_doc, "has 20 rows; `s_update_steps` in src/core/game_update.c has 19"),
            ("src/core/game_update.c", fish + faster_fish, faster_fish + fish,
             drift.check_update_order_doc, "update row 5 is `fish`, but row 5 of `s_update_steps`"),
            ("src/core/game_update.c", "UpdateStep s_update_steps[]", "UpdateStep s_steps[]",
             drift.check_update_order_doc, "no `s_update_steps` table found"),
            ("src/render/game_render.c", player_layer, "",
             drift.check_render_order_doc, "has 33 layers; `s_render_layers` in src/render/game_render.c has 32"),
            ("src/render/game_render.c", player_layer, "",
             drift.check_render_order_doc, "`s_render_layers` must number its layers 1..N in order"),
            ("src/render/game_render.c", '"fish",                 render_fish ', '"sharks",               render_fish ',
             drift.check_render_order_doc, "but layer 19 of `s_render_layers` in src/render/game_render.c is `sharks`"),
            ("src/render/game_render.c", "    fish_render(draw, count,", "    faster_fish_render(draw, count,",
             drift.check_render_order_doc, "render layer 19 names `fish_render`, which `render_fish()`"),
            ("src/render/game_render.c", "    fish_render(draw, count,", "    faster_fish_render(draw, count,",
             drift.check_render_order_doc, "`render_fish()` (layer 19) calls `faster_fish_render`, which is missing"),
            ("src/render/game_render.c", "    draw_overlay(gs);\n",
             "    player_render(&gs->world.player, cam_x);\n    draw_overlay(gs);\n",
             drift.check_render_order_doc, "game_render_frame() calls `player_render` itself"),
            ("src/render/game_render.c", "RenderLayer s_render_layers[]", "RenderLayer s_layers[]",
             drift.check_render_order_doc, "no `s_render_layers` table found"),
        ]
        original_read = drift.read
        for rel, old, new, check, expected in cases:
            with self.subTest(source=rel, expected=expected):
                target = ROOT / rel
                self.assertIn(old, original_read(target))

                def mutated(path):
                    text = original_read(path)
                    return text.replace(old, new) if path == target else text

                drift.FAILURES.clear()
                with patch.object(drift, "read", side_effect=mutated):
                    check()
                self.assertTrue(any(expected in error for error in drift.FAILURES), drift.FAILURES)
        drift.FAILURES.clear()

    def test_stale_stack_claims_fail(self):
        # The maintainer pages and STATE.md quote pins. A rewritten version,
        # a WAV description, or an old regression-binary count must fail drift.
        original_read = drift.read
        raylib = json.loads(original_read(ROOT / "vendor" / "raylib" / "manifest.json"))["version"]
        count = len(drift.makefile_test_targets())
        cases = [
            (ROOT / ".specs" / "project" / "STATE.md", f"raylib {raylib}", "raylib 1.0",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / ".specs" / "project" / "STATE.md", "twelve QOA files", "twelve WAVs",
             drift.check_state_stack_claims, "must name the QOA files"),
            # Every page that quotes the raylib pin, in each spelling it uses.
            (ROOT / "README.md", f"| raylib | {raylib},", "| raylib | 1.0,",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / "README.md", f"pinned raylib {raylib} source", "pinned raylib 1.0 source",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / "THIRD_PARTY_NOTICES.md", f"raylib {raylib}", "raylib 1.0",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / ".specs" / "project" / "PROJECT.md", f"raylib {raylib}", "raylib 1.0",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / "docs" / "wiki" / "build-system.md", f"raylib **{raylib}**", "raylib **1.0**",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / ".specs" / "features" / "level-editor" / "design.md", f"raylib {raylib}", "raylib 1.0",
             drift.check_state_stack_claims, "says raylib 1.0"),
            (ROOT / "docs" / "README.md", "does not run on pushes to `main`",
             "checks every `main` push",
             drift.check_docs_readme_workflow, "does not run on pushes to `main`"),
            # The toolchain pages name the docs site's packages but no versions.
            (ROOT / "docs" / "README.md", "The frontend versions (Astro,", "Astro **7.4** (Astro,",
             drift.check_frontend_versions, "docs/README.md: quotes a version for astro"),
            (ROOT / "docs" / "wiki" / "build-system.md", "and TypeScript) are the",
             "and TypeScript **6.0**) are the",
             drift.check_frontend_versions, "build-system.md: quotes a version for typescript"),
            (ROOT / "docs" / "README.md", "TypeScript", "TS",
             drift.check_frontend_versions, "docs/README.md: the toolchain paragraph must still name typescript"),
            (ROOT / "Makefile", f"{count}-regression-binary", f"{count - 1}-regression-binary",
             drift.check_native_test_counts, f"says {count - 1}-regression-binary"),
            # The feature specs are checked too, in the "N-native-binary" spelling as well.
            (ROOT / ".specs" / "features" / "level-editor" / "tasks.md", f"runs {count} native binaries",
             "runs 15 native binaries", drift.check_native_test_counts, "says 15 native"),
            (ROOT / ".specs" / "project" / "PROJECT.md", f"{count}-native-binary", "15-native-binary",
             drift.check_native_test_counts, "says 15 native"),
            (ROOT / ".specs" / "features" / "level-editor" / "tasks.md", "`src/shared/serializer*.c`",
             "`src/editor/serializer.*`", drift.check_src_paths_exist,
             "`src/editor/serializer.*` matches no file"),
        ]
        for target, old, new, check, expected in cases:
            with self.subTest(expected=expected):
                self.assertIn(old, original_read(target))

                def mutated(path, target=target, old=old, new=new):
                    text = original_read(path)
                    return text.replace(old, new) if path == target else text

                drift.FAILURES.clear()
                with patch.object(drift, "read", side_effect=mutated):
                    check()
                self.assertTrue(any(expected in error for error in drift.FAILURES), drift.FAILURES)
        drift.FAILURES.clear()

    def test_dependency_bumps_need_no_docs_edit(self):
        """What Renovate changes for a docs-site bump or a Node bump passes drift on its own."""
        real_read = drift.read
        lock_path = ROOT / "docs" / "bun.lock"
        lock = real_read(lock_path)
        self.assertIn('"typescript": ["typescript@', lock)

        def bumped_lock(path):
            text = real_read(path)
            if path == lock_path:
                # TypeScript 7 and a minor Astro bump, as bun would record them.
                text = re.sub(r'"typescript": \["typescript@[^"]+"', '"typescript": ["typescript@7.0.1"', text)
                text = re.sub(r'"astro": \["astro@[^"]+"', '"astro": ["astro@7.9.0"', text)
            return text

        with patch.object(drift, "read", bumped_lock), patch.object(drift, "FAILURES", []):
            self.assertEqual(drift.locked_frontend_versions()["typescript"], "7.0.1")
            drift.check_frontend_versions()
            self.assertEqual(drift.FAILURES, [])

        # Node: .node-version plus the mentions renovate.json's Node manager
        # rewrites, all moved to one new version, pass together.
        pin = real_read(ROOT / ".node-version").strip()
        manager = next(item for item in json.loads(real_read(ROOT / "renovate.json"))["customManagers"]
                       if item.get("depNameTemplate") == "node")
        pattern = re.compile(manager["matchStrings"][0].replace("(?<currentValue>", "(?P<currentValue>"))
        mentions = {rel: real_read(ROOT / rel) for rel in drift.NODE_MENTION_PAGES}
        for rel, text in mentions.items():
            self.assertTrue(pattern.search(text), f"renovate.json's Node manager matches nothing in {rel}")

        def node_bump(path):
            text = real_read(path)
            if path == ROOT / ".node-version":
                return "99.1.2\n"
            rel = path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else ""
            if rel in mentions:
                text = pattern.sub(lambda m: m.group(0).replace(m.group("currentValue"), "99.1.2"), text)
            return text

        with patch.object(drift, "read", node_bump), patch.object(drift, "FAILURES", []):
            drift.check_readme_prerequisites()
            self.assertEqual(drift.FAILURES, [])
        self.assertTrue(pin)

    def test_script_test_lists_must_match_the_makefile(self):
        """Node/Python tests: files in tests/, Makefile lists and docs agree."""
        real_read = drift.read

        def failures_with(replacements):
            def read(path):
                text = real_read(path)
                for rel, old, new in replacements:
                    if path == ROOT / rel:
                        self.assertIn(old, text, f"test is stale: {old!r} is not in {rel}")
                        text = text.replace(old, new)
                return text
            with patch.object(drift, "read", read), patch.object(drift, "FAILURES", []):
                drift.check_script_test_counts()
                return list(drift.FAILURES)

        own = [item for item in failures_with([])]
        self.assertEqual(own, [], "the repository's own test lists are out of step")
        node, python = drift.makefile_script_tests()
        self.assertIn("tests/boot_test.cjs", node)
        self.assertIn("tests/parser_validator_test.py", python)
        self.assertNotIn("tests/docs_checks_test.py", python, "it runs from bun run check-site")

        cases = [
            # The drift this check was written for: the README's count.
            ([("README.md", "its seven JavaScript host-contract tests", "its four JavaScript host-contract tests")],
             f"says four Node tests; the Makefile runs {len(node)}"),
            ([(".specs/project/STATE.md", "seven Node tests", "5 Node tests")],
             f"says 5 Node tests; the Makefile runs {len(node)}"),
            # A test file that exists but that no target runs.
            ([("Makefile", "tests/audio_unlock_test.cjs", "")],
             "tests/audio_unlock_test.cjs: no make target runs this test"),
            ([("Makefile", "tests/doctor_test.py", "")],
             "tests/doctor_test.py: no make target runs this test"),
            # A path in the Makefile with no file behind it.
            ([("Makefile", "tests/doctor_test.py", "tests/doctors_test.py")],
             "Makefile: runs tests/doctors_test.py, which does not exist"),
            # A test the docs forgot (STATE.md once listed half of them).
            ([(".specs/project/STATE.md", "`tests/coverage_baseline_test.py`, ", "")],
             "STATE.md: the `- Tests:` line does not list `tests/coverage_baseline_test.py`"),
            ([("docs/wiki/testing.md", "`tests/boot_test.cjs`", "`tests/boot.cjs`")],
             "docs/wiki/testing.md: does not list `tests/boot_test.cjs`"),
            ([("docs/wiki/build-system.md", "`tests/wasm_artifacts_test.py`", "the artifact test")],
             "docs/wiki/build-system.md: does not list `tests/wasm_artifacts_test.py`"),
            # The one test that runs from the docs site's check-site script.
            ([("docs/package.json", "../tests/docs_checks_test.py", "../tests/other.py")],
             "tests/docs_checks_test.py: no make target runs this test"),
        ]
        for replacements, expected in cases:
            with self.subTest(expected=expected):
                found = failures_with(replacements)
                self.assertTrue(any(expected in item for item in found), found)

    def test_ci_node_version_has_one_source(self):
        """README and workflows follow .node-version."""
        real_read = drift.read

        def failures_with(rel, old, new):
            def read(path):
                text = real_read(path)
                if path == ROOT / rel:
                    self.assertIn(old, text, f"test is stale: {old!r} is not in {rel}")
                    text = text.replace(old, new)
                return text
            with patch.object(drift, "read", read), patch.object(drift, "FAILURES", []):
                drift.check_readme_prerequisites()
                return list(drift.FAILURES)

        pin = (ROOT / ".node-version").read_text(encoding="utf-8").strip()
        self.assertEqual(failures_with("README.md", "README", "README"), [])
        cases = [
            ("README.md", f"CI uses Node {pin}", "CI uses Node 1.2.3", f"CI uses Node.js 1.2.3; .node-version says {pin}"),
            ("docs/README.md", f"CI pins Node **{pin}**", "CI pins Node **1.2.3**",
             f"docs/README.md: says CI uses Node.js 1.2.3; .node-version says {pin}"),
            ("docs/wiki/build-system.md", f"CI uses Node **{pin}**", "CI uses Node **1.2.3**",
             f"build-system.md: says CI uses Node.js 1.2.3; .node-version says {pin}"),
            ("docs/wiki/build-system.md", f"CI uses Node **{pin}**", "CI uses a recent Node",
             "build-system.md: must quote the Node.js version CI uses"),
            (".node-version", pin, "latest", ".node-version: must hold the Node.js version CI uses"),
            (".github/workflows/docs.yml", "node-version-file: .node-version", "node-version: '20.0.0'",
             "docs.yml: use `node-version-file: .node-version`"),
            (".github/workflows/build.yml", "node-version-file: .node-version", "check-latest: true",
             "build.yml: every actions/setup-node step must read .node-version"),
        ]
        for rel, old, new, expected in cases:
            with self.subTest(expected=expected):
                found = failures_with(rel, old, new)
                self.assertTrue(any(expected in item for item in found), found)

    def test_function_locations_on_the_current_manual(self):
        # Every "`foo()` in `src/...`" claim in the manual holds today, and the
        # pattern sees the claims (so a regex that matched nothing would fail).
        drift.FAILURES.clear()
        drift.check_function_locations()
        self.assertEqual(drift.FAILURES, [])
        text = drift.read(drift.DOCS / "c-concepts.md")
        claims = [match.group(1) for match in drift.FUNCTION_LOCATION_RE.finditer(text)]
        self.assertIn("`campaign_manifest_load_entries()`", claims)
        self.assertIn("`texture_load()` and `texture_unload()`", claims)

    def test_function_definition_lookup(self):
        source = "static int\nhelper(void)\n{\n    return other(1);\n}\n#define MACRO(x) (x)\n"
        self.assertTrue(drift.file_defines_function(source, "helper"))
        self.assertTrue(drift.file_defines_function(source, "MACRO"))
        # A call inside a body is not a definition.
        self.assertFalse(drift.file_defines_function(source, "other"))
        # Nor is a call on the same file-scope line as another definition.
        one_line = "int wrapper(void) { return target(); }\nint target(void);\n"
        self.assertTrue(drift.file_defines_function(one_line, "wrapper"))
        self.assertTrue(drift.file_defines_function(one_line, "target"))
        self.assertFalse(drift.file_defines_function(one_line.splitlines()[0], "target"))

    def test_code_fences_close_like_commonmark(self):
        # A shorter or different fence line inside a fence is content, so the
        # prose after the real closing fence is still read as prose.
        text = "````md\n```\n`inside`\n````\n`after`\n~~~\n```\n~~~\n`last`\n"
        spans, fenced = drift.split_code(text)
        self.assertEqual([span for _, span in spans], ["after", "last"])
        self.assertEqual([line for _, line in fenced], ["```", "`inside`", "```"])

    def test_google_fonts_urls_fail_in_sources(self):
        # The real sources are clean, without building the site.
        self.assertEqual(site.check_font_sources(ROOT), [])
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            (root / "tools").mkdir()
            (root / "docs" / "node_modules" / "pkg").mkdir(parents=True)
            (root / "docs" / "node_modules" / "pkg" / "a.css").write_text(
                "@import url(https://fonts.googleapis.com/css2);", encoding="utf-8")
            (root / "tools" / "card.html").write_text(
                '<link href="https://fonts.googleapis.com/css2?family=X">\n'
                "<style>@font-face { src: url(//fonts.gstatic.com/x.woff2); }</style>\n",
                encoding="utf-8")
            failures = site.check_font_sources(root)
        self.assertEqual([item.split(": ")[0] for item in failures],
                         ["tools/card.html:1", "tools/card.html:2"], failures)


    def mutated_failures(self, check, target, old, new):
        """FAILURES from `check` with `old` replaced by `new` in one file."""
        original_read = drift.read
        self.assertIn(old, original_read(target))

        def mutated(path):
            text = original_read(path)
            return text.replace(old, new) if path == target else text

        drift.FAILURES.clear()
        with patch.object(drift, "read", side_effect=mutated):
            check()
        found = list(drift.FAILURES)
        drift.FAILURES.clear()
        return found

    def test_every_source_file_starts_with_a_summary(self):
        drift.FAILURES.clear()
        drift.check_source_headers()
        self.assertEqual(drift.FAILURES, [])
        header = drift.read(ROOT / "src" / "core" / "game_overlay.h").split("*/\n", 1)[0] + "*/\n"
        found = self.mutated_failures(drift.check_source_headers, ROOT / "src" / "core" / "game_overlay.h",
                                      header, "")
        self.assertTrue(any("src/core/game_overlay.h: must start with a module summary comment" in item
                            and "`#pragma once`" in item for item in found), found)
        # Without git the files on disk are listed instead.
        with patch.object(drift, "run_git", return_value=None):
            self.assertIn("src/core/game_overlay.h", drift.tracked_source_files())

    def test_generated_sound_claims_follow_assets(self):
        index = ROOT / "docs" / "wiki" / "index.md"
        cases = [
            ("The 12 generated QOA files", "The 12 generated WAVs", "calls the generated sounds WAV"),
            ("The 12 generated QOA files", "The 11 generated QOA files", "says 11 generated sounds"),
        ]
        for old, new, expected in cases:
            with self.subTest(expected=expected):
                found = self.mutated_failures(drift.check_generated_sound_format, index, old, new)
                self.assertTrue(any(expected in item for item in found), found)

    def test_enemy_and_hazard_counts_follow_the_entity_enum(self):
        drift.FAILURES.clear()
        drift.check_entity_type_counts()
        self.assertEqual(drift.FAILURES, [])
        self.assertEqual(len(drift.entity_groups()["enemy"]), 6)
        index = ROOT / "docs" / "wiki" / "index.md"
        state = ROOT / ".specs" / "project" / "STATE.md"
        editor = ROOT / "src" / "editor" / "editor.h"
        cases = [
            (index, "Six enemy types", "Five enemy types", "says Five enemy types"),
            (index, "7 hazard types", "8 hazard types", "says 8 hazard types"),
            (state, "| Hazard types | 7 |", "| Hazard types | 6 |", "Hazard types row says 6"),
            (state, "fish, faster_fish |", "fish |", "Enemy types row says 6 (spider"),
            # The code side: an enemy kind removed from the enum.
            (editor, "    ENT_FASTER_FISH,", "", "says Six enemy types; the editor's entity enum has 5"),
        ]
        for target, old, new, expected in cases:
            with self.subTest(expected=expected):
                found = self.mutated_failures(drift.check_entity_type_counts, target, old, new)
                self.assertTrue(any(expected in item for item in found), found)

    def test_in_progress_rows_name_open_branches(self):
        state = ROOT / ".specs" / "project" / "STATE.md"
        anchor = "| Item | Status | Notes |\n|------|--------|-------|\n"
        row = anchor + "| Something | In progress (branch feat/x) | notes |\n"

        def fake_git(remote_branches, cherry="", current="feat/other"):
            def run(*args):
                if args[:3] == ("branch", "-r", "--list"):
                    return args[3] + "\n" if args[3] in remote_branches else ""
                if args[0] == "rev-parse":
                    return current + "\n"
                if args[0] == "cherry":
                    return cherry
                return None
            return run

        cases = [
            ("deleted after merge", fake_git({"origin/main"}), "origin/feat/x does not exist"),
            ("rebase-merged", fake_git({"origin/main", "origin/feat/x"}, cherry="- abc\n- def\n"),
             "already on origin/main"),
            ("still open", fake_git({"origin/main", "origin/feat/x"}, cherry="- abc\n+ def\n"), None),
            ("checked out", fake_git({"origin/main"}, current="feat/x"), None),
            ("shallow CI clone", fake_git(set()), None),
            ("no git", lambda *args: None, None),
        ]
        for name, runner, expected in cases:
            with self.subTest(name), patch.object(drift, "run_git", side_effect=runner):
                found = self.mutated_failures(drift.check_in_progress_branches, state, anchor, row)
                if expected is None:
                    self.assertEqual(found, [])
                else:
                    self.assertTrue(any(expected in item for item in found), found)

    def test_module_graph_reads_includes_and_the_makefile(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import gen_module_graph as graph
        with tempfile.TemporaryDirectory() as scratch:
            src = Path(scratch) / "src"
            (src / "core").mkdir(parents=True)
            (src / "shared").mkdir()
            (src / "game.h").write_text('/* g */\n#include "shared/util.h"\n', encoding="utf-8")
            (src / "core" / "loop.c").write_text(
                '/* l */\n#include "../game.h"\n#include "loop.h"\n#include "tomlc17.h"\n', encoding="utf-8")
            (src / "core" / "loop.h").write_text("/* l */\n", encoding="utf-8")
            (src / "shared" / "util.h").write_text("/* u */\n", encoding="utf-8")
            (src / "levels" / "exported").mkdir(parents=True)
            (src / "levels" / "exported" / "00_sandbox_01.h").write_text("/* x */\n", encoding="utf-8")
            (src / "levels" / "exported" / "00_sandbox_01.c").write_text(
                '#include "00_sandbox_01.h"\n#include "../../game.h"\n', encoding="utf-8")
            edges = graph.include_edges(src)
            sources = graph.source_files(src)
        self.assertFalse(any("exported" in str(p) for p in sources))
        self.assertEqual(edges, {"src": {"src/shared"}, "src/core": {"src"}, "src/shared": set()})
        self.assertIn("`src/shared/serializer.c`", graph.render())
        self.assertIsNone(graph.replace_block("no markers", "x"))
        page = f"a\n{graph.START}\nold\n{graph.END}\nb"
        self.assertEqual(graph.replace_block(page, "NEW"), "a\nNEW\nb")

    def test_web_csp_strict_allowlist_and_site_404_ga_policy(self):
        base = '<meta http-equiv="Content-Security-Policy" content="{csp}">'
        good_csp = (
            "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; "
            "style-src 'self' 'unsafe-inline'; font-src 'self'; "
            "connect-src 'self'; img-src 'self' data: blob:; "
            "media-src 'self' blob:; object-src 'none'; base-uri 'none'; form-action 'none'"
        )
        self.assertEqual(web_csp.problems(base.format(csp=good_csp)), [])
        bad_csp = good_csp.replace("'wasm-unsafe-eval'", "'wasm-unsafe-eval' https://evil.example")
        self.assertTrue(any("unexpected source" in e for e in web_csp.problems(base.format(csp=bad_csp))))
        self.assertTrue(any("'unsafe-inline'" in e for e in web_csp.problems(
            base.format(csp=good_csp.replace("'self'", "'self' 'unsafe-inline'"))
        )))
        # Extra script host is allowed only when opted in by check_page_csp(allow_ga=True) with GA script present.
        ga_host = "https://www.googletagmanager.com"
        ga_csp = (
            f"default-src 'self'; script-src 'self' {ga_host}; "
            "style-src 'self' 'unsafe-inline'; font-src 'self'; "
            "connect-src 'self' https://www.google-analytics.com; img-src 'self' data: blob:; "
            "media-src 'self' blob:; object-src 'none'; base-uri 'none'; form-action 'none'"
        )
        doc_no_ga = f"<html><head>{base.format(csp=ga_csp)}</head><body><h1>Doc</h1></body></html>"
        errs = site.check_page_csp("docs/index.html", doc_no_ga, site.Page(doc_no_ga), allow_wasm=False, allow_ga=True)
        self.assertTrue(any("without a GA script" in e for e in errs), errs)
        doc_with_ga = (
            f"<html><head>{base.format(csp=ga_csp)}"
            f'<script async src="{ga_host}/gtag/js?id=G-TEST"></script>'
            "</head><body><h1>Doc</h1></body></html>"
        )
        self.assertEqual(
            site.check_page_csp("docs/index.html", doc_with_ga, site.Page(doc_with_ga), allow_wasm=False, allow_ga=True),
            [],
        )
        # Allowed on index.html only when the GA script is present; still disallowed on 404.html.
        home_ga_csp = ga_csp.replace("script-src 'self'", "script-src 'self' 'wasm-unsafe-eval'")
        home_no_ga = f"<html><head>{base.format(csp=home_ga_csp)}</head><body><h1>Home</h1></body></html>"
        home_no_ga_errs = site.check_page_csp(
            "index.html", home_no_ga, site.Page(home_no_ga), allow_wasm=True, allow_ga=True
        )
        self.assertTrue(any("without a GA script" in e for e in home_no_ga_errs), home_no_ga_errs)
        home_with_ga = (
            f"<html><head>{base.format(csp=home_ga_csp)}"
            f'<script async src="{ga_host}/gtag/js?id=G-TEST"></script>'
            "</head><body><h1>Home</h1></body></html>"
        )
        self.assertEqual(
            site.check_page_csp("index.html", home_with_ga, site.Page(home_with_ga), allow_wasm=True, allow_ga=True),
            [],
        )
        err_404 = site.check_page_csp("404.html", doc_with_ga, site.Page(doc_with_ga), allow_wasm=False, allow_ga=False)
        self.assertTrue(any("must not load Google Analytics" in e for e in err_404), err_404)
        # Consent Mode v2 bootstrap (<script data-ga-id="G-...">) is treated identically.
        consent_script = '<script data-ga-id="G-TEST">window.dataLayer=[];</script>'
        consent_hash = web_csp.inline_script_hashes(consent_script)[0]
        home_consent_csp = home_ga_csp.replace("script-src 'self'", f"script-src 'self' {consent_hash}")
        home_with_consent = (
            f"<html><head>{base.format(csp=home_consent_csp)}</head><body><h1>Home</h1>{consent_script}</body></html>"
        )
        self.assertEqual(
            site.check_page_csp("index.html", home_with_consent, site.Page(home_with_consent), allow_wasm=True, allow_ga=True),
            [],
        )
        consent_404_errs = site.check_page_csp(
            "404.html", home_with_consent, site.Page(home_with_consent), allow_wasm=False, allow_ga=False
        )
        self.assertTrue(any("must not load Google Analytics" in e for e in consent_404_errs), consent_404_errs)

        # Synthetic site check covers 404.html checks (noindex, broken link, sitemap exclusion).
        with tempfile.TemporaryDirectory() as scratch:
            out = Path(scratch)
            (out / "og.png").write_bytes(b"PNG")
            doc_csp = good_csp.replace(" 'wasm-unsafe-eval'", "")
            def page_html(rel_url: str, title: str, extra_head: str = "", body: str = "") -> str:
                csp = good_csp if rel_url == site.SITE else doc_csp
                canonical = "" if "noindex" in extra_head else f'<link rel="canonical" href="{rel_url}"><meta property="og:url" content="{rel_url}">'
                return (
                    f'<!doctype html><html><head><meta http-equiv="Content-Security-Policy" content="{csp}">'
                    f'{canonical}<meta name="description" content="desc {title}"><meta property="og:description" content="desc {title}">'
                    f'<meta name="twitter:description" content="desc {title}"><meta property="og:image" content="{site.SITE}og.png">'
                    f'<meta name="twitter:image" content="{site.SITE}og.png">{extra_head}</head><body>{body}</body></html>'
                )
            (out / "index.html").write_text(page_html(site.SITE, "Home"), encoding="utf-8")
            (out / "404.html").write_text(
                page_html(site.SITE + "404.html", "404", '<meta name="robots" content="index">', '<a href="missing/">x</a>'),
                encoding="utf-8",
            )
            urls = [site.SITE]
            for source in sorted((ROOT / "docs/wiki").glob("*.md")):
                route = "docs/" if source.stem == "index" else f"docs/{source.stem}/"
                (out / route).mkdir(parents=True, exist_ok=True)
                heading = re.search(r"^# (.+)$", source.read_text(encoding="utf-8"), re.M)
                text = heading.group(1) if heading else source.stem
                (out / route / "index.html").write_text(
                    page_html(site.SITE + route, route, body=f"<h1>{text}</h1>"), encoding="utf-8"
                )
                urls.append(site.SITE + route)
            (out / "robots.txt").write_text(f"Sitemap: {site.SITE}sitemap-index.xml\n", encoding="utf-8")
            (out / "sitemap-index.xml").write_text(
                f"<sitemapindex><sitemap><loc>{site.SITE}sitemap-0.xml</loc></sitemap></sitemapindex>",
                encoding="utf-8",
            )
            (out / "sitemap-0.xml").write_text(
                "<urlset>" + "".join(f"<url><loc>{u}</loc></url>" for u in urls) + "</urlset>",
                encoding="utf-8",
            )
            site_errs = site.check_site(out)
            self.assertTrue(any("404.html: missing noindex" in e for e in site_errs), site_errs)
            self.assertTrue(any("404.html: missing target missing/" in e for e in site_errs), site_errs)

    def test_drift_precision_and_new_gates(self):
        # Word/hyphen boundary check in source file map: `renderer.c` does not satisfy `render.c` (TW-09).
        real_read = drift.read
        def fake_src_map(path):
            text = real_read(path)
            if path == drift.DOCS / "source-files.md":
                return text.replace("game_render", "game_renderer")
            return text
        with patch.object(drift, "read", side_effect=fake_src_map), patch.object(drift, "FAILURES", []):
            drift.check_source_file_map()
            self.assertTrue(any("game_render" in f for f in drift.FAILURES), drift.FAILURES)

        # Indented YAML `on:` parser reads (every_pr, main_push, has_paths) and ignores step bodies.
        fake_wf = (
            "name: Fake\n"
            "on:\n"
            "  pull_request:\n"
            "jobs:\n"
            "  test:\n"
            "    steps:\n"
            "      - run: |\n"
            "          echo 'push: main'\n"
            "          # paths:\n"
        )
        with patch.object(drift, "read", return_value=fake_wf):
            self.assertEqual(drift.workflow_triggers("fake.yml"), (True, False, False))
        fake_filtered = "on:\n  pull_request:\n    paths:\n      - 'docs/**'\njobs:\n  x: {}\n"
        with patch.object(drift, "read", return_value=fake_filtered):
            self.assertEqual(drift.workflow_triggers("fake.yml"), (False, False, True))

        # C lexer ignores string literals and comments inside table initializers.
        c_src = (
            'static Step tbl[] = {\n'
            '    /* { "commented", nope }, */\n'
            '    { "real /* kept */", real_fn },\n'
            '};\n'
        )
        self.assertEqual(drift.c_table_rows(c_src, "tbl"), [['real /* kept */', 'real_fn']])
        fn_src = 'void foo(void)\n{\n    const char *s = "}";\n    bar();\n}\n'
        bodies = drift.c_function_bodies(fn_src)
        self.assertIn("bar()", bodies["foo"])

        # Bun version workflow parity (DS-15).
        def bad_bun(path):
            text = real_read(path)
            if path.name == "build.yml":
                return re.sub(r"bun-version:\s*\S+", "bun-version: 0.0.1", text, count=1)
            return text
        with patch.object(drift, "read", side_effect=bad_bun), patch.object(drift, "FAILURES", []):
            drift.check_bun_pins()
            self.assertTrue(any("bun-version 0.0.1" in f for f in drift.FAILURES), drift.FAILURES)

if __name__ == "__main__":
    unittest.main()
