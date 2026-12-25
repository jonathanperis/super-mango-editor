#!/usr/bin/env python3
"""Mutation testing: change the code a little and see whether a test notices.

  python3 tools/mutate.py [--target GLOB]... [--tests PROGRAM]... [--max N]
      [--seed N] [--outdir out/mutate] [--cc clang] [--report FILE] [--list]

Coverage says which lines the tests run. It cannot say whether a test would
fail if one of those lines were wrong: a line can run a thousand times under
a test that never looks at its result. Mutation testing asks that question
directly. It makes one small change (a "mutant") at a time, of the kind a
real slip would make, rebuilds, and runs the tests:

  <  <=  >  >=    flipped to their neighbour (an off-by-one boundary)
  ==  !=          swapped
  &&  ||          swapped
  +  -            swapped (binary only, also += and -=)
  integer N       replaced by N + 1

A mutant is *killed* when some test fails (or crashes, or hangs past the
timeout) and *survives* when every test still passes. A survivor is either
a gap in the tests, worth a new check, or an "equivalent mutant" whose change
the program cannot observe (`i < n` and `i != n` in a loop that counts up by
one). Only a person can tell which, so the report lists every survivor with
its line. A mutant that does not compile is counted apart: it says nothing
about the tests.

The kill rate is killed / (killed + survived). Every mutant rebuilds a few
objects and reruns the test programs, so a whole file takes minutes; --max
picks that many mutants at random (with --seed, the same ones every time).

By default the targets are src/collision/*.c and the serializer's parsing
code (src/shared/serializer_validate.c and serializer_load.c), each with the
test programs that exercise it. The build uses raylib's Memory backend in --outdir, so it needs
no window and does not disturb an ordinary build. The source file is always
put back, even after Ctrl+C; run `git status` if in doubt.

`make mutate` runs it with the defaults; `make mutate MUTATE_ARGS="--max 50"`
passes options through. The weekly Mutation workflow (mutation.yml) runs it
and publishes the report; it is informational and never blocks a merge.
"""

from __future__ import annotations

import argparse
import fnmatch
import glob
import os
import queue
import random
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Which test programs exercise which files (Makefile names, without OUTDIR).
# The first matching pattern wins.
DEFAULT_TARGETS = ["src/collision/*.c", "src/shared/serializer_validate.c",
                   "src/shared/serializer_load.c"]
TESTS_FOR = [
    ("src/collision/collision_damage.c",
     ["gameplay-damage-test", "gameplay-mechanics-test", "session-test"]),
    ("src/collision/*.c", ["gameplay-mechanics-test", "session-test"]),
    ("src/shared/serializer*.c",
     ["level-serializer-test", "gameplay-mechanics-test", "session-test"]),
]
FALLBACK_TESTS = ["level-serializer-test", "collision-test", "gameplay-mechanics-test",
                  "session-test"]


@dataclass
class Mutant:
    path: str        # repository-relative file
    offset: int      # byte offset of the replaced text
    old: str
    new: str
    line: int
    operator: str

    def describe(self) -> str:
        return f"{self.path}:{self.line}: {self.operator}: `{self.old}` -> `{self.new}`"


def code_mask(text: str, *, mask_strings: bool = True, mask_preproc: bool = True) -> str:
    """The text with comments (and optionally string/char literals and
    preprocessor lines) blanked out (same length)."""
    out = list(text)
    i, n = 0, len(text)
    line_start = True
    while i < n:
        c = text[i]
        if line_start and c == "#":
            # A preprocessor line, with its backslash continuations.
            while i < n and text[i] != "\n":
                if text[i] == "\\" and i + 1 < n and text[i + 1] == "\n":
                    if mask_preproc:
                        out[i] = " "
                    i += 2
                    continue
                if mask_preproc:
                    out[i] = " "
                i += 1
            continue
        if c == "\n":
            line_start = True
            i += 1
            continue
        if c in " \t":
            i += 1
            continue
        line_start = False
        if text.startswith("//", i):
            while i < n and text[i] != "\n":
                out[i] = " "
                i += 1
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            for j in range(i, end):
                if text[j] != "\n":
                    out[j] = " "
            i = end
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            if mask_strings:
                for k in range(i, min(j + 1, n)):
                    if text[k] != "\n":
                        out[k] = " "
            i = j + 1
        else:
            i += 1
    return "".join(out)


