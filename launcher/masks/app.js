// Mask creator: an editor for the 256 x 256 textures Army of Two: The 40th Day
// reads from <game>\CustomLogos (preset_logo_* = face masks, shoulderpad_* =
// multiplayer shoulder armor). The design is drawn in texture space, multiplied
// by a shading map averaged from the game's own presets (rim, eye holes,
// scratches) and written over a preset slot with its thumbnail.
'use strict';

const N = 256;              // texture size
const $ = id => document.getElementById(id);
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const uid = () => Math.random().toString(36).slice(2, 10);

const PALETTE = ['#f2efe9', '#bdb7ae', '#77726b', '#3b3834', '#111111', '#7d1712', '#c62b1d', '#e3742f', '#e8b923', '#f4e27a',
  '#2f4a22', '#5d7c2f', '#8f9a5b', '#1f3550', '#3f78b5', '#7fc3e8', '#4b2c5e', '#a04a8e', '#5b3a22', '#a8794b'];

// ---------------------------------------------------------------- document

const TARGETS = {
  mask: { bg: '#c9c4ba', file: 'mask' },
  shoulder: { bg: '#4a5a3a', file: 'shoulderpad' },
};

function newDoc(target) {
  return { target, bg: TARGETS[target].bg, bgFill: true, wear: 85, layers: [] };
}

let docs = { mask: newDoc('mask'), shoulder: newDoc('shoulder') };
let target = 'mask';
let selId = null;
const hist = { mask: { undo: [], redo: [] }, shoulder: { undo: [], redo: [] } };
const doc = () => docs[target];
const sel = () => doc().layers.find(l => l.id === selId) || null;

try {
  const saved = JSON.parse(localStorage.getItem('ao40-maskcreator') || 'null');
  if (saved && saved.docs) {
    for (const t of Object.keys(TARGETS)) if (saved.docs[t]) docs[t] = Object.assign(newDoc(t), saved.docs[t]);
    if (TARGETS[saved.target]) target = saved.target;
  }
} catch { /* private window or bad data: start empty */ }

let saveTimer = 0;
function autosave() {
  clearTimeout(saveTimer);
  saveTimer = setTimeout(() => {
    try { localStorage.setItem('ao40-maskcreator', JSON.stringify({ docs, target })); } catch { /* quota: ignore */ }
  }, 300);
}

// Every finished change goes through commit(): one undo step, autosave, redraw.
let lastSnap = { mask: JSON.stringify(docs.mask), shoulder: JSON.stringify(docs.shoulder) };
function commit() {
  const s = JSON.stringify(doc());
  if (s === lastSnap[target]) { render(); return; }
  hist[target].undo.push(lastSnap[target]);
  if (hist[target].undo.length > 100) hist[target].undo.shift();
  hist[target].redo.length = 0;
  lastSnap[target] = s;
  autosave();
  refreshAll();
}
function undo(redo = false) {
  const h = hist[target], from = redo ? h.redo : h.undo, to = redo ? h.undo : h.redo;
  if (!from.length) return;
  to.push(lastSnap[target]);
  lastSnap[target] = from.pop();
  docs[target] = JSON.parse(lastSnap[target]);
  if (!sel()) selId = null;
  autosave();
  refreshAll();
}

// ---------------------------------------------------------------- templates
// A template is what the design is laid over: base colour (RGBA, used outside
// the silhouette and as the "no fill" background), shade (multiplier, 1 = no
// change) and sil (0..1, where the design shows). All N x N.

const templates = { mask: null, shoulder: null };
const averaged = { mask: null, shoulder: null };   // the average while a slot is the base
const scaled = new Map();   // `${target}:${size}` -> resampled template

function fallbackTemplate(t) {
  const c = new OffscreenCanvas(N, N), g = c.getContext('2d', { willReadFrequently: true });
  const silPath = new Path2D();
  if (t === 'mask') {
    silPath.moveTo(128, 7);
    silPath.bezierCurveTo(196, 7, 246, 50, 249, 120);
    silPath.bezierCurveTo(251, 160, 246, 185, 232, 200);
    silPath.bezierCurveTo(205, 225, 175, 238, 128, 239);
    silPath.bezierCurveTo(81, 238, 51, 225, 24, 200);
    silPath.bezierCurveTo(10, 185, 5, 160, 7, 120);
    silPath.bezierCurveTo(10, 50, 60, 7, 128, 7);
  } else {
    silPath.roundRect(34, 30, 188, 192, [28, 28, 60, 60]);
  }
  g.fillStyle = '#000'; g.fillRect(0, 0, N, N);
  g.fillStyle = '#fff'; g.fill(silPath);
  const silData = g.getImageData(0, 0, N, N).data;

  // Shade: darker towards the rim, eye holes and brow cuts for the mask.
  g.fillStyle = '#808080'; g.fillRect(0, 0, N, N);
  const rad = g.createRadialGradient(128, 118, 40, 128, 128, 140);
  rad.addColorStop(0, 'rgba(255,255,255,.18)'); rad.addColorStop(1, 'rgba(0,0,0,.35)');
  g.fillStyle = rad; g.fillRect(0, 0, N, N);
  g.lineWidth = 6; g.strokeStyle = 'rgba(0,0,0,.45)'; g.stroke(silPath);
  if (t === 'mask') {
    g.fillStyle = '#000';
    for (const x of [102, 152]) { g.beginPath(); g.ellipse(x, 134, 13, 9, 0, 0, Math.PI * 2); g.fill(); }
    g.strokeStyle = 'rgba(0,0,0,.5)'; g.lineWidth = 3;
    g.beginPath(); g.moveTo(88, 68); g.quadraticCurveTo(105, 62, 118, 66); g.lineTo(122, 104); g.stroke();
    g.beginPath(); g.moveTo(168, 68); g.quadraticCurveTo(151, 62, 138, 66); g.lineTo(134, 104); g.stroke();
  }
  const shData = g.getImageData(0, 0, N, N).data;

  const base = new Uint8ClampedArray(N * N * 4), shade = new Float32Array(N * N), sil = new Float32Array(N * N);
  for (let i = 0; i < N * N; i++) {
    sil[i] = silData[i * 4] / 255;
    shade[i] = shData[i * 4] / 128;
    const v = sil[i] ? 90 : (t === 'mask' ? 12 : 40);
    base[i * 4] = v; base[i * 4 + 1] = v * 0.95; base[i * 4 + 2] = v * 0.9; base[i * 4 + 3] = 255;
  }
  return { base, shade, sil, source: 'fallback' };
}

