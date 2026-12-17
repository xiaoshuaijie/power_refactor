export const BG_PRESETS = [
  { name: '星海', description: '星空下的紫色光翼', path: './img/backgrounds/starlight.webp' },
  { name: '窗边晨光', description: '阳光穿过教室的白色窗帘', path: './img/backgrounds/preset2.webp' },
  { name: '午后小憩', description: '暖色课桌与安静的午后', path: './img/backgrounds/preset3.webp' },
  { name: '晴空远山', description: '林荫坡道尽头的蓝天与山景', path: './img/backgrounds/preset4.webp' },
  { name: '春日小径', description: '樱花树下的上学路', path: './img/backgrounds/preset1.webp' },
];

const KEY = 'pss_bg_v1';
const IMAGE_KEY = KEY + '_image';
const defaults = { enabled: true, index: 0, blur: 0, autoRotate: false, mode: 'preset' };
const listeners = new Set();
let state = { ...defaults };
let host, timer, current, pending, custom;
let imageSaved = true;
let persisted = true;
let uploadId = 0;

const validImage = url => typeof url === 'string' && /^data:image\/(?:webp|jpeg|png);base64,[a-z0-9+/]+=*$/i.test(url);
const validIndex = i => Number.isInteger(i) && i >= 0 && i < BG_PRESETS.length;
const clampBlur = px => Math.min(28, Math.max(0, Math.round(Number(px) || 0)));

export function getBgState() {
  return { ...state, hasCustom: !!custom, persisted };
}

export function subscribeBg(listener) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

function notify() {
  for (const listener of listeners) listener(getBgState());
  return getBgState();
}

// Store image data separately so dragging the blur slider only writes a few bytes.
function save() {
  try {
    const mode = imageSaved ? state.mode : 'preset';
    localStorage.setItem(KEY, JSON.stringify({ ...state, mode }));
    persisted = imageSaved;
  } catch {
    persisted = false;
  }
}

function updateBlur() {
  if (!host) return;
  const side = Math.max(1, Math.min(host.clientWidth, host.clientHeight));
  // Cover three blur radii on each edge, including portrait viewports.
  host.style.setProperty('--bg-blur', state.blur + 'px');
  host.style.setProperty('--bg-scale', 1 + 6 * state.blur / side);
}

function render() {
  document.documentElement.dataset.wallpaper = state.enabled ? 'on' : 'off';
  if (!host) return;
  if (!state.enabled) {
    pending = current = null;
    host.replaceChildren();
    return;
  }

  const src = state.mode === 'custom' ? custom : BG_PRESETS[state.index].path;
  if (current?.getAttribute('src') === src) {
    pending = null;
    return;
  }
  const img = new Image();
  pending = img;
  img.alt = '';
  img.decoding = 'async';
  img.draggable = false;
  img.className = 'bg-layer';
  img.onload = () => {
    // A newer selection can finish decoding first. Never fade to a stale image.
    if (pending !== img) return;
    pending = null;
    if (current) {
      while (host.firstChild !== current && host.firstChild) host.firstChild.remove();
      current.className = 'bg-layer outgoing';
      const outgoing = current;
      setTimeout(() => outgoing.remove(), 600);
      img.classList.add('incoming');
    } else {
      img.classList.add('initial');
    }
    host.append(img);
    current = img;
  };
  img.onerror = () => {
    if (pending !== img) return;
    pending = null;
    if (state.mode === 'custom') setBgCustomDataUrl(null);
  };
  img.src = src;
}

function schedule() {
  clearInterval(timer);
  if (!state.enabled || !state.autoRotate || state.mode !== 'preset') return;
  timer = setInterval(() => {
    if (document.hidden) return;
    state.index = (state.index + 1) % BG_PRESETS.length;
    render();
    notify(); // Rotation alone never writes to storage.
  }, 10000);
}

function commit() {
  save();
  render();
  schedule();
  return notify();
}

export function initBg(element = document.getElementById('bg')) {
  uploadId++;
  if (host && element !== host) {
    host.replaceChildren();
    pending = current = null;
  }
  host = element;
  let saved;
  custom = null;
  persisted = imageSaved = true;
  try {
    saved = JSON.parse(localStorage.getItem(KEY));
    const url = localStorage.getItem(IMAGE_KEY);
    if (validImage(url)) custom = url;
  } catch { /* Invalid JSON or storage blocked. */ }
  state = {
    enabled: saved?.enabled !== false,
    autoRotate: saved?.autoRotate === true,
    index: validIndex(saved?.index) ? saved.index : defaults.index,
    blur: clampBlur(saved?.blur),
    mode: saved?.mode === 'custom' && custom ? 'custom' : 'preset',
  };
  window.addEventListener('resize', updateBlur);
  updateBlur();
  render();
  schedule();
  return notify();
}

// Preset indices are zero-based. Selecting a preset retains the last local image.
export function setBgPreset(index) {
  if (!validIndex(index)) throw new RangeError('无效的壁纸序号');
  uploadId++;
  Object.assign(state, { index, enabled: true, mode: 'preset' });
  return commit();
}

// Pass null to forget the stored image, or omit the argument to reuse it.
export function setBgCustomDataUrl(url = custom) {
  if (url !== null && !validImage(url)) throw new TypeError('请使用 WebP、JPEG 或 PNG 图片');
  uploadId++;
  custom = url;
  state.mode = url ? 'custom' : 'preset';
  if (url) state.enabled = true;
  try {
    if (url) localStorage.setItem(IMAGE_KEY, url);
    else localStorage.removeItem(IMAGE_KEY);
    imageSaved = true;
  } catch {
    // Still display this session's wallpaper when the storage quota is exhausted.
    imageSaved = false;
  }
  return commit();
}

export async function uploadBgFile(file) {
  if (!file?.type?.startsWith('image/')) throw new TypeError('请选择图片文件');
  const id = ++uploadId;
  const bitmap = await createImageBitmap(file);
  try {
    if (id !== uploadId) return getBgState();
    const canvas = document.createElement('canvas');
    const scale = Math.min(1, 1600 / Math.max(bitmap.width, bitmap.height));
    canvas.width = Math.max(1, Math.round(bitmap.width * scale));
    canvas.height = Math.max(1, Math.round(bitmap.height * scale));
    canvas.getContext('2d').drawImage(bitmap, 0, 0, canvas.width, canvas.height);
    const url = canvas.toDataURL('image/webp', .82);
    return setBgCustomDataUrl(url.startsWith('data:image/webp;') ? url : canvas.toDataURL('image/jpeg', .82));
  } finally {
    bitmap.close();
  }
}

export function setBgBlur(px) {
  state.blur = clampBlur(px);
  updateBlur();
  save();
  return notify();
}

export function setBgAutoRotate(on) {
  state.autoRotate = !!on;
  schedule();
  save();
  return notify();
}

export function setBgEnabled(on) {
  uploadId++;
  state.enabled = !!on;
  return commit();
}

export function resetBg() {
  state = { ...defaults };
  updateBlur();
  return setBgCustomDataUrl(null);
}
