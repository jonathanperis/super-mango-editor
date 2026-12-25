#!/usr/bin/env python3
"""Check that tools/run_clang_tidy.py keeps project findings and drops third-party ones."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import os
import subprocess
import tempfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("run_clang_tidy", ROOT / "tools" / "run_clang_tidy.py")
assert spec and spec.loader
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def main() -> None:
    output = "\n".join([
        f"{ROOT}/src/editor/tools.c:12:5: warning: Value stored to 'x' is never read "
        "[clang-analyzer-deadcode.DeadStores]",
        f"{ROOT}/src/editor/tools.c:12:5: note: Value stored to 'x' is never read",
        f"{ROOT}/vendor/tomlc17/tomlc17.c:40:1: warning: something [bugprone-branch-clone]",
        f"{ROOT}/out/raylib/build/raylib/include/raylib.h:9:1: warning: x [bugprone-macro-parentheses]",
        "/usr/include/stdio.h:1:1: warning: system header [bugprone-macro-parentheses]",
        f"{ROOT}/tools/level_check.c:3:9: error: 'x' | 'y' [cert-err34-c,bugprone-unused-return-value]",
        "1234 warnings generated.",
    ])
    findings = module.parse_findings(output)
    assert findings == [
        ("src/editor/tools.c", 12, 5, "warning", "clang-analyzer-deadcode.DeadStores",
         "Value stored to 'x' is never read"),
        ("tools/level_check.c", 3, 9, "error", "cert-err34-c,bugprone-unused-return-value", "'x' | 'y'"),
    ], findings

    # A Windows path keeps its drive letter instead of being cut at "C:".
    windows = module.FINDING_RE.match(
        "C:/a/super-mango/src/main.c:7:3: warning: w [bugprone-branch-clone]")
    assert windows and windows["path"] == "C:/a/super-mango/src/main.c" and windows["line"] == "7", windows

    table = module.markdown_summary(findings, 2)
    assert "2 findings in 2 files" in table, table
    assert "'x' \\| 'y'" in table, table  # a | in a message must not split the cell
    assert "No findings in 5 files" in module.markdown_summary([], 5)

    # run_one passes cwd=ROOT, handles missing binary cleanly, and preserves failure stderr/code (TW-07).
    calls = []

    def fake_run(cmd, **kwargs):
        calls.append(kwargs)
        return subprocess.CompletedProcess(cmd, 2, stdout="out", stderr="boom")

    with patch.object(module.subprocess, "run", side_effect=fake_run):
        res = module.run_one("clang-tidy", "src/main.c")
    assert res == (2, "out", "boom"), res
    assert calls[0]["cwd"] == module.ROOT, calls[0]

    with patch.object(module.subprocess, "run", side_effect=FileNotFoundError("no binary")):
        res_missing = module.run_one("missing-tidy", "src/main.c")
    assert res_missing[0] == 127 and "not found" in res_missing[2], res_missing

    # default_jobs caps workers at <= 4 unless CLANG_TIDY_JOBS overrides it.
    with patch.dict(os.environ, {}, clear=True), patch.object(module.os, "cpu_count", return_value=16):
        assert module.default_jobs() == 4
    with patch.dict(os.environ, {"CLANG_TIDY_JOBS": "2"}, clear=True):
        assert module.default_jobs() == 2

    # select_sources: --files, --changed-from, and sound full-scan fallbacks.
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        src_a = root / "src/a.c"
        src_b = root / "src/b.c"
        src_a.parent.mkdir(parents=True)
        src_a.write_text("int a(void) { return 0; }\n", encoding="utf-8")
        src_b.write_text("int b(void) { return 0; }\n", encoding="utf-8")
        db = root / "compile_commands.json"
        db.write_text(json.dumps([{"file": str(src_a)}, {"file": str(src_b)}]), encoding="utf-8")

        with patch.object(module, "ROOT", root):
            picked, inc = module.select_sources(db, files=[str(src_b)])
            assert picked == [str(src_b)] and inc is True

            with patch.object(module, "changed_paths_from_git", return_value=["src/a.c", "README.md"]):
                picked, inc = module.select_sources(db, changed_from="HEAD^1")
                assert picked == [str(src_a)] and inc is True

            for full_trigger in (
                ["src/game.h"],
                [".clang-tidy"],
                ["Makefile"],
                ["tools/build_raylib.py"],
                [".github/workflows/static-analysis.yml"],
                [".github/actions/raylib-cache/action.yml"],
                [".github/actions/install-linux-deps/action.yml"],
                ["vendor/raylib/manifest.json"],
                ["vendor/raygui/raygui_icons.h"],
                None,
            ):
                with patch.object(module, "changed_paths_from_git", return_value=full_trigger):
                    picked, inc = module.select_sources(db, changed_from="HEAD^1")
                    assert picked == sorted([str(src_a), str(src_b)]) and inc is False, (full_trigger, picked, inc)

            # changed_paths_from_git includes working-tree edits and untracked files, and fails open on git error.
            def fake_git(cmd, **kw):
                if cmd[:2] == ["git", "merge-base"]:
                    return subprocess.CompletedProcess(cmd, 0, "abc123\n", "")
                if cmd[:2] == ["git", "diff"]:
                    assert cmd == ["git", "diff", "--name-only", "--no-renames", "abc123"], cmd
                    return subprocess.CompletedProcess(cmd, 0, "src/a.c\n", "")
                if cmd[:2] == ["git", "ls-files"]:
                    return subprocess.CompletedProcess(cmd, 0, "src/new.c\n", "")
                raise AssertionError(cmd)

            with patch.object(module.subprocess, "run", side_effect=fake_git):
                assert module.changed_paths_from_git("origin/main") == ["src/a.c", "src/new.c"]
            with patch.object(module.subprocess, "run",
                              return_value=subprocess.CompletedProcess([], 1, "", "err")):
                assert module.changed_paths_from_git("origin/main") is None

            # 0 changed C files skips spawning clang-tidy completely.
            summary_file = root / "summary.md"
            buf = io.StringIO()
            with (
                patch.dict(os.environ, {}, clear=True),
                patch.object(module, "changed_paths_from_git", return_value=["docs/wiki/testing.md"]),
                patch.object(module, "run_one") as mock_run_one,
                contextlib.redirect_stdout(buf),
            ):
                rc = module.main(["--changed-from", "HEAD^1", "--summary", str(summary_file)])
            assert rc == 0 and mock_run_one.call_count == 0
            assert "0 findings in 0 changed files" in buf.getvalue()
            assert "No findings in 0 files" in summary_file.read_text(encoding="utf-8")
    print("clang_tidy_report_test: ok")


if __name__ == "__main__":
    main()