// Average of the game's presets: their common structure (rim, eye holes,
// bolts, scratches) stays, the individual designs wash out.
function templateFromImages(images, t) {
  const sum = new Float32Array(N * N * 4);
  const c = new OffscreenCanvas(N, N), g = c.getContext('2d', { willReadFrequently: true });
  for (const im of images) {
    g.clearRect(0, 0, N, N); g.drawImage(im, 0, 0, N, N);
    const d = g.getImageData(0, 0, N, N).data;
    for (let i = 0; i < d.length; i++) sum[i] += d[i];
  }
  const n = images.length, base = new Uint8ClampedArray(N * N * 4), lum = new Float32Array(N * N);
  for (let i = 0; i < N * N; i++) {
    for (let k = 0; k < 4; k++) base[i * 4 + k] = sum[i * 4 + k] / n;
    lum[i] = (0.299 * base[i * 4] + 0.587 * base[i * 4 + 1] + 0.114 * base[i * 4 + 2]);
  }
  const sil = silhouette(lum, t);
  // shade = brightness relative to the median inside the silhouette
  const inside = [];
  for (let i = 0; i < N * N; i++) if (sil[i] > 0.5) inside.push(lum[i]);
  inside.sort((a, b) => a - b);
  const med = inside[inside.length >> 1] || 128;
  const shade = new Float32Array(N * N);
  for (let i = 0; i < N * N; i++) shade[i] = clamp(lum[i] / med, 0, 1.8);
  return { base, shade, sil, source: 'game' };
}

// The design area: the bright region around the centre of the averaged
// image (blurred, thresholded, flood filled, holes filled, edge smoothed).
// The thresholds fit the game's presets: the mask's lower rim is dark (26
// still takes it), the shoulder pad's leather border is darker than 45.
function silhouette(lum, t) {
  const blur = boxBlur(lum, 2, 1), thr = t === 'mask' ? 26 : 45;
  const on = new Uint8Array(N * N);
  for (let i = 0; i < N * N; i++) on[i] = blur[i] > thr ? 1 : 0;
  const reach = flood(on, [120 * N + 128], 1);
  // fill holes: everything the outside cannot reach belongs to the shape
  const out = new Uint8Array(N * N);
  for (let i = 0; i < N * N; i++) out[i] = reach[i] ? 0 : 1;
  const seeds = [];
  for (let i = 0; i < N; i++) seeds.push(i, (N - 1) * N + i, i * N, i * N + N - 1);
  const outside = flood(out, seeds, 1);
  const hard = new Float32Array(N * N);
  for (let i = 0; i < N * N; i++) hard[i] = outside[i] ? 0 : 1;
  // smooth the outline (an odd preset leaves bumps), then a soft 2 px edge
  const smooth = boxBlur(hard, t === 'mask' ? 4 : 6, 2);
  for (let i = 0; i < N * N; i++) hard[i] = smooth[i] > 0.5 ? 1 : 0;
  const soft = boxBlur(hard, 1, 1);
  for (let i = 0; i < N * N; i++) soft[i] = clamp((soft[i] - 0.3) * 2.5, 0, 1);
  return soft;
}

function flood(mask, seeds, want) {
  const seen = new Uint8Array(N * N), stack = [];
  for (const s of seeds) if (mask[s] === want && !seen[s]) { seen[s] = 1; stack.push(s); }
  while (stack.length) {
    const i = stack.pop(), x = i % N, y = (i / N) | 0;
    for (const j of [x > 0 ? i - 1 : -1, x < N - 1 ? i + 1 : -1, y > 0 ? i - N : -1, y < N - 1 ? i + N : -1]) {
      if (j >= 0 && !seen[j] && mask[j] === want) { seen[j] = 1; stack.push(j); }
    }
  }
  return seen;
}

function boxBlur(src, r, passes) {
  let a = Float32Array.from(src), b = new Float32Array(N * N);
  for (let p = 0; p < passes; p++) {
    for (let y = 0; y < N; y++) for (let x = 0; x < N; x++) {
      let s = 0, c = 0;
      for (let k = -r; k <= r; k++) { const xx = x + k; if (xx >= 0 && xx < N) { s += a[y * N + xx]; c++; } }
      b[y * N + x] = s / c;
    }
    for (let y = 0; y < N; y++) for (let x = 0; x < N; x++) {
      let s = 0, c = 0;
      for (let k = -r; k <= r; k++) { const yy = y + k; if (yy >= 0 && yy < N) { s += b[yy * N + x]; c++; } }
      a[y * N + x] = s / c;
    }
  }
  return a;
}

// One texture as the base: its own colours show where the fill is off.
function templateFromSingle(img, t, avg) {
  const c = new OffscreenCanvas(N, N), g = c.getContext('2d', { willReadFrequently: true });
  g.drawImage(img, 0, 0, N, N);
  const base = new Uint8ClampedArray(g.getImageData(0, 0, N, N).data);
  return { base, shade: avg.shade, sil: avg.sil, source: 'slot' };
}

function tpl() {
  if (!templates[target]) templates[target] = fallbackTemplate(target);
  return templates[target];
}
function setTemplate(t, tp) { templates[t] = tp; for (const k of [...scaled.keys()]) if (k.startsWith(t + ':')) scaled.delete(k); }

// The template resampled to the view size (bilinear through a canvas).
function scaledTpl(size) {
  const key = target + ':' + size;
  if (scaled.has(key)) return scaled.get(key);
  const T = tpl();
  if (size === N) { scaled.set(key, T); return T; }
  const up = (src, toByte) => {
    const c = new OffscreenCanvas(N, N), g = c.getContext('2d');
    const id = new ImageData(N, N);
    for (let i = 0; i < N * N; i++) {
      if (toByte) { const v = toByte(src[i]); id.data[i * 4] = id.data[i * 4 + 1] = id.data[i * 4 + 2] = v; id.data[i * 4 + 3] = 255; }
      else for (let k = 0; k < 4; k++) id.data[i * 4 + k] = src[i * 4 + k];
    }
    g.putImageData(id, 0, 0);
    const c2 = new OffscreenCanvas(size, size), g2 = c2.getContext('2d', { willReadFrequently: true });
    g2.imageSmoothingQuality = 'high';
    g2.drawImage(c, 0, 0, size, size);
    return g2.getImageData(0, 0, size, size).data;
  };
  const baseD = up(T.base), shD = up(T.shade, v => clamp(v * 128, 0, 255)), silD = up(T.sil, v => v * 255);
  const shade = new Float32Array(size * size), sil = new Float32Array(size * size);
  for (let i = 0; i < size * size; i++) { shade[i] = shD[i * 4] / 128; sil[i] = silD[i * 4] / 255; }
  const s = { base: baseD, shade, sil };
  scaled.set(key, s);
  return s;
}

// ---------------------------------------------------------------- drawing

const images = new Map();   // layer.img (data URL) -> HTMLImageElement
function imageFor(src) {
  if (!images.has(src)) {
    const im = new Image();
    im.onload = () => { refreshAll(); };
    im.src = src;
    images.set(src, im);
  }
  return images.get(src);
}

