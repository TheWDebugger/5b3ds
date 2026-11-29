// Minimal browser environment for running HTML5b's 5b.js unmodified under QuickJS.
// Natives (__cv*, __readText, ...) are provided by the C host.
(function (g) {
  'use strict';
  g.window = g;
  g.self = g;
  g.devicePixelRatio = g.__dpr || 1;
  g.innerWidth = 960;
  g.innerHeight = 540;

  // ------------------------------------------------------------- console
  const fmt = (a) => a.map((x) => (typeof x === 'string' ? x : (() => { try { return JSON.stringify(x); } catch (e) { return String(x); } })())).join(' ');
  g.console = {
    log: (...a) => __log(fmt(a)), info: (...a) => __log(fmt(a)),
    warn: (...a) => __log('[warn] ' + fmt(a)), error: (...a) => __log('[error] ' + fmt(a)),
    debug: () => {},
  };

  // ------------------------------------------------------------- base64
  const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
  g.btoa = function (s) {
    let o = '';
    for (let i = 0; i < s.length; i += 3) {
      const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
      o += B64[a >> 2] + B64[((a & 3) << 4) | ((b || 0) >> 4)] +
        (i + 1 < s.length ? B64[((b & 15) << 2) | ((c || 0) >> 6)] : '=') +
        (i + 2 < s.length ? B64[c & 63] : '=');
    }
    return o;
  };
  g.atob = function (s) {
    s = String(s).replace(/=+$/, '');
    let o = '', bits = 0, acc = 0;
    for (let i = 0; i < s.length; i++) {
      acc = (acc << 6) | B64.indexOf(s[i]);
      bits += 6;
      if (bits >= 8) { bits -= 8; o += String.fromCharCode((acc >> bits) & 255); }
    }
    return o;
  };

  // ------------------------------------------------------------- time & timers
  g.performance = { now: () => __nowMs() };
  let timers = [], timerSeq = 1, rafs = [], rafSeq = 1;
  const guard = (fn, ...a) => { try { fn(...a); } catch (e) { __log('[callback error] ' + e + '\n' + (e && e.stack || '')); } };
  g.setTimeout = (fn, ms, ...a) => { const id = timerSeq++; timers.push({ id, at: __nowMs() + (+ms || 0), fn, a, iv: 0 }); return id; };
  g.setInterval = (fn, ms, ...a) => { const id = timerSeq++; ms = Math.max(1, +ms || 1); timers.push({ id, at: __nowMs() + ms, fn, a, iv: ms }); return id; };
  g.clearTimeout = g.clearInterval = (id) => { timers = timers.filter((t) => t.id !== id); };
  g.requestAnimationFrame = (fn) => { const id = rafSeq++; rafs.push({ id, fn }); return id; };
  g.cancelAnimationFrame = (id) => { rafs = rafs.filter((r) => r.id !== id); };
  g.__tick = function () {
    const now = __nowMs();
    const due = timers.filter((t) => t.at <= now).sort((x, y) => x.at - y.at);
    for (const t of due) {
      if (t.iv) t.at += t.iv; else timers = timers.filter((x) => x !== t);
      guard(t.fn, ...t.a);
    }
    const q = rafs; rafs = [];
    for (const r of q) guard(r.fn, now);
  };

  // ------------------------------------------------------------- events
  const listeners = {};
  g.addEventListener = (type, fn) => { (listeners[type] = listeners[type] || []).push(fn); };
  g.removeEventListener = (type, fn) => { listeners[type] = (listeners[type] || []).filter((f) => f !== fn); };
  g.dispatchEvent = (ev) => { (listeners[ev.type] || []).slice().forEach((f) => guard(f, ev)); };
  const baseEv = (type, extra) => Object.assign({ type, preventDefault() {}, stopPropagation() {}, target: null }, extra);
  g.__hostPointer = function (type, x, y) {
    const mk = (t) => baseEv(t, { pageX: x, pageY: y, clientX: x, clientY: y, offsetX: x, offsetY: y, button: 0,
      buttons: t === 'pointerdown' ? 1 : 0, pointerType: 'mouse', isPrimary: true });
    if (type === 'pointerdown') g.dispatchEvent(mk('pointermove'));
    g.dispatchEvent(mk(type));
  };
  g.__hostKey = function (type, code) {
    g.dispatchEvent(baseEv(type, { keyCode: code, which: code, key: String.fromCharCode(code), code: '', repeat: false,
      shiftKey: false, ctrlKey: false, altKey: false, metaKey: false }));
  };
  g.__fireOnload = function () { if (typeof g.onload === 'function') guard(g.onload, baseEv('load')); };

  // ------------------------------------------------------------- misc web APIs
  g.location = { hostname: '3ds.local', href: 'http://3ds.local/', search: '', pathname: '/', origin: 'http://3ds.local' };
  g.URLSearchParams = class {
    constructor(s) {
      this.m = {};
      s = String(s || ''); const q = s.indexOf('?'); s = q >= 0 ? s.slice(q + 1) : '';
      s.split('&').forEach((p) => { if (p) { const [k, v = ''] = p.split('='); this.m[decodeURIComponent(k)] = decodeURIComponent(v); } });
    }
    get(k) { return k in this.m ? this.m[k] : null; }
    has(k) { return k in this.m; }
  };
  g.DOMParser = class {
    parseFromString(str) {
      const tag = (String(str).match(/<svg[^>]*>/) || [''])[0];
      const el = { getAttribute: (n) => { const m = tag.match(new RegExp('\\s' + n + '="([^"]*)"')); return m ? m[1] : null; } };
      return { getElementsByTagName: (t) => (t === 'svg' ? [el] : []) };
    }
  };
  g.navigator = {
    userAgent: '5b3ds-host', maxTouchPoints: 0, msMaxTouchPoints: 0,
    clipboard: { readText: () => Promise.resolve(''), writeText: () => Promise.resolve(), write: () => Promise.resolve() },
  };
  g.open = () => null;
  // localStorage: in memory, optionally persisted through __storeLoad/__storeSave (the 3DS app provides them)
  const store = new Map();
  if (typeof __storeLoad === 'function') {
    try { const raw = __storeLoad(); if (raw) for (const [k, v] of Object.entries(JSON.parse(raw))) store.set(k, String(v)); } catch (e) { /* ignore corrupt save */ }
  }
  const persist = () => { if (typeof __storeSave === 'function') { try { __storeSave(JSON.stringify(Object.fromEntries(store))); } catch (e) { /* ignore */ } } };
  g.localStorage = {
    getItem: (k) => (store.has(k) ? store.get(k) : null), setItem: (k, v) => { store.set(k, String(v)); persist(); },
    removeItem: (k) => { store.delete(k); persist(); }, clear: () => { store.clear(); persist(); },
    key: (i) => [...store.keys()][i] ?? null, get length() { return store.size; },
  };
  g.Audio = class {
    constructor(src) { this.src = src; this.loop = false; this.volume = 1; this.paused = true; this.currentTime = 0; }
    play() { this.paused = false; return Promise.resolve(); }
    pause() { this.paused = true; }
    addEventListener() {}
    cloneNode() { return new g.Audio(this.src); }
  };

  // ------------------------------------------------------------- atlas / images
  let manifest = null, atlasIds = [];
  function loadManifest() {
    if (manifest) return manifest;
    const txt = __readText(1, 'manifest.json');
    if (!txt) throw new Error('assets/manifest.json not found (run tools/build_assets.py)');
    manifest = JSON.parse(txt);
    atlasIds = manifest.atlases.map((a) => __cvLoadImage(a.file));
    return manifest;
  }
  // 5b.js createImage() rasterizes every SVG onto a canvas scaleFactor (=3) times its logical size and
  // returns that canvas, so game code sees svg.width === 3 * logicalWidth (and divides by scaleFactor).
  // PNGs are returned as plain Images (natural size). Keep in sync with `const scaleFactor` in 5b.js.
  const SVG_RASTER_SCALE = 3;
  g.Image = class {
    constructor() { this.width = 0; this.height = 0; this.naturalWidth = 0; this.naturalHeight = 0; this.complete = false; this._sp = -1; this.onload = null; this.onerror = null; this._src = ''; }
    get src() { return this._src; }
    set src(v) {
      this._src = v;
      const m = /^data:image\/x-atlas;base64,(.*)$/.exec(v);
      if (!m) { Promise.resolve().then(() => this.onerror && this.onerror(new Error('unsupported image src'))); return; }
      const name = /data-atlas="([^"]*)"/.exec(g.atob(m[1]))[1];
      const a = loadManifest().assets[name];
      if (!a) { Promise.resolve().then(() => this.onerror && this.onerror(new Error('no atlas entry ' + name))); return; }
      const k = a.kind === 'svg' ? SVG_RASTER_SCALE : 1;
      this.width = this.naturalWidth = a.lw * k; this.height = this.naturalHeight = a.lh * k; this.complete = true;
      // native drawImage looks the sprite up by handle; width/height (game units) travel with it
      this._pg = a.atlas;                           // atlas page index (diagnostics only)
      this._sp = __spriteNew(atlasIds[a.atlas], a.x, a.y, a.w, a.h, a.ox, a.oy, a.fw, a.fh, this.width, this.height);
      Promise.resolve().then(() => this.onload && this.onload());
    }
  };

  // ------------------------------------------------------------- canvas 2D
  // The 2D context itself is native (core/cv2d.c); this file only supplies the DOM-ish element around it.
  g.Path2D = class { constructor(d) { this.d = typeof d === 'string' ? d : ''; } };

  class CanvasEl {
    constructor() { this._w = 300; this._h = 150; this._id = __cvNew(300, 150); this.style = {}; this._ctx = null; this._ls = {}; this._attrs = {}; }
    get width() { return this._w; }
    set width(v) { this._w = Math.max(1, v | 0); __cvResize(this._id, this._w, this._h); if (this._ctx) this._ctx.__reset(); }
    get height() { return this._h; }
    set height(v) { this._h = Math.max(1, v | 0); __cvResize(this._id, this._w, this._h); if (this._ctx) this._ctx.__reset(); }
    getContext(t) { if (t !== '2d') return null; return this._ctx || (this._ctx = __cv2dCreate(this._id, this)); }
    getBoundingClientRect() {
      const w = parseFloat(this.style.width) || this._w, h = parseFloat(this.style.height) || this._h;
      return { left: 0, top: 0, right: w, bottom: h, width: w, height: h, x: 0, y: 0 };
    }
    addEventListener(t, fn) { (this._ls[t] = this._ls[t] || []).push(fn); }
    removeEventListener() {}
    getAttribute(n) { return n in this._attrs ? this._attrs[n] : null; }
    setAttribute(n, v) { this._attrs[n] = String(v); }
    removeAttribute(n) { delete this._attrs[n]; }
  }
  g.HTMLCanvasElement = CanvasEl;

  const mainCanvas = new CanvasEl();
  g.document = {
    body: { style: {}, classList: { add() {}, remove() {} } },
    documentElement: { style: {} },
    getElementById: (id) => (id === 'cnv' ? mainCanvas : null),
    createElement: (tag) => { if (tag === 'canvas') return new CanvasEl(); return { style: {}, classList: { add() {}, remove() {} } }; },
    querySelectorAll: () => { const a = []; return a; },
    querySelector: () => null,
    addEventListener() {}, removeEventListener() {},
  };
  g.__screenshot = (path) => __shot(mainCanvas._id, path);

  // ------------------------------------------------------------- fetch (local files + synthetic image bundle)
  const resp = (text) => ({ ok: true, status: 200, text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) });
  g.fetch = function (url, opts) {
    url = String(url);
    if (/^https?:/.test(url)) return Promise.reject(new TypeError('network unavailable in host: ' + url));
    if (url === 'data/images6.json') {
      // Same keys as the real bundle; values are tiny stand-ins pointing at atlas sprites.
      const m = loadManifest(), out = {};
      for (const [name, a] of Object.entries(m.assets)) {
        const vb = a.vb ? a.vb.join(' ') : '0 0 ' + a.lw + ' ' + a.lh;
        out[name] = 'data:image/x-atlas;base64,' + g.btoa('<svg viewBox="' + vb + '" data-atlas="' + name + '"/>');
      }
      return Promise.resolve(resp(JSON.stringify(out)));
    }
    const txt = __readText(0, url);
    if (txt === undefined) return Promise.resolve({ ok: false, status: 404, text: () => Promise.resolve(''), json: () => Promise.reject(new Error('404 ' + url)) });
    return Promise.resolve(resp(txt));
  };
})(globalThis);
