/* Browsers keep an AudioContext suspended until the player interacts with
 * the page. raylib's miniaudio backend resumes its contexts only on 'click'
 * and 'touchend', so a player who starts the game from the keyboard heard
 * nothing until they clicked. This listener also resumes on a key press, a
 * pointer press/release, or a touch release. It never calls miniaudio.unlock(): that removes
 * miniaudio's own listeners on its first call, even when no context could
 * resume yet. It only resumes contexts of devices miniaudio has started,
 * and stays installed until every one of them is running. */
(function(root) {
    'use strict';
    const EVENTS = ['keydown', 'pointerdown', 'pointerup', 'touchend'];

    // The started devices' AudioContexts, or null before raylib has one.
    function startedContexts(miniaudio) {
        if (!miniaudio || !Array.isArray(miniaudio.devices) || !miniaudio.device_state) return null;
        const contexts = miniaudio.devices
            .filter(device => device && device.webaudio &&
                    device.state === miniaudio.device_state.started)
            .map(device => device.webaudio);
        return contexts.length ? contexts : null;
    }

    function install(view) {
        let installed = false;
        let disposed = false;
        const watched = new Set();
        const doc = view.document;

        function attach() {
            if (installed || disposed) return;
            for (const type of EVENTS) view.addEventListener(type, onInput, true);
            installed = true;
        }
        function detach() {
            if (!installed) return;
            for (const type of EVENTS) view.removeEventListener(type, onInput, true);
            installed = false;
        }
        function onStateChange(event) {
            if (disposed) return;
            const target = event && event.target;
            if (target && target.state !== 'running') attach();
            else finishIfRunning();
        }
        function watch(contexts) {
            for (const context of contexts) {
                if (context && !watched.has(context) && typeof context.addEventListener === 'function') {
                    watched.add(context);
                    context.addEventListener('statechange', onStateChange);
                }
            }
        }
        function remove() {
            disposed = true;
            detach();
            if (doc && typeof doc.removeEventListener === 'function') {
                doc.removeEventListener('visibilitychange', onVisibilityChange);
            }
            for (const context of watched) {
                if (typeof context.removeEventListener === 'function') {
                    context.removeEventListener('statechange', onStateChange);
                }
            }
            watched.clear();
        }
        function finishIfRunning() {
            if (disposed) return;
            const contexts = startedContexts(view.miniaudio);
            if (!contexts) return;
            watch(contexts);
            if (contexts.every(context => context.state === 'running')) detach();
            else attach();
        }
        function onVisibilityChange() {
            if (disposed || (doc && doc.hidden)) return;
            finishIfRunning();
        }
        function onInput(event) {
            // Escape is not a user activation, so it cannot resume audio.
            if (event.type === 'keydown' && event.key === 'Escape') return;
            const contexts = startedContexts(view.miniaudio);
            if (!contexts) return;
            watch(contexts);
            for (const context of contexts) {
                if (context.state === 'running') continue;
                Promise.resolve(context.resume()).then(finishIfRunning, () => {});
            }
            finishIfRunning();
        }
        attach();
        if (doc && typeof doc.addEventListener === 'function') {
            doc.addEventListener('visibilitychange', onVisibilityChange);
        }
        finishIfRunning();
        return remove;
    }

    const api = {install};
    root.SuperMangoAudioUnlock = api;
    if (typeof module === 'object' && module.exports) module.exports = api;
    else if (typeof window === 'object') install(window);
})(typeof window === 'object' ? window : globalThis);
