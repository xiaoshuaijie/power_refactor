import test from 'node:test';
import assert from 'node:assert/strict';
import * as appearance from '../src/appearance.js';
import * as bg from '../src/bg.js';
import { ICONS, icon } from '../src/icons.js';

const storage = new Map();
const variables = new Map();
const root = { dataset: {}, style: { setProperty: (key, value) => variables.set(key, value) } };
globalThis.document = { documentElement: root };
globalThis.window = { addEventListener() {} };
Object.defineProperty(globalThis, 'localStorage', { configurable: true, value: {
  getItem: key => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value),
  removeItem: key => storage.delete(key),
} });

test('appearance restores valid preferences and ignores corrupt storage', () => {
  storage.set('pss_appearance_v1', '{');
  const defaults = appearance.initAppearance();
  assert.deepEqual(defaults, { theme: 'dark', glass: 'on', accent: '#b9adff' });
  appearance.toggleTheme();
  appearance.setGlass('off');
  assert.ok(appearance.setAccent('#AbC'));
  assert.equal(appearance.setAccent('#abcxyy'), false);
  assert.equal(appearance.setTheme('neon'), false);
  assert.equal(appearance.setGlass('light'), false);
  assert.deepEqual(appearance.initAppearance(), { theme: 'light', glass: 'off', accent: '#aabbcc' });
  assert.equal(root.dataset.glass, 'off');
  appearance.resetAppearance();
  assert.deepEqual(appearance.getAppearance(), defaults);
});

test('subscribers see derived colors, cannot mutate state and can unsubscribe', () => {
  const seen = [];
  const unsubscribe = appearance.subscribeAppearance(snapshot => {
    seen.push(variables.get('--accent-contrast'));
    snapshot.accent = '#123456';
  });
  appearance.setAccent('#000');
  assert.equal(appearance.getAppearance().accent, '#000000');
  appearance.setAccent('#fff');
  assert.equal(variables.get('--accent-soft'), 'rgba(255, 255, 255, 0.16)');
  assert.ok(!variables.has('--coral'));
  unsubscribe();
  appearance.resetAppearance();
  assert.deepEqual(seen, ['#ffffff', '#211d38']);
});

test('wallpaper clamps blur, restores preferences and resets custom images', () => {
  const defaults = bg.initBg(null);
  assert.equal(bg.setBgBlur(-1).blur, 0);
  assert.equal(bg.setBgBlur(60).blur, 28);
  assert.equal(bg.BG_PRESETS[defaults.index].path, './img/backgrounds/starlight.webp');
  assert.throws(() => bg.setBgPreset(bg.BG_PRESETS.length), RangeError);
  bg.setBgPreset(3);
  bg.setBgEnabled(false);
  assert.equal(bg.initBg(null).index, 3);
  assert.equal(root.dataset.wallpaper, 'off');
  const states = [];
  const unsubscribe = bg.subscribeBg(s => states.push(s.mode));
  assert.throws(() => bg.setBgCustomDataUrl('invalid'), TypeError);
  bg.setBgCustomDataUrl('data:image/webp;base64,YQ==');
  assert.equal(bg.initBg(null).mode, 'custom');
  unsubscribe();
  assert.deepEqual(bg.resetBg(), defaults);
  assert.deepEqual(states, ['custom', 'custom']);
  assert.deepEqual(bg.initBg(null), defaults);
});

test('navigation icons use inline SVG and wallpaper paths resolve below the deployment directory', () => {
  for (const id of ['overview', 'scope', 'control', 'wireless', 'calibrate', 'flash', 'settings']) {
    assert.ok(ICONS[id]);
    assert.match(icon(id, 'nav-icon'), /^<svg class="nav-icon"/);
  }
  assert.deepEqual(bg.BG_PRESETS.map(p => p.path),
    ['./img/backgrounds/starlight.webp', ...[2, 3, 4, 1].map(i => `./img/backgrounds/preset${i}.webp`)]);
});
