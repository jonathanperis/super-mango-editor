#!/usr/bin/env python3
"""Check the built Pages site without a browser or network access."""

from __future__ import annotations

import os
import re
import sys
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote, urljoin, urlsplit
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from web_csp import (  # noqa: E402
    CSP_META,
    extract_csp_content,
    inline_script_hashes,
    parse_csp_directives,
    problems as csp_problems,
)
SITE = "https://jonathanperis.dev/super-mango-editor/"
OUT = ROOT / "docs/out"

GA_SCRIPT_HOSTS = {"https://www.googletagmanager.com"}
GA_CONNECT_HOSTS = {
    "https://www.googletagmanager.com",
    "https://www.google-analytics.com",
    "https://*.google-analytics.com",
    "https://*.analytics.google.com",
}
GA_IMG_HOSTS = {"https://www.googletagmanager.com", "https://www.google-analytics.com", "https://*.google-analytics.com"}
GA_FORBIDDEN_DOMAINS = ("googletagmanager.com", "google-analytics.com", "analytics.google.com")
GA_SCRIPT_SRC_RE = re.compile(r"^https://www\.googletagmanager\.com/gtag/js\?id=G-[A-Z0-9]+$", re.I)
GA_DATA_ID_RE = re.compile(r"^G-[A-Z0-9]+$", re.I)


def _token_has_ga_host(token: str) -> bool:
    t = token.strip().lower()
    if not t or t.startswith("'"):
        return False
    if "://" in t:
        host = urlsplit(t).hostname or ""
    elif ":" in t and not any(ch in t for ch in "./"):
        return False
    else:
        host = t.split("/", 1)[0].split(":", 1)[0]
    host = host.lstrip("*.")
    return any(host == domain or host.endswith(f".{domain}") for domain in GA_FORBIDDEN_DOMAINS)


class Page(HTMLParser):
    def __init__(self, text: str):
        super().__init__()
        self.ids: set[str] = set()
        self.links: list[str] = []
        self.scripts: list[dict[str, str]] = []
        self.meta: dict[str, str] = {}
        self.canonical = ""
        self.text: list[str] = []
        self.feed(text)

    def handle_starttag(self, tag, attrs):
        attrs = {key: value or "" for key, value in attrs}
        if attrs.get("id"):
            self.ids.add(attrs["id"])
        for key in ("href", "src"):
            if attrs.get(key):
                self.links.append(attrs[key])
        if tag == "script":
            self.scripts.append(attrs)
        if tag == "meta":
            self.meta[attrs.get("name") or attrs.get("property", "")] = attrs.get("content", "")
        if tag == "link" and attrs.get("rel") == "canonical":
            self.canonical = attrs.get("href", "")

    def handle_data(self, data):
        self.text.append(data)


def check_page_csp(
    relative: str,
    html: str,
    page: Page,
    *,
    allow_wasm: bool,
    allow_ga: bool,
) -> list[str]:
    """Validate strict parsed CSP directives and GA gating for one HTML page."""
    failures: list[str] = []
    has_ga_script = any(
        GA_SCRIPT_SRC_RE.match(s.get("src", "")) or GA_DATA_ID_RE.match(s.get("data-ga-id", ""))
        for s in page.scripts
    )
    if has_ga_script and not allow_ga:
        failures.append(f"{relative}: must not load Google Analytics script")

    ga_allowed = allow_ga and has_ga_script
    csp_errors = csp_problems(
        html,
        allow_wasm=allow_wasm,
        extra_script_sources=GA_SCRIPT_HOSTS if ga_allowed else None,
    )
    for problem in csp_errors:
        failures.append(f"{relative}: {problem}")
        if relative == "index.html" and (
            "'unsafe-inline'" in problem or "unexpected source" in problem or "missing script-src" in problem
        ):
            failures.append("index.html: CSP script-src must be 'self' plus inline script hashes only")

    metas = CSP_META.findall(html)
    if len(metas) != 1:
        return failures

    first_script = html.lower().find("<script")
    if first_script >= 0 and html.find(metas[0]) > first_script:
        failures.append(f"{relative}: CSP meta must precede every script")

    policy = extract_csp_content(metas[0])
    if policy is None:
        return failures
    directives = parse_csp_directives(policy)

    if not ga_allowed and any(_token_has_ga_host(tok) for tokens in directives.values() for tok in tokens):
        failures.append(f"{relative}: CSP must not allow Google Analytics without a GA script")

    expected_script = {"'self'"} | set(inline_script_hashes(html))
    if allow_wasm:
        expected_script.add("'wasm-unsafe-eval'")
    if ga_allowed:
        expected_script |= GA_SCRIPT_HOSTS
    actual_script = set(directives.get("script-src", []))
    if actual_script != expected_script:
        msg = (
            "CSP script-src must be 'self' plus inline script hashes only"
            if relative == "index.html"
            else f"CSP script-src tokens mismatch: got {sorted(actual_script)}, expected {sorted(expected_script)}"
        )
        if f"{relative}: {msg}" not in failures:
            failures.append(f"{relative}: {msg}")

    # Fonts are self-hosted; no style or font may come from another origin.
    # Each directive has an exact allowlist, so a wildcard such as
    # `font-src *` fails as surely as a named remote host does.
    allowed_directives: dict[str, set[str]] = {
        "default-src": {"'self'"},
        "style-src": {"'self'", "'unsafe-inline'"},
        "font-src": {"'self'"},
        "connect-src": {"'self'"} | (GA_CONNECT_HOSTS if ga_allowed else set()),
        "img-src": {"'self'", "data:", "blob:"} | (GA_IMG_HOSTS if ga_allowed else set()),
        "media-src": {"'self'", "blob:"},
        "object-src": {"'none'"},
        "base-uri": {"'none'"},
        "form-action": {"'none'"},
    }
    for directive, allowed in allowed_directives.items():
        tokens = directives.get(directive)
        if not tokens or set(tokens) - allowed:
            failures.append(
                f"{relative}: CSP {directive} may only list {' '.join(sorted(allowed))}"
            )
    return failures