RELATIONAL = re.compile(r"<=|>=|==|!=|&&|\|\||<<=?|>>=?|->|<|>")
INTEGER = re.compile(r"(?<![\w.])(\d+)(?![\w.])")
UNARY_PREFIX_KEYWORDS = {"return", "case", "else", "sizeof"}
C_TYPE_KEYWORDS = {
    "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
    "const", "volatile", "restrict", "struct", "union", "enum", "_Bool", "bool",
    "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t", "intmax_t", "uintmax_t",
}
POINTER_CAST_RE = re.compile(
    r"[A-Za-z_]\w*(?:\s+[A-Za-z_]\w*)*\s*(?:\*(?:\s*(?:const|volatile|restrict))?\s*)+"
)


def _prev_word(code: str, end_idx: int) -> str:
    start = end_idx
    while start > 0 and (code[start - 1].isalnum() or code[start - 1] == "_"):
        start -= 1
    return code[start:end_idx + 1]


def _is_parenthesized_cast(code: str, close_idx: int) -> bool:
    depth = 0
    open_idx = -1
    for k in range(close_idx, -1, -1):
        ch = code[k]
        if ch == ")":
            depth += 1
        elif ch == "(":
            depth -= 1
            if depth == 0:
                open_idx = k
                break
    if open_idx < 0:
        return False

    k = open_idx - 1
    while k >= 0 and code[k] in " \t\n":
        k -= 1
    if k >= 0:
        if code[k] in ")]":
            return False
        if code[k].isalnum() or code[k] == "_":
            if _prev_word(code, k) not in {"return", "case", "else"}:
                return False

    inner = code[open_idx + 1:close_idx].strip()
    if not inner:
        return False
    if "*" in inner:
        return bool(POINTER_CAST_RE.fullmatch(inner))
    words = inner.split()
    if not all(re.fullmatch(r"[A-Za-z_]\w*", w) for w in words):
        return False
    if len(words) >= 2:
        return True
    word = words[0]
    return (
        word in C_TYPE_KEYWORDS
        or word.endswith("_t")
        or (word[0].isupper() and any(ch.islower() for ch in word))
    )


def find_mutants(path: str) -> list[Mutant]:
    text = (ROOT / path).read_text(encoding="utf-8")
    code = code_mask(text)
    found: list[Mutant] = []

    def line_of(offset: int) -> int:
        return text.count("\n", 0, offset) + 1

    swaps = {"<": ("<=", "boundary"), "<=": ("<", "boundary"), ">": (">=", "boundary"),
             ">=": (">", "boundary"), "==": ("!=", "equality"), "!=": ("==", "equality"),
             "&&": ("||", "logic"), "||": ("&&", "logic")}
    for match in RELATIONAL.finditer(code):
        token = match.group(0)
        if token not in swaps:
            continue   # shifts and -> are not mutated
        new, operator = swaps[token]
        found.append(Mutant(path, match.start(), token, new, line_of(match.start()), operator))

    for i, c in enumerate(code):
        if c not in "+-":
            continue
        after = code[i + 1] if i + 1 < len(code) else ""
        before_raw = code[i - 1] if i else ""
        if after in "+-" or before_raw in "+-" or (c == "-" and after == ">"):
            continue   # ++, --, ->
        j = i - 1
        while j >= 0 and code[j] in " \t\n":
            j -= 1
        prev = code[j] if j >= 0 else ""
        if not (prev.isalnum() or prev in "_)]"):
            continue   # unary minus or plus
        if (prev.isalnum() or prev == "_") and _prev_word(code, j) in UNARY_PREFIX_KEYWORDS:
            continue   # unary operator after return/case/else/sizeof
        if prev == ")" and _is_parenthesized_cast(code, j):
            continue   # unary operator after a parenthesized C cast
        if prev in "eE" and j > 0 and (code[j - 1].isdigit() or code[j - 1] == "."):
            continue   # the exponent of 1e-5
        other = "-" if c == "+" else "+"
        found.append(Mutant(path, i, c, other, line_of(i), "arithmetic"))

    for match in INTEGER.finditer(code):
        value = match.group(1)
        if len(value) > 1 and value.startswith("0"):
            continue   # octal; not worth the confusion
        new = str(int(value) + 1)
        found.append(Mutant(path, match.start(1), value, new, line_of(match.start(1)), "constant"))

    found.sort(key=lambda m: m.offset)
    return found


