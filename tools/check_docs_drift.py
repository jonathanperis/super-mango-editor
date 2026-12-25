#!/usr/bin/env python3
"""Semantic documentation drift checks for the Super Mango docs.

Astro compiles Markdown; check_docs_site.py checks emitted links. This script
catches project-specific drift: undocumented test targets, missing
source-map entries, stale TOML snippets, stale constants, and omitted runtime
flags/workflows. It also cross-checks every manual page against the code:
`make` targets, backticked src/ paths, function names on the learning pages,
documented constant values, the inspector key table and the render order.
"""

from __future__ import annotations

import ast
import json
import re
import shlex
import subprocess
import sys
from pathlib import Path

from mutate import code_mask
from validate_levels import (
    active_asset_paths,
    campaign_manifest_entries,
    load_level,
    load_max_constants,
    validate_schema,
)

try:
    import tomllib
except ModuleNotFoundError:  # pragma: no cover - CI uses Python 3.11+
    sys.stderr.write("check_docs_drift: Python 3.11+ required for tomllib\n")
    sys.exit(2)

ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / "docs" / "wiki"


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def fail(message: str) -> None:
    FAILURES.append(message)


FAILURES: list[str] = []

SCREEN_WORDS = {
    "zero": 0,
    "one": 1,
    "two": 2,
    "three": 3,
    "four": 4,
    "five": 5,
    "six": 6,
    "seven": 7,
    "eight": 8,
    "nine": 9,
    "ten": 10,
    "eleven": 11,
    "twelve": 12,
    "thirteen": 13,
    "fourteen": 14,
    "fifteen": 15,
    "sixteen": 16,
    "seventeen": 17,
    "eighteen": 18,
    "nineteen": 19,
    "twenty": 20,
    "thirty": 30,
    "forty": 40,
    "fifty": 50,
    "sixty": 60,
    "seventy": 70,
    "eighty": 80,
    "ninety": 90,
    "hundred": 100,
}

SCREEN_WORD_PATTERN = "|".join(sorted(SCREEN_WORDS, key=len, reverse=True))
SCREEN_COUNT_RE = re.compile(
    rf"\b((?:\d+|(?:{SCREEN_WORD_PATTERN}))(?:[-\s]+(?:{SCREEN_WORD_PATTERN}))*)\s+screens?\b",
    re.I,
)


def makefile_test_targets() -> list[str]:
    makefile = read(ROOT / "Makefile")
    match = re.search(r"TEST_TARGETS\s*=\s*(.*?)(?=\n[A-Z_]+\s*=)", makefile, re.S)
    if not match:
        fail("Makefile: TEST_TARGETS block not found")
        return []
    return re.findall(r"\$\(OUTDIR\)/([A-Za-z0-9_-]+)", match.group(1))


def check_test_targets_documented() -> None:
    doc = read(DOCS / "build-system.md")
    targets = makefile_test_targets()
    for target in targets:
        if f"`out/{target}`" not in doc:
            fail(f"docs/wiki/build-system.md: missing test target `out/{target}`")
    count_match = re.search(r"Current test binaries \((\d+)\):", doc)
    if not count_match:
        fail("docs/wiki/build-system.md: missing current test binary count")
    elif int(count_match.group(1)) != len(targets):
        fail(
            f"docs/wiki/build-system.md: test count is {count_match.group(1)}, expected {len(targets)}"
        )


def check_source_file_map() -> None:
    doc = read(DOCS / "source-files.md")
    missing: list[str] = []
    for path in sorted((ROOT / "src").rglob("*")):
        if path.suffix not in {".c", ".h"}:
            continue
        rel = path.relative_to(ROOT).as_posix()
        # .gitignore lists src/levels/exported/*.c and *.h: files an old
        # export workflow may have left in a checkout. They are not part of
        # the tree and no target builds them, so the map need not name them.
        if rel.startswith("src/levels/exported/"):
            continue
        stem = path.stem
        # The docs often group headers and sources as `name.h / .c`; accepting
        # the stem with word/backtick boundaries keeps the check semantic without
        # false substring matches inside unrelated words.
        stem_boundary = re.search(rf"(?<![\w-]){re.escape(stem)}(?![\w-])", doc)
        if rel not in doc and path.name not in doc and not stem_boundary:
            missing.append(rel)
    for rel in missing:
        fail(f"docs/wiki/source-files.md: missing source map entry for {rel}")


def check_public_api_docs() -> None:
    source_doc = read(DOCS / "source-files.md")
    player_doc = read(DOCS / "player-module.md")
    source_expectations = {
        "src/game.h": ["int  game_init(GameState *gs);"],
        "src/levels/level_loader.h": ["int level_load(GameState *gs, const LevelDef *def);"],
        "src/player/player.h": ["int player_init(Player *player, AssetCache *cache);"],
    }
    source_doc_expectations = {
        "int  game_init(GameState *gs);",
        "int level_load(GameState *gs, const LevelDef *def);",
    }
    for rel, signatures in source_expectations.items():
        source = read(ROOT / rel)
        for signature in signatures:
            normalized = " ".join(signature.split())
            if normalized not in " ".join(source.split()):
                fail(f"{rel}: expected public signature `{signature}` in source")
            if signature in source_doc_expectations and normalized not in " ".join(source_doc.split()):
                fail(f"docs/wiki/source-files.md: missing public signature `{signature}`")
    if "int player_init(Player *player, AssetCache *cache);" not in player_doc:
        fail("docs/wiki/player-module.md: stale or missing `int player_init(...)` signature")
    for stale in ["void game_init(GameState *gs);", "void player_init(Player *player);",
                  "int player_init(Player *player);", "phase_resolve_path"]:
        for page, text in [("docs/wiki/source-files.md", source_doc), ("docs/wiki/player-module.md", player_doc)]:
            if stale in text:
                fail(f"{page}: stale public API token `{stale}`")


def check_runtime_error_docs() -> None:
    pages = [
        "docs/wiki/architecture.md",
        "docs/wiki/developer-guide.md",
        "docs/wiki/assets.md",
    ]
    for rel in pages:
        text = read(ROOT / rel)
        if "exit(EXIT_FAILURE)" in text:
            fail(f"{rel}: stale runtime error handling docs still mention `exit(EXIT_FAILURE)`")
    architecture = read(DOCS / "architecture.md")
    if "return `-1`" not in architecture or "top-level runner returns `EXIT_FAILURE`" not in architecture:
        fail("docs/wiki/architecture.md: missing return-based game_init failure semantics")


def check_collectible_source_guards() -> None:
    """Each star colour is loaded into its own array with its own limit.

    The serializer's schema table names the LevelDef array and count a TOML
    array is loaded into (ROOT_TABLES(key, fields, array, count)); the limit
    is then that array's length. A row pointing "star_reds" at the yellow
    array would compile and silently load into the wrong place.
    """
    parser = read(ROOT / "src" / "shared" / "serializer_schema.c")
    required_rows = {
        "star_greens": ("star_greens", "star_green_count"),
        "star_reds": ("star_reds", "star_red_count"),
    }
    for toml_key, (array, count) in required_rows.items():
        pattern = rf'ROOT_TABLES\("{toml_key}",\s*XY_FIELDS,\s*{array},\s*{count}\)'
        if not re.search(pattern, parser, re.S):
            fail(
                f"src/shared/serializer_schema.c: `{toml_key}` must load into "
                f"`{array}` / `{count}`"
            )


def check_layer_snippets() -> None:
    for page in [DOCS / "assets.md", DOCS / "level-design.md"]:
        text = read(page)
        for line_no, line in enumerate(text.splitlines(), start=1):
            stripped = line.strip()
            if stripped in {"[background_layers]", "[foreground_layers]", "[fog_layers]"}:
                fail(
                    f"{page.relative_to(ROOT)}:{line_no}: use [[...]] array-of-tables for layer snippets, not {stripped}"
                )
    level_design = read(DOCS / "level-design.md")
    for required in ["[[background_layers]]", "[[foreground_layers]]", "[[fog_layers]]"]:
        if required not in level_design:
            fail(f"docs/wiki/level-design.md: missing {required} example")


def check_toml_examples() -> None:
    constants = load_max_constants()
    for page in sorted(DOCS.glob("*.md")):
        text = read(page)
        for match in re.finditer(r"^```toml\n(.*?)^```", text, re.M | re.S):
            line = text.count("\n", 0, match.start()) + 1
            label = f"{page.relative_to(ROOT)}:{line}"
            try:
                data = tomllib.loads(match.group(1))
            except tomllib.TOMLDecodeError as exc:
                fail(f"{label}: invalid TOML example: {exc}")
                continue
            # Campaign snippets describe the actual ordered manifest.
            if set(data) == {"format_version", "levels"}:
                if data != load_level(ROOT / "levels/campaigns/main.toml"):
                    fail(f"{label}: campaign example differs from the manifest")
                continue
            # Partial level snippets still need strict v1 types and table shape.
            for error in validate_schema({"format_version": 1, **data}, constants=constants):
                fail(f"{label}: {error}")


def check_input_reference() -> None:
    controls = read(DOCS / "controls.md")
    for flag in set(re.findall(r'"(--[a-z-]+)"', read(ROOT / "src/main.c"))):
        if flag not in controls:
            fail(f"docs/wiki/controls.md: missing runtime flag `{flag}`")
    header = read(ROOT / "src/player/player.h")
    doc = read(DOCS / "player-module.md")
    declarations = r"\b(?:int|void|IntRect)\s+player_\w+\([^;{}]*\);"
    documented = {" ".join(item.split()) for item in re.findall(declarations, doc)}
    for declaration in re.findall(declarations, header):
        if " ".join(declaration.split()) not in documented:
            fail(f"docs/wiki/player-module.md: missing/stale declaration `{declaration.split('(')[0]}`")