def check_site(out: Path) -> list[str]:
    failures: list[str] = []
    # Standalone Emscripten shells are added by deployment, not Astro routes.
    page_texts = {path: path.read_text(encoding="utf-8") for path in sorted(out.rglob("index.html"))}
    pages = {path: Page(text) for path, text in page_texts.items()}
    if not pages:
        return [f"{out}: no built pages; run bun run build first"]

    def local_file(url: str) -> Path | None:
        parsed = urlsplit(url)
        if parsed.scheme not in ("http", "https") or parsed.netloc != urlsplit(SITE).netloc:
            return None
        prefix = urlsplit(SITE).path
        if parsed.path == prefix.rstrip("/"):
            return out / "index.html"
        if not parsed.path.startswith(prefix):
            failures.append(f"URL outside project base: {url}")
            return None
        target = out / unquote(parsed.path[len(prefix):])
        return target / "index.html" if target.is_dir() else target

    # The home page hosts the game; docs/integrations/home-csp.mjs pins its
    # inline scripts (never 'unsafe-inline'), allows Google Analytics hosts only
    # when the GA script is present (same strict rule as /docs/), and places the
    # policy before every script.
    home_path = out / "index.html"
    home = page_texts[home_path]
    failures.extend(check_page_csp("index.html", home, pages[home_path], allow_wasm=True, allow_ga=True))

    # No page or stylesheet may ask a font CDN for anything: every visitor's
    # browser would otherwise contact Google on each page view.
    for path in sorted(out.rglob("*")):
        if path.suffix in {".html", ".css"}:
            text = page_texts.get(path)
            if text is None:
                text = path.read_text(encoding="utf-8", errors="replace")
            for host in ("fonts.googleapis.com", "fonts.gstatic.com"):
                if host in text:
                    failures.append(f"{path.relative_to(out).as_posix()}: loads fonts from {host}; self-host them")

    def check_page_links_and_meta(relative: str, url: str, page: Page, *, is_noindex: bool = False) -> None:
        if not is_noindex:
            if page.canonical != url or page.meta.get("og:url") != url:
                failures.append(f"{relative}: canonical/og:url must be {url}")
        description = page.meta.get("description", "")
        if not description or (not is_noindex and description in descriptions):
            failures.append(f"{relative}: missing or duplicate page description")
        if not is_noindex:
            descriptions.add(description)
        for key in ("og:description", "twitter:description"):
            if page.meta.get(key) != description:
                failures.append(f"{relative}: {key} differs from page description")
        # Link previews fetch the image by absolute URL, so it must be one of ours.
        for key in ("og:image", "twitter:image"):
            image = local_file(page.meta.get(key, ""))
            if image is None or not image.is_file():
                failures.append(f"{relative}: {key} must point at an image in the build")
        for link in page.links:
            target_url = urljoin(url, link)
            target = local_file(target_url)
            if target is None:
                continue
            if not target.is_file():
                failures.append(f"{relative}: missing target {link}")
            fragment = unquote(urlsplit(target_url).fragment)
            if fragment and target in pages and fragment not in pages[target].ids:
                failures.append(f"{relative}: missing anchor {link}")

    descriptions: set[str] = set()
    for path, page in pages.items():
        relative = path.relative_to(out).as_posix()
        url = urljoin(SITE, relative.removesuffix("index.html"))
        check_page_links_and_meta(relative, url, page, is_noindex=False)
        if relative != "index.html":
            doc_html = page_texts[path]
            failures.extend(
                check_page_csp(
                    relative,
                    doc_html,
                    page,
                    allow_wasm=False,
                    allow_ga=relative.startswith("docs/"),
                )
            )

    not_found_path = out / "404.html"
    if not not_found_path.is_file():
        failures.append("404.html: missing built 404 page")
    else:
        html_404 = not_found_path.read_text(encoding="utf-8")
        page_404 = Page(html_404)
        robots_tokens = {tok.strip().lower() for tok in page_404.meta.get("robots", "").split(",") if tok.strip()}
        if "noindex" not in robots_tokens:
            failures.append("404.html: missing noindex robots meta")
        check_page_links_and_meta("404.html", urljoin(SITE, "404.html"), page_404, is_noindex=True)
        failures.extend(check_page_csp("404.html", html_404, page_404, allow_wasm=False, allow_ga=False))

    expected_urls: set[str] = {SITE}
    for source in sorted((ROOT / "docs/wiki").glob("*.md")):
        route = "docs/" if source.stem == "index" else f"docs/{source.stem}/"
        expected_urls.add(urljoin(SITE, route))
        page = pages.get(out / route / "index.html")
        heading = re.search(r"^# (.+)$", source.read_text(encoding="utf-8"), re.M)
        if page is None or (heading and heading.group(1) not in "".join(page.text)):
            failures.append(f"{source.name}: Markdown page content is not published at {route}")

    robots = out / "robots.txt"
    sitemap_urls = re.findall(r"^Sitemap:\s*(\S+)", robots.read_text(encoding="utf-8"), re.M) if robots.exists() else []
    if not sitemap_urls:
        failures.append("robots.txt: missing sitemap declaration")
    indexed_urls: set[str] = set()
    visited: set[str] = set()

    def check_sitemap(url: str):
        if url in visited:
            return
        visited.add(url)
        path = local_file(url)
        if path is None or not path.is_file():
            failures.append(f"missing sitemap: {url}")
            return
        tree = ElementTree.fromstring(path.read_text(encoding="utf-8"))
        locations = [node.text for node in tree.findall(".//{*}loc") if node.text]
        if tree.tag.endswith("sitemapindex"):
            for location in locations:
                check_sitemap(location)
        else:
            indexed_urls.update(locations)

    for sitemap in sitemap_urls:
        check_sitemap(sitemap)
    for forbidden in (urljoin(SITE, "404.html"), urljoin(SITE, "404/")):
        if forbidden in indexed_urls:
            failures.append(f"sitemap must exclude 404 page ({forbidden})")
    if indexed_urls != expected_urls:
        failures.append(f"sitemap route mismatch: missing={sorted(expected_urls - indexed_urls)}, extra={sorted(indexed_urls - expected_urls)}")
    return failures