def tests_for(path: str) -> list[str]:
    for pattern, tests in TESTS_FOR:
        if fnmatch.fnmatch(path, pattern):
            return tests
    return FALLBACK_TESTS


class Restorer:
    """Put every touched file back, also on Ctrl+C or a kill."""

    def __init__(self) -> None:
        self.saved: dict[Path, str] = {}

    def save(self, path: Path) -> None:
        self.saved.setdefault(path, path.read_text(encoding="utf-8"))

    def restore(self) -> None:
        for path, text in self.saved.items():
            if path.read_text(encoding="utf-8") != text:
                path.write_text(text, encoding="utf-8")

    def install(self) -> None:
        def handler(signum, _frame):
            self.restore()
            sys.exit(128 + signum)
        signal.signal(signal.SIGINT, handler)
        signal.signal(signal.SIGTERM, handler)


def object_paths(path: str, args) -> list[Path]:
    obj_root = ROOT / args.outdir / "obj"
    if not obj_root.is_dir():
        return []
    stem = Path(path).with_suffix(".o").as_posix()
    return sorted(
        obj
        for obj in obj_root.rglob(Path(path).stem + ".o")
        if obj.as_posix().endswith("/" + stem)
    )


def forget_objects(path: str, args) -> None:
    """Delete the objects compiled from `path`, so the next build recompiles it.

    make compares timestamps, and the make that ships with macOS (3.81)
    keeps only whole seconds: a mutant written in the same second as the
    previous build would look older than its object, and the tests would run
    the previous mutant instead. Deleting the objects removes the guess.
    """
    for obj in object_paths(path, args):
        obj.unlink()


def build(programs: list[str], args, source: str | None = None) -> tuple[bool, str]:
    targets = [f"{args.outdir}/{p}" for p in programs]
    # Delete the linked programs too: with whole-second timestamps, an object
    # rebuilt in the same second as the old program would not be relinked,
    # and the tests would run the previous mutant (see forget_objects).
    for target in targets:
        for path in (ROOT / target, ROOT / (target + ".exe")):
            path.unlink(missing_ok=True)
    cmd = ["make", *targets, f"OUTDIR={args.outdir}", "RAYLIB_PLATFORM=memory", f"CC={args.cc}",
           f"-j{args.jobs}"]
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    log = result.stdout[-2000:] + result.stderr[-2000:]
    if result.returncode != 0:
        return False, log
    if source is not None and not object_paths(source, args):
        return False, f"build of {', '.join(programs)} did not compile {source}"
    return True, log


def run_tests(programs: list[str], args) -> tuple[bool, str]:
    """(all passed, the name of the first program that did not)."""
    for program in programs:
        try:
            result = subprocess.run([str(ROOT / args.outdir / program)], cwd=ROOT,
                                    capture_output=True, timeout=args.timeout)
        except subprocess.TimeoutExpired:
            return False, f"{program} (timed out)"
        if result.returncode != 0:
            return False, program
    return True, ""