const TEXT_PX = 40;
const measureCtx = new OffscreenCanvas(4, 4).getContext('2d');
function layerBox(L) {
  if (L.type === 'text') {
    measureCtx.font = `${TEXT_PX}px ${L.font}`;
    const lines = String(L.text || ' ').split('\n');
    const w = Math.max(...lines.map(s => measureCtx.measureText(s).width), 10);
    return { w, h: lines.length * TEXT_PX * 1.1 };
  }
  if (L.type === 'image') {
    const im = imageFor(L.img);
    const iw = im.naturalWidth || 100, ih = im.naturalHeight || 100, k = 100 / Math.max(iw, ih);
    return { w: iw * k, h: ih * k };
  }
  return { w: 100, h: 100 };
}

function applyTransform(g, L) {
  g.translate(L.x, L.y);
  g.rotate(L.rot * Math.PI / 180);
  g.scale(L.sx * (L.flipX ? -1 : 1), L.sy * (L.flipY ? -1 : 1));
}

function drawLayer(g, L) {
  if (!L.visible) return;
  g.save();
  applyTransform(g, L);
  g.globalAlpha = L.opacity / 100;
  const sw = L.strokeW > 0 ? L.strokeW * 2 / ((Math.abs(L.sx) + Math.abs(L.sy)) / 2) : 0;
  g.lineJoin = 'round'; g.lineWidth = sw; g.strokeStyle = L.stroke; g.fillStyle = L.color;
  if (L.type === 'shape') {
    g.translate(-50, -50);
    const p = SHAPES.path(L.shape);
    if (sw) g.stroke(p);
    g.fill(p, SHAPES.rule(L.shape));
  } else if (L.type === 'text') {
    g.font = `${TEXT_PX}px ${L.font}`;
    g.textAlign = 'center'; g.textBaseline = 'middle';
    const lines = String(L.text || '').split('\n'), lh = TEXT_PX * 1.1;
    lines.forEach((s, i) => {
      const y = (i - (lines.length - 1) / 2) * lh;
      if (sw) g.strokeText(s, 0, y);
      g.fillText(s, 0, y);
    });
  } else if (L.type === 'image') {
    const im = imageFor(L.img), b = layerBox(L);
    if (im.complete && im.naturalWidth) g.drawImage(im, -b.w / 2, -b.h / 2, b.w, b.h);
  }
  g.restore();
}

// The finished texture at `size` px: layers over the fill, both multiplied by
// the shade, inside the silhouette; the template's base outside it.
function composite(size, D) {
  const T = scaledTpl(size), d = doc(), w = d.wear / 100;
  const out = new ImageData(size, size), o = out.data, b = T.base;
  const bg = hex(d.bg);
  for (let i = 0, n = size * size; i < n; i++) {
    const j = i * 4, s = T.sil[i], f = 1 + (T.shade[i] - 1) * w;
    let r = b[j], gg = b[j + 1], bb = b[j + 2];
    if (s > 0) {
      let fr, fg, fb;
      if (d.bgFill) { fr = bg[0] * f; fg = bg[1] * f; fb = bg[2] * f; } else { fr = r; fg = gg; fb = bb; }
      const a = D[j + 3] / 255;
      if (a > 0) {
        fr += (D[j] * f - fr) * a; fg += (D[j + 1] * f - fg) * a; fb += (D[j + 2] * f - fb) * a;
      }
      r += (fr - r) * s; gg += (fg - gg) * s; bb += (fb - bb) * s;
    }
    o[j] = r; o[j + 1] = gg; o[j + 2] = bb; o[j + 3] = 255;
  }
  return out;
}

function hex(c) { const v = parseInt(c.slice(1), 16); return [v >> 16 & 255, v >> 8 & 255, v & 255]; }

function designData(size) {
  const c = new OffscreenCanvas(size, size), g = c.getContext('2d', { willReadFrequently: true });
  g.scale(size / N, size / N);
  for (const L of doc().layers) drawLayer(g, L);
  return g.getImageData(0, 0, size, size).data;
}

function renderTexture(size = N) {
  const c = new OffscreenCanvas(size, size);
  c.getContext('2d').putImageData(composite(size, designData(size)), 0, 0);
  return c;
}

// ---------------------------------------------------------------- view

const view = $('view'), overlay = $('overlay'), wrap = $('wrap');
let viewSize = 512, cssSize = 512;

function resizeView() {
  cssSize = wrap.clientWidth;
  const dpr = window.devicePixelRatio || 1;
  viewSize = clamp(Math.round(cssSize * dpr), 128, 1024);
  for (const c of [view, overlay]) { c.width = viewSize; c.height = viewSize; }
  render();
}
new ResizeObserver(resizeView).observe(wrap);

let raf = 0;
function render() {
  if (raf) return;
  raf = requestAnimationFrame(() => {
    raf = 0;
    view.getContext('2d').putImageData(composite(viewSize, designData(viewSize)), 0, 0);
    drawOverlay();
    updatePreview();
  });
}

// The 3D preview gets the finished texture and, per template, what to cut
// away: everything outside the silhouette and the mask's eye holes.
let has3d = false, cutFor = null;
function updatePreview() {
  if (!has3d) return;
  const T = tpl();
  if (cutFor !== T) {
    const cut = new Uint8Array(N * N);
    for (let i = 0; i < N * N; i++) cut[i] = T.sil[i] > 0.5 && !(target === 'mask' && T.shade[i] < 0.4) ? 255 : 0;
    Preview3D.setKind(target);
    Preview3D.setCut(cut, N);
    cutFor = T;
  }
  $('hint3d').textContent = target !== 'mask' ? translate('Approximate shoulder pad model.')
    : Preview3D.hasMaskMesh() ? translate('In-game mask model.')
    : translate('Approximate mask model.');
  Preview3D.setTexture(renderTexture(N));
}

let guideCanvas = null, guideFor = null;
function guide() {
  if (guideFor === tpl()) return guideCanvas;
  const T = tpl(), id = new ImageData(N, N);
  const edge = (i, f) => { const x = i % N, y = (i / N) | 0; return [[1, 0], [-1, 0], [0, 1], [0, -1]].some(([dx, dy]) => { const xx = x + dx, yy = y + dy; return xx >= 0 && yy >= 0 && xx < N && yy < N && !f(yy * N + xx); }); };
  const inS = i => T.sil[i] > 0.5;
  const hole = i => T.sil[i] > 0.5 && T.shade[i] < 0.45;
  for (let i = 0; i < N * N; i++) {
    if (inS(i) && edge(i, inS)) { id.data.set([227, 116, 47, 230], i * 4); }
    else if (hole(i)) { id.data.set([0, 0, 0, ((i % N) + ((i / N) | 0)) % 4 < 2 ? 150 : 60], i * 4); }
  }
  guideCanvas = new OffscreenCanvas(N, N);
  guideCanvas.getContext('2d').putImageData(id, 0, 0);
  guideFor = T;
  return guideCanvas;
}

