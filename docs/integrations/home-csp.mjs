// Content-Security-Policy for the built site (index.html, /docs/, and 404.html).
//
// Astro's built-in `security.csp` applies one policy to every page and pins
// style-src to hashes, which would block the game's injected touch-control
// <style> and the docs pages' optional analytics. This integration runs after
// the build writes HTML: it hashes every executable inline script per page and
// inserts the tightest matching <meta> policy for that route before any script.
import { createHash } from "node:crypto";
import { readdir, readFile, writeFile } from "node:fs/promises";
import path from "node:path";
import { fileURLToPath } from "node:url";

const INLINE_PLACEHOLDER = "'sha256-MANGO_HOME_INLINE_SCRIPTS'";
const GA_TAG_HOST = "https://www.googletagmanager.com";
const GA_COLLECT_HOST = "https://www.google-analytics.com";

// 'self' serves the Astro bundle and the game's super-mango.js/.wasm/.data;
// 'wasm-unsafe-eval' compiles WebAssembly without allowing JavaScript eval.
// Styles keep 'unsafe-inline' because the game injects its touch-control CSS
// and Astro components use inline style attributes for sprite properties.
// Fonts are self-hosted (see BaseLayout.astro), so no font or style host is
// allowed beyond 'self'.
export const HOME_CSP = [
    "default-src 'self'",
    `script-src 'self' 'wasm-unsafe-eval' ${INLINE_PLACEHOLDER}`,
    "style-src 'self' 'unsafe-inline'",
    "font-src 'self'",
    "img-src 'self' data: blob:",
    "media-src 'self' blob:",
    "connect-src 'self'",
    "object-src 'none'",
    "base-uri 'none'",
    "form-action 'none'",
].join("; ");