def try_mutant(programs: list[str], args, source: str | None = None) -> tuple[str, str]:
    """Build and run one program at a time, quickest first, and stop at the
    first failure: most mutants die in the first, small program, and the
    large ones are then never relinked."""
    for index, program in enumerate(programs):
        built, _ = build([program], args, source=source)
        if not built:
            # A compile error shows up in the first build; a later one means
            # this program alone does not link, which also says nothing.
            return "no-compile", ""
        passed, detail = run_tests([program], args)
        if not passed:
            return "killed", detail
    return "survived", ""


@dataclass
class BuildPlan:
    compiles: dict[str, list[str]]   # orig_obj -> shlex argv compiling source to orig_obj
    links: dict[str, list[str]]      # program -> shlex argv linking orig_bin
    program_objs: dict[str, list[str]]  # program -> orig_objs in link argv used by this source


def _strip_dep_flags(tokens: list[str]) -> list[str]:
    """Drop -MMD/-MP/-MD/-MF <file> so isolated worker compiles write no .d files."""
    out: list[str] = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok in {"-MMD", "-MP", "-MD"}:
            i += 1
            continue
        if tok == "-MF" and i + 1 < len(tokens):
            i += 2
            continue
        out.append(tok)
        i += 1
    return out


def parse_make_plan(output: str, source: str, programs: list[str], outdir: str) -> BuildPlan:
    """Parse `make -n -W <source> ...` stdout into reusable compile/link argvs."""
    compiles: dict[str, list[str]] = {}
    links: dict[str, list[str]] = {}
    norm_source = Path(source).as_posix()
    wanted_bins = {p: f"{outdir.rstrip('/')}/{p}" for p in programs}

    for raw in output.splitlines():
        line = raw.strip()
        if not line or line.startswith(("mkdir ", "echo ", "@", "make[")):
            continue
        try:
            tokens = shlex.split(line)
        except ValueError:
            continue
        if "-o" not in tokens:
            continue
        o_idx = tokens.index("-o")
        if o_idx + 1 >= len(tokens):
            continue
        out_path = Path(tokens[o_idx + 1]).as_posix()
        if "-c" in tokens:
            if any(Path(tok).as_posix() == norm_source for tok in tokens):
                compiles[out_path] = _strip_dep_flags(tokens)
        else:
            for prog, bin_path in wanted_bins.items():
                if out_path == bin_path or out_path == bin_path + ".exe":
                    links[prog] = tokens

    program_objs: dict[str, list[str]] = {}
    for prog in programs:
        link_tokens = links.get(prog)
        if not link_tokens:
            raise ValueError(f"no link command discovered for {prog} ({source})")
        used = [tok for tok in link_tokens if Path(tok).as_posix() in compiles]
        used_norm = list(dict.fromkeys(Path(tok).as_posix() for tok in used))
        if not used_norm:
            raise ValueError(f"link command for {prog} does not use any object from {source}")
        program_objs[prog] = used_norm
    return BuildPlan(compiles=compiles, links=links, program_objs=program_objs)


WORKER_SYMLINKS = ("assets", "levels", "tests", "src", "vendor")


def discover_build_plan(source: str, programs: list[str], args) -> BuildPlan:
    targets = [f"{args.outdir}/{p}" for p in programs]
    cmd = ["make", "-j1", "-n", "-W", source, *targets, f"OUTDIR={args.outdir}",
           "RAYLIB_PLATFORM=memory", f"CC={args.cc}"]
    serial_env = {k: v for k, v in os.environ.items() if k not in ("MAKEFLAGS", "GNUMAKEFLAGS", "MFLAGS")}
    result = subprocess.run(cmd, cwd=ROOT, env=serial_env, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"make -n -W failed for {source}: {result.stderr[-1000:]}")
    return parse_make_plan(result.stdout, source, programs, args.outdir)