function handlesOf(L) {
  const b = layerBox(L), m = new DOMMatrix();
  m.translateSelf(L.x, L.y).rotateSelf(L.rot).scaleSelf(L.sx * (L.flipX ? -1 : 1), L.sy * (L.flipY ? -1 : 1));
  const pt = (x, y) => { const p = m.transformPoint({ x, y }); return { x: p.x, y: p.y }; };
  const hw = b.w / 2, hh = b.h / 2;
  const corners = [pt(-hw, -hh), pt(hw, -hh), pt(hw, hh), pt(-hw, hh)];
  const sides = [pt(0, -hh), pt(hw, 0), pt(0, hh), pt(-hw, 0)];
  // rotation knob: above the top edge in screen terms, 18 css px out
  const a = L.rot * Math.PI / 180, top = pt(0, (L.flipY ? 1 : -1) * hh), off = 18 * N / cssSize;
  const knob = { x: top.x + Math.sin(a) * off, y: top.y - Math.cos(a) * off };
  return { corners, sides, top, knob, box: b };
}

function drawOverlay() {
  const g = overlay.getContext('2d'), k = viewSize / N;
  g.setTransform(1, 0, 0, 1, 0, 0);
  g.clearRect(0, 0, viewSize, viewSize);
  g.imageSmoothingEnabled = false;
  if ($('showGuide').checked) g.drawImage(guide(), 0, 0, viewSize, viewSize);
  const L = sel();
  if (!L) return;
  const h = handlesOf(L), px = viewSize / cssSize;
  g.setTransform(k, 0, 0, k, 0, 0);
  g.lineWidth = 1.2 * px / k;
  g.strokeStyle = '#fff'; g.setLineDash([4 * px / k, 3 * px / k]);
  g.beginPath(); h.corners.forEach((p, i) => i ? g.lineTo(p.x, p.y) : g.moveTo(p.x, p.y)); g.closePath(); g.stroke();
  g.setLineDash([]);
  g.beginPath(); g.moveTo(h.top.x, h.top.y); g.lineTo(h.knob.x, h.knob.y); g.stroke();
  const r = 4.5 * px / k;
  const dot = (p, fill) => { g.beginPath(); g.arc(p.x, p.y, r, 0, Math.PI * 2); g.fillStyle = fill; g.fill(); g.strokeStyle = '#000'; g.stroke(); };
  h.corners.forEach(p => dot(p, '#fff'));
  h.sides.forEach(p => dot(p, '#bbb'));
  dot(h.knob, '#e3742f');
}

// ---------------------------------------------------------------- pointer editing

function toDoc(e) {
  const r = overlay.getBoundingClientRect();
  return { x: (e.clientX - r.left) * N / r.width, y: (e.clientY - r.top) * N / r.height };
}
function toLocal(L, p) {
  const m = new DOMMatrix().translateSelf(L.x, L.y).rotateSelf(L.rot).scaleSelf(L.sx * (L.flipX ? -1 : 1), L.sy * (L.flipY ? -1 : 1)).inverse();
  const q = m.transformPoint(p);
  return { x: q.x, y: q.y };
}
function hit(p) {
  const ls = doc().layers;
  for (let i = ls.length - 1; i >= 0; i--) {
    const L = ls[i];
    if (!L.visible) continue;
    const q = toLocal(L, p), b = layerBox(L);
    if (Math.abs(q.x) <= b.w / 2 && Math.abs(q.y) <= b.h / 2) return L;
  }
  return null;
}

let drag = null;
overlay.addEventListener('pointerdown', e => {
  const p = toDoc(e), L = sel(), grab = 8 * N / cssSize;
  const near = (a) => Math.hypot(a.x - p.x, a.y - p.y) <= grab;
  if (L) {
    const h = handlesOf(L);
    if (near(h.knob)) drag = { mode: 'rot', L };
    else {
      const ci = h.corners.findIndex(near), si = h.sides.findIndex(near);
      if (ci >= 0) drag = { mode: 'corner', L, start: p, sx: L.sx, sy: L.sy };
      else if (si >= 0) drag = { mode: si % 2 ? 'sideX' : 'sideY', L };
    }
  }
  if (!drag) {
    const H = hit(p);
    selId = H ? H.id : null;
    if (H) drag = { mode: 'move', L: H, dx: p.x - H.x, dy: p.y - H.y };
    refreshPanels();
  }
  if (drag) overlay.setPointerCapture(e.pointerId);
  render();
});
overlay.addEventListener('pointermove', e => {
  const p = toDoc(e);
  if (!drag) {
    const L = sel();
    let cur = hit(p) ? 'move' : 'default';
    if (L) {
      const h = handlesOf(L), grab = 8 * N / cssSize, near = a => Math.hypot(a.x - p.x, a.y - p.y) <= grab;
      if (near(h.knob)) cur = 'grab';
      else if (h.corners.some(near)) cur = 'nwse-resize';
      else if (h.sides.some(near)) cur = 'ew-resize';
    }
    overlay.style.cursor = cur;
    return;
  }
  const L = drag.L, b = layerBox(L);
  if (drag.mode === 'move') { L.x = p.x - drag.dx; L.y = p.y - drag.dy; }
  else if (drag.mode === 'rot') {
    let a = Math.atan2(p.y - L.y, p.x - L.x) * 180 / Math.PI + 90;
    if (L.flipY) a += 180;
    if (e.shiftKey) a = Math.round(a / 15) * 15;
    L.rot = ((a % 360) + 540) % 360 - 180;
  } else if (drag.mode === 'corner') {
    if (e.shiftKey) {
      const q = toLocal(L, p);
      L.sx = Math.max(0.02, Math.abs(q.x * L.sx) / (b.w / 2));
      L.sy = Math.max(0.02, Math.abs(q.y * L.sy) / (b.h / 2));
    } else {
      const k = Math.hypot(p.x - L.x, p.y - L.y) / Math.max(1e-3, Math.hypot(drag.start.x - L.x, drag.start.y - L.y));
      L.sx = Math.max(0.02, drag.sx * k); L.sy = Math.max(0.02, drag.sy * k);
    }
  } else if (drag.mode === 'sideX') {
    L.sx = Math.max(0.02, Math.abs(toLocal(L, p).x * L.sx) / (b.w / 2));
  } else if (drag.mode === 'sideY') {
    L.sy = Math.max(0.02, Math.abs(toLocal(L, p).y * L.sy) / (b.h / 2));
  }
  render();
});
const endDrag = () => { if (drag) { drag = null; commit(); } };
overlay.addEventListener('pointerup', endDrag);
overlay.addEventListener('pointercancel', endDrag);

// ---------------------------------------------------------------- layers

