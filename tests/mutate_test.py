#!/usr/bin/env python3
"""Unit tests for tools/mutate.py (TW-03 / TW-20)."""

from __future__ import annotations

import contextlib
import io
import os
import subprocess
import sys
import tempfile
import types
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import mutate  # noqa: E402


def test_code_mask_options() -> None:
    src = (
        '#define IGNORED 1 + 2\n'
        '/* block comment x < y */\n'
        'int a = 3; // line comment a + b\n'
        'const char *s = "str /* keep */ 1 < 2";\n'
    )
    masked_all = mutate.code_mask(src)
    assert len(masked_all) == len(src)
    assert "IGNORED" not in masked_all and "block comment" not in masked_all
    assert "line comment" not in masked_all and "1 < 2" not in masked_all
    assert "int a = 3;" in masked_all

    kept_strings = mutate.code_mask(src, mask_strings=False, mask_preproc=False)
    assert len(kept_strings) == len(src)
    assert "#define IGNORED 1 + 2" in kept_strings
    assert '"str /* keep */ 1 < 2"' in kept_strings
    assert "block comment" not in kept_strings and "line comment" not in kept_strings


def test_find_mutants_unary_and_binary_operators() -> None:
    sample = "\n".join([
        '#define SKIP_CONST 42',
        'typedef struct Vec Vec;',
        'int fn(int a, int b) {',
        '    int x = +a;',
        '    int y = -b;',
        '    if (a < b && b != 0) {',
        '        return -1;',
        '    } else +x;',
        '    switch (a) { case -2: break; default: break; }',
        '    int sz = sizeof -x;',
        '    int diff = sizeof(int) - 1;',
        '    int cast_unary = (float)-x;',
        '    int ptr_cast = (const Vec *)-a;',
        '    int u8_cast = (uint8_t)+1;',
        '    int cast_bin = (a + b) - 1;',
        '    double sci = 1e-5;',
        '    int oct = 0755;',
        '    return (int)-a;',
        '}',
    ])
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src = root / "sample.c"
        src.write_text(sample, encoding="utf-8")
        with patch.object(mutate, "ROOT", root):
            mutants = mutate.find_mutants("sample.c")

    arith_lines = [(m.line, m.old, m.new) for m in mutants if m.operator == "arithmetic"]
    # Only genuine binary + / - appear: line 11 (`sizeof(int) - 1`) and line 15 (`(a + b) - 1`).
    assert arith_lines == [
        (11, "-", "+"),
        (15, "+", "-"),
        (15, "-", "+"),
    ], f"unexpected arithmetic mutants: {arith_lines}"

    rel_ops = [(m.line, m.old, m.new) for m in mutants if m.operator in {"boundary", "equality", "logic"}]
    assert rel_ops == [
        (6, "<", "<="),
        (6, "&&", "||"),
        (6, "!=", "=="),
    ], f"unexpected relational/logic mutants: {rel_ops}"

    consts = [(m.line, m.old) for m in mutants if m.operator == "constant"]
    assert all(line != 1 for line, _ in consts), "preprocessor constant mutated"
    assert (17, "0755") not in consts, "octal literal mutated"
    assert (16, "1") not in consts, "scientific notation mantissa mutated"
    assert (6, "0") in consts


def test_build_verifies_source_object_compilation() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        src = root / "src/collision/a.c"
        src.parent.mkdir(parents=True)
        src.write_text("int f(void) { return 1; }\n", encoding="utf-8")
        obj = root / "out/mutate/obj/prog/src/collision/a.o"
        obj.parent.mkdir(parents=True)
        obj.write_bytes(b"obj")

        args = type("Args", (), {"outdir": "out/mutate", "cc": "clang", "jobs": 1, "timeout": 5.0})()
        with patch.object(mutate, "ROOT", root):
            assert mutate.object_paths("src/collision/a.c", args) == [obj]
            with patch.object(mutate.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "", "")):
                ok, _ = mutate.build(["prog"], args, source="src/collision/a.c")
                assert ok
            mutate.forget_objects("src/collision/a.c", args)
            assert mutate.object_paths("src/collision/a.c", args) == []
            with patch.object(mutate.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "", "")):
                ok, msg = mutate.build(["prog"], args, source="src/collision/a.c")
                assert not ok and "did not compile src/collision/a.c" in msg, (ok, msg)

        # Restorer puts back modified files.
        restorer = mutate.Restorer()
        restorer.save(src)
        src.write_text("mutated\n", encoding="utf-8")
        restorer.restore()
        assert src.read_text(encoding="utf-8") == "int f(void) { return 1; }\n"