def _is_contained_relative_path(path_str: str) -> bool:
    if not path_str or path_str.startswith(("/", "\\")):
        return False
    if len(path_str) >= 2 and path_str[1] == ":" and path_str[0].isalpha():
        return False
    p = Path(path_str)
    if p.is_absolute() or p.anchor or p.drive or p.root:
        return False
    parts: list[str] = []
    for part in p.parts:
        if part in ("", "."):
            continue
        if part == "..":
            return False
        parts.append(part)
    return bool(parts) and parts[0] not in WORKER_SYMLINKS


def prepare_worker_dir(worker_dir: Path, outdir: str) -> None:
    """Create an isolated cwd sharing read-only repo dirs via symlinks."""
    shutil.rmtree(worker_dir, ignore_errors=True)
    worker_dir.mkdir(parents=True, exist_ok=True)
    for name in WORKER_SYMLINKS:
        src_path = ROOT / name
        dst_path = worker_dir / name
        if src_path.exists():
            dst_path.symlink_to(src_path)
    (worker_dir / outdir).mkdir(parents=True, exist_ok=True)


def _rewrite_compile_cmd(tokens: list[str], source: str, orig_obj: str,
                         mutated_c: Path, worker_obj: Path) -> list[str]:
    norm_source = Path(source).as_posix()
    source_inc = f"-I{ROOT / Path(source).parent}"
    out: list[str] = []
    injected_inc = False
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok == "-o" and i + 1 < len(tokens):
            out += ["-o", str(worker_obj)]
            i += 2
            continue
        if not injected_inc and tok.startswith("-I"):
            out.append(source_inc)
            injected_inc = True
        if Path(tok).as_posix() == norm_source:
            out.append(str(mutated_c))
        else:
            out.append(tok)
        i += 1
    if not injected_inc:
        out.insert(1, source_inc)
    _ = orig_obj
    return out


def _rewrite_link_cmd(tokens: list[str], obj_map: dict[str, Path], worker_bin: Path) -> list[str]:
    out: list[str] = []
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok == "-o" and i + 1 < len(tokens):
            out += ["-o", str(worker_bin)]
            i += 2
            continue
        norm = Path(tok).as_posix()
        if norm in obj_map:
            out.append(str(obj_map[norm]))
        else:
            out.append(tok)
        i += 1
    return out