def check_constants_doc() -> None:
    doc = read(DOCS / "constants-reference.md")
    stale = ["FOG_TEX_COUNT", "PARALLAX_MAX_LAYERS", "GAME_W / WINDOW_W", "GAME_H / WINDOW_H"]
    for token in stale:
        if token in doc:
            fail(f"docs/wiki/constants-reference.md: stale token still present: {token}")
    for token in ["MAX_FOG_TEXTURES", "MAX_BACKGROUND_LAYERS", "WINDOW_W / GAME_W", "WINDOW_H / GAME_H"]:
        if token not in doc:
            fail(f"docs/wiki/constants-reference.md: missing current token: {token}")


def check_gamestate_doc() -> None:
    doc = read(DOCS / "architecture.md")
    for token in ["game_over", "paused", "pause_reasons", "respawn_x", "checkpoint_index", "completion", "level_def"]:
        if token not in doc:
            fail(f"docs/wiki/architecture.md: GameState docs missing `{token}`")


def check_level_schema_doc() -> None:
    doc = read(DOCS / "level-design.md")
    for token in ["initial_hearts", "initial_lives", "score_per_life", "coin_score", "fog_layers"]:
        if token not in doc:
            fail(f"docs/wiki/level-design.md: schema docs missing `{token}`")
    top_scalar_block = doc.split("## Rails", 1)[0]
    if "next_phase" in top_scalar_block:
        fail("docs/wiki/level-design.md: `next_phase` is stale as a top-level scalar; document it under `[last_star]`")
    last_star_section = doc.split("## Last Star", 1)[1].split("---", 1)[0]
    if "next_phase" not in last_star_section or "serialized inside `[last_star]`" not in last_star_section:
        fail("docs/wiki/level-design.md: `[last_star]` section must document nested `next_phase`")


def check_cli_and_workflows() -> None:
    source_doc = read(DOCS / "source-files.md")
    if "--seed" not in source_doc:
        fail("docs/wiki/source-files.md: CLI flags missing `--seed`")
    build_doc = read(DOCS / "build-system.md")
    for workflow in ["build.yml", "docs.yml", "codeql.yml"]:
        if workflow not in build_doc:
            fail(f"docs/wiki/build-system.md: workflow docs missing `{workflow}`")
    for token in ["Astro 7", "Vite 8", "Rolldown", "Sätteri Markdown processor", "output: \"static\""]:
        if token not in build_doc:
            fail(f"docs/wiki/build-system.md: Astro 7 docs toolchain missing `{token}`")
    if "src/fetch.ts" not in build_doc or "not" not in build_doc.split("src/fetch.ts", 1)[1][:120].lower():
        fail("docs/wiki/build-system.md: must explain why Astro 7 advanced routing is not configured")


def check_overlay_controls_doc() -> None:
    render = read(ROOT / "src" / "render" / "render_overlay.c")
    arch = read(DOCS / "architecture.md")
    index = read(DOCS / "index.md")
    collectibles = read(DOCS / "collectibles-and-surfaces.md")
    level_design = read(DOCS / "level-design.md")
    for label in ["Esc/B/Back: Exit", "Enter/Space/A/Start: Confirm"]:
        if label not in render:
            fail(f"src/render/render_overlay.c: overlay hint missing `{label}`")
    for page_name, text in [
        ("docs/wiki/architecture.md", arch),
        ("docs/wiki/index.md", index),
        ("docs/wiki/collectibles-and-surfaces.md", collectibles),
        ("docs/wiki/level-design.md", level_design),
    ]:
        if "Back" not in text:
            fail(f"{page_name}: overlay controls missing controller Back exit docs")
        if "Enter/Space/Start" not in text and "Enter/Space/A/Start" not in text and "Enter, Space, or controller Start" not in text:
            fail(f"{page_name}: overlay controls missing Enter/Space/Start confirmation docs")


def check_level_catalog_doc() -> None:
    catalog = read(DOCS / "level-catalog.md")
    index = read(DOCS / "index.md")
    sidebar = read(ROOT / "docs" / "src" / "lib" / "docsSidebar.ts")
    labels = read(ROOT / "docs" / "src" / "pages" / "docs" / "[...slug].astro")
    manifest_entries, manifest_errors = campaign_manifest_entries()
    for error in manifest_errors:
        fail(f"campaign manifest: {error}")
    for rel, level, data in manifest_entries:
        if rel not in catalog:
            fail(f"docs/wiki/level-catalog.md: missing level entry for `{rel}`")
        last_star = data.get("last_star")
        if isinstance(last_star, dict):
            next_phase = str(last_star.get("next_phase") or "")
            if next_phase and f"`{next_phase}`" not in catalog:
                fail(f"docs/wiki/level-catalog.md: missing next_phase `{next_phase}` from {rel}")
    if "`last_star`" not in catalog:
        fail("docs/wiki/level-catalog.md: collectibles counts must include `last_star`")
    if "tools/generate_level_catalog.py" not in catalog:
        fail("docs/wiki/level-catalog.md: missing generated-file banner")
    for page_name, text in [
        ("docs/wiki/index.md", index),
        ("docs/src/lib/docsSidebar.ts", sidebar),
        ("docs/src/pages/docs/[...slug].astro", labels),
    ]:
        if "level-catalog" not in text:
            fail(f"{page_name}: missing level-catalog navigation/reference")


def parse_screen_count_token(token: str) -> int | None:
    token = token.strip().lower()
    if token.isdigit():
        return int(token)
    total = 0
    current = 0
    saw_word = False
    for part in re.split(r"[-\s]+", token):
        if not part:
            continue
        if part not in SCREEN_WORDS:
            return None
        saw_word = True
        value = SCREEN_WORDS[part]
        if value == 100:
            current = max(current, 1) * 100
        else:
            current += value
    total += current
    return total if saw_word else None


def screen_mentions(description: str) -> list[int]:
    mentions: list[int] = []
    for match in SCREEN_COUNT_RE.finditer(description):
        parsed = parse_screen_count_token(match.group(1))
        if parsed is not None:
            mentions.append(parsed)
    return mentions


def check_level_prose_counts() -> None:
    for level in sorted((ROOT / "levels").glob("*.toml")):
        data = load_level(level)
        expected = int(data.get("screen_count", 0))
        for mentioned in screen_mentions(str(data.get("description", ""))):
            if mentioned != expected:
                fail(
                    f"{level.relative_to(ROOT)}: description says {mentioned} screens, "
                    f"but screen_count is {expected}"
                )
        generated_by = str(data.get("generated_by", ""))
        if generated_by.lower().startswith("generated by "):
            fail(
                f"{level.relative_to(ROOT)}: `generated_by` should be a credit string, "
                "not prose that repeats the catalog label"
            )


def check_developer_context_docs() -> None:
    expected_count = len(makefile_test_targets())
    rel = "docs/wiki/developer-guide.md"
    text = read(ROOT / rel)
    if f"{expected_count}-test `make test` suite" not in text:
        fail(f"{rel}: stale make test count; expected {expected_count}")
    for token in ["Enter/Space/Start", "Esc/Back", "semantic docs drift"]:
        if token not in text:
            fail(f"{rel}: missing current project context token `{token}`")


def check_test_count_mentions() -> None:
    """The two other pages that say how many programs `make test` builds.

    build-system.md, developer-guide.md and README.md are checked above;
    the testing page and the project state file state the same number in
    their own words, and used to be left behind when a program was added.
    """
    expected_count = len(makefile_test_targets())
    mentions = [
        (ROOT / "docs" / "wiki" / "testing.md", f"Builds and runs {expected_count} native regression binaries"),
        (ROOT / ".specs" / "project" / "STATE.md", f"`make test` runs {expected_count} native binaries"),
    ]
    for path, phrase in mentions:
        if phrase not in read(path):
            fail(f"{path.relative_to(ROOT)}: stale make test count; expected \"{phrase}\"")


def check_public_readme_docs() -> None:
    expected_count = len(makefile_test_targets())
    readme = read(ROOT / "README.md")
    if f"{expected_count} native regression tests" not in readme:
        fail(f"README.md: stale make test count; expected {expected_count}")
    # The README keeps a short summary and links to the manual, which holds
    # the full feature list (overlay controls: check_overlay_controls_doc) and
    # the one CI summary (build-system.md, checked here).
    if "scripted replay smoke on Linux" not in read(DOCS / "build-system.md"):
        fail("docs/wiki/build-system.md: the CI/CD table must say Build & Release runs "
             "`scripted replay smoke on Linux`")
    if "3 coins restore a heart" in readme:
        fail("README.md: stale coin pickup docs; coins award score/bonus-life threshold, stars restore hearts")
    if "GitHub CI is the authoritative WASM release verification" not in readme:
        fail("README.md: missing current authoritative CI WebAssembly verification note")

    docs_readme = read(ROOT / "docs" / "README.md")
    docs_package = read(ROOT / "docs" / "package.json")
    for token in ["bun run lint", "bun run drift", "PUBLIC_GA_ID"]:
        if token not in docs_readme:
            fail(f"docs/README.md: missing docs command/environment token `{token}`")
    if "super-mango{,-debug}" in docs_readme or (
        "cp out/super-mango.{html,js,wasm,data} out/super-mango-debug.html docs/out/" not in docs_readme
    ):
        fail(
            "docs/README.md: WASM copy command must copy `out/super-mango.{html,js,wasm,data} "
            "out/super-mango-debug.html` (no super-mango-debug.{js,wasm,data})"
        )
    if '"drift": "cd .. && make docs-drift"' not in docs_package:
        fail("docs/package.json: `bun run drift` must delegate to the full `make docs-drift` gate")

    contributing = read(ROOT / "CONTRIBUTING.md")
    checks_section = contributing.split("## Checks", 1)[1].split("\n## ", 1)[0] if "## Checks" in contributing else contributing
    for label in ("Bench", "Mutation testing", "Live site check"):
        if label not in checks_section:
            fail(f"CONTRIBUTING.md: Checks section must list `{label}`")