# A Google Fonts URL (with or without the scheme) in a source file.
GOOGLE_FONTS_URL = re.compile(r"//fonts\.(?:googleapis|gstatic)\.com")
SOURCE_SUFFIXES = {".astro", ".css", ".html", ".js", ".json", ".md", ".mdx",
                   ".mjs", ".py", ".svg", ".ts", ".txt", ".xml"}
GENERATED_DIRS = {"node_modules", "out", "dist", ".astro"}


def check_font_sources(root: Path) -> list[str]:
    """Fail on any Google Fonts URL in the website and tool sources.

    The built-site check above only sees what Astro published; a template
    such as tools/og-image.html is never built, so it is checked here, as is
    every source a later build would publish. Installed packages and build
    output are skipped. Works without building the site.
    """
    failures: list[str] = []
    for folder in ("docs", "tools"):
        base = root / folder
        if not base.exists():
            continue
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames[:] = sorted(d for d in dirnames if d not in GENERATED_DIRS)
            dp = Path(dirpath)
            for fname in sorted(filenames):
                path = dp / fname
                if path.suffix not in SOURCE_SUFFIXES:
                    continue
                relative = path.relative_to(root)
                text = path.read_text(encoding="utf-8", errors="replace")
                for number, line in enumerate(text.splitlines(), 1):
                    if GOOGLE_FONTS_URL.search(line):
                        failures.append(f"{relative.as_posix()}:{number}: Google Fonts URL; "
                                        "use the self-hosted @fontsource files")
    return failures


def main() -> int:
    failures = check_font_sources(ROOT) + check_site(OUT)
    if failures:
        print("built docs check failed:\n" + "\n".join(f"- {item}" for item in failures))
        return 1
    print("built docs check: ok (routes, content, links, anchors, metadata, sitemap, home CSP, self-hosted fonts in pages and sources)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
