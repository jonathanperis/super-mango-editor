const assert = require('node:assert/strict');
const controls = require('../web/touch-controls.js');

function environment() {
    const nodes = [];
    let document;
    function element() {
        const listeners = new Map(), captures = new Set(), attributes = new Map();
        const node = { children: [], dataset: {}, ownerDocument: document,
            addEventListener(type, listener) {
                if (!listeners.has(type)) listeners.set(type, new Set());
                listeners.get(type).add(listener);
            },
            removeEventListener(type, listener) { listeners.get(type)?.delete(listener); },
            emit(type, data = {}) {
                const event = { button: 0, pointerType: 'touch', preventDefault() { this.prevented = true; }, ...data };
                if (type === 'lostpointercapture') captures.delete(event.pointerId);
                for (const listener of [...(listeners.get(type) || [])]) listener(event);
                return event;
            },
            appendChild(child) { this.children.push(child); child.parent = this; },
            remove() { if (this.parent) this.parent.children = this.parent.children.filter(child => child !== this); },
            setAttribute(key, value) { attributes.set(key, value); },
            getAttribute(key) { return attributes.get(key); },
            setPointerCapture(id) { captures.add(id); },
            hasPointerCapture(id) { return captures.has(id); },
            releasePointerCapture(id) { captures.delete(id); this.emit('lostpointercapture', {pointerId: id}); },
            focus() {
                if (document.activeElement !== this) document.activeElement?.emit('blur');
                document.activeElement = this;
            },
            listenerCount() { return [...listeners.values()].reduce((sum, group) => sum + group.size, 0); }
        };
        nodes.push(node);
        return node;
    }
    const view = element();
    document = element();
    document.defaultView = view;
    document.createElement = element;
    document.getElementById = id => nodes.find(node => node.id === id);
    document.head = element();
    const container = element(), canvas = element(), sent = [];
    const ui = controls.mount(container, canvas, (action, pressed) => { sent.push([action, pressed]); return 1; });
    return { document, view, container, canvas, sent, ui, buttons: container.children[0].children };
}

const env = environment();
const [left, right, up, down, jump, run, pause] = env.buttons;
right.emit('pointerdown', {pointerId: 1});
assert.equal(env.sent.length, 0, 'input accepted before startup');
env.ui.setEnabled(true);
right.emit('pointerdown', {pointerId: 1});
right.emit('pointerdown', {pointerId: 1});
jump.emit('pointerdown', {pointerId: 2});
assert.deepEqual(env.sent, [[1,1],[4,1]]);
assert.equal(right.hasPointerCapture(1), true);
right.emit('pointerleave', {pointerId: 1});
assert.equal(env.sent.length, 2, 'leaving a captured button released too early');
jump.emit('pointercancel', {pointerId: 2});
right.emit('pointerup', {pointerId: 1, clientX: -100});
assert.deepEqual(env.sent.slice(-2), [[4,0],[1,0]]);

env.sent.length = 0;
left.emit('pointerdown', {pointerId: 3});
left.emit('pointerdown', {pointerId: 4});
left.emit('pointerup', {pointerId: 3});
assert.deepEqual(env.sent, [[0,1]]);
assert.equal(left.getAttribute('aria-pressed'), 'true');
left.emit('lostpointercapture', {pointerId: 4});
assert.deepEqual(env.sent, [[0,1],[0,0]]);
assert.equal(left.getAttribute('aria-pressed'), 'false');

for (const boundary of ['blur', 'hidden', 'route', 'disabled']) {
    env.ui.setEnabled(true);
    up.emit('pointerdown', {pointerId: 5});
    run.emit('pointerdown', {pointerId: 6});
    if (boundary === 'blur') env.view.emit('blur');
    if (boundary === 'hidden') { env.document.hidden = true; env.document.emit('visibilitychange'); env.document.hidden = false; }
    if (boundary === 'route') env.ui.clear();
    if (boundary === 'disabled') env.ui.setEnabled(false);
    assert.deepEqual(env.sent.slice(-2), [[2,0],[5,0]], boundary);
}