def check_wasm_authority_docs() -> None:
    expectations = {
        "docs/wiki/build-system.md": "GitHub Actions WebAssembly build is authoritative",
        "docs/wiki/release-checklist.md": "The authoritative WebAssembly gate is GitHub CI",
        "docs/wiki/index.md": "CI is authoritative for WASM releases",
    }
    for rel, token in expectations.items():
        if token not in read(ROOT / rel):
            fail(f"{rel}: missing current CI-authoritative WebAssembly verification note")


# The project notes and feature specs under .specs/ that describe the current
# tree. .specs/archive/ is history and the loose .specs/*.md files are old pull
# request bodies, so neither is checked.
SPEC_PAGES = sorted((ROOT / ".specs" / "project").glob("*.md")) + \
    sorted((ROOT / ".specs" / "features").rglob("*.md"))
# "18 native binaries", "18 native test binaries", "an 18-native-binary suite".
NATIVE_COUNT_RE = re.compile(
    r"\b(\d+)(?:[ \t\n-]+)native(?:[ \t\n-]+)(?:(?:regression|test)(?:[ \t\n-]+))?(?:binar(?:y|ies)|harness(?:es)?|tests?)\b")


def check_native_test_counts() -> None:
    """Every "N native binaries" claim, and the spec's list of them, match TEST_TARGETS."""
    targets = makefile_test_targets()
    tomlc_readme = ROOT / "vendor" / "tomlc17" / "README.md"
    for page in doc_pages() + SPEC_PAGES + ([tomlc_readme] if tomlc_readme.is_file() else []):
        text = read(page)
        for match in NATIVE_COUNT_RE.finditer(text):
            count = int(match.group(1))
            if count != len(targets):
                line_no = text.count("\n", 0, match.start()) + 1
                fail(f"{page_label(page, line_no)}: says {count} native test binaries; "
                     f"the Makefile's TEST_TARGETS has {len(targets)}")
    state = read(ROOT / ".specs" / "project" / "STATE.md")
    tests_line = next((line for line in state.splitlines() if line.startswith("- Tests:")), "")
    for target in targets:
        if target.removesuffix("-test") not in tests_line:
            fail(f".specs/project/STATE.md: the `- Tests:` line does not list `{target}`")
    # A comment such as "the 17-regression-binary inventory" is not a prose sentence,
    # so the regex above never sees it. The Makefile is the inventory those comments describe.
    makefile = read(ROOT / "Makefile")
    for line_no, line in enumerate(makefile.splitlines(), start=1):
        for count in re.findall(r"\b(\d+)-regression-binary\b", line):
            if int(count) != len(targets):
                fail(f"Makefile:{line_no}: says {count}-regression-binary; "
                     f"TEST_TARGETS has {len(targets)}")


# Script tests that no make target runs, with the file whose command does.
SCRIPT_TESTS_RUN_ELSEWHERE = {
    "tests/docs_checks_test.py": ("docs/package.json", "../tests/docs_checks_test.py"),
}
# "four JavaScript host-contract tests", "six Node tests", "6 Node tests".
NODE_COUNT_RE = re.compile(
    rf"\b(\d+|{SCREEN_WORD_PATTERN}) (?:Node|JavaScript)(?:\.js)?(?: host-contract)? tests\b", re.I)
# Pages that list the script tests one by one.
SCRIPT_TEST_LISTS = ["docs/wiki/testing.md", "docs/wiki/build-system.md"]


def makefile_script_tests() -> tuple[list[str], list[str]]:
    """(Node tests, Python tests) the Makefile names, as tests/<file> paths."""
    makefile = read(ROOT / "Makefile")
    node = sorted(set(re.findall(r"\btests/[\w-]+\.cjs\b", makefile)))
    python = sorted(set(re.findall(r"\btests/[\w-]+_test\.py\b", makefile)))
    return node, python


def check_script_test_counts() -> None:
    """The Node and Python tests on disk, in the Makefile and in the docs are one list.

    The README once said "four" Node tests while the Makefile ran five, and
    STATE.md listed half of the Python tests. Three things are compared:
    the files in tests/, the paths the Makefile runs, and what the docs say.
    """
    node, python = makefile_script_tests()
    wired = set(node) | set(python)
    on_disk = {path.relative_to(ROOT).as_posix()
               for pattern in ("*.cjs", "*_test.py") for path in (ROOT / "tests").glob(pattern)}
    for rel in sorted(on_disk - wired):
        elsewhere = SCRIPT_TESTS_RUN_ELSEWHERE.get(rel)
        if elsewhere and elsewhere[1] in read(ROOT / elsewhere[0]):
            continue
        fail(f"{rel}: no make target runs this test; add it to PYTHON_TESTS, WEB_PYTHON_TESTS "
             "or NODE_TESTS in the Makefile")
    for rel in sorted(wired - on_disk):
        fail(f"Makefile: runs {rel}, which does not exist")

    for page in doc_pages() + SPEC_PAGES:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for token in NODE_COUNT_RE.findall(line):
                count = parse_screen_count_token(token)
                if count is not None and count != len(node):
                    fail(f"{page_label(page, line_no)}: says {token} Node tests; "
                         f"the Makefile runs {len(node)} (tests/*.cjs)")
    readme = read(ROOT / "README.md")
    if not re.search(r"its \w+ JavaScript host-contract tests", readme):
        fail("README.md: the Prerequisites must say how many JavaScript host-contract tests `make test` runs")

    state_path = ROOT / ".specs" / "project" / "STATE.md"
    tests_line = next((line for line in read(state_path).splitlines() if line.startswith("- Tests:")), "")
    if not NODE_COUNT_RE.search(tests_line):
        fail(".specs/project/STATE.md: the `- Tests:` line must say how many Node tests run")
    listed_everywhere = sorted(wired | (on_disk & set(SCRIPT_TESTS_RUN_ELSEWHERE)))
    for rel in listed_everywhere:
        if f"`{rel}`" not in tests_line:
            fail(f".specs/project/STATE.md: the `- Tests:` line does not list `{rel}`")
    for page in SCRIPT_TEST_LISTS:
        text = read(ROOT / page)
        for rel in listed_everywhere:
            if f"`{rel}`" not in text:
                fail(f"{page}: does not list `{rel}`, which the Makefile runs")


# "`NAME` in `src/file.h`" names the file that defines NAME. When a constant
# moves (as the world constants did to game_constants.h), these go stale.
CONSTANT_LOCATION_RE = re.compile(r"`([A-Z][A-Z0-9_]{2,})` in `(src/[\w/]+\.[ch])`")


def check_constant_locations() -> None:
    for page in doc_pages() + [ROOT / "PRODUCT.md"] + SPEC_PAGES:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for name, rel in CONSTANT_LOCATION_RE.findall(line):
                path = ROOT / rel
                if not path.is_file():
                    fail(f"{page_label(page, line_no)}: `{rel}` does not exist")
                    continue
                source = read(path)
                # A #define, or an enum member (followed by `,`, `=`, a comment or the line end).
                if not re.search(rf"#\s*define\s+{name}\b|^\s*{name}\b\s*(?:[,=]|/\*|$)", source, re.M):
                    fail(f"{page_label(page, line_no)}: `{name}` is not defined in `{rel}`")
            for rel in re.findall(r"camera constants in `(src/[\w/]+\.[ch])`", line):
                if not (ROOT / rel).is_file() or "#define CAM_" not in read(ROOT / rel):
                    fail(f"{page_label(page, line_no)}: the CAM_* camera constants are not in `{rel}`")


def workflow_triggers(name: str) -> tuple[bool, bool, bool]:
    """(runs on every pull request, runs on main pushes, has a paths filter)."""
    lines = read(ROOT / ".github" / "workflows" / name).splitlines()
    on_lines: list[str] = []
    in_on = False
    for line in lines:
        stripped = line.strip()
        if not in_on:
            if re.match(r"^on:\s*(?:#.*)?$", line):
                in_on = True
            continue
        if stripped and not stripped.startswith("#") and not line[0].isspace():
            break
        on_lines.append(line)

    indents = [
        len(line) - len(line.lstrip(" "))
        for line in on_lines
        if line.strip() and not line.strip().startswith("#")
    ]
    child_indent = min(indents) if indents else 2
    triggers: dict[str, list[str]] = {}
    current: str | None = None
    for line in on_lines:
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        indent = len(line) - len(line.lstrip(" "))
        if indent == child_indent and ":" in stripped:
            key, rest = stripped.split(":", 1)
            current = key.strip()
            triggers[current] = [rest.strip()]
        elif current is not None and indent > child_indent:
            triggers[current].append(line)

    pull_lines = triggers.get("pull_request")
    push_lines = triggers.get("push")
    pull_blob = "\n".join(pull_lines) if pull_lines is not None else ""
    push_blob = "\n".join(push_lines) if push_lines is not None else ""
    filtered = pull_lines is not None and bool(re.search(r"^\s*paths:\s*(?:#.*)?$", pull_blob, re.M))
    return pull_lines is not None and not filtered, push_lines is not None and "main" in push_blob, filtered


