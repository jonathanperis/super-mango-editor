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

        # Tailwind and its Vite plugin on different lines still fail.
        def split_tailwind(path):
            text = real_read(path)
            if path == lock_path:
                text = re.sub(r'"tailwindcss": \["tailwindcss@[^"]+"', '"tailwindcss": ["tailwindcss@9.9.0"', text)
            return text

        with patch.object(drift, "read", split_tailwind), patch.object(drift, "FAILURES", []):
            drift.check_frontend_versions()
            self.assertTrue(any("different major.minor" in item for item in drift.FAILURES), drift.FAILURES)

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
            ([("README.md", "its six JavaScript host-contract tests", "its four JavaScript host-contract tests")],
             f"says four Node tests; the Makefile runs {len(node)}"),
            ([(".specs/project/STATE.md", "six Node tests", "5 Node tests")],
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
        self.assertIn("`campaign_manifest_parse_text()`", claims)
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

    def clean_failures(self, check):
        drift.FAILURES.clear()
        check()
        found = list(drift.FAILURES)
        drift.FAILURES.clear()
        return found

    def test_all_github_workflows_must_be_documented(self):
        self.assertEqual(self.clean_failures(drift.check_cli_and_workflows), [])
        workflows = sorted(p.name for p in (ROOT / ".github" / "workflows").glob("*.yml"))
        self.assertGreaterEqual(len(workflows), 7)

        build_doc = ROOT / "docs" / "wiki" / "build-system.md"
        readme = ROOT / "README.md"
        for workflow in ("bench.yml", "fuzz.yml", "mutation.yml", "static-analysis.yml"):
            with self.subTest(doc="build-system", workflow=workflow):
                found = self.mutated_failures(drift.check_cli_and_workflows, build_doc, f"`{workflow}`", "`removed`")
                self.assertTrue(any(f"docs/wiki/build-system.md: workflow docs missing `{workflow}`" in item
                                    for item in found), found)
            with self.subTest(doc="README", workflow=workflow):
                found = self.mutated_failures(drift.check_cli_and_workflows, readme, f"`{workflow}`", "`removed`")
                self.assertTrue(any(f"README.md: workflow docs missing `{workflow}`" in item
                                    for item in found), found)

        # Synthetic repo check: any new *.yml added under .github/workflows/ is discovered dynamically.
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            (root / ".github" / "workflows").mkdir(parents=True)
            (root / "docs" / "wiki").mkdir(parents=True)
            (root / ".github" / "workflows" / "nightly.yml").write_text("on: workflow_dispatch\n", encoding="utf-8")
            (root / "README.md").write_text("CI: `nightly.yml`\n", encoding="utf-8")
            (root / "docs" / "wiki" / "source-files.md").write_text("CLI: `--seed`\n", encoding="utf-8")
            (root / "docs" / "wiki" / "build-system.md").write_text(
                "Astro 7 Vite 8 Rolldown Sätteri Markdown processor output: \"static\" "
                "src/fetch.ts is not used.\n",
                encoding="utf-8",
            )
            with patch.object(drift, "ROOT", root), patch.object(drift, "DOCS", root / "docs" / "wiki"):
                found = self.clean_failures(drift.check_cli_and_workflows)
            self.assertEqual(found, ["docs/wiki/build-system.md: workflow docs missing `nightly.yml`"])

    def test_glossary_cli_flags_match_main_c(self):
        self.assertEqual(self.clean_failures(drift.check_glossary_flags), [])
        glossary = ROOT / "docs" / "wiki" / "glossary.md"
        glossary_text = drift.read(glossary)
        self.assertIn("`--smoke-test-frames`", glossary_text)
        self.assertIn("`--replay-script`", glossary_text)

        for old, new, expected in [
            ("`--replay-script`", "`--replay`", "unknown CLI flag `--replay`"),
            ("`--smoke-test-frames`", "`--smoke-test`", "unknown CLI flag `--smoke-test`"),
        ]:
            with self.subTest(old=old, new=new):
                found = self.mutated_failures(drift.check_glossary_flags, glossary, old, new)
                self.assertTrue(any(expected in item for item in found), found)

        main_c = ROOT / "src" / "main.c"
        found = self.mutated_failures(drift.check_glossary_flags, main_c, '"--replay-script"', '"--removed-flag"')
        self.assertTrue(any("unknown CLI flag `--replay-script`" in item for item in found), found)

    def test_testing_md_is_a_checked_learning_page(self):
        self.assertIn("testing.md", drift.LEARNING_PAGES)
        self.assertEqual(self.clean_failures(drift.check_learning_page_functions), [])
        testing_md = ROOT / "docs" / "wiki" / "testing.md"
        found = self.mutated_failures(
            drift.check_learning_page_functions,
            testing_md,
            "## Coverage",
            "## Coverage\n\nCall `palette_reset_for_test()` first.",
        )
        self.assertTrue(any("docs/wiki/testing.md:" in item and "`palette_reset_for_test()` is not defined" in item
                            for item in found), found)

    def test_duplicate_markdown_headings(self):
        self.assertEqual(self.clean_failures(drift.check_duplicate_headings), [])
        testing_md = ROOT / "docs" / "wiki" / "testing.md"

        # Repeated ### subsection names under different ## parents and # comments inside fences are valid.
        valid_extra = (
            "\n## First Extra Section\n\n### Shared Subsection\n\n```sh\n# comment\n# comment\n```\n"
            "\n## Second Extra Section\n\n### Shared Subsection\n"
        )
        found = self.mutated_failures(
            drift.check_duplicate_headings,
            testing_md,
            "## Related Pages",
            valid_extra + "\n## Related Pages",
        )
        self.assertEqual(found, [])

        for old, new, expected in [
            ("## Fuzzing", "## Fuzzing\n\n## Fuzzing", "duplicate heading `## Fuzzing`"),
            ("## Related Pages", "## Fuzzing\n\n## Related Pages", "duplicate heading `## Fuzzing`"),
            ("## Coverage", "## Coverage\n\n### Details\n\n### Details", "duplicate heading `### Details`"),
            ("## Coverage", "## Coverage\n\n#### Note\n\n#### Note", "consecutive duplicate heading `#### Note`"),
        ]:
            with self.subTest(expected=expected):
                found = self.mutated_failures(drift.check_duplicate_headings, testing_md, old, new)
                self.assertTrue(any(expected in item for item in found), found)

    def test_wasm_artifact_parity(self):
        self.assertEqual(self.clean_failures(drift.check_wasm_artifact_parity), [])
        checklist = ROOT / "docs" / "wiki" / "release-checklist.md"
        build_doc = ROOT / "docs" / "wiki" / "build-system.md"
        docs_readme = ROOT / "docs" / "README.md"

        cases = [
            (docs_readme, "super-mango.{html,js,wasm,data} out/super-mango-debug.html",
             "super-mango{,-debug}.{html,js,wasm,data}", "stale `{,-debug}`"),
            (docs_readme, "super-mango.{html,js,wasm,data} out/super-mango-debug.html",
             "super-mango{,-debug}.{html,js,wasm,data}", "super-mango-debug.js"),
            (docs_readme, " out/super-mango-debug.html", "", "Local Game Preview copies"),
            (checklist, "the five output files", "the eight output files", "says eight files; WASM_FILES has 5"),
            (checklist, "does not ship a separate `super-mango-debug.js`",
             "ships a separate `super-mango-debug.js`", "stale `super-mango-debug.js`"),
            (checklist, "`out/super-mango-debug.html`, ", "", "WebAssembly Gates missing `super-mango-debug.html`"),
            (build_doc, "super-mango.{js,wasm,data}",
             "super-mango{,-debug}.{html,js,wasm,data}", "stale `{,-debug}`"),
            (build_doc, "### `make web`", "### `make web`\n\nBuilds 8 output files.", "says 8 files; WASM_FILES has 5"),
        ]
        for target, old, new, expected in cases:
            with self.subTest(target=target.name, expected=expected):
                found = self.mutated_failures(drift.check_wasm_artifact_parity, target, old, new)
                self.assertTrue(any(expected in item for item in found), found)

        with patch.object(drift, "REQUIRED_OUT", ["super-mango.html"]):
            found = self.clean_failures(drift.check_wasm_artifact_parity)
        self.assertTrue(any("REQUIRED_OUT differs from WASM_FILES" in item for item in found), found)

    def test_optional_chunks_initializer_arity(self):
        self.assertEqual(self.clean_failures(drift.check_optional_chunks_docs), [])
        sounds_md = ROOT / "docs" / "wiki" / "sounds.md"
        found = self.mutated_failures(
            drift.check_optional_chunks_docs,
            sounds_md,
            '{ CHUNK_FIELD(<name>), "assets/sounds/<category>/<name>.qoa" },',
            '{ CHUNK_FIELD(<name>), "assets/sounds/<category>/<name>.qoa", "<name>.qoa" },',
        )
        self.assertTrue(any("has 3 fields" in item and "has 2" in item for item in found), found)

        resources_c = ROOT / "src" / "core" / "game_resources.c"
        found = self.mutated_failures(
            drift.check_optional_chunks_docs,
            resources_c,
            "    const char *path;\n} ChunkLoadSpec;",
            "    const char *path;\n    const char *label;\n} ChunkLoadSpec;",
        )
        self.assertTrue(any("has 2 fields" in item and "has 3" in item for item in found), found)

    def test_404_astro_references_world_hearts(self):
        self.assertEqual(self.clean_failures(drift.check_404_astro_hearts), [])
        astro_404 = ROOT / "docs" / "src" / "pages" / "404.astro"
        for new, expected in [
            ("gs-&gt;hearts", "stale `gs->hearts` reference"),
            ("gs->hearts", "stale `gs->hearts` reference"),
            ("hearts", "expected `gs->world.hearts` reference"),
        ]:
            with self.subTest(new=new):
                found = self.mutated_failures(drift.check_404_astro_hearts, astro_404, "gs-&gt;world.hearts", new)
                self.assertTrue(any(expected in item for item in found), found)

        game_h = ROOT / "src" / "game.h"
        found = self.mutated_failures(
            drift.check_404_astro_hearts,
            game_h,
            "    int           hearts;",
            "    int           hp;",
        )
        self.assertTrue(any("expected `int hearts;` inside `GameWorld`" in item for item in found), found)

    def test_website_fonts_provenance(self):
        self.assertEqual(self.clean_failures(drift.check_website_fonts_provenance), [])
        notices = ROOT / "THIRD_PARTY_NOTICES.md"
        provenance = ROOT / "docs" / "wiki" / "asset-provenance.md"

        # Without ## Website fonts in THIRD_PARTY_NOTICES.md, the check degrades cleanly.
        self.assertEqual(
            self.mutated_failures(drift.check_website_fonts_provenance, notices, "## Website fonts", "## Other"),
            [],
        )

        for old, new, expected in [
            ("Website fonts", "Removed", "missing Website fonts row"),
            ("@fontsource/dm-mono", "dm-mono", "missing `@fontsource/dm-mono`"),
        ]:
            with self.subTest(expected=expected):
                found = self.mutated_failures(drift.check_website_fonts_provenance, provenance, old, new)
                self.assertTrue(any(expected in item for item in found), found)

    def test_build_and_renovate_parity(self):
        self.assertEqual(self.clean_failures(drift.check_build_and_renovate_parity), [])
        build_doc = ROOT / "docs" / "wiki" / "build-system.md"
        testing_doc = ROOT / "docs" / "wiki" / "testing.md"
        makefile = ROOT / "Makefile"
        renovate = ROOT / "renovate.json"
        docs_readme = ROOT / "docs" / "README.md"
        docs_pkg = ROOT / "docs" / "package.json"

        cases = [
            (build_doc, "the six fuzz replay programs", "the five fuzz replay programs",
             "says five fuzz replay programs; Makefile FUZZ_HARNESSES has 6"),
            (makefile, "FUZZ_HARNESSES = level profile editor campaign replay bindings",
             "FUZZ_HARNESSES = level profile editor campaign replay bindings extra",
             "Makefile FUZZ_HARNESSES has 7"),
            (build_doc, "Rebuilds and runs `make test-native`", "Rebuilds and runs `make test`",
             "must cite `make test-native`"),
            (testing_doc, "runs `make test-native` there", "runs `make test` there",
             "must cite `make test-native`"),
            (renovate, '"depNameTemplate": "bun"', '"depNameTemplate": "other"',
             "missing `customManagers` entry for `bun`"),
            (build_doc, "Bun **1.4.4**", "Bun 1.4.4", "matching renovate.json's `bun` customManager"),
            (build_doc, "the Bun\nversion quoted", "the tool\nversion quoted",
             "Renovate `customManagers` docs must cover Bun"),
            (docs_readme, "Bun **1.4.4**", "Bun **1.0.0**", "packageManager is 1.4.4"),
        ]
        for target, old, new, expected in cases:
            with self.subTest(target=target.name, expected=expected):
                found = self.mutated_failures(drift.check_build_and_renovate_parity, target, old, new)
                self.assertTrue(any(expected in item for item in found), found)

        # Coordinated Bun bump across package.json, build-system.md, and docs/README.md passes cleanly.
        real_read = drift.read

        def bun_bump(path):
            text = real_read(path)
            if path == docs_pkg:
                return text.replace('"packageManager": "bun@1.4.4"', '"packageManager": "bun@9.8.7"')
            if path in (build_doc, docs_readme):
                return text.replace("Bun **1.4.4**", "Bun **9.8.7**")
            return text

        with patch.object(drift, "read", bun_bump), patch.object(drift, "FAILURES", []):
            drift.check_renovate_bun_parity()
            self.assertEqual(drift.FAILURES, [])

    def test_editor_globs_and_required_constants(self):
        self.assertEqual(self.clean_failures(drift.check_editor_serializer_docs), [])
        self.assertEqual(self.clean_failures(drift.check_constant_values), [])

        level_editor = ROOT / "docs" / "wiki" / "level-editor.md"
        found = self.mutated_failures(
            drift.check_editor_serializer_docs,
            level_editor,
            "`serializer_load_header.c`",
            "`serializer_load_*.c`",
        )
        self.assertTrue(any("stale serializer glob `serializer_load_*.c`" in item for item in found), found)
        self.assertTrue(any("missing serializer module `serializer_load_header.c`" in item for item in found), found)

        found = self.mutated_failures(
            drift.check_editor_serializer_docs,
            level_editor,
            "`serializer_io.c`",
            "`serializer_io.c`, `serializer_missing_*.c`",
        )
        self.assertTrue(any("stale serializer glob `serializer_missing_*.c`" in item for item in found), found)

        constants = ROOT / "docs" / "wiki" / "constants-reference.md"
        for name in (
            "EFFECT_VOICES",
            "COIN_STREAK_GAP_STEPS",
            "COIN_STREAK_MAX_RISE",
            "GHOST_MAX_STEPS",
            "GHOST_WEB_BUDGET",
            "GHOST_FORMAT_VERSION",
            "GHOST_TEXT_MAX",
            "GHOST_COORD_OFFSET",
        ):
            with self.subTest(constant=name):
                found = self.mutated_failures(
                    drift.check_constant_values,
                    constants,
                    f"| `{name}` |",
                    f"| `REMOVED_{name}` |",
                )
                self.assertTrue(any(f"missing required constant row `{name}`" in item for item in found), found)

        found = self.mutated_failures(
            drift.check_constant_values,
            ROOT / "src" / "shared" / "audio.c",
            "#define EFFECT_VOICES 8",
            "#define EFFECT_VOICES 16",
        )
        self.assertTrue(any("`EFFECT_VOICES` is documented as `8`" in item for item in found), found)

if __name__ == "__main__":
    unittest.main()
