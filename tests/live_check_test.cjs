// Contract tests for tools/live-check/check_live_site.mjs (TW-05 / TEO-18).
const assert = require('node:assert/strict');

(async () => {
    const mod = await import('../tools/live-check/check_live_site.mjs');

    // Argument parsing & UsageError validation.
    const defaults = mod.parseArgs([]);
    assert.equal(defaults.timeoutSeconds, 300);
    assert.equal(defaults.expectVersion, '');
    const parsed = mod.parseArgs([
        '--url', 'https://example.test/super-mango.html',
        '--expect-version', 'ABCDEF12',
        '--timeout-seconds', '120',
        '--out', 'out/custom',
    ]);
    assert.deepEqual(parsed, {
        url: 'https://example.test/super-mango.html',
        expectVersion: 'abcdef12',
        timeoutSeconds: 120,
        out: 'out/custom',
    });
    for (const badArgs of [
        ['--bogus', '1'],
        ['--url'],
        ['--timeout-seconds', '0'],
        ['--expect-version', 'not-hex'],
    ]) {
        assert.throws(() => mod.parseArgs(badArgs), mod.UsageError);
    }

    // Dedicated boot window ensures waitForVersion cannot starve page boot (TW-05).
    const full = mod.computeDeadlines(300, 1000);
    assert.equal(full.bootWindowMs, mod.BOOT_TIMEOUT_MS);
    assert.equal(full.versionDeadline, 1000 + (300000 - mod.BOOT_TIMEOUT_MS));
    const mid = mod.computeDeadlines(90, 5000);
    assert.equal(mid.bootWindowMs, 45000);
    assert.equal(mid.versionDeadline, 50000);
    const tiny = mod.computeDeadlines(15, 0);
    assert.equal(tiny.bootWindowMs, 10000);
    assert.equal(tiny.versionDeadline, 5000);

    // Asset version extraction, prefix matching, noise filter, fresh URL.
    const html = '<script src="super-mango.js?v=AbCdEf1"></script><link href="super-mango.wasm?v=abcdef1">';
    assert.deepEqual(mod.assetVersions(html), ['abcdef1']);
    assert.equal(mod.sameVersion('abcdef1', 'abcdef123456'), true);
    assert.equal(mod.sameVersion('abcdef123456', 'abcdef1'), true);
    assert.equal(mod.sameVersion('123456', '1234567'), false);
    assert.equal(mod.isKnownNoise('The AudioContext was not allowed to start. It must be resumed (or created) after a user gesture on the page.'), true);
    assert.equal(mod.isKnownNoise('ReferenceError: foo is not defined'), false);
    assert.match(mod.freshUrl('https://example.test/game.html'), /\?live-check=\d+/);

    // waitForVersion resolves on expected match and throws OtherVersionError past deadline.
    const realFetch = global.fetch;
    try {
        global.fetch = async () => ({
            ok: true,
            text: async () => '<script src="super-mango.js?v=abc1234"></script>',
        });
        const got = await mod.waitForVersion({ url: 'https://example.test/', expectVersion: 'abc1234567' }, Date.now() + 1000);
        assert.deepEqual(got, ['abc1234']);

        await assert.rejects(
            mod.waitForVersion({ url: 'https://example.test/', expectVersion: '9999999' }, Date.now() - 1),
            err => err instanceof mod.OtherVersionError && err.served[0] === 'abc1234',
        );
    } finally {
        global.fetch = realFetch;
    }

    console.log('live_check_test: ok');
})().catch(err => {
    console.error(err);
    process.exit(1);
});