def check_workflow_claims() -> None:
    """The README's trigger summary and every "docs.yml runs drift" claim match the workflows."""
    readme = read(ROOT / "README.md")
    workflows = sorted(p.name for p in (ROOT / ".github" / "workflows").glob("*.yml"))
    cicd_section = readme.split("## CI/CD", 1)[1].split("\n## ", 1)[0] if "## CI/CD" in readme else readme
    for wf_name in workflows:
        if wf_name not in cicd_section:
            fail(f"README.md: CI/CD section must list workflow `{wf_name}`")
    build_doc = read(DOCS / "build-system.md")
    for wf_name in workflows:
        if wf_name not in build_doc:
            fail(f"docs/wiki/build-system.md: workflow docs missing `{wf_name}`")
    claim = re.search(r"((?:`\w+\.yml`(?:,|\s+and)?\s*)+)run on every pull request and every push to\s+`main`",
                      readme)
    if not claim:
        fail("README.md: CI/CD section must say which workflows run on every pull request and main push")
    else:
        for name in re.findall(r"`(\w+\.yml)`", claim.group(1)):
            every_pr, main_push, _ = workflow_triggers(name)
            if not (every_pr and main_push):
                fail(f"README.md: says `{name}` runs on every pull request and main push; its triggers disagree")
    _, docs_on_main, docs_filtered = workflow_triggers("docs.yml")
    docs_runs_drift = "make docs-drift" in "\n".join(
        line for line in read(ROOT / ".github" / "workflows" / "docs.yml").splitlines()
        if line.strip().startswith("run:"))
    for page in doc_pages() + SPEC_PAGES:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            if not docs_runs_drift and re.search(
                    r"docs\.yml`?\*{0,2}\s+(?:runs|checks)\b[^.|\n]*(?:\bdrift\b|manual against the code)", line):
                fail(f"{page_label(page, line_no)}: says docs.yml runs the docs drift check; "
                     "only build.yml's `Docs drift` job does")
            if not docs_on_main and docs_filtered and re.search(r"Docs \(runs on every `main` push", line):
                fail(f"{page_label(page, line_no)}: docs.yml does not run on main pushes")


# "raylib 6.2", "raylib **6.2**", the README table's "| raylib | 6.2". Renovate
# rewrites only vendor/raylib/manifest.json, so every other mention is held to
# that pin here. vendor/raylib/README.md is left out: it narrates past releases.
# docs/src/ (site UI pills like Hero.astro's "raylib 6.2") also flags major-only
# "raylib 6", whereas wiki prose may say "raylib 6 pans..." for the series API.
RAYLIB_MENTION_RE = re.compile(r"\braylib(?: \*{0,2}| \| )v?(\d+\.\d+(?:\.\d+)?)\b")
RAYLIB_SRC_MENTION_RE = re.compile(r"\braylib(?: \*{0,2}| \| )v?(\d+(?:\.\d+)*)\b")


def raylib_docs_src_pages() -> list[Path]:
    return [
        p
        for p in sorted((ROOT / "docs" / "src").rglob("*"))
        if p.is_file() and p.suffix in {".astro", ".ts", ".tsx", ".js", ".mjs", ".md"}
    ]


def raylib_mention_pages() -> list[Path]:
    return (
        doc_pages()
        + SPEC_PAGES
        + [ROOT / name for name in ("THIRD_PARTY_NOTICES.md", "PRODUCT.md", "docs/README.md")]
    )


def check_state_stack_claims() -> None:
    """Quoted raylib versions follow the manifest; STATE.md's sound format follows the generator."""
    manifest = json.loads(read(ROOT / "vendor" / "raylib" / "manifest.json"))
    pin = str(manifest["version"])
    for page in raylib_mention_pages():
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for found in RAYLIB_MENTION_RE.findall(line):
                if found != pin:
                    fail(f"{page_label(page, line_no)}: says raylib {found}; "
                         f"vendor/raylib/manifest.json pins {pin}")
    for page in raylib_docs_src_pages():
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for found in RAYLIB_SRC_MENTION_RE.findall(line):
                if found != pin:
                    fail(f"{page_label(page, line_no)}: says raylib {found}; "
                         f"vendor/raylib/manifest.json pins {pin}")
    state = read(ROOT / ".specs" / "project" / "STATE.md")
    audio = next((line for line in state.splitlines() if line.startswith("- Audio:")), "")
    if "QOA" not in audio or re.search(r"\bWAVs?\b", audio):
        fail(".specs/project/STATE.md: the `- Audio:` line must name the QOA files "
             "tools/gen_sounds.py writes, not WAV")


def locked_frontend_versions() -> dict[str, str]:
    """Resolved versions of the docs site's direct dependencies, from bun.lock.

    bun.lock is JSON with trailing commas, which json.loads rejects. Dropping
    a comma that sits immediately before a closing brace or bracket is enough.
    """
    text = re.sub(r",(\s*[}\]])", r"\1", read(ROOT / "docs" / "bun.lock"))
    lock = json.loads(text)
    workspace = lock["workspaces"][""]
    names = list(workspace.get("dependencies", {})) + list(workspace.get("devDependencies", {}))
    resolved: dict[str, str] = {}
    for name in names:
        entry = lock["packages"][name][0]
        prefix = name + "@"
        if not entry.startswith(prefix):
            fail(f"docs/bun.lock: package {name} is recorded as {entry}")
            continue
        resolved[name] = entry[len(prefix):]
    return resolved


# The two maintainer pages that describe the docs toolchain. They name the
# packages but not their versions: docs/package.json and docs/bun.lock are the
# record, and a Renovate pull request that bumps them must not fail on prose.
FRONTEND_PAGES = ["docs/README.md", "docs/wiki/build-system.md"]
FRONTEND_PACKAGE_WORDS = {
    "astro": r"Astro",
    "@astrojs/markdown-satteri": r"`@astrojs/markdown-satteri`",
    "@astrojs/sitemap": r"`@astrojs/sitemap`",
    "@astrojs/check": r"`@astrojs/check`|Astro Check",
    "typescript": r"TypeScript",
}


def check_bun_pins() -> None:
    """Workflow setup-bun steps match docs/package.json's packageManager bun pin."""
    pkg = json.loads(read(ROOT / "docs" / "package.json"))
    pm = str(pkg.get("packageManager", ""))
    match = re.fullmatch(r"bun@([0-9][0-9A-Za-z.+-]*)", pm)
    if not match:
        fail(f"docs/package.json: missing valid `packageManager` bun pin (got {pm!r})")
        return
    pin = match.group(1)
    for workflow in sorted((ROOT / ".github" / "workflows").glob("*.yml")):
        text = read(workflow)
        if "oven-sh/setup-bun" not in text and "bun-version:" not in text:
            continue
        versions = re.findall(r"^\s*bun-version:\s*(\S+)", text, re.M)
        setup_count = len(re.findall(r"oven-sh/setup-bun@", text))
        if len(versions) != setup_count:
            fail(f".github/workflows/{workflow.name}: every setup-bun step must pin bun-version")
        for version in versions:
            if version.strip("\"'") != pin:
                fail(f".github/workflows/{workflow.name}: bun-version {version} differs from docs/package.json ({pin})")


def check_frontend_versions() -> None:
    """Docs toolchain pages name the packages without quoting versions."""
    locked_frontend_versions()
    check_bun_pins()
    for rel in FRONTEND_PAGES:
        text = read(ROOT / rel)
        for package, words in FRONTEND_PACKAGE_WORDS.items():
            if not re.search(words, text):
                fail(f"{rel}: the toolchain paragraph must still name {package}")
            quoted = re.search(rf"(?:{words})\s+\*\*v?\d+(?:\.\d+)*\*\*", text)
            if quoted:
                fail(f"{rel}: quotes a version for {package} ({quoted.group(0)!r}); "
                     "docs/bun.lock is the record, so leave the number out")


def check_docs_readme_workflow() -> None:
    """docs/README.md's deployment section matches docs.yml's real triggers."""
    rel = "docs/README.md"
    text = read(ROOT / rel)
    marker = "## Deployment and Analytics"
    if marker not in text:
        fail(f"{rel}: missing the Deployment and Analytics section")
        return
    section = text.split(marker, 1)[1].split("\n## ", 1)[0]
    _, docs_on_main, _ = workflow_triggers("docs.yml")
    docs_runs_drift = "make docs-drift" in "\n".join(
        line for line in read(ROOT / ".github" / "workflows" / "docs.yml").splitlines()
        if line.strip().startswith("run:"))
    if not docs_on_main:
        if "does not run on pushes to `main`" not in section:
            fail(f"{rel}: Deployment must say docs.yml does not run on pushes to `main`")
        if re.search(r"docs\.yml`? checks every `main` push", section):
            fail(f"{rel}: docs.yml does not run on every main push")
    if not docs_runs_drift:
        if "does not run `make docs-drift`" not in section:
            fail(f"{rel}: Deployment must say docs.yml does not run `make docs-drift`")
        if re.search(r"\bIt runs drift\b", section):
            fail(f"{rel}: docs.yml does not run the docs drift check")


# The form renovate.json's Node manager matches; keep the two patterns equal.
NODE_MENTION_RE = r"CI (?:uses|pins) Node \*{0,2}(\d+\.\d+\.\d+)"
NODE_MENTION_PAGES = ["README.md", "docs/README.md", "docs/wiki/build-system.md"]


