export const ACCENT_PRESETS = [
  { name: '薰衣草', hex: '#b9adff' },
  { name: '薄荷', hex: '#98ddd0' },
  { name: '天青', hex: '#93b7ff' },
  { name: '粉紫', hex: '#e0a5dc' },
  { name: '珊瑚', hex: '#ffb49e' },
  { name: '琥珀', hex: '#eac779' },
];

const KEY = 'pss_appearance_v1';
const defaults = { theme: 'dark', glass: 'on', accent: ACCENT_PRESETS[0].hex };
const listeners = new Set();
let state = { ...defaults };

function normalizeHex(value) {
  if (typeof value !== 'string') return null;
  const hex = value.trim().replace(/^#/, '').toLowerCase();
  if (!/^(?:[\da-f]{3,4}|[\da-f]{6}|[\da-f]{8})$/.test(hex)) return null;
  return '#' + (hex.length <= 4 ? [...hex].map(c => c + c).join('') : hex);
}

// Flatten translucent input against the page so filled controls have a known contrast.
function palette(accent, light) {
  const [r, g, b, a = 255] = accent.slice(1).match(/../g).map(s => parseInt(s, 16));
  const base = light ? [242, 243, 246] : [32, 30, 48];
  const rgb = [r, g, b].map((v, i) => Math.round(base[i] + (v - base[i]) * a / 255));
  const hex = channels => '#' + channels.map(n => n.toString(16).padStart(2, '0')).join('');
  const mix = (target, weight) => hex(rgb.map(v => Math.round(v + (target - v) * weight)));
  const alpha = value => `rgba(${rgb.join(', ')}, ${value})`;
  const linear = rgb.map(n => n / 255).map(c => c <= .04045 ? c / 12.92 : ((c + .055) / 1.055) ** 2.4);
  const luminance = .2126 * linear[0] + .7152 * linear[1] + .0722 * linear[2];

  return {
    '--accent': hex(rgb),
    '--accent-rgb': rgb.join(', '),
    '--accent-dim': alpha(.08),
    '--accent-soft': alpha(.16),
    '--accent-hover': alpha(.35),
    '--accent-active': alpha(.55),
    '--accent-border': alpha(.45),
    '--accent-glow': alpha(.38),
    '--accent-highlight': mix(255, .28),
    '--accent-text': light ? mix(0, .46) : mix(255, .45),
    '--accent-contrast': luminance > .32 ? '#211d38' : luminance > .179 ? '#000000' : '#ffffff',
  };
}

function apply(persist = true) {
  const root = document.documentElement;
  root.dataset.theme = state.theme;
  root.dataset.glass = state.glass;
  const colors = palette(state.accent, state.theme === 'light');
  for (const [key, value] of Object.entries(colors)) root.style.setProperty(key, value);
  if (persist) {
    try { localStorage.setItem(KEY, JSON.stringify(state)); }
    catch { /* Storage may be disabled. Keep this tab usable. */ }
  }
  for (const notify of listeners) notify(getAppearance());
  return true;
}

export function initAppearance() {
  let saved;
  try { saved = JSON.parse(localStorage.getItem(KEY)); } catch { /* Use defaults. */ }
  state = {
    theme: saved?.theme === 'light' ? 'light' : defaults.theme,
    glass: saved?.glass === 'off' ? 'off' : defaults.glass,
    accent: normalizeHex(saved?.accent) ?? defaults.accent,
  };
  apply(false);
  return getAppearance();
}

export function getAppearance() { return { ...state }; }

export function setTheme(theme) {
  if (theme !== 'light' && theme !== 'dark') return false;
  state.theme = theme;
  return apply();
}

export function toggleTheme() {
  return setTheme(state.theme === 'dark' ? 'light' : 'dark');
}

export function setGlass(glass) {
  if (glass !== 'on' && glass !== 'off') return false;
  state.glass = glass;
  return apply();
}

export function setAccent(value) {
  const accent = normalizeHex(value);
  if (!accent) return false;
  state.accent = accent;
  return apply();
}

export function resetAppearance() {
  state = { ...defaults };
  return apply();
}

export function subscribeAppearance(listener) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}