def test_main_rejects_uncompiled_source_without_mutating() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "src").mkdir()
        (root / "src/a.c").write_text("int f(void) { return 1 < 2; }\n", encoding="utf-8")
        buf = io.StringIO()
        with (
            patch.object(mutate, "ROOT", root),
            patch.object(mutate.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, "", "")),
            contextlib.redirect_stdout(io.StringIO()),
            contextlib.redirect_stderr(buf),
        ):
            code = mutate.main(["--target", "src/a.c", "--tests", "prog"])
        assert code == 2 and "do not compile src/a.c" in buf.getvalue(), (code, buf.getvalue())


def test_parse_make_plan_and_rewrite() -> None:
    make_out = "\n".join([
        "mkdir -p out/mutate/obj/tests/src/collision",
        "clang -std=c11 -Iout/mutate/raylib/build/raylib/include -DMANGO_TEST_OUTDIR='\"out/mutate\"' "
        + "-Isrc -MMD -MP -MF foo.d -c -o out/mutate/obj/tests/src/collision/a.o src/collision/a.c",
        "clang -std=c11 -o out/mutate/prog-a out/mutate/obj/tests/src/collision/a.o out/mutate/obj/other.o -lm",
    ])
    plan = mutate.parse_make_plan(make_out, "src/collision/a.c", ["prog-a"], "out/mutate")
    assert list(plan.compiles) == ["out/mutate/obj/tests/src/collision/a.o"]
    comp = plan.compiles["out/mutate/obj/tests/src/collision/a.o"]
    assert "-MMD" not in comp and "-MP" not in comp and "-MF" not in comp and "foo.d" not in comp
    assert plan.program_objs["prog-a"] == ["out/mutate/obj/tests/src/collision/a.o"]

    mut_c = Path("/tmp/w0/mutated.c")
    mut_o = Path("/tmp/w0/mut_0.o")
    rewritten = mutate._rewrite_compile_cmd(
        comp, "src/collision/a.c", "out/mutate/obj/tests/src/collision/a.o", mut_c, mut_o)
    assert f"-I{mutate.ROOT / 'src/collision'}" in rewritten
    assert str(mut_c) in rewritten and str(mut_o) in rewritten
    assert rewritten.index(f"-I{mutate.ROOT / 'src/collision'}") < rewritten.index("-Isrc")

    linked = mutate._rewrite_link_cmd(
        plan.links["prog-a"], {"out/mutate/obj/tests/src/collision/a.o": mut_o}, Path("/tmp/w0/out/mutate/prog-a"))
    assert str(mut_o) in linked and "/tmp/w0/out/mutate/prog-a" in linked
    assert "out/mutate/obj/other.o" in linked