def check_readme_prerequisites() -> None:
    """`make test` runs Node tests, so the README prerequisites must name Node.js and CI's version."""
    makefile = read(ROOT / "Makefile")
    test_rule = re.search(r"^test:([^\n#]*)", makefile, re.M)
    host_rule = makefile.split("\nweb-host-contract:", 1)[-1].split("\n\n", 1)[0]
    runs_node = "$(NODE)" in host_rule or (
        "$(NODE_TEST_RUN_TARGETS)" in host_rule and "$(NODE)" in makefile
    )
    if not test_rule or "web-host-contract" not in test_rule.group(1) or not runs_node:
        return  # make test no longer runs Node; nothing to require
    readme = read(ROOT / "README.md")
    section = readme.split("### Prerequisites", 1)[-1].split("\n### ", 1)[0]
    # The opening paragraph is the build/test list; a later docs-site note does not count.
    if "Node.js" not in section.strip().split("\n\n", 1)[0]:
        fail("README.md: the Prerequisites list must name Node.js; `make test` runs the Node host-contract tests")
    # CI's Node.js version is one line in .node-version; every workflow reads
    # that file, so no workflow may carry a number of its own.
    pin_path = ROOT / ".node-version"
    ci_node = read(pin_path).strip() if pin_path.is_file() else ""
    if not re.fullmatch(r"\d+\.\d+\.\d+", ci_node):
        fail(".node-version: must hold the Node.js version CI uses, as MAJOR.MINOR.PATCH")
        return
    quoted = re.findall(NODE_MENTION_RE, section)
    if not quoted:
        fail("README.md: the Prerequisites must say which Node.js version CI uses (`CI uses Node X.Y.Z`)")
    # Every page Renovate's Node manager rewrites (renovate.json) quotes the pin.
    for rel in NODE_MENTION_PAGES:
        found = re.findall(NODE_MENTION_RE, read(ROOT / rel))
        if not found:
            fail(f"{rel}: must quote the Node.js version CI uses as `CI uses Node X.Y.Z` "
                 "or `CI pins Node **X.Y.Z**` (renovate.json rewrites that form)")
        for version in found:
            if version != ci_node:
                fail(f"{rel}: says CI uses Node.js {version}; .node-version says {ci_node}")
    for workflow in sorted((ROOT / ".github" / "workflows").glob("*.yml")):
        text = read(workflow)
        if re.search(r"^\s*node-version:", text, re.M):
            fail(f".github/workflows/{workflow.name}: use `node-version-file: .node-version`, "
                 "not a version written in the workflow")
        if text.count("actions/setup-node@") != text.count("node-version-file: .node-version"):
            fail(f".github/workflows/{workflow.name}: every actions/setup-node step must read .node-version")


# "33 render layers", "33-layer render order", "the full 33-layer order", "these 33 layers".
RENDER_LAYER_COUNT_RE = re.compile(r"\b(\d+)(?:[ -]render layers\b|-layer (?:render )?order\b)|\bthese (\d+) layers\b")


def render_order_rows() -> list[tuple[str, str]]:
    """(layer number, "Drawn by" cell) for each row of architecture.md's render order table."""
    section = read(DOCS / "architecture.md").split("### Render Order (back to front)", 1)
    if len(section) != 2:
        return []
    return re.findall(r"^\|\s*(\d+)\s*\|[^|]*\|\s*(.+?)\s*\|\s*$", section[1].split("\n### ", 1)[0], re.M)


def render_layer_count() -> int | None:
    """How many layers the render order table lists, numbered 1..N (None if it is missing)."""
    numbers = [int(layer) for layer, _ in render_order_rows()]
    if not numbers:
        return None
    if numbers != list(range(1, len(numbers) + 1)):
        fail("docs/wiki/architecture.md: the render order table must number its layers 1..N in order")
    return len(numbers)


def check_content_counts() -> None:
    """Level, screen, lab and render layer numbers outside the generated pages match their sources."""
    facts = json.loads(read(ROOT / "docs" / "src" / "generated" / "project.json"))
    expected = {"levels": facts["levels"], "campaign levels": facts["levels"],
                "screens": facts["screens"], "labs": facts["labs"]}
    for page in [ROOT / "PRODUCT.md", ROOT / "README.md"] + SPEC_PAGES:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for count, noun in re.findall(r"\b(\d+) (campaign levels|levels|screens|labs)\b", line):
                if int(count) != expected[noun]:
                    fail(f"{page_label(page, line_no)}: says {count} {noun}; the levels have "
                         f"{expected[noun]} (docs/src/generated/project.json, make content-inventory)")
    layers = render_layer_count()
    for page in doc_pages() + [ROOT / "PRODUCT.md"] + SPEC_PAGES:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for match in RENDER_LAYER_COUNT_RE.finditer(line):
                count = int(match.group(1) or match.group(2))
                if layers is not None and count != layers:
                    fail(f"{page_label(page, line_no)}: says {count} render layers; the render order "
                         f"table in docs/wiki/architecture.md has {layers}")
    state = read(ROOT / ".specs" / "project" / "STATE.md")
    row = re.search(r"^\| Playable TOML level files \| (\d+) \|", state, re.M)
    on_disk = len(list((ROOT / "levels").glob("*.toml")))
    if row and int(row.group(1)) != on_disk:
        fail(f".specs/project/STATE.md: Playable TOML level files is {row.group(1)}; levels/ has {on_disk}")


# Files that quote the Emscripten version. Renovate's "emscripten" group
# (renovate.json) rewrites all of them together; this check catches a pin
# changed by hand in only one place.
EMSCRIPTEN_MENTIONS = [
    "README.md",
    "docs/README.md",
    "docs/wiki/build-system.md",
    "vendor/raylib/README.md",
    "web/keyboard-scope.js",
]


def check_release_version() -> None:
    """VERSION is semver and the release job tags v$VERSION, not a commit count."""
    raw = read(ROOT / "VERSION")
    version = raw.strip()
    if raw != version + "\n" or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        fail("VERSION: must be MAJOR.MINOR.PATCH followed by a single trailing newline")
    workflow = read(ROOT / ".github" / "workflows" / "build.yml")
    if "v1.0.$(git rev-list --count HEAD)" in workflow:
        fail("build.yml: manual releases must read VERSION, not the commit count on main")
    if "version=$(tr -d '[:space:]' < VERSION)" not in workflow or 'tag="v${version}"' not in workflow:
        fail("build.yml: the release job must tag v plus the VERSION file")
    checklist = read(ROOT / "docs" / "wiki" / "release-checklist.md")
    if "a routine release bumps the patch" not in checklist or "2.0.x" not in checklist:
        fail("docs/wiki/release-checklist.md: document semver, with routine releases on 2.0.x")
    build_system = read(ROOT / "docs" / "wiki" / "build-system.md")
    if "v1.0.<commit count>" in build_system:
        fail("docs/wiki/build-system.md: still describes releases as v1.0.<commit count>")
    if "the `VERSION` file" not in build_system:
        fail("docs/wiki/build-system.md: the Build & Release row must name the VERSION file")


def check_mesa_pin() -> None:
    """Mesa's version and archive SHA-256 are one Renovate attachment pin."""
    workflow = read(ROOT / ".github" / "workflows" / "build.yml")
    pin = re.search(
        r"# renovate-attachment: datasource=github-release-attachments depName=pal1000/mesa-dist-win\s*\n"
        r"\s*MESA_VERSION:\s*(\d+\.\d+\.\d+)\s*\n"
        r"\s*MESA_SHA256:\s*([a-f0-9]{64})",
        workflow,
    )
    if not pin:
        fail("build.yml: Mesa pin must be MESA_VERSION plus MESA_SHA256 under a "
             "# renovate-attachment: github-release-attachments comment")
    renovate = read(ROOT / "renovate.json")
    if "github-release-attachments" not in renovate or "MESA_SHA256" not in renovate:
        fail("renovate.json: the Mesa manager must capture MESA_SHA256 with the version")
    if "renovate-attachment:" not in renovate:
        fail("renovate.json: the Mesa manager must match the # renovate-attachment: marker")
    if "(?!" in renovate or "(?<!" in renovate:
        fail("renovate.json: custom manager patterns must stay RE2-safe (no lookahead or lookbehind)")
    manual = read(ROOT / "docs" / "wiki" / "build-system.md")
    if "github-release-attachments" not in manual:
        fail("docs/wiki/build-system.md: Mesa's checksum must name the "
             "github-release-attachments manager")
    if "renovate-attachment:" not in manual:
        fail("docs/wiki/build-system.md: Mesa's comment marker must be # renovate-attachment:")


def check_emscripten_pins() -> None:
    makefile = re.search(r"^EMSCRIPTEN_VERSION \?= (\S+)$", read(ROOT / "Makefile"), re.M)
    workflow = re.search(r"depName=emscripten-core/emsdk\s*\n\s*version: (\S+)",
                         read(ROOT / ".github" / "workflows" / "build.yml"))
    if not makefile or not workflow:
        fail("Makefile/build.yml: Emscripten pin (EMSCRIPTEN_VERSION / setup-emsdk version) not found")
        return
    pin = makefile.group(1)
    if workflow.group(1) != pin:
        fail(f".github/workflows/build.yml: Emscripten {workflow.group(1)} differs from the Makefile's {pin}")
    for rel in EMSCRIPTEN_MENTIONS:
        for found in re.findall(r"Emscripten[^\n]{0,100}?(\d+\.\d+\.\d+)", read(ROOT / rel)):
            if found != pin:
                fail(f"{rel}: mentions Emscripten {found}; the pin is {pin}")


def check_pages_metadata() -> None:
    layout = read(ROOT / "docs" / "src" / "layouts" / "BaseLayout.astro")
    if "const canonicalUrl = new URL(Astro.url.pathname, Astro.site).toString();" not in layout:
        fail("docs/src/layouts/BaseLayout.astro: canonical URL must be derived from the current Astro page path")
    for stale in [
        '<meta property="og:url" content="https://jonathanperis.github.io/super-mango-editor/" />',
        '<link rel="canonical" href="https://jonathanperis.github.io/super-mango-editor/" />',
    ]:
        if stale in layout:
            fail("docs/src/layouts/BaseLayout.astro: stale root-only canonical/og URL remains")


# ── Cross-checks between the manual and the code ──────────────────────
#
# The checks below read every manual page (plus the README) and compare what
# the prose names with what exists: make targets, src/ paths, function names,
# constant values, inspector keys and the render order. Each failure names the
# page and line so the fix is a single edit.

# Pages a learner reads first. Their backticked `name()` calls must exist.
LEARNING_PAGES = [
    "learning-path.md",
    "mechanics-museum.md",
    "entity-walkthrough.md",
    "debugging-c.md",
    "c-concepts.md",
]