function baseLayer(type, extra) {
  const n = doc().layers.length;
  return Object.assign({
    id: uid(), type, x: 128, y: 120, sx: 0.8, sy: 0.8, rot: 0, flipX: false, flipY: false,
    color: n % 2 ? '#111111' : '#c62b1d', opacity: 100, stroke: '#000000', strokeW: 0, visible: true,
  }, extra);
}
function addLayer(L) { doc().layers.push(L); selId = L.id; commit(); }

function layerName(L) {
  if (L.type === 'shape') return (SHAPES.list.find(s => s.key === L.shape) || {}).name || L.shape;
  if (L.type === 'text') return '«' + String(L.text).replace(/\n/g, ' ') + '»';
  return translate('Image');
}

function thumb(L, size) {
  const c = document.createElement('canvas');
  c.width = c.height = size;
  const g = c.getContext('2d'), b = layerBox(L);
  const k = (size * 0.8) / Math.max(b.w * L.sx, b.h * L.sy, 1);
  g.translate(size / 2, size / 2); g.scale(k, k); g.translate(-L.x, -L.y);
  drawLayer(g, Object.assign({}, L, { visible: true, opacity: 100 }));
  return c;
}

function refreshLayers() {
  const ul = $('layers');
  ul.innerHTML = '';
  const ls = doc().layers;
  if (!ls.length) {
    const empty = document.createElement('li');
    empty.className = 'empty';
    empty.textContent = translate('No layers yet. Add a shape on the left.');
    ul.append(empty);
    return;
  }
  for (let i = ls.length - 1; i >= 0; i--) {
    const L = ls[i], li = document.createElement('li');
    if (L.id === selId) li.className = 'sel';
    li.append(thumb(L, 56));
    const nm = document.createElement('span'); nm.className = 'nm'; nm.textContent = layerName(L);
    const eye = document.createElement('button'); eye.textContent = L.visible ? '👁' : '–'; eye.title = translate('Show / Hide');
    eye.onclick = ev => { ev.stopPropagation(); L.visible = !L.visible; commit(); };
    li.append(nm, eye);
    li.onclick = () => { selId = L.id; refreshAll(); };
    ul.append(li);
  }
}

function refreshProps() {
  const L = sel(), dis = !L;
  for (const id of ['pColor', 'pOpacity', 'pStroke', 'pStrokeW', 'pText']) $(id).disabled = dis;
  for (const b of $('swatches').children) b.disabled = dis;
  for (const id of ['tFlipH', 'tFlipV', 'tRotL', 'tRotR', 'tUp', 'tDown', 'tCenter', 'tMirror', 'tDup', 'tDel']) $(id).disabled = dis;
  $('rowText').hidden = !L || L.type !== 'text';
  if (L) {
    $('pColor').value = L.color; $('pOpacity').value = L.opacity; $('oOpacity').value = L.opacity + '%';
    $('pStroke').value = L.stroke; $('pStrokeW').value = L.strokeW; $('oStrokeW').value = L.strokeW;
    if (L.type === 'text' && document.activeElement !== $('pText')) $('pText').value = L.text;
    $('pColor').disabled = L.type === 'image';
  }
  const d = doc();
  $('bgColor').value = d.bg; $('wear').value = d.wear; $('oWear').value = d.wear + '%';
  $('tUndo').disabled = !hist[target].undo.length; $('tRedo').disabled = !hist[target].redo.length;
}

function refreshPanels() { refreshLayers(); refreshProps(); }
function refreshAll() { refreshPanels(); render(); }

// ---------------------------------------------------------------- controls

function buildLibrary() {
  const lib = $('lib');
  for (const s of SHAPES.list) {
    const b = document.createElement('button'), c = document.createElement('canvas');
    c.width = c.height = 96;
    const g = c.getContext('2d');
    g.scale(0.84, 0.84); g.translate(9, 9);
    g.fillStyle = '#d8d2c8';
    g.fill(SHAPES.path(s.key), s.rule);
    b.title = s.name; b.setAttribute('aria-label', s.name);
    b.append(c);
    b.onclick = () => addLayer(baseLayer('shape', { shape: s.key }));
    lib.append(b);
  }
}

function buildSwatches(el, onPick) {
  for (const c of PALETTE) {
    const b = document.createElement('button');
    b.style.background = c; b.title = c; b.setAttribute('aria-label', c);
    b.onclick = () => onPick(c);
    el.append(b);
  }
}

function bindProps() {
  const live = (id, f) => { $(id).addEventListener('input', () => { const L = sel(); if (L) { f(L, $(id).value); refreshProps(); render(); } }); $(id).addEventListener('change', commit); };
  live('pColor', (L, v) => { L.color = v; });
  live('pOpacity', (L, v) => { L.opacity = +v; });
  live('pStroke', (L, v) => { L.stroke = v; if (!L.strokeW) L.strokeW = 2; });
  live('pStrokeW', (L, v) => { L.strokeW = +v; });
  live('pText', (L, v) => { L.text = v; });
  buildSwatches($('swatches'), c => { const L = sel(); if (L) { L.color = c; commit(); } });
  buildSwatches($('bgSwatches'), c => { doc().bg = c; doc().bgFill = true; commit(); });
  $('bgColor').addEventListener('input', () => { doc().bg = $('bgColor').value; doc().bgFill = true; render(); });
  $('bgColor').addEventListener('change', commit);
  $('wear').addEventListener('input', () => { doc().wear = +$('wear').value; $('oWear').value = doc().wear + '%'; render(); });
  $('wear').addEventListener('change', commit);
  $('showGuide').addEventListener('change', render);
}

function act(fn) { const L = sel(); if (!L) return; fn(L); commit(); }
function move(dir) {
  const ls = doc().layers, i = ls.findIndex(l => l.id === selId), j = i + dir;
  if (i < 0 || j < 0 || j >= ls.length) return;
  [ls[i], ls[j]] = [ls[j], ls[i]];
  commit();
}
function duplicate(mirror) {
  const L = sel(); if (!L) return;
  const C = Object.assign(JSON.parse(JSON.stringify(L)), { id: uid() });
  if (mirror) { C.x = N - L.x; C.flipX = !L.flipX; C.rot = -L.rot; } else { C.x += 8; C.y += 8; }
  const ls = doc().layers;
  ls.splice(ls.indexOf(L) + 1, 0, C);
  selId = C.id;
  commit();
}
function del() {
  const ls = doc().layers, i = ls.findIndex(l => l.id === selId);
  if (i < 0) return;
  ls.splice(i, 1);
  selId = null;
  commit();
}