def test_parallel_workers_preserve_order_and_source() -> None:
    if mutate.os.name == "nt":
        return
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "src/collision").mkdir(parents=True)
        src = root / "src/collision/a.c"
        original_text = "int f(void) { return 1 < 2 && 3 != 4; }\n"
        src.write_text(original_text, encoding="utf-8")
        obj = root / "out/mutate/obj/src/collision/a.o"
        obj.parent.mkdir(parents=True)
        obj.write_bytes(b"obj")
        orig_mtime = src.stat().st_mtime_ns

        plan = mutate.BuildPlan(
            compiles={"out/mutate/obj/src/collision/a.o": [
                "cc", "-Isrc", "-c", "-o", "out/mutate/obj/src/collision/a.o", "src/collision/a.c"]},
            links={"prog": ["cc", "-o", "out/mutate/prog", "out/mutate/obj/src/collision/a.o"]},
            program_objs={"prog": ["out/mutate/obj/src/collision/a.o"]},
        )

        def fake_run(cmd, **kw):
            if cmd[0] == "make":
                obj.parent.mkdir(parents=True, exist_ok=True)
                obj.write_bytes(b"obj")
                return subprocess.CompletedProcess(cmd, 0, "", "")
            if cmd[0] == "cc":
                mut_text = Path(cmd[-1]).read_text(encoding="utf-8")
                Path(cmd[cmd.index("-o") + 1]).write_text(mut_text, encoding="utf-8")
                return subprocess.CompletedProcess(cmd, 0, "", "")
            # Simulate killing only mutations changing `<` to `<=`.
            bin_text = Path(cmd[0]).read_text(encoding="utf-8") if Path(cmd[0]).is_file() else ""
            rc = 1 if "<=" in bin_text else 0
            return subprocess.CompletedProcess(cmd, rc, b"", b"")

        out = io.StringIO()
        with (
            patch.object(mutate, "ROOT", root),
            patch.object(mutate, "discover_build_plan", return_value=plan),
            patch.object(mutate.subprocess, "run", side_effect=fake_run),
            contextlib.redirect_stdout(out),
        ):
            code = mutate.main(["--target", "src/collision/a.c", "--tests", "prog", "--workers", "2"])
        assert code == 0
        assert src.read_text(encoding="utf-8") == original_text
        assert src.stat().st_mtime_ns == orig_mtime
        assert not (root / "out/mutate/workers").exists()
        lines = [line for line in out.getvalue().splitlines() if line.startswith("mutate: [")]
        assert len(lines) == 7, lines
        assert any("killed" in l and "`<` -> `<=`" in l for l in lines)
        assert any("survived" in l and "`!=` -> `==`" in l for l in lines)
        assert [int(l.split("[")[1].split("/")[0]) for l in lines] == list(range(1, len(lines) + 1))


def test_is_contained_relative_path() -> None:
    assert mutate._is_contained_relative_path("out/mutate") is True
    for bad in ("src/out", "assets/x", "out/../out2", "../escape", "a/../../escape",
                ".", "", "/tmp/abs", "\\tmp\\abs", "C:/abs", "C:rel"):
        assert mutate._is_contained_relative_path(bad) is False, bad


def test_discover_build_plan_forces_serial_make() -> None:
    seen: dict[str, object] = {}

    def fake_run(cmd, cwd=None, env=None, capture_output=False, text=False):
        seen["cmd"] = cmd
        seen["env"] = env
        out = "\n".join([
            "clang -std=c11 -Isrc -c -o out/mutate/obj/src/a.o src/a.c",
            "clang -std=c11 -o out/mutate/prog out/mutate/obj/src/a.o",
        ])
        return subprocess.CompletedProcess(cmd, 0, out, "")

    args = types.SimpleNamespace(outdir="out/mutate", cc="clang")
    with (
        patch.dict(os.environ, {"MAKEFLAGS": "-j8", "GNUMAKEFLAGS": "-j4", "MFLAGS": "-j4"}),
        patch.object(mutate.subprocess, "run", side_effect=fake_run),
    ):
        mutate.discover_build_plan("src/a.c", ["prog"], args)
    cmd = seen["cmd"]
    env = seen["env"]
    assert isinstance(cmd, list) and "-j1" in cmd, cmd
    assert isinstance(env, dict)
    for flag in ("MAKEFLAGS", "GNUMAKEFLAGS", "MFLAGS"):
        assert flag not in env, (flag, env)


def main() -> int:
    test_code_mask_options()
    test_find_mutants_unary_and_binary_operators()
    test_build_verifies_source_object_compilation()
    test_main_rejects_uncompiled_source_without_mutating()
    test_parse_make_plan_and_rewrite()
    test_is_contained_relative_path()
    test_discover_build_plan_forces_serial_make()
    test_parallel_workers_preserve_order_and_source()
    print("mutate_test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