# Names that only exist inside the Token exercise in entity-walkthrough.md.
EXERCISE_NAMES = {"MAX_TOKENS", "TOKEN_SCORE", "tokens_render", "tokens_update", "load_tokens",
                  "render_tokens", "draw_token_properties"}

# Backticked src/ paths that deliberately name something absent from the
# repository, with the reason. Ignored local folders are read from .gitignore.
ABSENT_SRC_PATHS = {
    "src/fetch.ts": "build-system.md explains why the docs site has no Astro src/fetch.ts",
}

FENCE_OPEN_RE = re.compile(r"^(`{3,}|~{3,})")
INLINE_CODE_RE = re.compile(r"`([^`\n]+)`")


def doc_pages() -> list[Path]:
    return sorted(DOCS.glob("*.md")) + [ROOT / "README.md"]


def page_label(path: Path, line_no: int) -> str:
    return f"{path.relative_to(ROOT).as_posix()}:{line_no}"


def split_code(text: str) -> tuple[list[tuple[int, str]], list[tuple[int, str]]]:
    """Return (inline code spans outside fences, lines inside fences), each
    with its 1-based line number."""
    spans: list[tuple[int, str]] = []
    fenced: list[tuple[int, str]] = []
    # A fence closes only on a line made of the opener's character, at least
    # as many of them as it opened with, as in CommonMark: a ``` line inside
    # a ```` block, or ~~~ inside ```, is content.
    fence: str | None = None
    for line_no, line in enumerate(text.splitlines(), start=1):
        stripped = line.strip()
        if fence is None:
            opener = FENCE_OPEN_RE.match(stripped)
            if opener:
                fence = opener.group(1)
                continue
            spans.extend((line_no, span) for span in INLINE_CODE_RE.findall(line))
        elif re.fullmatch(re.escape(fence[0]) + "{%d,}" % len(fence), stripped):
            fence = None
        else:
            fenced.append((line_no, line))
    return spans, fenced


def makefile_targets() -> set[str]:
    """Every target a user can name: .PHONY entries and plain rule names.
    Rules added later (for example `help`) are accepted automatically."""
    targets: set[str] = set()
    for line in read(ROOT / "Makefile").splitlines():
        phony = re.match(r"^\.PHONY\s*:(.*)$", line)
        if phony:
            targets.update(phony.group(1).split())
            continue
        rule = re.match(r"^([A-Za-z0-9_.\-]+(?:[ \t]+[A-Za-z0-9_.\-]+)*)[ \t]*:(?!=)", line)
        if rule:
            targets.update(rule.group(1).split())
    return targets


def make_targets_in(command: str) -> list[str]:
    """Targets named by one `make ...` command (variables and flags skipped)."""
    command = re.split(r"\s(?:&&|\|\||[|;#])", command, maxsplit=1)[0]
    try:
        words = shlex.split(command)
    except ValueError:
        words = command.split()
    if not words or words[0] != "make":
        return []
    return [word for word in words[1:]
            if "=" not in word and not word.startswith("-") and "/" not in word
            and word not in {"...", "<target>"}]


def check_make_targets_documented() -> None:
    known = makefile_targets()
    for page in doc_pages():
        spans, fenced = split_code(read(page))
        commands = [(n, s.strip()) for n, s in spans if s.strip().startswith("make")]
        commands += [(n, re.sub(r"^\$\s+", "", line.strip())) for n, line in fenced
                     if re.match(r"^(\$\s+)?make(\s|$)", line.strip())]
        for line_no, command in commands:
            for target in make_targets_in(command):
                if target not in known:
                    fail(f"{page_label(page, line_no)}: `make {target}` is not a Makefile target "
                         "(check the spelling or the Makefile's .PHONY list)")


def ignored_src_prefixes() -> list[str]:
    prefixes = []
    for line in read(ROOT / ".gitignore").splitlines():
        line = line.strip()
        if line.startswith("src/"):
            prefixes.append(line.split("*", 1)[0])
    return prefixes


def check_src_paths_exist() -> None:
    ignored = ignored_src_prefixes()
    for page in doc_pages() + SPEC_PAGES:
        spans, _ = split_code(read(page))
        for line_no, span in spans:
            for raw in re.findall(r"(?<![\w./-])src/[\w./*<>{}-]+", span):
                path = re.sub(r":\d+$", "", raw).rstrip(".")
                if any(ch in path for ch in "<>{}") or path in ABSENT_SRC_PATHS:
                    continue
                if "*" in path:
                    # `src/shared/serializer.*` names a group of files: one must exist.
                    if not any(ROOT.glob(path)):
                        fail(f"{page_label(page, line_no)}: `{path}` matches no file; "
                             "update the path or remove the reference")
                    continue
                if any(path.startswith(prefix) for prefix in ignored):
                    continue
                if not (ROOT / path).exists() and not (ROOT / "docs" / path).exists():
                    fail(f"{page_label(page, line_no)}: `{path}` does not exist; "
                         "update the path or remove the reference")


def defined_c_names() -> set[str]:
    """Function and macro names declared or defined at file scope in src/,
    tests/ and labs/ (calls are indented, so column-0 lines are enough)."""
    names: set[str] = set()
    for folder in ("src", "tests", "labs"):
        for path in (ROOT / folder).rglob("*.[ch]"):
            for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
                macro = re.match(r"^\s*#\s*define\s+(\w+)", line)
                if macro:
                    names.add(macro.group(1))
                    continue
                if line[:1].isalpha() and not line.startswith(("return", "if", "else")):
                    names.update(re.findall(r"\b([A-Za-z_]\w*)\s*\(", line))
    return names


def check_learning_page_functions() -> None:
    names = defined_c_names() | EXERCISE_NAMES
    for page_name in LEARNING_PAGES:
        page = DOCS / page_name
        spans, _ = split_code(read(page))
        for line_no, span in spans:
            for name in re.findall(r"^([a-z]\w*_\w*)\(\)$", span.strip()):
                if name not in names:
                    fail(f"{page_label(page, line_no)}: `{name}()` is not defined in src/, tests/ "
                         "or labs/; rename it to match the code")


# "`foo()` in `src/x/y.c`", "`foo()` and `bar()` in `src/x/y.h`", "`foo()` (`src/x/y.c`".
FUNCTION_LOCATION_RE = re.compile(
    r"((?:`[A-Za-z_]\w*\(\)`(?:,\s+|\s+and\s+|\s+or\s+|\s*/\s*))*`[A-Za-z_]\w*\(\)`)"
    r"\s+(?:in\s+|\()`(src/[\w/]+\.[ch])`")


def file_defines_function(source: str, name: str) -> bool:
    """A file-scope definition or declaration of `name(` (a line that starts
    with a type or the name itself), or a function-like macro."""
    for line in source.splitlines():
        if re.match(rf"^\s*#\s*define\s+{name}\(", line):
            return True
        # The declared name is the identifier right before the first "(" of
        # a file-scope line. Looking for `name(` anywhere would also accept
        # `int other(void) { return name(); }`, which only calls it.
        if line[:1].isalpha() and not line.startswith(("return", "if", "else")):
            declared = re.match(r"[^(]*?\b(\w+)\s*\(", line)
            if declared and declared.group(1) == name:
                return True
    return False


def check_function_locations() -> None:
    """Every "`foo()` in `src/...`" claim names a file that defines or declares foo."""
    for page in doc_pages() + [ROOT / "PRODUCT.md"] + SPEC_PAGES:
        text = read(page)
        for match in FUNCTION_LOCATION_RE.finditer(text):
            line_no = text.count("\n", 0, match.start()) + 1
            rel = match.group(2)
            path = ROOT / rel
            if not path.is_file():
                fail(f"{page_label(page, line_no)}: `{rel}` does not exist")
                continue
            source = read(path)
            for name in re.findall(r"`(\w+)\(\)`", match.group(1)):
                if name not in EXERCISE_NAMES and not file_defines_function(source, name):
                    fail(f"{page_label(page, line_no)}: `{name}()` is not defined in `{rel}`; "
                         "name the file that defines it")


_DEFINE_RE = re.compile(r"^\s*#\s*define\s+(\w+)(?!\()\s+(.+?)\s*$")


def source_defines() -> dict[str, list[str]]:
    defines: dict[str, list[str]] = {}
    for path in sorted((ROOT / "src").rglob("*.[ch]")):
        rel = path.relative_to(ROOT).as_posix()
        if any(rel.startswith(prefix) for prefix in ignored_src_prefixes()):
            continue
        raw = read(path)
        if "define" not in raw:
            continue
        for line in code_mask(raw, mask_strings=False, mask_preproc=False).splitlines():
            match = _DEFINE_RE.match(line)
            if match:
                defines.setdefault(match.group(1), []).append(match.group(2))
    return defines


def normalize_c_value(value: str) -> str:
    value = re.sub(r"/\*.*?\*/|//.*$", "", value).strip()
    value = re.sub(r"(?<=\d)[fFuUlL]+\b", "", value)
    value = re.sub(r"\s+", "", value)
    while value.startswith("(") and value.endswith(")") and value.count("(") == 1:
        value = value[1:-1]
    return value


def eval_c_value(value: str, defines: dict[str, list[str]], depth: int = 0) -> float | None:
    """Evaluate a numeric #define expression, following other #defines."""
    if depth > 8:
        return None
    expr = normalize_c_value(value)
    expr = re.sub(r"\((?:int|float|double|unsigned)\)", "", expr)

    def substitute(match: re.Match[str]) -> str:
        name = match.group(0)
        values = defines.get(name)
        if not values:
            raise KeyError(name)
        result = eval_c_value(values[0], defines, depth + 1)
        if result is None:
            raise KeyError(name)
        return repr(result)

    try:
        expr = re.sub(r"[A-Za-z_]\w*", substitute, expr)
    except KeyError:
        return None
    try:
        return arithmetic(ast.parse(expr, mode="eval").body)
    except (SyntaxError, ValueError, ZeroDivisionError):
        return None