def evaluate_mutant_in_worker(worker_dir: Path, mutant: Mutant, original: str,
                              programs: list[str], plan: BuildPlan, args) -> tuple[str, str]:
    """Compile and run one mutant in an isolated worker dir without touching src/."""
    mutated_c = worker_dir / "mutated.c"
    mutated_text = (original[:mutant.offset] + mutant.new
                    + original[mutant.offset + len(mutant.old):])
    mutated_c.write_text(mutated_text, encoding="utf-8")

    # Compile each distinct object for this source at most once per mutant.
    built_objs: dict[str, Path] = {}
    obj_index = 0
    for program in programs:
        needed = plan.program_objs[program]
        for orig_obj in needed:
            if orig_obj in built_objs:
                continue
            worker_obj = worker_dir / f"mut_{obj_index}.o"
            obj_index += 1
            compile_cmd = _rewrite_compile_cmd(
                plan.compiles[orig_obj], mutant.path, orig_obj, mutated_c, worker_obj)
            res = subprocess.run(compile_cmd, cwd=ROOT, capture_output=True, text=True)
            if res.returncode != 0:
                return "no-compile", ""
            built_objs[orig_obj] = worker_obj

        worker_bin = worker_dir / args.outdir / program
        link_cmd = _rewrite_link_cmd(plan.links[program], built_objs, worker_bin)
        res = subprocess.run(link_cmd, cwd=ROOT, capture_output=True, text=True)
        if res.returncode != 0:
            return "no-compile", ""

        try:
            run_res = subprocess.run([str(worker_bin)], cwd=worker_dir,
                                     capture_output=True, timeout=args.timeout)
        except subprocess.TimeoutExpired:
            return "killed", f"{program} (timed out)"
        if run_res.returncode != 0:
            return "killed", program
    return "survived", ""


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--target", action="append", help="source glob (repeatable)")
    parser.add_argument("--tests", action="append", help="test program to run (repeatable); "
                        "default: the programs that exercise each target")
    parser.add_argument("--max", type=int, default=0, help="test at most N mutants (random sample)")
    parser.add_argument("--seed", type=int, default=1, help="sample seed (default 1)")
    parser.add_argument("--outdir", default="out/mutate", help="build folder (default out/mutate)")
    parser.add_argument("--cc", default=os.environ.get("CC", "clang"))
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--workers", type=int, default=0,
                        help="isolated parallel mutant workers (0 = auto: up to 4 on POSIX, 1 on Windows)")
    parser.add_argument("--in-place", action="store_true",
                        help="force legacy sequential in-place mutation via make")
    parser.add_argument("--timeout", type=float, default=120.0, help="seconds per test program")
    parser.add_argument("--report", type=Path, help="write a Markdown report here")
    parser.add_argument("--list", action="store_true", help="only list the mutants")
    args = parser.parse_args(argv)
    if args.workers < 0:
        parser.error("--workers must be >= 0")
    workers = args.workers or (1 if os.name == "nt" else min(os.cpu_count() or 2, 4))

    files = sorted({str(Path(f).as_posix()) for pattern in (args.target or DEFAULT_TARGETS)
                    for f in glob.glob(pattern, root_dir=ROOT)})
    if not files:
        print("mutate: no target files")
        return 2
    mutants = [m for f in files for m in find_mutants(f)]
    if args.max and len(mutants) > args.max:
        mutants = sorted(random.Random(args.seed).sample(mutants, args.max),
                         key=lambda m: (m.path, m.offset))
    if args.list:
        for m in mutants:
            print(m.describe())
        print(f"mutate: {len(mutants)} mutants in {len(files)} files")
        return 0

    restorer = Restorer()
    restorer.install()
    programs_of = {f: (args.tests or tests_for(f)) for f in files}
    every_program = sorted({p for f in files for p in programs_of[f]})
    print(f"mutate: baseline build and tests ({', '.join(every_program)})", flush=True)
    for f in files:
        forget_objects(f, args)   # whatever an earlier, interrupted run left
    ok, log = build(every_program, args)
    if not ok:
        print(log)
        print("mutate: the unmutated code does not build")
        return 2
    uncompiled = [f for f in files if not object_paths(f, args)]
    if uncompiled:
        print(f"mutate: selected test programs do not compile {', '.join(uncompiled)}", file=sys.stderr)
        return 2
    ok, which = run_tests(every_program, args)
    if not ok:
        print(f"mutate: {which} fails without any mutation; fix that first")
        return 2

    use_workers = (not args.in_place and os.name != "nt" and _is_contained_relative_path(args.outdir))
    plans: dict[str, BuildPlan] = {}
    if use_workers:
        try:
            for f in files:
                plans[f] = discover_build_plan(f, programs_of[f], args)
        except (RuntimeError, ValueError) as exc:
            print(f"mutate: falling back to in-place mode ({exc})", file=sys.stderr)
            use_workers = False

    results: list[tuple[Mutant, str, str]] = []
    started = time.time()
    if use_workers:
        originals = {f: (ROOT / f).read_text(encoding="utf-8") for f in files}
        worker_root = ROOT / args.outdir / "workers"
        pool_q: queue.Queue[Path] = queue.Queue()
        worker_dirs = [worker_root / f"w{i}" for i in range(workers)]
        try:
            for wd in worker_dirs:
                prepare_worker_dir(wd, args.outdir)
                pool_q.put(wd)

            def run_indexed(item: tuple[int, Mutant]) -> tuple[int, Mutant, str, str]:
                idx, mutant = item
                orig = originals[mutant.path]
                assert orig[mutant.offset:mutant.offset + len(mutant.old)] == mutant.old
                wd = pool_q.get()
                try:
                    status, detail = evaluate_mutant_in_worker(
                        wd, mutant, orig, programs_of[mutant.path], plans[mutant.path], args)
                finally:
                    pool_q.put(wd)
                return idx, mutant, status, detail

            indexed: list[tuple[int, Mutant, str, str]] = []
            with ThreadPoolExecutor(max_workers=workers) as pool:
                for idx, mutant, status, detail in pool.map(run_indexed, enumerate(mutants, 1)):
                    indexed.append((idx, mutant, status, detail))
                    print(f"mutate: [{idx}/{len(mutants)}] {status:10} {mutant.describe()}"
                          + (f" ({detail})" if detail else ""), flush=True)
            indexed.sort(key=lambda row: row[0])
            results = [(m, s, d) for _, m, s, d in indexed]
        finally:
            shutil.rmtree(worker_root, ignore_errors=True)
    else:
        try:
            for index, mutant in enumerate(mutants, 1):
                path = ROOT / mutant.path
                restorer.save(path)
                original = restorer.saved[path]
                assert original[mutant.offset:mutant.offset + len(mutant.old)] == mutant.old
                path.write_text(original[:mutant.offset] + mutant.new +
                                original[mutant.offset + len(mutant.old):], encoding="utf-8")
                forget_objects(mutant.path, args)
                status, detail = try_mutant(programs_of[mutant.path], args, source=mutant.path)
                path.write_text(original, encoding="utf-8")
                forget_objects(mutant.path, args)
                results.append((mutant, status, detail))
                print(f"mutate: [{index}/{len(mutants)}] {status:10} {mutant.describe()}"
                      + (f" ({detail})" if detail else ""), flush=True)
        finally:
            restorer.restore()
            for f in files:
                forget_objects(f, args)
            # Rebuild once more so OUTDIR holds the real code again.
            build(every_program, args)

    killed = sum(1 for _, s, _ in results if s == "killed")
    survived = [m for m, s, _ in results if s == "survived"]
    no_compile = sum(1 for _, s, _ in results if s == "no-compile")
    tested = killed + len(survived)
    rate = 100.0 * killed / tested if tested else 0.0
    summary = (f"mutate: {len(results)} mutants, {killed} killed, {len(survived)} survived, "
               f"{no_compile} did not compile; kill rate {rate:.1f}% "
               f"({time.time() - started:.0f} s)")
    print(summary)
    for m in survived:
        print(f"mutate: SURVIVED {m.describe()}")

    if args.report:
        lines = ["## Mutation testing", "", summary.replace("mutate: ", ""), "",
                 "| File | Kill rate | Killed | Survived | No compile |",
                 "| --- | ---: | ---: | ---: | ---: |"]
        for f in files:
            mine = [(m, s) for m, s, _ in results if m.path == f]
            k = sum(1 for _, s in mine if s == "killed")
            sv = sum(1 for _, s in mine if s == "survived")
            nc = sum(1 for _, s in mine if s == "no-compile")
            fr = f"{100.0 * k / (k + sv):.1f}%" if k + sv else "-"
            lines.append(f"| `{f}` | {fr} | {k} | {sv} | {nc} |")
        survivors_note = ("Each is a change no test noticed: a missing check, or a change the "
                          "program cannot observe (an equivalent mutant).")
        lines += ["", "### Survivors", "", survivors_note, ""]
        for m in survived:
            source = (ROOT / m.path).read_text(encoding="utf-8").splitlines()[m.line - 1].strip()
            lines.append(f"- `{m.path}:{m.line}` {m.operator} `{m.old}` -> `{m.new}`: `{source}`")
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text("\n".join(lines) + "\n", encoding="utf-8")
        print(f"mutate: report written to {args.report}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
