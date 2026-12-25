#!/usr/bin/env python3
"""Run clang-tidy over the project's own C files and summarise what it finds.

  make tidy                      (writes compile_commands.json first)
  python3 tools/run_clang_tidy.py [--summary FILE] [--strict]
      [--jobs N] [--files FILE...] [--changed-from REF]

The checks come from the repository's .clang-tidy. Files are taken from
compile_commands.json; only those under src/ and tools/ are analysed, and
only findings in those folders are reported, so vendor/ (tomlc17) and
raylib's headers under out/ never show up. A header included by many files
is reported once.

By default the script prints the findings and exits 0: the CI job is
informational. --strict exits 1 when there is any finding. --summary appends
a Markdown table to FILE (CI passes $GITHUB_STEP_SUMMARY). CLANG_TIDY names
the program (default: clang-tidy).
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PROJECT_DIRS = ("src", "tools")
FULL_SCAN_FILES = {
    ".clang-tidy",
    "Makefile",
    "tools/run_clang_tidy.py",
    "tools/gen_compile_commands.py",
    "tools/build_raylib.py",
    ".github/workflows/static-analysis.yml",
}
FULL_SCAN_PREFIXES = (
    "vendor/",
    ".github/actions/raylib-cache/",
    ".github/actions/install-linux-deps/",
)
DEFAULT_MAX_JOBS = 4

# path:line:col: warning: message [check-name]
# The path may start with a Windows drive letter ("C:/..."), whose colon is
# part of the path and not the separator before the line number.
FINDING_RE = re.compile(r"^(?P<path>(?:[A-Za-z]:)?[^\s:][^:]*):(?P<line>\d+):(?P<col>\d+): "
                        r"(?P<level>warning|error): (?P<message>.*?) \[(?P<check>[\w.,-]+)\]$")


def project_relative(path: str) -> str | None:
    """The path relative to the repository when it is project code, else None."""
    try:
        rel = Path(path).resolve().relative_to(ROOT)
    except ValueError:
        return None
    return rel.as_posix() if rel.parts and rel.parts[0] in PROJECT_DIRS else None


def parse_findings(output: str) -> list[tuple[str, int, int, str, str, str]]:
    """(file, line, column, level, check, message) for each project finding."""
    findings = []
    for line in output.splitlines():
        match = FINDING_RE.match(line.strip())
        if not match:
            continue
        rel = project_relative(match["path"])
        if rel is None:
            continue
        findings.append((rel, int(match["line"]), int(match["col"]),
                         match["level"], match["check"], match["message"]))
    return findings


def default_jobs() -> int:
    """Bounded worker count (CLANG_TIDY_JOBS override, else min(cpu_count, 4))."""
    raw = os.environ.get("CLANG_TIDY_JOBS", "").strip()
    if raw:
        try:
            value = int(raw)
        except ValueError as exc:
            raise SystemExit("CLANG_TIDY_JOBS must be a positive integer") from exc
        if value < 1:
            raise SystemExit("CLANG_TIDY_JOBS must be at least 1")
        return value
    return min(os.cpu_count() or 2, DEFAULT_MAX_JOBS)


def sources_to_check(database: Path) -> list[str]:
    entries = json.loads(database.read_text(encoding="utf-8"))
    return sorted({entry["file"] for entry in entries if project_relative(entry["file"])})


def changed_paths_from_git(ref: str) -> list[str] | None:
    """Return repo-relative paths changed since `ref` (commits, working tree, untracked), or None on error."""
    base = ref
    try:
        mb = subprocess.run(
            ["git", "merge-base", ref, "HEAD"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if mb.returncode == 0 and mb.stdout.strip():
            base = mb.stdout.strip()
        diff_res = subprocess.run(
            ["git", "diff", "--name-only", "--no-renames", base],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if diff_res.returncode != 0:
            return None
        untracked = subprocess.run(
            ["git", "ls-files", "--others", "--exclude-standard"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if untracked.returncode != 0:
            return None
    except OSError:
        return None
    paths = {
        line.strip().replace("\\", "/")
        for line in (*diff_res.stdout.splitlines(), *untracked.stdout.splitlines())
        if line.strip()
    }
    return sorted(paths)


def _requires_full_scan(rel: str) -> bool:
    return (
        rel.endswith(".h")
        or rel in FULL_SCAN_FILES
        or any(rel.startswith(prefix) for prefix in FULL_SCAN_PREFIXES)
    )


def select_sources(database: Path, files: list[str] | None = None,
                   changed_from: str | None = None) -> tuple[list[str], bool]:
    """Return (sources, is_incremental). Falls back to full scan when soundness requires it."""
    all_sources = sources_to_check(database)
    if files:
        wanted = {project_relative(f) for f in files}
        wanted.discard(None)
        return [s for s in all_sources if project_relative(s) in wanted], True
    if not changed_from:
        return all_sources, False
    changed = changed_paths_from_git(changed_from)
    if changed is None or any(_requires_full_scan(path) for path in changed):
        return all_sources, False
    changed_c = {path for path in changed if path.endswith(".c")}
    return [s for s in all_sources if project_relative(s) in changed_c], True


def run_one(tidy: str, source: str) -> tuple[int, str, str]:
    try:
        result = subprocess.run(
            [tidy, "--quiet", "-p", str(ROOT), source],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
    except FileNotFoundError as exc:
        return 127, "", f"run_clang_tidy: {tidy}: {exc.strerror or 'not found'}"
    return result.returncode, result.stdout, result.stderr


def markdown_summary(findings: list[tuple[str, int, int, str, str, str]], files: int) -> str:
    lines = ["### clang-tidy (informational)", ""]
    if not findings:
        lines.append(f"No findings in {files} files under src/ and tools/.")
        return "\n".join(lines) + "\n"
    lines.append(f"{len(findings)} findings in {files} files under src/ and tools/.")
    lines += ["", "| File | Line | Check | Message |", "| --- | --- | --- | --- |"]
    for rel, line, _col, _level, check, message in findings:
        cell = message.replace("|", "\\|")  # a | would end the table cell
        lines.append(f"| `{rel}` | {line} | `{check}` | {cell} |")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--summary", type=Path, help="append a Markdown table to this file")
    parser.add_argument("--strict", action="store_true", help="exit 1 when anything is found")
    parser.add_argument("--jobs", type=int, default=None,
                        help="max concurrent clang-tidy processes (default: CLANG_TIDY_JOBS or min(cpu_count, 4))")
    parser.add_argument("--files", nargs="+", help="analyse only these project C files")
    parser.add_argument("--changed-from", metavar="REF",
                        help="analyse only C files changed since REF (falls back to full scan on headers/build config)")
    args = parser.parse_args(argv)
    if args.jobs is not None and args.jobs < 1:
        parser.error("--jobs must be at least 1")
    jobs = args.jobs if args.jobs is not None else default_jobs()

    database = ROOT / "compile_commands.json"
    if not database.is_file():
        sys.stderr.write("run_clang_tidy: compile_commands.json is missing; run `make compile-commands`\n")
        return 2
    tidy = os.environ.get("CLANG_TIDY", "clang-tidy")
    sources, is_incremental = select_sources(database, files=args.files, changed_from=args.changed_from)
    if not sources:
        label = "changed files" if is_incremental else "files"
        print(f"run_clang_tidy: 0 findings in 0 {label}")
        if args.summary:
            with args.summary.open("a", encoding="utf-8") as out:
                out.write(markdown_summary([], 0))
        return 0

    # One clang-tidy process per file, bounded to keep RAM usage predictable.
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = list(pool.map(lambda source: run_one(tidy, source), sources))

    outputs: list[str] = []
    tool_error = False
    for source, (rc, stdout, stderr) in zip(sources, results):
        outputs.append(stdout + stderr)
        if rc != 0:
            tool_error = True
            detail = (stderr or stdout).strip() or f"{tidy} exited with code {rc} for {source}"
            sys.stderr.write(detail + "\n")

    findings = sorted(set(f for output in outputs for f in parse_findings(output)))
    for rel, line, col, level, check, message in findings:
        print(f"{rel}:{line}:{col}: {level}: {message} [{check}]")
    print(f"run_clang_tidy: {len(findings)} findings in {len(sources)} files")
    if args.summary:
        with args.summary.open("a", encoding="utf-8") as out:
            out.write(markdown_summary(findings, len(sources)))
    if tool_error:
        return 1
    return 1 if args.strict and findings else 0


if __name__ == "__main__":
    sys.exit(main())