function bindToolbar() {
  $('tUndo').onclick = () => undo();
  $('tRedo').onclick = () => undo(true);
  $('tFlipH').onclick = () => act(L => { L.flipX = !L.flipX; });
  $('tFlipV').onclick = () => act(L => { L.flipY = !L.flipY; });
  $('tRotL').onclick = () => act(L => { L.rot = ((L.rot - 15 + 540) % 360) - 180; });
  $('tRotR').onclick = () => act(L => { L.rot = ((L.rot + 15 + 540) % 360) - 180; });
  $('tUp').onclick = () => move(1);
  $('tDown').onclick = () => move(-1);
  $('tCenter').onclick = () => act(L => { L.x = 128; });
  $('tMirror').onclick = () => duplicate(true);
  $('tDup').onclick = () => duplicate(false);
  $('tDel').onclick = del;

  document.addEventListener('keydown', e => {
    const tag = (e.target.tagName || '').toLowerCase();
    if (tag === 'input' && e.target.type === 'text' || tag === 'textarea' || tag === 'select') return;
    const ctrl = e.ctrlKey || e.metaKey;
    if (ctrl && e.key.toLowerCase() === 'z') { e.preventDefault(); undo(e.shiftKey); return; }
    if (ctrl && e.key.toLowerCase() === 'y') { e.preventDefault(); undo(true); return; }
    if (ctrl && e.key.toLowerCase() === 'd') { e.preventDefault(); duplicate(false); return; }
    const L = sel(); if (!L) return;
    const step = e.shiftKey ? 10 : 1;
    const moves = { ArrowLeft: [-step, 0], ArrowRight: [step, 0], ArrowUp: [0, -step], ArrowDown: [0, step] };
    if (moves[e.key]) { e.preventDefault(); L.x += moves[e.key][0]; L.y += moves[e.key][1]; render(); clearTimeout(bindToolbar.t); bindToolbar.t = setTimeout(commit, 400); }
    else if (e.key === 'Delete' || e.key === 'Backspace') { e.preventDefault(); del(); }
    else if (e.key === 'Escape') { selId = null; refreshAll(); }
  });
}

function bindAdders() {
  for (const b of document.querySelectorAll('.tabs button')) {
    b.onclick = () => {
      for (const x of document.querySelectorAll('.tabs button')) {
        x.classList.toggle('on', x === b);
        x.setAttribute('aria-pressed', x === b);
      }
      for (const p of document.querySelectorAll('.tabpane')) p.classList.toggle('on', p.id === 'tab-' + b.dataset.tab);
    };
  }
  $('btnAddText').onclick = () => {
    const text = $('newText').value || 'TEXT';
    addLayer(baseLayer('text', { text, font: $('newFont').value, sx: 1, sy: 1, color: '#111111' }));
  };
  $('btnAddImage').onclick = () => $('fileImage').click();
  $('fileImage').onchange = async () => {
    const f = $('fileImage').files[0]; $('fileImage').value = '';
    if (!f) return;
    // Downscale big pictures: the texture is 256 px, the project stays small.
    const bmp = await createImageBitmap(f);
    const k = Math.min(1, 512 / Math.max(bmp.width, bmp.height));
    const c = document.createElement('canvas');
    c.width = Math.round(bmp.width * k); c.height = Math.round(bmp.height * k);
    c.getContext('2d').drawImage(bmp, 0, 0, c.width, c.height);
    addLayer(baseLayer('image', { img: c.toDataURL('image/png'), sx: 1, sy: 1, color: '#ffffff' }));
  };

  for (const b of document.querySelectorAll('.target button')) {
    b.onclick = () => setTarget(b.dataset.target);
  }
  $('btnNew').onclick = () => {
    if (doc().layers.length && !confirm(translate('Delete all layers and start over?'))) return;
    const keep = doc();
    docs[target] = newDoc(target);
    docs[target].wear = keep.wear;
    if (averaged[target]) { setTemplate(target, averaged[target]); averaged[target] = null; guideFor = null; }
    selId = null;
    commit();
  };
  $('btnSaveJson').onclick = () => download(new Blob([JSON.stringify(doc(), null, 1)], { type: 'application/json' }), `${TARGETS[target].file}_design.json`);
  $('btnOpen').onclick = () => $('fileJson').click();
  $('fileJson').onchange = async () => {
    const f = $('fileJson').files[0]; $('fileJson').value = '';
    if (!f) return;
    try {
      const d = JSON.parse(await f.text());
      if (!d || !Array.isArray(d.layers)) throw new Error(translate('This file is not a valid project'));
      const t = TARGETS[d.target] ? d.target : target;
      docs[t] = Object.assign(newDoc(t), d, { target: t });
      setTarget(t);
      selId = null;
      commit();
    } catch (err) { status(translate('Could not open project: {0}', err.message), 'err'); }
  };
  $('btnPng').onclick = async () => {
    const tex = renderTexture(N);
    const blob = await encodePng(tex, target === 'mask' ? 2 : 6);
    download(blob, `${TARGETS[target].file}_custom.png`);
  };
}

function setTarget(t) {
  target = t;
  selId = null;
  for (const b of document.querySelectorAll('.target button')) {
    const active = b.dataset.target === t;
    b.classList.toggle('on', active);
    b.setAttribute('aria-pressed', active);
  }
  refreshSlots();
  autosave();
  refreshAll();
}

function download(blob, name) {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob); a.download = name;
  document.body.append(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 2000);
}

// ---------------------------------------------------------------- PNG