env.ui.setEnabled(true);
env.sent.length = 0;
// Pointer activation focuses the game canvas; keyboard and assistive clicks keep focus on the button.
jump.focus();
jump.emit('pointerdown', {pointerId: 10});
assert.equal(env.document.activeElement, env.canvas);
jump.emit('pointerup', {pointerId: 10});
env.sent.length = 0;

jump.focus();
jump.emit('keydown', {code: 'Space', repeat: true});
assert.equal(env.sent.length, 0, 'key repeat re-triggered press');
jump.emit('keydown', {code: 'Space', repeat: false});
assert.equal(env.document.activeElement, jump, 'keydown moved focus away from the button');
env.view.emit('keyup', {code: 'Space'});
assert.deepEqual(env.sent, [[4,1],[4,0]], 'keyboard activation did not release');

jump.emit('keydown', {code: 'Enter', repeat: false});
jump.emit('keyup', {code: 'Enter'});
assert.deepEqual(env.sent.slice(-2), [[4,1],[4,0]], 'Enter activation did not press/release');

pause.focus();
pause.emit('click', {detail: 0});
assert.equal(env.document.activeElement, pause, 'assistive click stole button focus');
assert.deepEqual(env.sent.slice(-2), [[6,1],[6,0]], 'assistive click did not activate');
pause.emit('click', {detail: 1});
assert.equal(env.sent.length, 6, 'pointer click double-fired');

// Right-click on mouse is ignored; contextmenu is suppressed.
const rightClick = right.emit('pointerdown', {pointerId: 11, pointerType: 'mouse', button: 2});
assert.equal(rightClick.prevented, undefined);
assert.equal(right.hasPointerCapture(11), false);
assert.equal(env.sent.length, 6);
const ctxMenu = right.emit('contextmenu');
assert.equal(ctxMenu.prevented, true);

// When send(action, 1) returns 0, pointer capture and state roll back cleanly.
const rollback = environment();
const host2 = rollback.document.createElement();
const sent2 = [];
const ui2 = controls.mount(host2, rollback.canvas, (a, p) => { sent2.push([a, p]); return 0; });
ui2.setEnabled(true);
const btn2 = host2.children[0].children[0];
btn2.emit('pointerdown', {pointerId: 20});
assert.deepEqual(sent2, [[0, 1]]);
assert.equal(btn2.hasPointerCapture(20), false, 'pointer capture stayed after send===0 rollback');
assert.equal(btn2.getAttribute('aria-pressed'), 'false');
ui2.clear();
assert.equal(sent2.length, 1, 'clear emitted release after failed press');
ui2.destroy();

// Multi-mount shares one <style> tag and destroys independently.
const multiEnv = environment();
const secondContainer = multiEnv.document.createElement();
const secondSent = [];
const secondUi = controls.mount(secondContainer, multiEnv.canvas, (a, p) => { secondSent.push([a, p]); return 1; });
assert.equal(multiEnv.document.head.children.filter(el => el.id === 'mango-touch-style').length, 1);
secondUi.setEnabled(true);
multiEnv.ui.setEnabled(true);
multiEnv.ui.destroy();
secondContainer.children[0].children[1].emit('pointerdown', {pointerId: 30});
assert.deepEqual(secondSent, [[1, 1]], 'destroying first panel broke second panel');
secondUi.destroy();

down.emit('pointerdown', {pointerId: 7});
env.ui.destroy();
assert.deepEqual(env.sent.at(-1), [3,0]);
assert.equal(env.container.children.length, 0);
assert.equal(env.view.listenerCount(), 0);
assert.equal(env.document.listenerCount(), 0);
assert.equal(env.canvas.listenerCount(), 0);
const count = env.sent.length;
down.emit('pointerdown', {pointerId: 8});
assert.equal(env.sent.length, count);
env.ui.destroy();
console.log('touch_controls_test: ok');
