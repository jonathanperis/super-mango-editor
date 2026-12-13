const assert = require('node:assert/strict');
const {install} = require('../web/audio-unlock.js');

const STOPPED = 2, STARTED = 3;
function context(state) {
    const ctx = new EventTarget();
    ctx.state = state;
    ctx.resumes = 0;
    ctx.allow = false;
    ctx.reject = false;
    ctx.resume = function() {
        this.resumes++;
        if (this.reject) return Promise.reject(new Error('not allowed'));
        if (this.allow) this.state = 'running';
        return Promise.resolve();
    };
    return ctx;
}
function key(view, keyName) {
    const event = new Event('keydown');
    event.key = keyName;
    view.dispatchEvent(event);
}
const tick = () => new Promise(resolve => setImmediate(resolve));

(async () => {
    const view = new EventTarget();
    view.document = new EventTarget();
    view.document.hidden = false;
    let miniaudioListeners = 0;
    const disposeMain = install(view);

    // Before raylib opens its audio device there is nothing to resume.
    key(view, 'a');

    const playback = context('suspended'), stopped = context('suspended');
    view.miniaudio = {
        device_state: {stopped: STOPPED, started: STARTED},
        devices: [null, {webaudio: stopped, state: STOPPED}, {webaudio: playback, state: STARTED}],
        unlock() { miniaudioListeners++; }
    };
    key(view, 'Escape');
    assert.equal(playback.resumes, 0, 'Escape is not a user activation');

    // A rejected resume() must not cause an unhandled rejection or drop listeners.
    playback.reject = true;
    key(view, 'ArrowRight');
    await tick();
    assert.equal(playback.resumes, 1);
    assert.equal(stopped.resumes, 0, 'resumed a device miniaudio had not started');
    playback.reject = false;

    playback.allow = true;
    view.dispatchEvent(new Event('pointerdown'));
    await tick();
    assert.equal(playback.resumes, 2);
    assert.equal(playback.state, 'running');

    key(view, 'a');
    view.dispatchEvent(new Event('pointerdown'));
    await tick();
    assert.equal(playback.resumes, 2, 'listener stayed installed after audio ran');
    assert.equal(miniaudioListeners, 0, 'called miniaudio.unlock, which drops its own listeners');

    // Interrupted recovery via statechange re-arms listeners.
    playback.state = 'interrupted';
    playback.dispatchEvent(new Event('statechange'));
    key(view, 'a');
    await tick();
    assert.equal(playback.resumes, 3, 'did not re-arm on statechange interrupted');
    assert.equal(playback.state, 'running');

    // Interrupted recovery via visibilitychange (tab returns visible) re-arms listeners.
    playback.state = 'interrupted';
    view.document.hidden = true;
    view.document.dispatchEvent(new Event('visibilitychange'));
    view.document.hidden = false;
    view.document.dispatchEvent(new Event('visibilitychange'));
    view.dispatchEvent(new Event('pointerdown'));
    await tick();
    assert.equal(playback.resumes, 4, 'did not re-arm on visibilitychange');
    assert.equal(playback.state, 'running');
    disposeMain();

    // Pre-running context at install() time skips resume until it leaves running.
    const preView = new EventTarget();
    preView.document = new EventTarget();
    preView.document.hidden = false;
    const preCtx = context('running');
    preCtx.allow = true;
    preView.miniaudio = {
        device_state: {stopped: STOPPED, started: STARTED},
        devices: [{webaudio: preCtx, state: STARTED}],
        unlock() { miniaudioListeners++; }
    };
    const disposePre = install(preView);
    key(preView, 'a');
    await tick();
    assert.equal(preCtx.resumes, 0, 'resumed a pre-running context unnecessarily');
    preCtx.state = 'interrupted';
    preCtx.dispatchEvent(new Event('statechange'));
    key(preView, 'a');
    await tick();
    assert.equal(preCtx.resumes, 1, 'pre-running context did not recover from interrupted');
    assert.equal(preCtx.state, 'running');
    disposePre();

    // Touch-release (touchend / pointerup) must unlock audio when pointerdown
    // alone is not granted user activation (such as iOS WebKit).
    for (const releaseEvent of ['touchend', 'pointerup']) {
        const touchView = new EventTarget();
        const touchPlayback = context('suspended');
        touchView.miniaudio = {
            device_state: {stopped: STOPPED, started: STARTED},
            devices: [{webaudio: touchPlayback, state: STARTED}],
            unlock() { miniaudioListeners++; }
        };
        install(touchView);
        touchView.dispatchEvent(new Event('pointerdown'));
        await tick();
        assert.equal(touchPlayback.state, 'suspended');
        touchPlayback.allow = true;
        touchView.dispatchEvent(new Event(releaseEvent));
        await tick();
        assert.equal(touchPlayback.state, 'running', `${releaseEvent} did not resume audio`);
        assert.equal(touchPlayback.resumes, 2);
        touchView.dispatchEvent(new Event(releaseEvent));
        await tick();
        assert.equal(touchPlayback.resumes, 2, `${releaseEvent} listener stayed installed after running`);
    }
    console.log('audio_unlock_test: ok');
})().catch(error => { console.error(error); process.exit(1); });
