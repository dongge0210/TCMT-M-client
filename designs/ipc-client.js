// TCMT IPC Client — motion data comes from the LOCAL TCMT-M motion HTTP
// server (127.0.0.1:9876). Enable it with `"motion_http": { "enabled": true }`
// in system_monitor.json — there is no CLI flag. tcmt-server (8080)
// is a separate backend for other things and is not needed by this page.

const BASE = 'http://127.0.0.1:8080';           // tcmt-server (other features)
const MOTION_BASE = 'http://127.0.0.1:9876';    // local TCMT-M motion HTTP server
let deviceId = null;
let deviceToken = null;

// fetch with a hard timeout so a dead/silent peer cannot stall polling forever
async function fetchWithTimeout(url, options = {}, timeoutMs = 1500) {
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    return await fetch(url, { ...options, signal: ctrl.signal });
  } finally {
    clearTimeout(timer);
  }
}

/**
 * Register this client as a device on tcmt-server.
 * Must be called before any polling client can fetch data.
 * @param {string} name - Friendly device name
 * @returns {Promise<{id: string, token: string}>}
 */
export async function registerDevice(name) {
  const res = await fetch(BASE + '/api/register', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ name: name || 'Browser Client', os: navigator.platform, model: 'Web' })
  });
  const d = await res.json();
  deviceId = d.id;
  deviceToken = d.token;
  return d;
}

/* ── Motion Client ─────────────────────────────── */
export class MotionClient {
  constructor() {
    this._cb = null;
    this._statusCb = null;
    this._timer = null;
    this._online = null;
    this.lastOkAt = 0;
  }
  onData(fn) { this._cb = fn; }
  // Called only on transitions: true when a poll succeeds, false when it fails.
  onStatus(fn) { this._statusCb = fn; }
  _setOnline(online) {
    if (this._online === online) return;
    this._online = online;
    if (this._statusCb) this._statusCb(online);
  }
  start(intervalMs = 200) {
    this.stop();
    const tick = async () => {
      try {
        const res = await fetchWithTimeout(MOTION_BASE + '/sensors/motion');
        if (res.ok) {
          const d = await res.json();
          this.lastOkAt = performance.now();
          if (this._cb) this._cb(d);
          this._setOnline(true);
        } else {
          this._setOnline(false);
        }
      } catch (_) {
        this._setOnline(false);
      }
      // Schedule the next poll only after this one settles, so a slow or
      // hanging response cannot pile up overlapping requests.
      if (this._timer) this._timer = setTimeout(tick, intervalMs);
    };
    this._timer = setTimeout(tick, 0);
  }
  stop() {
    if (!this._timer) return;
    clearTimeout(this._timer);
    this._timer = null;
  }
}

/* ── System Client ─────────────────────────────── */
export class SystemClient {
  constructor() { this._cb = null; }
  onData(fn) { this._cb = fn; }
  async poll() {
    if (!deviceId) return;
    try {
      const res = await fetch(BASE + '/api/devices/' + deviceId + '/latest');
      if (res.ok && this._cb) this._cb(await res.json());
    } catch (_) {}
  }
}

/* ── Temperature Client ────────────────────────── */
export class TemperatureClient {
  constructor() { this._cb = null; }
  onData(fn) { this._cb = fn; }
  async poll() {
    if (!deviceId) return;
    try {
      const res = await fetch(BASE + '/api/devices/' + deviceId + '/temperatures');
      if (res.ok && this._cb) this._cb(await res.json());
    } catch (_) {}
  }
}

/* ── Connection monitor ────────────────────────── */
export async function connectionState() {
  try {
    const res = await fetchWithTimeout(MOTION_BASE + '/system/ping', {}, 1000);
    if (res.ok) {
      const d = await res.json();
      return 'connected · ' + (d.status === 'ok' || d.status === true ? 'ok' : '?');
    }
    return 'disconnected';
  } catch (_) { return 'disconnected'; }
}

/* ── Data ingest (for TCMT-M agents) ──────────── */
export async function ingestData(data) {
  if (!deviceToken) return false;
  const payload = { ...data, token: deviceToken };
  const res = await fetch(BASE + '/api/ingest', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload)
  });
  return res.ok;
}