const CRC = (() => { const t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; } return t; })();
function crc32(bytes) { let c = 0xffffffff; for (const b of bytes) c = CRC[(c ^ b) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; }

// The game's own files are 8-bit RGB (type 2: masks) or RGBA (type 6:
// shoulder pads, thumbnails); write the same kind the slot had.
async function encodePng(canvas, colorType) {
  const w = canvas.width, h = canvas.height;
  const px = canvas.getContext('2d').getImageData(0, 0, w, h).data;
  if (typeof CompressionStream === 'undefined') return canvas.convertToBlob({ type: 'image/png' });
  const ch = colorType === 6 ? 4 : 3, row = w * ch + 1, raw = new Uint8Array(row * h);
  for (let y = 0; y < h; y++) {
    raw[y * row] = 0;
    for (let x = 0; x < w; x++) for (let k = 0; k < ch; k++) raw[y * row + 1 + x * ch + k] = px[(y * w + x) * 4 + k];
  }
  const z = new Uint8Array(await new Response(new Blob([raw]).stream().pipeThrough(new CompressionStream('deflate'))).arrayBuffer());
  const chunk = (type, data) => {
    const out = new Uint8Array(12 + data.length), dv = new DataView(out.buffer);
    dv.setUint32(0, data.length);
    out.set([...type].map(c => c.charCodeAt(0)), 4);
    out.set(data, 8);
    dv.setUint32(8 + data.length, crc32(out.subarray(4, 8 + data.length)));
    return out;
  };
  const ihdr = new Uint8Array(13), dv = new DataView(ihdr.buffer);
  dv.setUint32(0, w); dv.setUint32(4, h); ihdr.set([8, colorType, 0, 0, 0], 8);
  return new Blob([new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', z), chunk('IEND', new Uint8Array())], { type: 'image/png' });
}

function thumbnailOf(tex) {
  const half = new OffscreenCanvas(128, 128), hg = half.getContext('2d');
  hg.imageSmoothingQuality = 'high'; hg.drawImage(tex, 0, 0, 128, 128);
  const t = new OffscreenCanvas(64, 64), g = t.getContext('2d');
  g.imageSmoothingQuality = 'high'; g.drawImage(half, 0, 0, 64, 64);
  return t;
}

async function sha1Hex(bytes) {
  if (!crypto.subtle) return null;
  const h = new Uint8Array(await crypto.subtle.digest('SHA-1', bytes));
  return [...h].map(b => b.toString(16).padStart(2, '0')).join('');
}

// ---------------------------------------------------------------- game folder
// The launcher supplies the assets folder of the selected installation.
// Two ways to save:
// - Custom masks (assets\CustomMasks\custom_mask_N.png + _thumb, N = 1..5):
//   the Masks menu's five custom slots. The port serves the folder as EA's
//   locker (port\src\mask_locker.cpp); X in the menu loads them again.
// - Over a preset (AO3Game / AO3MPGame \CustomLogos): the original goes to
//   CustomLogos\_mask_creator_backup first, and Xbox360TOC.txt gets the new
//   size (and SHA-1 where the TOC has one) for the file. The shoulder pads
//   only have this way.

const BACKUP = '_mask_creator_backup';
let sets = [];          // slot sets found in the folder
let slotSel = null;     // { set, slot }

async function sub(dir, name) { try { return await dir.getDirectoryHandle(name); } catch { return null; } }
async function fileIn(dir, name) { try { return await dir.getFileHandle(name); } catch { return null; } }

async function findGames(root) {
  const games = [];
  for (const g of ['AO3Game', 'AO3MPGame']) {
    if (root.name.toLowerCase() === g.toLowerCase()) games.push({ name: g, dir: root });
    else { const d = await sub(root, g); if (d) games.push({ name: g, dir: d }); }
  }
  if (!games.length && root.name.toLowerCase() === 'customlogos') games.push({ name: null, dir: null, logos: root });
  return games;
}

async function scanFolder(root) {
  sets = [];
  if (await sub(root, 'AO3Game')) {
    const logos = await root.getDirectoryHandle('CustomMasks', { create: true });
    const slots = [1, 2, 3, 4, 5].map(n => ({ id: n, file: `custom_mask_${n}.png`, thumb: `custom_mask_${n}_thumb.png`, label: String(n) }));
    sets.push({ kind: 'mask', custom: true, label: translate('Custom Masks'), logos, slots });
  }
  for (const game of await findGames(root)) {
    const logos = game.logos || await sub(game.dir, 'CustomLogos');
    if (!logos) continue;
    const toc = game.dir ? await fileIn(game.dir, 'Xbox360TOC.txt') : null;
    const backup = await logos.getDirectoryHandle(BACKUP, { create: false }).catch(() => null);
    const names = [];
    for await (const [name, h] of logos.entries()) if (h.kind === 'file') names.push(name);
    const mk = (kind, re, thumb, label) => {
      const slots = names.map(n => n.match(re)).filter(Boolean).map(m => ({
        id: m[1], file: m[0], thumb: thumb(m[1]),
        label: /^\d+$/.test(m[1]) ? String(+m[1]) : m[1][0].toUpperCase() + m[1].slice(1),
      })).filter(s => names.includes(s.thumb)).sort((a, b) => a.file.localeCompare(b.file));
      if (slots.length) sets.push({ kind, label, game: game.name, logos, toc, backup, slots });
    };
    const mp = game.name === 'AO3MPGame';
    mk('mask', /^preset_logo_(\w+)\.png$/i, id => `preset_thumbnail_${id}.png`, mp ? translate('Multiplayer') : translate('Campaign'));
    mk('shoulder', /^shoulderpad_(\d+)\.png$/i, id => `shoulderpad_thumbnail_${id}.png`, translate('Multiplayer'));
  }
  if (!sets.length) throw new Error(translate('No mask or shoulder pad sets were found in the assets folder. Check the game installation in the launcher.'));
  await buildTemplates();
  refreshSlots();
}

async function readOriginal(set, file) {
  const b = set.backup && await fileIn(set.backup, file);
  const h = b || await fileIn(set.logos, file);
  return h ? h.getFile() : null;
}

async function buildTemplates() {
  for (const kind of Object.keys(TARGETS)) {
    const files = [];
    for (const s of sets.filter(x => x.kind === kind && !x.custom)) for (const sl of s.slots) files.push(readOriginal(s, sl.file));
    const imgs = [];
    for (const f of await Promise.all(files)) if (f) { try { imgs.push(await createImageBitmap(f)); } catch { /* not a png */ } }
    if (imgs.length >= 3) { setTemplate(kind, templateFromImages(imgs, kind)); averaged[kind] = null; }
  }
  guideFor = null;
  render();
}

function refreshSlots() {
  const mine = sets.filter(s => s.kind === target);
  $('slotsBox').hidden = !mine.length;
  if (!mine.length) return;
  const ss = $('slotSet'), prev = ss.value;
  ss.innerHTML = '';
  mine.forEach((s, i) => { const o = document.createElement('option'); o.value = i; o.textContent = s.label; ss.append(o); });
  if (prev && +prev < mine.length) ss.value = prev;
  showSlots();
}

const currentSet = () => sets.filter(s => s.kind === target)[+$('slotSet').value || 0];

async function showSlots() {
  const set = currentSet();
  const box = $('slots');
  box.innerHTML = '';
  if (slotSel && slotSel.set !== set) slotSel = null;
  for (const sl of set.slots) {
    const b = document.createElement('button');
    b.title = sl.file;
    const img = document.createElement('img');
    const f = await fileIn(set.logos, sl.thumb);
    sl.exists = !!(await fileIn(set.logos, sl.file));
    if (f) img.src = URL.createObjectURL(await f.getFile());
    img.alt = sl.label;
    const num = document.createElement('span'); num.className = 'num'; num.textContent = sl.label;
    if (f) b.append(img); else { const e = document.createElement('span'); e.className = 'emptyslot'; e.textContent = translate('Empty'); b.append(e); }
    b.append(num);
    // custom: there is something to take back (a backup over a preset, a file in a custom slot)
    sl.custom = set.custom ? sl.exists : !!(set.backup && await fileIn(set.backup, sl.file));
    if (sl.custom && !set.custom) { const bd = document.createElement('span'); bd.className = 'badge'; bd.textContent = translate('Custom'); b.append(bd); }
    if (slotSel && slotSel.slot === sl) b.classList.add('on');
    b.onclick = () => { slotSel = { set, slot: sl }; for (const x of box.children) x.classList.toggle('on', x === b); slotButtons(); };
    box.append(b);
  }
  slotButtons();
}
$('slotSet').onchange = () => { slotSel = null; showSlots(); };

function slotButtons() {
  $('btnInstall').disabled = !slotSel;
  $('btnLoadSlot').disabled = !(slotSel && slotSel.slot.exists);
  $('btnRestore').disabled = !(slotSel && slotSel.slot.custom);
  $('btnRestore').textContent = currentSet()?.custom ? translate('Clear Slot') : translate('Restore Original');
}

async function writeFile(dir, name, blob) {
  const h = await dir.getFileHandle(name, { create: true });
  const w = await h.createWritable();
  await w.write(blob);
  await w.close();
}

async function backupOnce(set, file) {
  if (!set.backup) set.backup = await set.logos.getDirectoryHandle(BACKUP, { create: true });
  if (await fileIn(set.backup, file)) return;
  const src = await fileIn(set.logos, file);
  if (src) await writeFile(set.backup, file, await src.getFile());
}

// Size (and hash) of `file` in the game's Xbox360TOC.txt. Lines look like
// "106954 0 85380 ..\AO3Game\CustomLogos\preset_logo_001.png <sha1 or 0>".
async function updateToc(set, entries) {
  if (!set.toc) return 0;
  const text = await (await set.toc.getFile()).text();
  let changed = 0;
  const lines = text.split('\n').map(line => {
    const m = line.match(/^(\d+)( \d+ \d+ )(\S+)( (\S+))?(\r?)$/);
    if (!m) return line;
    const name = m[3].split('\\').pop().toLowerCase();
    const e = entries.find(x => x.file.toLowerCase() === name && m[3].toLowerCase().includes('\\customlogos\\'));
    if (!e) return line;
    changed++;
    const hash = m[5] === undefined ? '' : ' ' + (m[5] === '0' || !e.sha ? m[5] : e.sha);
    return `${e.size}${m[2]}${m[3]}${hash}${m[6]}`;
  });
  if (changed) {
    const w = await set.toc.createWritable();
    await w.write(lines.join('\n'));
    await w.close();
  }
  return changed;
}

async function install() {
  const { set, slot } = slotSel;
  status(translate('Saving…'));
  if (set.custom) {
    const tex = renderTexture(N);
    await writeFile(set.logos, slot.file, await encodePng(tex, 2));
    await writeFile(set.logos, slot.thumb, await encodePng(thumbnailOf(tex), 6));
    await showSlots();
    status(translate('Saved to slot {0}. In the game, open Masks, press X (Refresh custom masks), and select slot {0} in the bottom row.', slot.label), 'ok');
    return;
  }
  const logoType = await pngColorType(set, slot.file, target === 'mask' ? 2 : 6);
  const thumbType = await pngColorType(set, slot.thumb, 6);
  const tex = renderTexture(N);
  const logo = await encodePng(tex, logoType), th = await encodePng(thumbnailOf(tex), thumbType);
  await backupOnce(set, slot.file);
  await backupOnce(set, slot.thumb);
  await writeFile(set.logos, slot.file, logo);
  await writeFile(set.logos, slot.thumb, th);
  const entries = [];
  for (const [file, blob] of [[slot.file, logo], [slot.thumb, th]]) {
    const bytes = new Uint8Array(await blob.arrayBuffer());
    entries.push({ file, size: bytes.length, sha: await sha1Hex(bytes) });
  }
  const n = await updateToc(set, entries);
  await showSlots();
  status(n ? translate('Saved {0} and updated the TOC. Restart the game and select this preset.', slot.file)
    : translate('Saved {0}. Restart the game and select this preset.', slot.file), 'ok');
}

async function restore() {
  const { set, slot } = slotSel;
  if (set.custom) {
    for (const file of [slot.file, slot.thumb]) await set.logos.removeEntry(file).catch(() => {});
    await showSlots();
    status(translate('Cleared slot {0}.', slot.label), 'ok');
    return;
  }
  const entries = [];
  for (const file of [slot.file, slot.thumb]) {
    const b = set.backup && await fileIn(set.backup, file);
    if (!b) continue;
    const f = await b.getFile();
    await writeFile(set.logos, file, f);
    const bytes = new Uint8Array(await f.arrayBuffer());
    entries.push({ file, size: bytes.length, sha: await sha1Hex(bytes) });
    await set.backup.removeEntry(file);
  }
  await updateToc(set, entries);
  await showSlots();
  status(translate('Restored the original {0}.', slot.file), 'ok');
}

async function pngColorType(set, file, dflt) {
  const f = await readOriginal(set, file);
  if (!f) return dflt;
  const b = new Uint8Array(await f.slice(0, 26).arrayBuffer());
  return b[25] === 2 || b[25] === 6 ? b[25] : dflt;
}

async function loadSlotAsBase() {
  const { set, slot } = slotSel;
  const f = await (await fileIn(set.logos, slot.file)).getFile();
  const img = await createImageBitmap(f);
  if (tpl().source !== 'slot') averaged[target] = tpl();
  setTemplate(target, templateFromSingle(img, target, averaged[target]));
  doc().bgFill = false;
  doc().wear = 0;
  guideFor = null;
  commit();
  status(translate('Using {0} as the base. Changing the base color will turn the fill back on.', slot.file));
}

function status(msg, kind = '') { const s = $('status'); s.textContent = msg; s.className = kind; }

function bindGame() {
  $('btnInstall').onclick = () => install().catch(e => status(translate('Could not write to disk: {0}', e.message), 'err'));
  $('btnRestore').onclick = () => restore().catch(e => status(translate('Could not write to disk: {0}', e.message), 'err'));
  $('btnLoadSlot').onclick = () => loadSlotAsBase().catch(e => status(translate('Error: {0}', e.message), 'err'));

  const host = window.chrome?.webview;
  if (!host) {
    status(translate('Open the editor from the launcher to save masks to the game.'), 'err');
    return;
  }

  host.addEventListener('message', async event => {
    if (event.data?.type !== 'game-folder') return;
    try {
      const folder = event.additionalObjects[0];
      if (await folder.queryPermission({ mode: 'readwrite' }) !== 'granted') {
        throw new Error(translate('Write access was denied'));
      }
      Preview3D.setMaskMesh(event.data.maskMesh);
      await scanFolder(folder);
      status(translate('Game folder connected.'), 'ok');
    } catch (error) {
      status(translate('Could not connect to the game folder: {0}', error.message), 'err');
    }
  });
  host.postMessage('ready');
}

// ---------------------------------------------------------------- start

has3d = Preview3D.init($('view3d'));
$('preview3d').hidden = !has3d;
buildLibrary();
bindProps();
bindToolbar();
bindAdders();
bindGame();
setTarget(target);
