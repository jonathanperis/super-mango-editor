#!/usr/bin/env python3
"""Pin a built Emscripten shell's inline boot script in its CSP.

web/shell.html carries a Content-Security-Policy meta tag whose script-src
holds a placeholder hash. emcc minifies the shell while linking, so the inline
script's final bytes (and therefore its SHA-256) are only known afterwards.
This tool rewrites the placeholder with the hash of every inline script in a
built page, or with --check verifies that a built page is already pinned.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import re
import sys
from html.parser import HTMLParser
from pathlib import Path

PLACEHOLDER = "'sha256-MANGO_INLINE_SCRIPT_HASHES'"
# Scripts with a src attribute are covered by 'self'; only inline bodies need
# hashes. Data blocks such as JSON-LD never execute, so they need none.
# HTML ends a script at "</script" followed by any attributes or whitespace up
# to ">" (e.g. "</script\t\n foo>"), so the end tag accepts [^>]* as well.
INLINE_SCRIPT = re.compile(r"<script((?![^>]*\bsrc\s*=)[^>]*)>(.*?)</script\b[^>]*>", re.S | re.I)
SCRIPT_TYPE = re.compile(r"\btype\s*=\s*[\"']?([^\"'\s>]+)", re.I)
JS_TYPES = {"module", "text/javascript", "application/javascript"}
CSP_META = re.compile(r"<meta\b[^>]*\bhttp-equiv\s*=\s*[\"']?Content-Security-Policy[\"']?[^>]*>", re.I)


class _MetaAttrParser(HTMLParser):
    def __init__(self) -> None:
        super().__init__()
        self.content: str | None = None

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        if tag.lower() == "meta" and self.content is None:
            for key, value in attrs:
                if key.lower() == "content" and value is not None:
                    self.content = value


def extract_csp_content(meta_tag: str) -> str | None:
    """Return the decoded content attribute from a <meta ...> tag."""
    parser = _MetaAttrParser()
    parser.feed(meta_tag)
    parser.close()
    return parser.content


def parse_csp_directives(policy: str) -> dict[str, list[str]]:
    """Parse a CSP header/meta string into {directive_name: [source_tokens]}."""
    directives: dict[str, list[str]] = {}
    for raw_part in policy.split(";"):
        tokens = raw_part.split()
        if not tokens:
            continue
        name = tokens[0].lower()
        # CSP specifies that duplicate directives are ignored after the first.
        directives.setdefault(name, tokens[1:])
    return directives


def inline_script_hashes(html: str) -> list[str]:
    """Return CSP source expressions for each inline script, in page order."""
    hashes = []
    for attrs, body in INLINE_SCRIPT.findall(html):
        script_type = SCRIPT_TYPE.search(attrs)
        if script_type and script_type.group(1).lower() not in JS_TYPES:
            continue
        digest = hashlib.sha256(body.encode("utf-8")).digest()
        hashes.append("'sha256-" + base64.b64encode(digest).decode("ascii") + "'")
    return hashes


def problems(
    html: str,
    *,
    allow_wasm: bool = True,
    extra_script_sources: set[str] | None = None,
) -> list[str]:
    """Describe why a built page's CSP does not exactly cover its inline scripts."""
    metas = CSP_META.findall(html)
    if len(metas) != 1:
        return [f"expected one Content-Security-Policy meta tag, found {len(metas)}"]
    if PLACEHOLDER in html:
        return ["CSP placeholder hash was not replaced"]
    policy = extract_csp_content(metas[0])
    if policy is None:
        return ["Content-Security-Policy meta tag has no content attribute"]

    directives = parse_csp_directives(policy)
    errors: list[str] = []
    script_tokens = directives.get("script-src")
    if script_tokens is None:
        errors.append("CSP is missing script-src directive")
        return errors

    script_set = set(script_tokens)
    if "'unsafe-eval'" in script_set or "unsafe-eval'" in policy.replace("wasm-unsafe-eval'", ""):
        errors.append("CSP must not allow JavaScript eval")
    if "'unsafe-inline'" in script_set:
        errors.append("CSP script-src must not allow 'unsafe-inline'")
    if "'self'" not in script_set:
        errors.append("CSP script-src must include 'self'")

    expected_hashes = inline_script_hashes(html)
    for expected in expected_hashes:
        if expected not in script_set:
            errors.append(f"CSP does not allow inline script {expected}")

    allowed_script_src = {"'self'"} | set(expected_hashes)
    if allow_wasm:
        allowed_script_src.add("'wasm-unsafe-eval'")
    if extra_script_sources:
        allowed_script_src |= extra_script_sources

    unexpected = sorted(script_set - allowed_script_src)
    if unexpected:
        errors.append(f"CSP script-src contains unexpected source(s): {' '.join(unexpected)}")
    return errors


def pin(path: Path) -> None:
    html = path.read_text(encoding="utf-8")
    hashes = inline_script_hashes(html)
    if html.count(PLACEHOLDER) != 1 or not hashes:
        raise SystemExit(f"web_csp: {path}: expected one CSP placeholder and an inline boot script")
    path.write_text(html.replace(PLACEHOLDER, " ".join(hashes)), encoding="utf-8", newline="")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("html", nargs="+", type=Path, help="built Emscripten HTML page(s)")
    parser.add_argument("--check", action="store_true", help="verify instead of rewriting")
    args = parser.parse_args()
    failed = False
    for path in args.html:
        if not args.check:
            pin(path)
        for problem in problems(path.read_text(encoding="utf-8")):
            print(f"web_csp: {path}: {problem}", file=sys.stderr)
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
