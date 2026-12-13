#!/usr/bin/env python3
"""Drop CodeQL code-quality results reported inside third-party code.

The C/C++ CodeQL job compiles the game, so it also extracts the pinned raylib
build headers under out/ and the vendored tomlc17 parser under vendor/. For
compiled languages CodeQL's `paths-ignore` setting does not filter results, so
style notes about raylib's commented-out code or tomlc17's layout would sit in
the Security tab forever, where nobody can fix them.

This script edits the SARIF file between analysis and upload:

  * results located under an ignored prefix are removed, but only when their
    rule is NOT a security rule;
  * security results are always kept, wherever they are. The vendored parser
    reads untrusted level files, so a real security finding there must stay
    visible.

A rule counts as "security" when CodeQL gives it a security-severity score or
a "security" tag, which is how GitHub decides what is a security alert.

Usage: filter_codeql_sarif.py SARIF_FILE [SARIF_FILE ...]   (edited in place)
"""

from __future__ import annotations

import json
import posixpath
import sys
from pathlib import Path

IGNORED_PREFIXES = ("out/", "vendor/")


def rule_is_security(rule: dict | None) -> bool:
    if not isinstance(rule, dict):
        return False
    properties = rule.get("properties") or {}
    tags = properties.get("tags") or []
    return "security-severity" in properties or "security" in tags


def _rule_tables(run: dict) -> tuple[set[str], list[dict], list[list[dict]]]:
    """Collect security rule ids and index-addressable driver/extension rule lists."""
    tool = run.get("tool") or {}
    driver = tool.get("driver") or {}
    extensions = tool.get("extensions") or []
    driver_rules = driver.get("rules") or []
    extension_rules = [(ext or {}).get("rules") or [] for ext in extensions]
    ids: set[str] = set()
    for rules in [driver_rules, *extension_rules]:
        for rule in rules:
            if isinstance(rule, dict) and rule.get("id") and rule_is_security(rule):
                ids.add(rule["id"])
    return ids, driver_rules, extension_rules


def security_rules(run: dict) -> set[str]:
    """Collect the ids of security rules from the tool and its extensions."""
    return _rule_tables(run)[0]


def normalize_uri(uri: str | None) -> str:
    if not uri:
        return ""
    cleaned = uri.replace("\\", "/")
    if cleaned.startswith("file://"):
        cleaned = cleaned.removeprefix("file://")
    norm = posixpath.normpath(cleaned)
    return "" if norm == "." else norm


def result_path(result: dict) -> str:
    """Normalized repository-relative path of the result's primary location, or ''."""
    locations = result.get("locations") or [{}]
    first = locations[0] or {}
    physical = first.get("physicalLocation") or {}
    artifact = physical.get("artifactLocation") or {}
    return normalize_uri(artifact.get("uri"))


def _result_is_security(
    result: dict,
    security_ids: set[str],
    driver_rules: list[dict],
    extension_rules: list[list[dict]],
) -> bool:
    rule_obj = result.get("rule") or {}
    rule_id = result.get("ruleId") or rule_obj.get("id")
    if rule_id in security_ids:
        return True
    comp_idx = (rule_obj.get("toolComponent") or {}).get("index")
    rule_idx = result.get("ruleIndex")
    if rule_idx is None:
        rule_idx = rule_obj.get("index")
    if isinstance(rule_idx, int) and not isinstance(rule_idx, bool) and rule_idx >= 0:
        if comp_idx is None or comp_idx == -1:
            rules = driver_rules
        elif isinstance(comp_idx, int) and not isinstance(comp_idx, bool) and 0 <= comp_idx < len(extension_rules):
            rules = extension_rules[comp_idx]
        else:
            rules = []
        if rule_idx < len(rules) and rule_is_security(rules[rule_idx]):
            return True
    return False


def filter_sarif(sarif: dict) -> int:
    """Remove ignorable results in place and return how many were removed."""
    removed = 0
    for run in sarif.get("runs") or []:
        if not isinstance(run, dict):
            continue
        security_ids, driver_rules, extension_rules = _rule_tables(run)
        kept = []
        for result in run.get("results") or []:
            third_party = result_path(result).startswith(IGNORED_PREFIXES)
            if third_party and not _result_is_security(result, security_ids, driver_rules, extension_rules):
                removed += 1
                continue
            kept.append(result)
        run["results"] = kept
    return removed


def main(paths: list[str]) -> int:
    if not paths:
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        return 2
    for name in paths:
        path = Path(name)
        sarif = json.loads(path.read_text(encoding="utf-8"))
        removed = filter_sarif(sarif)
        path.write_text(json.dumps(sarif), encoding="utf-8")
        print(f"{path}: removed {removed} non-security result(s) in third-party code")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