// HTML ends a script at "</script" plus anything up to ">" (even
// "</script\t\n foo>"), so the end tag accepts [^>]* rather than just spaces.
const SCRIPT = /<script\b([^>]*)>([\s\S]*?)<\/script\b[^>]*>/gi;
const SRC = /(?:^|\s)src\s*=\s*["']?([^"'\s>]+)/i;
const TYPE = /(?:^|\s)type\s*=\s*["']?([^"'\s>]+)/i;
const JS_TYPES = new Set(["module", "text/javascript", "application/javascript"]);
const CHARSET_META = /<meta\b[^>]*\bcharset\s*=\s*(?:"utf-8"|'utf-8'|utf-8)(?=[\s/>])[^>]*>/i;
const EXISTING_CSP = /<meta\b[^>]*\bhttp-equiv\s*=\s*["']?content-security-policy["']?/i;

/** CSP hash sources for every inline script the browser would execute. */
export function inlineScriptHashes(html) {
    const hashes = [];
    for (const [, attrs, body] of html.matchAll(SCRIPT)) {
        if (SRC.test(attrs)) continue;                    // external script
        const type = TYPE.exec(attrs)?.[1]?.toLowerCase();
        if (type && !JS_TYPES.has(type)) continue;        // e.g. JSON-LD data
        const digest = createHash("sha256").update(body, "utf8").digest("base64");
        hashes.push(`'sha256-${digest}'`);
    }
    return hashes;
}

/** True when the document embeds a Google Analytics script tag or Consent Mode bootstrap. */
function hasAnalyticsScript(html) {
    for (const [, attrs] of html.matchAll(SCRIPT)) {
        const src = SRC.exec(attrs)?.[1] ?? "";
        if (src.startsWith(`${GA_TAG_HOST}/`)) return true;
        const gaId = /(?:^|\s)data-ga-id\s*=\s*["']?([^"'\s>]+)/i.exec(attrs)?.[1] ?? "";
        if (/^G-[A-Z0-9]+$/i.test(gaId)) return true;
    }
    return false;
}

function buildPagePolicy(relativePath, hashes, hasGa) {
    const scriptHashes = hashes.length ? ` ${hashes.join(" ")}` : "";
    if (relativePath === "index.html") {
        if (!hashes.length) {
            throw new Error("home-csp: expected inline scripts in index.html");
        }
        if (!hasGa) {
            return HOME_CSP.replace(INLINE_PLACEHOLDER, hashes.join(" "));
        }
        return [
            "default-src 'self'",
            `script-src 'self' 'wasm-unsafe-eval' ${GA_TAG_HOST} ${hashes.join(" ")}`,
            "style-src 'self' 'unsafe-inline'",
            "font-src 'self'",
            `img-src 'self' data: blob: ${GA_COLLECT_HOST} https://*.google-analytics.com ${GA_TAG_HOST}`,
            "media-src 'self' blob:",
            `connect-src 'self' ${GA_COLLECT_HOST} https://*.google-analytics.com https://*.analytics.google.com ${GA_TAG_HOST}`,
            "object-src 'none'",
            "base-uri 'none'",
            "form-action 'none'",
        ].join("; ");
    }

    const isDocsPage = relativePath.startsWith("docs/");
    if (hasGa && !isDocsPage) {
        throw new Error(`home-csp: ${relativePath} must not include Google Analytics`);
    }

    const scriptSrc = hasGa
        ? `script-src 'self' ${GA_TAG_HOST}${scriptHashes}`
        : `script-src 'self'${scriptHashes}`;
    const imgSrc = hasGa
        ? `img-src 'self' data: ${GA_COLLECT_HOST} https://*.google-analytics.com ${GA_TAG_HOST}`
        : "img-src 'self' data:";
    const connectSrc = hasGa
        ? `connect-src 'self' ${GA_COLLECT_HOST} https://*.google-analytics.com https://*.analytics.google.com ${GA_TAG_HOST}`
        : "connect-src 'self'";

    return [
        "default-src 'self'",
        scriptSrc,
        "style-src 'self' 'unsafe-inline'",
        "font-src 'self'",
        imgSrc,
        "media-src 'self'",
        connectSrc,
        "object-src 'none'",
        "base-uri 'none'",
        "form-action 'none'",
    ].join("; ");
}

async function listHtmlFiles(rootDir) {
    const found = [];
    async function walk(currentDir) {
        const entries = await readdir(currentDir, { withFileTypes: true });
        for (const entry of entries) {
            const fullPath = path.join(currentDir, entry.name);
            if (entry.isDirectory()) {
                await walk(fullPath);
            } else if (entry.isFile() && entry.name.endsWith(".html")) {
                found.push(fullPath);
            }
        }
    }
    await walk(rootDir);
    return found.sort();
}

export function homeCsp() {
    return {
        name: "super-mango-home-csp",
        hooks: {
            "astro:build:done": async ({ dir, logger }) => {
                const outRoot = fileURLToPath(dir);
                const htmlFiles = await listHtmlFiles(outRoot);
                let homeHashes = 0;
                let gaPages = 0;

                for (const file of htmlFiles) {
                    const rel = path.relative(outRoot, file).split(path.sep).join("/");
                    const html = await readFile(file, "utf8");
                    if (!CHARSET_META.test(html) || EXISTING_CSP.test(html)) {
                        throw new Error(`home-csp: expected a charset meta and no existing CSP in ${rel}`);
                    }
                    const hashes = inlineScriptHashes(html);
                    const hasGa = hasAnalyticsScript(html);
                    const policy = buildPagePolicy(rel, hashes, hasGa);
                    const meta = `<meta http-equiv="Content-Security-Policy" content="${policy}">`;
                    const updated = html.replace(CHARSET_META, (tag) => tag + meta);
                    const firstScript = updated.search(/<script\b/i);
                    const metaPos = updated.indexOf(meta);
                    if (firstScript !== -1 && metaPos > firstScript) {
                        throw new Error(`home-csp: CSP meta appeared after a script tag in ${rel}`);
                    }
                    await writeFile(file, updated);
                    if (rel === "index.html") homeHashes = hashes.length;
                    if (hasGa) gaPages++;
                }

                logger.info(
                    `CSP applied to ${htmlFiles.length} HTML page(s) (index.html pins ${homeHashes} inline script hash(es), ${gaPages} page(s) with GA)`,
                );
            },
        },
    };
}