def arithmetic(node: ast.AST) -> float:
    """Evaluate +, -, *, / and parentheses over numbers; reject anything else."""
    if isinstance(node, ast.Constant) and isinstance(node.value, (int, float)):
        return float(node.value)
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
        value = arithmetic(node.operand)
        return -value if isinstance(node.op, ast.USub) else value
    if isinstance(node, ast.BinOp) and isinstance(node.op, (ast.Add, ast.Sub, ast.Mult, ast.Div)):
        left, right = arithmetic(node.left), arithmetic(node.right)
        if isinstance(node.op, ast.Add):
            return left + right
        if isinstance(node.op, ast.Sub):
            return left - right
        if isinstance(node.op, ast.Mult):
            return left * right
        return left / right
    raise ValueError("not plain arithmetic")


def values_match(doc_value: str, source_value: str, defines: dict[str, list[str]]) -> bool:
    if normalize_c_value(doc_value) == normalize_c_value(source_value):
        return True
    doc_number = eval_c_value(doc_value, defines)
    source_number = eval_c_value(source_value, defines)
    return (doc_number is not None and source_number is not None
            and abs(doc_number - source_number) <= 1e-6 * max(1.0, abs(source_number)))


def check_constant_values() -> None:
    defines = source_defines()

    def compare(page: Path, line_no: int, name: str, doc_value: str) -> None:
        if name in EXERCISE_NAMES:
            return
        values = defines.get(name)
        if not values:
            fail(f"{page_label(page, line_no)}: constant `{name}` is not #defined in src/")
        elif not any(values_match(doc_value, value, defines) for value in values):
            fail(f"{page_label(page, line_no)}: `{name}` is documented as `{doc_value}` "
                 f"but src/ defines `{values[0]}`")

    constants = DOCS / "constants-reference.md"
    for line_no, line in enumerate(read(constants).splitlines(), start=1):
        row = re.match(r"^\|\s*`([A-Z][A-Z0-9_]+)`\s*\|\s*`([^`]+)`\s*\|", line)
        if row:
            compare(constants, line_no, row.group(1), row.group(2))
    for page in doc_pages():
        _, fenced = split_code(read(page))
        for line_no, line in fenced:
            define = re.match(r"^\s*#define\s+([A-Z][A-Z0-9_]+)\s+(.+?)\s*(?://.*)?$", line)
            if define and "(" not in define.group(1):
                compare(page, line_no, define.group(1), define.group(2))


def check_inspector_keys_doc() -> None:
    source = read(ROOT / "src" / "core" / "game_inspector.c")
    handled = set(re.findall(r"KEY_(F\d+)", source))
    controls = DOCS / "controls.md"
    text = read(controls)
    if "### Debug inspector keys" not in text:
        fail("docs/wiki/controls.md: missing the `### Debug inspector keys` table "
             "(other pages link to #debug-inspector-keys)")
        return
    section = text.split("### Debug inspector keys", 1)[1].split("\n### ", 1)[0]
    documented = set(re.findall(r"^\|\s*(F\d+)\s*\|", section, re.M))
    for key in sorted(handled - documented, key=lambda k: int(k[1:])):
        fail(f"docs/wiki/controls.md: inspector key {key} is handled in "
             "src/core/game_inspector.c but missing from the Debug inspector keys table")
    for key in sorted(documented - handled, key=lambda k: int(k[1:])):
        fail(f"docs/wiki/controls.md: Debug inspector keys table lists {key}, "
             "which src/core/game_inspector.c does not handle")
    help_keys = re.search(r"static const char \*keys\[\]\s*=\s*\{(.*?)\};", source, re.S)
    if help_keys:
        in_game = set(re.findall(r'"(F\d+)"', help_keys.group(1)))
        for key in sorted(handled - in_game, key=lambda k: int(k[1:])):
            fail(f"src/core/game_inspector.c: key {key} is handled but missing from the F5 help list")


C_FUNCTION_RE = re.compile(r"^[A-Za-z_][\w \t*]*?\b(\w+)\s*\([^;{)]*\)\s*\{", re.M)


def c_function_bodies(source: str) -> dict[str, str]:
    """Map each function defined in a C file to its body text (comments
    and literals removed), found by matching braces from the definition's opening {."""
    source = code_mask(source, mask_strings=True, mask_preproc=True)
    bodies: dict[str, str] = {}
    for match in C_FUNCTION_RE.finditer(source):
        depth, end = 0, match.end() - 1
        for end in range(match.end() - 1, len(source)):
            if source[end] == "{":
                depth += 1
            elif source[end] == "}":
                depth -= 1
                if depth == 0:
                    break
        bodies[match.group(1)] = source[match.end():end]
    return bodies


def expanded_body(bodies: dict[str, str], name: str) -> str:
    """The body of function `name` with each call to another function of the
    same file replaced by that function's own (expanded) body, so the text
    lists every call `name` ends up making. A helper's name stays in front of
    its body, so a table may name the helper as well."""
    def expand(current: str, seen: tuple[str, ...]) -> str:
        def inline(match: re.Match[str]) -> str:
            callee = match.group(1)
            if callee not in bodies or callee in seen:
                return match.group(0)
            return f"{callee}( {expand(callee, seen + (callee,))} ) ("
        return re.sub(r"\b(\w+)\s*\(", inline, bodies.get(current, ""))

    return expand(name, (name,))


def c_table_rows(source: str, table: str) -> list[list[str]]:
    """The rows of a `static const T table[] = { {a, b}, ... };` initializer:
    each row's fields, in order, with the quotes taken off strings. Comments
    are ignored via the string-aware C lexer so string literals keep their text."""
    source = code_mask(source, mask_strings=False, mask_preproc=False)
    found = re.search(rf"\b{table}\s*\[\s*\]\s*=\s*\{{(.*?)\n\}};", source, re.S)
    if not found:
        return []
    return [[field.strip().strip('"') for field in row.split(",")]
            for row in re.findall(r"\{([^{}]*)\}", found.group(1))]


def numbered_doc_rows(heading: str) -> list[list[str]] | None:
    """The cells of every numbered row of the table under `heading` in
    architecture.md (None when the section is missing)."""
    section = read(DOCS / "architecture.md").split(heading, 1)
    if len(section) != 2:
        return None
    rows = re.findall(r"^\|\s*(\d+)\s*\|(.+)\|\s*$", section[1].split("\n### ", 1)[0], re.M)
    return [[number] + [cell.strip() for cell in cells.split("|")] for number, cells in rows]


def check_render_order_doc() -> None:
    """architecture.md's Render Order table and s_render_layers list the same
    layers in the same order: row N of the manual starts with the name of
    row N of the code and names exactly the *_render functions that row's
    render_<layer>() calls. Nothing is drawn outside the table unnoticed."""
    rel = "src/render/game_render.c"
    source = read(ROOT / rel)
    layers = c_table_rows(source, "s_render_layers")
    if not layers:
        fail(f"{rel}: no `s_render_layers` table found; tools/check_docs_drift.py reads it")
        return
    if [row[0] for row in layers] != [str(number) for number in range(1, len(layers) + 1)]:
        fail(f"{rel}: `s_render_layers` must number its layers 1..N in order")
    functions = [row[2] for row in layers]
    for function in sorted({name for name in functions if functions.count(name) > 1}):
        fail(f"{rel}: `{function}` is in more than one row of `s_render_layers`")
    rows = numbered_doc_rows("### Render Order (back to front)")
    if rows is None:
        fail("docs/wiki/architecture.md: missing `### Render Order (back to front)` section")
        return
    if len(rows) != len(layers):
        fail(f"docs/wiki/architecture.md: the render order table has {len(rows)} layers; "
             f"`s_render_layers` in {rel} has {len(layers)}")
    bodies = c_function_bodies(source)
    for (layer, what, drawn_by, *_), (number, name, function) in zip(rows, layers):
        if not what.lower().startswith(name.lower()):
            fail(f"docs/wiki/architecture.md: render layer {layer} is `{what.split(':')[0]}`, but layer "
                 f"{number} of `s_render_layers` in {rel} is `{name}`; fix the order, or start the "
                 "What cell with that name")
        # The row's own function counts as named too ("`render_floor`, a loop").
        body = f"{function}( {expanded_body(bodies, function)}"
        named = set(re.findall(r"`(\w+)`", drawn_by))
        for called in sorted(named):
            if not re.search(rf"\b{called}\s*\(", body):
                fail(f"docs/wiki/architecture.md: render layer {layer} names `{called}`, which "
                     f"`{function}()` in {rel} does not call; fix the order or the name")
        for called in sorted(set(re.findall(r"\b(\w+_render)\s*\(", body)) - named):
            fail(f"docs/wiki/architecture.md: `{function}()` (layer {number}) calls `{called}`, "
                 "which is missing from the render order table")
    # The frame itself draws only through the table; the settings panel and
    # the overlays (render_*_overlay) go on top of every layer.
    frame = expanded_body(bodies, "game_render_frame")
    outside = set(re.findall(r"\b(\w+_render)\s*\(", frame)) - {"settings_menu_render"}
    outside |= {function for function in functions if re.search(rf"\b{function}\s*\(", frame)}
    for called in sorted(outside):
        fail(f"{rel}: game_render_frame() calls `{called}` itself; draw it from a row of "
             "`s_render_layers` so the render order table stays complete")


