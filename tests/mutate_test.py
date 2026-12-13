#!/usr/bin/env python3
"""Unit tests for tools/mutate.py (TW-03 / TW-20)."""

from __future__ import annotations

import contextlib
import io
import subprocess
import sys
import tempfile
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


def main() -> int:
    test_code_mask_options()
    test_find_mutants_unary_and_binary_operators()
    test_build_verifies_source_object_compilation()
    test_main_rejects_uncompiled_source_without_mutating()
    print("mutate_test: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