def check_update_order_doc() -> None:
    """architecture.md's Update Order table and s_update_steps list the same
    names in the same order, and each row's function calls what the manual
    says it calls."""
    rel = "src/core/game_update.c"
    source = read(ROOT / rel)
    steps = c_table_rows(source, "s_update_steps")
    if not steps:
        fail(f"{rel}: no `s_update_steps` table found; tools/check_docs_drift.py reads it")
        return
    rows = numbered_doc_rows("### Update Order (one fixed step)")
    if rows is None:
        fail("docs/wiki/architecture.md: missing `### Update Order (one fixed step)` section")
        return
    if [int(row[0]) for row in rows] != list(range(1, len(rows) + 1)):
        fail("docs/wiki/architecture.md: the update order table must number its rows 1..N in order")
    if len(rows) != len(steps):
        fail(f"docs/wiki/architecture.md: the update order table has {len(rows)} rows; "
             f"`s_update_steps` in {rel} has {len(steps)}")
    bodies = c_function_bodies(source)
    for (number, name, calls, *_), (step_name, function) in zip(rows, steps):
        if name != step_name:
            fail(f"docs/wiki/architecture.md: update row {number} is `{name}`, but row {number} of "
                 f"`s_update_steps` in {rel} is `{step_name}`; fix the order or the name")
        for called in re.findall(r"`(\w+)`", calls):
            if not re.search(rf"\b{called}\s*\(", bodies.get(function, "")):
                fail(f"docs/wiki/architecture.md: update row {number} ({name}) names `{called}`, "
                     f"which `{function}()` in {rel} does not call")


def tracked_source_files() -> list[str]:
    """src/ .c and .h files git tracks, or every one on disk when git cannot say."""
    listed = run_git("ls-files", "--", "src")
    if listed is not None:
        names = listed.splitlines()
    else:
        names = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*")]
    return sorted(name for name in names if name.endswith((".c", ".h")))


def check_source_headers() -> None:
    """Every src/ file opens with a module summary comment (developer guide,
    "Comments and Module Layout"). Blank lines before it are fine; code,
    #pragma once, #include or #define before it are not."""
    for rel in tracked_source_files():
        path = ROOT / rel
        if not path.is_file():
            continue
        text = read(path).lstrip()
        if not text.startswith(("/*", "//")):
            first = text.splitlines()[0] if text else "(empty file)"
            fail(f"{rel}: must start with a module summary comment (see docs/wiki/developer-guide.md, "
                 f"\"Comments and Module Layout\"); it starts with `{first}`")


def run_git(*args: str) -> str | None:
    """Output of `git -C ROOT <args>`, or None when git is missing or the call fails."""
    try:
        done = subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True,
                              timeout=20, check=False)
    except (OSError, subprocess.SubprocessError):
        return None
    return done.stdout if done.returncode == 0 else None


IN_PROGRESS_BRANCH_RE = re.compile(r"In progress \(branch `?([\w./-]+?)`?\)")


def check_in_progress_branches() -> None:
    """A table row in .specs/ that says "In progress (branch X)" must name a branch
    that still exists on origin and still has work main lacks.

    The check reads only refs already in the clone, so it never needs the
    network. It skips itself without git, and in a clone that has no
    origin/main (a pull request's shallow CI checkout), where the remote
    branch list says nothing. The branch you are on is left alone, so a pull
    request may describe itself as in progress until it merges.
    """
    claims = []
    for page in SPEC_PAGES:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            if line.lstrip().startswith("|"):  # table rows only; prose may quote the pattern
                claims += [(page, line_no, branch) for branch in IN_PROGRESS_BRANCH_RE.findall(line)]
    if not claims or not (run_git("branch", "-r", "--list", "origin/main") or "").strip():
        return
    current = (run_git("rev-parse", "--abbrev-ref", "HEAD") or "").strip()
    for page, line_no, branch in claims:
        if branch == current:
            continue
        label = page_label(page, line_no)
        if not (run_git("branch", "-r", "--list", f"origin/{branch}") or "").strip():
            fail(f"{label}: says \"In progress (branch {branch})\", but origin/{branch} does not exist; "
                 "if it merged, mark the row Shipped")
            continue
        # `git cherry` compares patches, so rebase-merged commits count as merged.
        cherry = run_git("cherry", "origin/main", f"origin/{branch}")
        if cherry is not None and not any(line.startswith("+") for line in cherry.splitlines()):
            fail(f"{label}: says \"In progress (branch {branch})\", but every commit on it is already "
                 "on origin/main; mark the row Shipped")


SOUND_FORMATS = "WAV|QOA|OGG|MP3|FLAC"
GENERATED_SOUND_RE = re.compile(
    rf"\b(?:(\d+|{SCREEN_WORD_PATTERN})\s+)?generated\s+({SOUND_FORMATS})s?\b"
    rf"|\b({SOUND_FORMATS})s?(?:\s+files)?\s+(?:generated|synthesized)\s+by\b", re.I)


def check_generated_sound_format() -> None:
    """Pages that name the format (and count) of the generated sounds match assets/sounds."""
    files = [p for p in active_asset_paths(ROOT, ROOT / "assets" / "sounds") if p.suffix]
    formats = {p.suffix[1:].upper() for p in files}
    for page in doc_pages() + SPEC_PAGES + [ROOT / "PRODUCT.md"]:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for match in GENERATED_SOUND_RE.finditer(line):
                count, fmt = match.group(1), (match.group(2) or match.group(3)).upper()
                if fmt not in formats:
                    fail(f"{page_label(page, line_no)}: calls the generated sounds {fmt}; "
                         f"assets/sounds holds {', '.join(sorted(formats)) or 'no'} files")
                number = parse_screen_count_token(count) if count else None
                if number is not None and number != len(files):
                    fail(f"{page_label(page, line_no)}: says {count} generated sounds; "
                         f"assets/sounds holds {len(files)}")


# The editor's entity enum lists every kind in palette order: enemies from
# ENT_SPIDER up to ENT_AXE_TRAP, hazards from ENT_AXE_TRAP up to
# ENT_FLOAT_PLATFORM. Each group's size is what the pages may claim.
ENTITY_GROUPS = {"enemy": ("ENT_SPIDER", "ENT_AXE_TRAP"), "hazard": ("ENT_AXE_TRAP", "ENT_FLOAT_PLATFORM")}
ENTITY_COUNT_RE = re.compile(rf"\b(\d+|{SCREEN_WORD_PATTERN})\s+(enemy|hazard)\s+types\b", re.I)


def entity_groups() -> dict[str, list[str]]:
    """{"enemy": ["spider", ...], "hazard": [...]} from the entity enum in src/editor/editor.h."""
    names = re.findall(r"^\s*(ENT_[A-Z0-9_]+)\b", read(ROOT / "src" / "editor" / "editor.h"), re.M)
    groups: dict[str, list[str]] = {}
    for group, (first, stop) in ENTITY_GROUPS.items():
        if first not in names or stop not in names:
            fail(f"src/editor/editor.h: no `{first}` … `{stop}` range in the entity enum; "
                 "tools/check_docs_drift.py reads it")
            continue
        groups[group] = [n[4:].lower() for n in names[names.index(first):names.index(stop)]]
    return groups


def check_entity_type_counts() -> None:
    """"Six enemy types", "7 hazard types" and STATE.md's count rows match the code."""
    groups = entity_groups()
    for page in doc_pages() + SPEC_PAGES + [ROOT / "PRODUCT.md"]:
        for line_no, line in enumerate(read(page).splitlines(), start=1):
            for token, group in ENTITY_COUNT_RE.findall(line):
                kinds = groups.get(group.lower())
                number = parse_screen_count_token(token)
                if kinds is not None and number is not None and number != len(kinds):
                    fail(f"{page_label(page, line_no)}: says {token} {group} types; the editor's entity "
                         f"enum has {len(kinds)} ({', '.join(kinds)})")
    state = read(ROOT / ".specs" / "project" / "STATE.md")
    for group, kinds in groups.items():
        row = re.search(rf"^\| {group.capitalize()} types \| (\d+) \| ([^|]+) \|", state, re.M)
        if not row:
            fail(f".specs/project/STATE.md: missing the `| {group.capitalize()} types |` count row")
            continue
        listed = [name.strip() for name in row.group(2).split(",")]
        if int(row.group(1)) != len(kinds) or sorted(listed) != sorted(kinds):
            fail(f".specs/project/STATE.md: {group.capitalize()} types row says {row.group(1)} "
                 f"({', '.join(listed)}); the editor's entity enum has {len(kinds)} ({', '.join(kinds)})")


def main() -> int:
    check_test_targets_documented()
    check_source_file_map()
    check_public_api_docs()
    check_runtime_error_docs()
    check_collectible_source_guards()
    check_layer_snippets()
    check_toml_examples()
    check_input_reference()
    check_constants_doc()
    check_gamestate_doc()
    check_level_schema_doc()
    check_cli_and_workflows()
    check_overlay_controls_doc()
    check_level_catalog_doc()
    check_level_prose_counts()
    check_developer_context_docs()
    check_public_readme_docs()
    check_test_count_mentions()
    check_wasm_authority_docs()
    check_release_version()
    check_emscripten_pins()
    check_mesa_pin()
    check_native_test_counts()
    check_script_test_counts()
    check_state_stack_claims()
    check_frontend_versions()
    check_constant_locations()
    check_workflow_claims()
    check_docs_readme_workflow()
    check_readme_prerequisites()
    check_content_counts()
    check_pages_metadata()
    check_make_targets_documented()
    check_src_paths_exist()
    check_learning_page_functions()
    check_function_locations()
    check_constant_values()
    check_inspector_keys_doc()
    check_render_order_doc()
    check_update_order_doc()
    check_source_headers()
    check_in_progress_branches()
    check_generated_sound_format()
    check_entity_type_counts()

    if FAILURES:
        print("docs drift check failed:")
        for item in FAILURES:
            print(f"- {item}")
        return 1
    print("docs drift check: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
