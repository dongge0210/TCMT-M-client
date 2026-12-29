// TCMT Device Attitude 3D — MacBook Air M2 model
// Data source: tcmt-server via IPC MotionClient
import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { MotionClient } from './ipc-client.js?v=14-gpu-friendly';

// Keyboard state (must be before render loop)
let keys = {};
let dirty = true;
let motionDirty = false;

/* ── Scene ──────────────────────────────────────────────────── */
const scene = new THREE.Scene();
scene.background = new THREE.Color(0x2a2a3a);

const camera = new THREE.PerspectiveCamera(42, innerWidth / innerHeight, 0.5, 60);
camera.position.set(4.7, 2.1, -5.4);

const renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: 'high-performance' });
renderer.setSize(innerWidth, innerHeight);
renderer.setPixelRatio(Math.min(devicePixelRatio, 1.25));
renderer.shadowMap.enabled = true;
renderer.toneMapping = THREE.ACESFilmicToneMapping;
renderer.toneMappingExposure = 1.1;
renderer.shadowMap.type = THREE.PCFSoftShadowMap;
document.body.appendChild(renderer.domElement);

// Procedural studio environment so the anodized aluminium picks up real reflections
{
  const c = document.createElement('canvas');
  c.width = 512; c.height = 256;
  const ctx = c.getContext('2d');
  const g = ctx.createLinearGradient(0, 0, 0, 256);
  g.addColorStop(0.00, '#1a2334');
  g.addColorStop(0.35, '#50617f');
  g.addColorStop(0.52, '#aebbd3');
  g.addColorStop(0.62, '#485368');
  g.addColorStop(1.00, '#10131b');
  ctx.fillStyle = g; ctx.fillRect(0, 0, 512, 256);
  const glow = (x, y, r, color) => {
    const rg = ctx.createRadialGradient(x, y, 0, x, y, r);
    rg.addColorStop(0, color); rg.addColorStop(1, 'rgba(0,0,0,0)');
    ctx.fillStyle = rg; ctx.fillRect(x - r, y - r, r * 2, r * 2);
  };
  glow(110, 70, 95, 'rgba(255,245,230,0.95)');
  glow(400, 55, 75, 'rgba(170,205,255,0.85)');
  glow(260, 205, 130, 'rgba(90,120,200,0.28)');
  glow(40, 200, 85, 'rgba(160,110,220,0.22)');
  const envTex = new THREE.CanvasTexture(c);
  envTex.mapping = THREE.EquirectangularReflectionMapping;
  envTex.colorSpace = THREE.SRGBColorSpace;
  const pmrem = new THREE.PMREMGenerator(renderer);
  const envRT = pmrem.fromEquirectangular(envTex);
  scene.environment = envRT.texture;
  if ('environmentIntensity' in scene) scene.environmentIntensity = 1.1;
  envTex.dispose();
  pmrem.dispose();
}

const controls = new OrbitControls(camera, renderer.domElement);
controls.enableDamping = true;
controls.dampingFactor = 0.15;
controls.touches = { ONE: THREE.TOUCH.ROTATE, TWO: THREE.TOUCH.DOLLY_PAN };
// Left-click orbit (default), trackpad pinch-zoom + two-finger pan
controls.target.set(0, 0.06, 0);
controls.zoomSpeed = 8.0;
controls.rotateSpeed = 1.0;
controls.panSpeed = 1.2;
controls.minDistance = 1.5;
controls.maxDistance = 15;
controls.update();

/* ── Lighting ───────────────────────────────────────────────── */
scene.add(new THREE.AmbientLight(0x6a7590, 1.9));
const sun = new THREE.DirectionalLight(0xffffff, 3.2);
sun.position.set(2.5, 9, 1.5);
sun.castShadow = true;
sun.shadow.mapSize.set(1024, 1024);
sun.shadow.camera.near = 0.5;  sun.shadow.camera.far = 40;
sun.shadow.camera.left = -8;   sun.shadow.camera.right = 8;
sun.shadow.camera.top = 8;     sun.shadow.camera.bottom = -2;
sun.shadow.bias = -0.0002;
if ('radius' in sun.shadow) sun.shadow.radius = 4;
scene.add(sun);
const fillFront = new THREE.DirectionalLight(0x4a5f8a, 1.3);
fillFront.position.set(-3, 2, -2);
scene.add(fillFront);
const fillBack = new THREE.DirectionalLight(0x8899cc, 0.7);
fillBack.position.set(0, 1, -5);
scene.add(fillBack);

/* ── Materials (MacBook Air M2 — Midnight) ─────────────────── */
const ALU = new THREE.MeshStandardMaterial({ color: 0x39414f, roughness: 0.34, metalness: 0.88 });
const ALU_D = new THREE.MeshStandardMaterial({ color: 0x2a303d, roughness: 0.4, metalness: 0.86 });
const ALU_L = new THREE.MeshStandardMaterial({ color: 0x3f4858, roughness: 0.32, metalness: 0.90 });
const BLACK = new THREE.MeshStandardMaterial({ color: 0x111216, roughness: 0.45, metalness: 0.05 });
const RUBBER = new THREE.MeshStandardMaterial({ color: 0x111216, roughness: 0.95, metalness: 0 });
const HINGE = new THREE.MeshStandardMaterial({ color: 0x343a47, roughness: 0.32, metalness: 0.9 });
const KEY = new THREE.MeshStandardMaterial({ color: 0x15161a, roughness: 0.55, metalness: 0.05 });
const WELL = new THREE.MeshStandardMaterial({ color: 0x08090b, roughness: 0.55, metalness: 0.2 });
const GRILLE = new THREE.MeshStandardMaterial({ color: 0x0a0b0e, roughness: 0.9, metalness: 0.1 });
const LOGO = new THREE.MeshStandardMaterial({ color: 0x7f8794, roughness: 0.12, metalness: 1.0 });
const SCREEN = new THREE.MeshStandardMaterial({ color: 0x05070c, roughness: 0.08, metalness: 0.55 });
const PORT = new THREE.MeshStandardMaterial({ color: 0x060608, roughness: 0.5, metalness: 0.2 });
// MagSafe plug LED — kept dim until a charging state is wired in
const CHARGE_LED = new THREE.MeshStandardMaterial({ color: 0x0d1410, roughness: 0.3, emissive: 0x00ff66, emissiveIntensity: 0.15 });

/* ── Geometry helpers ───────────────────────────────────────── */
function roundedRectShape(w, h, r) {
  const s = new THREE.Shape();
  s.moveTo(-w / 2 + r, -h / 2);
  s.lineTo(w / 2 - r, -h / 2);   s.quadraticCurveTo(w / 2, -h / 2, w / 2, -h / 2 + r);
  s.lineTo(w / 2, h / 2 - r);    s.quadraticCurveTo(w / 2, h / 2, w / 2 - r, h / 2);
  s.lineTo(-w / 2 + r, h / 2);   s.quadraticCurveTo(-w / 2, h / 2, -w / 2, h / 2 - r);
  s.lineTo(-w / 2, -h / 2 + r);  s.quadraticCurveTo(-w / 2, -h / 2, -w / 2 + r, -h / 2);
  return s;
}

// Flat rounded slab with exact outer dimensions (w along X, h along Z, thickness along Y).
// The slab sits from y = 0 to y = thickness.
function flatSlab(w, h, thickness, radius, mat, bevel = 0.01, shadow = true) {
  const b = Math.min(bevel, thickness / 2 - 0.0005, w / 4, h / 4);
  const shape = roundedRectShape(w - 2 * b, h - 2 * b, Math.max(0.001, radius - b));
  const geo = new THREE.ExtrudeGeometry(shape, {
    depth: Math.max(0.0005, thickness - 2 * b),
    bevelEnabled: true, bevelThickness: b, bevelSize: b, bevelSegments: 3,
  });
  geo.rotateX(-Math.PI / 2);
  geo.translate(0, b, 0);
  const mesh = new THREE.Mesh(geo, mat);
  mesh.castShadow = shadow;
  mesh.receiveShadow = shadow;
  return mesh;
}

/* ── Keyboard texture (keycaps + legends drawn on a canvas) ─── */
function makeKeyboardTexture() {
  const W = 2048, H = 760;
  const c = document.createElement('canvas');
  c.width = W; c.height = H;
  const ctx = c.getContext('2d');
  const FONT = '"SF Pro Display","SF Pro Text",-apple-system,"Helvetica Neue",Arial,sans-serif';

  const rr = (x, y, w, h, r) => {
    r = Math.min(r, w / 2, h / 2);
    ctx.beginPath();
    ctx.moveTo(x + r, y);
    ctx.lineTo(x + w - r, y); ctx.quadraticCurveTo(x + w, y, x + w, y + r);
    ctx.lineTo(x + w, y + h - r); ctx.quadraticCurveTo(x + w, y + h, x + w - r, y + h);
    ctx.lineTo(x + r, y + h); ctx.quadraticCurveTo(x, y + h, x, y + h - r);
    ctx.lineTo(x, y + r); ctx.quadraticCurveTo(x, y, x + r, y);
    ctx.closePath();
  };

  // well background
  const bg = ctx.createLinearGradient(0, 0, 0, H);
  bg.addColorStop(0, '#0b0c10'); bg.addColorStop(1, '#050608');
  ctx.fillStyle = bg; ctx.fillRect(0, 0, W, H);

  const padX = 18, padY = 14, gap = 11;
  const rowH = (H - padY * 2 - gap * 5) / 6;

  function fillKey(x, y, w, h) {
    ctx.save();
    // soft drop shadow
    ctx.shadowColor = 'rgba(0,0,0,0.55)';
    ctx.shadowBlur = 8; ctx.shadowOffsetY = 3;
    rr(x, y, w, h, Math.min(11, h * 0.2));
    const g = ctx.createLinearGradient(0, y, 0, y + h);
    g.addColorStop(0, '#2d3039');
    g.addColorStop(0.45, '#22242c');
    g.addColorStop(1, '#15171d');
    ctx.fillStyle = g; ctx.fill();
    ctx.restore();
    rr(x + 0.75, y + 0.75, w - 1.5, h - 1.5, Math.min(10, h * 0.18));
    ctx.strokeStyle = 'rgba(255,255,255,0.07)'; ctx.lineWidth = 1.5; ctx.stroke();
    // top inner highlight
    ctx.beginPath();
    ctx.moveTo(x + 8, y + 3.5); ctx.lineTo(x + w - 8, y + 3.5);
    ctx.strokeStyle = 'rgba(255,255,255,0.05)'; ctx.lineWidth = 1.5; ctx.stroke();
  }

  function drawTriangle(cx, cy, dir, size) {
    ctx.beginPath();
    if (dir === 'left')  { ctx.moveTo(cx - size, cy); ctx.lineTo(cx + size * 0.8, cy - size); ctx.lineTo(cx + size * 0.8, cy + size); }
    if (dir === 'right') { ctx.moveTo(cx + size, cy); ctx.lineTo(cx - size * 0.8, cy - size); ctx.lineTo(cx - size * 0.8, cy + size); }
    if (dir === 'up')    { ctx.moveTo(cx, cy - size); ctx.lineTo(cx - size, cy + size * 0.8); ctx.lineTo(cx + size, cy + size * 0.8); }
    if (dir === 'down')  { ctx.moveTo(cx, cy + size); ctx.lineTo(cx - size, cy - size * 0.8); ctx.lineTo(cx + size, cy - size * 0.8); }
    ctx.closePath(); ctx.fill();
  }

  function drawFnIcon(kind, cx, cy, s) {
    ctx.save();
    ctx.strokeStyle = '#eff1f6'; ctx.fillStyle = '#eff1f6';
    ctx.lineWidth = 3; ctx.lineCap = 'round'; ctx.lineJoin = 'round';
    const sun = (r, rays) => {
      ctx.beginPath(); ctx.arc(cx, cy, r, 0, Math.PI * 2); ctx.stroke();
      for (let i = 0; i < 8; i++) {
        const a = i * Math.PI / 4;
        ctx.beginPath();
        ctx.moveTo(cx + Math.cos(a) * (r + 4), cy + Math.sin(a) * (r + 4));
        ctx.lineTo(cx + Math.cos(a) * (r + 4 + rays), cy + Math.sin(a) * (r + 4 + rays));
        ctx.stroke();
      }
    };
    const speaker = () => {
      ctx.beginPath();
      ctx.moveTo(cx - s * 0.9, cy - s * 0.22);
      ctx.lineTo(cx - s * 0.45, cy - s * 0.22);
      ctx.lineTo(cx + s * 0.05, cy - s * 0.62);
      ctx.lineTo(cx + s * 0.05, cy + s * 0.62);
      ctx.lineTo(cx - s * 0.45, cy + s * 0.22);
      ctx.lineTo(cx - s * 0.9, cy + s * 0.22);
      ctx.closePath(); ctx.fill();
    };
    const tri = (x, y, dx) => {
      ctx.beginPath();
      ctx.moveTo(x, y - s * 0.42); ctx.lineTo(x + dx, y); ctx.lineTo(x, y + s * 0.42);
      ctx.closePath(); ctx.fill();
    };
    switch (kind) {
      case 'bright-down': sun(s * 0.34, s * 0.18); break;
      case 'bright-up':
        sun(s * 0.38, s * 0.20); break;
      case 'mission': {
        ctx.strokeRect(cx - s * 0.85, cy - s * 0.55, s * 0.72, s * 0.72);
        ctx.strokeRect(cx - s * 0.30, cy - s * 0.35, s * 0.72, s * 0.72);
        ctx.strokeRect(cx + s * 0.20, cy - s * 0.15, s * 0.62, s * 0.62);
        break;
      }
      case 'search':
        ctx.beginPath(); ctx.arc(cx - s * 0.15, cy - s * 0.15, s * 0.48, 0, Math.PI * 2); ctx.stroke();
        ctx.beginPath(); ctx.moveTo(cx + s * 0.2, cy + s * 0.2); ctx.lineTo(cx + s * 0.75, cy + s * 0.75); ctx.stroke();
        break;
      case 'mic':
        ctx.beginPath(); ctx.roundRect(cx - s * 0.22, cy - s * 0.78, s * 0.44, s * 0.86, s * 0.22); ctx.fill();
        ctx.beginPath(); ctx.arc(cx, cy - s * 0.25, s * 0.52, 0.15 * Math.PI, 0.85 * Math.PI); ctx.stroke();
        ctx.beginPath(); ctx.moveTo(cx, cy + s * 0.55); ctx.lineTo(cx, cy + s * 0.82); ctx.stroke();
        break;
      case 'moon':
        ctx.beginPath(); ctx.arc(cx, cy, s * 0.6, 0.35 * Math.PI, 1.55 * Math.PI); ctx.stroke();
        ctx.beginPath(); ctx.arc(cx + s * 0.28, cy - s * 0.12, s * 0.5, 1.1 * Math.PI, 0.55 * Math.PI); ctx.stroke();
        break;
      case 'rewind':
        tri(cx - s * 0.15, cy, s * 0.48); tri(cx + s * 0.35, cy, s * 0.48); break;
      case 'playpause':
        tri(cx - s * 0.25, cy, s * 0.46);
        ctx.fillRect(cx + s * 0.25, cy - s * 0.40, s * 0.18, s * 0.80);
        ctx.fillRect(cx + s * 0.52, cy - s * 0.40, s * 0.18, s * 0.80);
        break;
      case 'forward':
        tri(cx - s * 0.45, cy, s * 0.48); tri(cx + s * 0.05, cy, s * 0.48); break;
      case 'mute':
        speaker();
        ctx.beginPath(); ctx.moveTo(cx + s * 0.32, cy - s * 0.38); ctx.lineTo(cx + s * 0.95, cy + s * 0.38);
        ctx.moveTo(cx + s * 0.95, cy - s * 0.38); ctx.lineTo(cx + s * 0.32, cy + s * 0.38); ctx.stroke();
        break;
      case 'vol-down':
        speaker();
        ctx.beginPath(); ctx.arc(cx + s * 0.25, cy, s * 0.45, -0.35 * Math.PI, 0.35 * Math.PI); ctx.stroke();
        break;
      case 'vol-up':
        speaker();
        ctx.beginPath(); ctx.arc(cx + s * 0.25, cy, s * 0.40, -0.35 * Math.PI, 0.35 * Math.PI); ctx.stroke();
        ctx.beginPath(); ctx.arc(cx + s * 0.25, cy, s * 0.72, -0.35 * Math.PI, 0.35 * Math.PI); ctx.stroke();
        break;
    }
    ctx.restore();
  }

  function drawLegend(x, y, w, h, item) {
    ctx.save();
    ctx.fillStyle = item.modifier ? 'rgba(232,234,241,0.94)' : '#f7f8fa';
    ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
    if (item.kind === 'touchid') {
      const cx = x + w * 0.5, cy = y + h * 0.5, r = Math.min(w, h) * 0.22;
      ctx.strokeStyle = 'rgba(205,208,216,0.8)'; ctx.lineWidth = 3;
      ctx.beginPath(); ctx.arc(cx, cy, r, 0, Math.PI * 2); ctx.stroke();
      ctx.beginPath(); ctx.arc(cx, cy, r * 0.58, 0, Math.PI * 2);
      ctx.strokeStyle = 'rgba(205,208,216,0.42)'; ctx.lineWidth = 2; ctx.stroke();
    } else if (item.icon) {
      ctx.fillStyle = '#eff1f6';
      drawFnIcon(item.icon, x + w * 0.5, y + h * 0.40, h * 0.22);
      ctx.font = `500 ${Math.round(h * 0.185)}px ${FONT}`;
      ctx.fillStyle = 'rgba(205,208,216,0.7)';
      ctx.fillText(item.label, x + w * 0.5, y + h * 0.78);
    } else if (item.arrow) {
      ctx.fillStyle = '#f2f3f7';
      drawTriangle(x + w * 0.5, y + h * 0.5, item.arrow, Math.min(w, h) * 0.16);
    } else if (item.top) {
      ctx.font = `500 ${Math.round(h * 0.28)}px ${FONT}`;
      ctx.fillStyle = 'rgba(205,208,216,0.82)';
      ctx.fillText(item.top, x + w * 0.5, y + h * 0.29);
      ctx.font = `600 ${Math.round(h * 0.37)}px ${FONT}`;
      ctx.fillStyle = '#f7f8fa';
      ctx.fillText(item.main, x + w * 0.5, y + h * 0.66);
    } else {
      const label = item.label ?? '';
      const len = label.length;
      let fs = h * 0.38;
      if (len >= 7) fs = h * 0.24;
      else if (len >= 5) fs = h * 0.28;
      else if (item.modifier) fs = h * 0.29;
      ctx.font = `${item.modifier ? 500 : 600} ${Math.round(fs)}px ${FONT}`;
      ctx.fillText(label, x + w * 0.5, y + h * 0.53);
    }
    ctx.restore();
  }

  const L = main => ({ main });
  const LT = (main, top) => ({ main, top });
  const M = label => ({ label, modifier: true });

  const rows = [
    // function row (14 keys: esc + F1..F12 + Touch ID)
    [M('esc'),
     { label: 'F1', icon: 'bright-down' }, { label: 'F2', icon: 'bright-up' },
     { label: 'F3', icon: 'mission' }, { label: 'F4', icon: 'search' },
     { label: 'F5', icon: 'mic' }, { label: 'F6', icon: 'moon' },
     { label: 'F7', icon: 'rewind' }, { label: 'F8', icon: 'playpause' },
     { label: 'F9', icon: 'forward' }, { label: 'F10', icon: 'mute' },
     { label: 'F11', icon: 'vol-down' }, { label: 'F12', icon: 'vol-up' },
     { kind: 'touchid' }],
    // number row (13)
    [LT('`', '~'), LT('1', '!'), LT('2', '@'), LT('3', '#'), LT('4', '$'), LT('5', '%'),
     LT('6', '^'), LT('7', '&'), LT('8', '*'), LT('9', '('), LT('0', ')'), LT('-', '_'), M('delete')],
    // QWERTY (14)
    [M('tab'), L('Q'), L('W'), L('E'), L('R'), L('T'), L('Y'), L('U'), L('I'), L('O'), L('P'),
     LT('[', '{'), LT(']', '}'), LT('\\', '|')],
    // home row (13)
    [M('caps lock'), L('A'), L('S'), L('D'), L('F'), L('G'), L('H'), L('J'), L('K'), L('L'),
     LT(';', ':'), LT("'", '"'), M('return')],
    // bottom letters (12)
    [M('shift'), L('Z'), L('X'), L('C'), L('V'), L('B'), L('N'), L('M'),
     LT(',', '<'), LT('.', '>'), LT('/', '?'), M('shift')],
    // space row (fn, control, option, command, space, command, option, arrows)
    [{ label: 'fn', modifier: true }, M('control'), M('option'), M('command'), { label: '', u: 5.0 },
     M('command'), M('option'), { arrow: 'left' }, { kind: 'arrowSplit' }, { arrow: 'right' }],
  ];

  const unitsOf = it => {
    if (it.kind === 'arrowSplit') return 0.95;
    if (it.label === 'delete') return 1.25;
    if (it.label === 'tab') return 1.45;
    if (it.label === 'caps lock') return 1.62;
    if (it.label === 'return') return 1.65;
    if (it.label === 'shift') return 2.15;
    if (it.label === 'control') return 1.05;
    if (it.label === 'option') return 1.05;
    if (it.label === 'command') return 1.25;
    if (it.label === 'fn') return 0.95;
    if (it.kind === 'touchid') return 1.1;
    if (it.u) return it.u;
    if (it.arrow) return 0.95;
    return 1.0;
  };

  for (let r = 0; r < rows.length; r++) {
    const row = rows[r];
    const y = padY + r * (rowH + gap);
    const units = row.map(unitsOf);
    const total = units.reduce((a, b) => a + b, 0);
    const unit = (W - padX * 2 - gap * (row.length - 1)) / total;
    let x = padX;
    for (let i = 0; i < row.length; i++) {
      const w = units[i] * unit;
      const item = row[i];
      if (item.kind === 'arrowSplit') {
        const half = (rowH - gap * 0.5) / 2;
        fillKey(x, y, w, half);
        drawLegend(x, y, w, half, { arrow: 'up' });
        fillKey(x, y + half + gap * 0.5, w, half);
        drawLegend(x, y + half + gap * 0.5, w, half, { arrow: 'down' });
      } else {
        fillKey(x, y, w, rowH);
        drawLegend(x, y, w, rowH, item);
      }
      x += w + gap;
    }
  }
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  tex.anisotropy = renderer.capabilities.getMaxAnisotropy();
  return tex;
}

/* ── MacBook Air M2 — 30.41×21.5×1.13cm ─────── */
const BW = 3.041, BD = 2.15, BH = 0.113, R = 0.058;

// device: rotation pivot at the base mid-plane (centre of the body), not the bottom face
// macbook: model parts built with y=0 at the bottom face, shifted down by half the thickness
const device = new THREE.Group();
scene.add(device);
const macbook = new THREE.Group();
macbook.position.y = -BH / 2;
device.add(macbook);

// Base body (flat slab, top face exactly at y = BH)
const baseBody = flatSlab(BW, BD, BH, R, ALU, 0.018);
macbook.add(baseBody);

// Keyboard recess well + textured keyboard plate
const KB_W = 2.73, KB_H = KB_W * (760 / 2048);
const WELL_Y = BH - 0.0005;
const well = flatSlab(2.79, KB_H + 0.07, 0.006, 0.06, WELL, 0.002, false);
well.position.set(0, WELL_Y, 0.155);
macbook.add(well);

const keyTex = makeKeyboardTexture();
const keyMat = new THREE.MeshStandardMaterial({
  map: keyTex, emissiveMap: keyTex, emissive: 0xffffff, emissiveIntensity: 0.20,
  roughness: 0.58, metalness: 0.25,
});
const keyGeo = new THREE.PlaneGeometry(KB_W, KB_H);
keyGeo.rotateX(-Math.PI / 2);
keyGeo.rotateY(Math.PI);
const keyPlate = new THREE.Mesh(keyGeo, keyMat);
keyPlate.position.set(0, WELL_Y + 0.0065, 0.155);
macbook.add(keyPlate);

// Trackpad (front half of the palm rest, front edge is -Z)
const tpBorder = flatSlab(1.335, 0.775, 0.002, 0.085, BLACK, 0.001, false);
tpBorder.position.set(0, BH - 0.001, -0.70);
macbook.add(tpBorder);
const tpMat = new THREE.MeshStandardMaterial({ color: 0x3c4555, roughness: 0.38, metalness: 0.84 });
const trackpad = flatSlab(1.30, 0.74, 0.006, 0.075, tpMat, 0.003);
trackpad.position.set(0, BH - 0.001, -0.70);
macbook.add(trackpad);

// Speaker grilles flanking the keyboard
for (const sx of [-1, 1]) {
  const grille = flatSlab(0.055, 0.84, 0.003, 0.024, GRILLE, 0.001, false);
  grille.position.set(sx * 1.458, BH - 0.0005, 0.20);
  macbook.add(grille);
}

// Feet
const footGeo = new THREE.CylinderGeometry(0.05, 0.05, 0.012, 16);
for (const [fx, fz] of [[-1.25, -0.82], [1.25, -0.82], [-1.25, 0.82], [1.25, 0.82]]) {
  const foot = new THREE.Mesh(footGeo, RUBBER);
  foot.position.set(fx, 0.006, fz);
  macbook.add(foot);
}

// Ports on the MacBook's left edge (+X, back → front: MagSafe 3, 2× USB-C, audio)
const PORT_Y = BH * 0.48;
const PINS = new THREE.MeshStandardMaterial({ color: 0xbfa678, roughness: 0.28, metalness: 1.0 });
function sidePill(z, w, h, r) {
  const shape = roundedRectShape(w, h, r);
  const geo = new THREE.ExtrudeGeometry(shape, {
    depth: 0.010, bevelEnabled: true, bevelThickness: 0.0015, bevelSize: 0.0015, bevelSegments: 2,
  });
  geo.rotateY(Math.PI / 2); // shape X → world Z, extrude depth → world X
  const mesh = new THREE.Mesh(geo, PORT);
  mesh.position.set(BW / 2 - 0.007, PORT_Y, z);
  return mesh;
}
// MagSafe 3: rounded pill with 5 contact pins
const msPort = sidePill(0.62, 0.19, 0.036, 0.018);
macbook.add(msPort);
for (const dz of [-0.060, -0.030, 0, 0.030, 0.060]) {
  const pin = new THREE.Mesh(new THREE.BoxGeometry(0.003, 0.011, 0.013), PINS);
  pin.position.set(BW / 2 + 0.0055, PORT_Y, 0.62 + dz);
  macbook.add(pin);
}
// Two Thunderbolt / USB 4 ports
for (const pz of [0.33, 0.14]) {
  macbook.add(sidePill(pz, 0.095, 0.028, 0.014));
  const tongue = new THREE.Mesh(new THREE.BoxGeometry(0.003, 0.006, 0.058), ALU_D);
  tongue.position.set(BW / 2 + 0.0055, PORT_Y, pz);
  macbook.add(tongue);
}
// 3.5 mm headphone jack
const audio = new THREE.Mesh(new THREE.CylinderGeometry(0.0185, 0.0185, 0.010, 24), PORT);
audio.rotation.z = Math.PI / 2;
audio.position.set(BW / 2 - 0.004, PORT_Y, -0.32);
macbook.add(audio);

// ── Hinge + Lid ──
const hingePivot = new THREE.Group();
hingePivot.position.set(0, BH, BD / 2 - 0.03);
macbook.add(hingePivot);

const hinge = new THREE.Mesh(new THREE.CylinderGeometry(0.026, 0.026, BW - 0.56, 24), HINGE);
hinge.rotation.z = Math.PI / 2;
hingePivot.add(hinge);

// Lid body — local z spans [-LD, 0], thickness along Y from 0 (inner) to LT (outer)
const LW = BW, LD = BD - 0.01, LT = 0.048;
const lidBody = flatSlab(LW, LD, LT, R + 0.012, ALU_L, 0.012);
lidBody.position.set(0, 0, -LD / 2);
hingePivot.add(lidBody);

// Display glass on the inner face (local y < 0) with rounded corners
const glass = flatSlab(LW - 0.10, LD - 0.12, 0.004, 0.055, SCREEN, 0.001);
glass.position.set(0, -0.004, -LD / 2);
hingePivot.add(glass);

// Screen wallpaper texture (generated asset)
const screenMat = new THREE.MeshStandardMaterial({
  color: 0x0a1224, emissive: 0x102040, emissiveIntensity: 0.35,
  roughness: 0.25, metalness: 0.1,
});
new THREE.TextureLoader().load('./assets/screen-wallpaper.jpg', (tex) => {
  tex.colorSpace = THREE.SRGBColorSpace;
  tex.anisotropy = renderer.capabilities.getMaxAnisotropy();
  screenMat.map = tex;
  screenMat.emissiveMap = tex;
  screenMat.emissive = new THREE.Color(0xffffff);
  screenMat.emissiveIntensity = 0.78;
  screenMat.needsUpdate = true;
  dirty = true;
});
const screenGeo = new THREE.PlaneGeometry(LW - 0.20, LD - 0.26);
screenGeo.rotateX(Math.PI / 2);
screenGeo.rotateY(Math.PI);
const screenPlane = new THREE.Mesh(screenGeo, screenMat);
screenPlane.position.set(0, -0.005, -LD / 2);
hingePivot.add(screenPlane);

// Camera notch at the top edge of the display (local -Z is up when open)
const notch = flatSlab(0.26, 0.095, 0.003, 0.03, BLACK, 0.001, false);
notch.position.set(0, -0.0055, -LD + 0.11);
hingePivot.add(notch);
const cameraDot = new THREE.Mesh(new THREE.CircleGeometry(0.012, 16),
  new THREE.MeshStandardMaterial({ color: 0x0a0a12, roughness: 0.1, metalness: 0.6 }));
cameraDot.geometry.rotateX(Math.PI / 2);
cameraDot.position.set(0, -0.0075, -LD + 0.115);
hingePivot.add(cameraDot);

// Apple logo on the lid exterior (local +Y face), drawn from the real silhouette path
function makeAppleLogoTex() {
  const c = document.createElement('canvas');
  c.width = 384; c.height = 512;
  const ctx = c.getContext('2d');
  const path = new Path2D('M318.7 268.7c-.2-36.7 16.4-64.4 50-84.8-18.8-26.9-47.2-41.7-84.7-44.6-35.5-2.8-74.3 20.7-88.5 20.7-15 0-49.4-19.7-76.4-19.7C63.3 141.2 4 184.8 4 273.5q0 39.3 14.4 81.2c12.8 36.7 59 126.7 107.2 125.2 25.2-.6 43-17.9 75.8-17.9 31.8 0 48.3 17.9 76.4 17.9 48.6-.7 90.4-82.5 102.6-119.3-65.2-30.7-61.7-90-61.7-91.9zm-56.6-164.2c27.3-32.4 24.8-61.9 24-72.5-24.1 1.4-52 16.4-67.9 34.9-17.5 19.8-27.8 44.3-25.6 71.9 26.1 2 49.9-11.4 69.5-34.3z');
  ctx.fillStyle = '#ffffff';
  ctx.fill(path);
  const tex = new THREE.CanvasTexture(c);
  tex.colorSpace = THREE.SRGBColorSpace;
  tex.anisotropy = renderer.capabilities.getMaxAnisotropy();
  return tex;
}
{
  const logoMat = new THREE.MeshStandardMaterial({
    map: makeAppleLogoTex(), color: 0x8b94a4, metalness: 1.0, roughness: 0.16,
    transparent: true, alphaTest: 0.5,
  });
  const logoGeo = new THREE.PlaneGeometry(0.24, 0.32);
  logoGeo.rotateX(-Math.PI / 2);
  const logo = new THREE.Mesh(logoGeo, logoMat);
  logo.position.set(0, LT + 0.0012, -LD / 2);
  hingePivot.add(logo);
}

// Lid angle set by sensor data on first update() call


/* ── Axis gizmo (3D RGB arrows on model corner) ────────────── */
const axisGizmo = new THREE.Group();
axisGizmo.position.set(-BW/2 + 0.18, BH + 0.55, BD/2 - 0.16);
macbook.add(axisGizmo);
function addAxis(color, rot, len) {
  const g = new THREE.Group();
  const cone = new THREE.Mesh(new THREE.ConeGeometry(0.04, 0.12, 6, 1), new THREE.MeshStandardMaterial({color, roughness:0.1, emissive:color, emissiveIntensity:0.5}));
  cone.position.y = len;
  const rod = new THREE.Mesh(new THREE.CylinderGeometry(0.015, 0.015, len, 6), new THREE.MeshStandardMaterial({color, roughness:0.1, emissive:color, emissiveIntensity:0.3}));
  rod.position.y = len/2;
  g.add(cone, rod);
  if (rot) g.rotation.set(rot[0], rot[1], rot[2]);
  return g;
}
axisGizmo.add(addAxis(0xff3333, null, 0.35));        // +Y = Red (Up)
axisGizmo.add(addAxis(0x33ff33, [Math.PI/2,0,0], 0.35)); // +X = Green (Right)
axisGizmo.add(addAxis(0x3388ff, [0,0,-Math.PI/2], 0.35)); // +Z = Blue (Forward)

/* ── Floor ──────────────────────────────────────────────────── */
const floor = new THREE.Mesh(
  new THREE.PlaneGeometry(20, 20),
  new THREE.MeshStandardMaterial({ color: 0x232838, roughness: 0.8, metalness: 0.12 }),
);
floor.rotation.x = -Math.PI / 2;
floor.position.y = -1.5;
floor.receiveShadow = true;
scene.add(floor);

/* ── HUD & Panel builders ───────────────────────────────────── */
function buildPanel() {
  const p = document.getElementById('panel');
  p.replaceChildren();
  const add = (l, id, cls = 'v') => {
    const r = document.createElement('div'); r.className = 'row';
    const s1 = document.createElement('span'); s1.className = 'l'; s1.textContent = l;
    const s2 = document.createElement('span'); s2.className = cls; s2.id = id; s2.textContent = '—';
    r.append(s1, s2);
    p.appendChild(r);
  };
  add('Accel X', 'ax'); add('Accel Y', 'ay'); add('Accel Z', 'az');
  const s1 = document.createElement('div'); s1.className = 'sec'; s1.textContent = 'm/s²'; p.appendChild(s1);
  add('Gyro X', 'gx'); add('Gyro Y', 'gy'); add('Gyro Z', 'gz');
  const s2 = document.createElement('div'); s2.className = 'sec'; s2.textContent = 'deg/s'; p.appendChild(s2);
  add('Lid Angle', 'lid');
  add('Heartbeat', 'hb');
  add('IMU Temp', 'imut');
}
buildPanel();

// Cache HUD/panel element references instead of querying the DOM 15 times per packet
const ui = {
  ax: document.getElementById('ax'), ay: document.getElementById('ay'), az: document.getElementById('az'),
  gx: document.getElementById('gx'), gy: document.getElementById('gy'), gz: document.getElementById('gz'),
  lid: document.getElementById('lid'), hb: document.getElementById('hb'), imut: document.getElementById('imut'),
};

/* ── Update from sensor data ────────────────────────────────── */
let _sax = 0, _say = 0, _saz = -1, _sgx = 0, _sgy = 0, _sgz = 0, _slid = 110;
const ALPHA = 0.05; // heavy LP filter — rejects linear acceleration noise
// Yaw (left/right turning) cannot be derived from gravity — integrate the
// gyro Z rate instead. Deadzone + smoothing keep it jitter-free while idle.
let _yaw = 0;                 // degrees around world-Y
let _sYawRate = 0;            // smoothed gyro Z rate (deg/s)
let _lastT = performance.now();
const YAW_ALPHA = 0.4;        // faster response (~80ms lag at 30Hz)
const GYRO_DEADZONE = 0.2;    // deg/s — just above the sensor noise floor
                              // (server already deadzones ~0.1 LSB)
// Sensor frame: Z = keyboard normal, Y = front-back, X = left-right.
// Flip a sign if the corresponding tilt direction is inverted.
const PITCH_SIGN = 1;
const ROLL_SIGN = -1;

// Reusable temporaries — update() runs at sensor rate (~30 Hz)
const _gWorld = new THREE.Vector3();
const _upAxis = new THREE.Vector3(0, 1, 0);
const _tiltQ = new THREE.Quaternion();
const _yawQ = new THREE.Quaternion();
// Pose last handed to the renderer; compare incoming sensor packets against
// this instead of the previous packet so slow convergence still commits.
const _renderedQuat = new THREE.Quaternion().copy(device.quaternion);
let _renderedLid = hingePivot.rotation.x;

export function update(data) {
  const { ax = 0, ay = 0, az = -1, gx = 0, gy = 0, gz = 0, lidAngle, hb, imut } = data;

  // Low-pass filter sensor values
  _sax += ALPHA * (ax - _sax); _say += ALPHA * (ay - _say); _saz += ALPHA * (az - _saz);
  _sgx += ALPHA * (gx - _sgx); _sgy += ALPHA * (gy - _sgy); _sgz += ALPHA * (gz - _sgz);

  // Model lies in XZ plane (long edge=X, short edge=Z, thickness=Y)
  // Pitch = rotate around device-X (world-X), Roll = rotate around device-Y (world-Z)
  // Quaternion from gravity — avoids Euler gimbal cross-coupling
  const gWorld = _gWorld.set(ROLL_SIGN * _sax, -_saz, PITCH_SIGN * _say).normalize(); // device→world remap
  const tiltQ = _tiltQ.setFromUnitVectors(_upAxis, gWorld);

  // Yaw: integrate gyro Z with deadzone, then apply around the world-Y axis
  const now = performance.now();
  const dt = Math.min((now - _lastT) / 1000, 0.2);
  _lastT = now;
  // Deadzone the RAW rate first so slow deliberate turns still integrate;
  // smooth afterwards to reject noise.
  const rawYawRate = Math.abs(gz) > GYRO_DEADZONE ? gz : 0;
  _sYawRate += YAW_ALPHA * (rawYawRate - _sYawRate);
  _yaw += _sYawRate * dt;
  const yawQ = _yawQ.setFromAxisAngle(_upAxis, _yaw * (Math.PI / 180));
  device.quaternion.copy(yawQ.multiply(tiltQ));
  // Lid: smoothed angle for 30Hz sync
  if (lidAngle != null && lidAngle > 0) _slid += ALPHA * (lidAngle - _slid);
  hingePivot.rotation.x = _slid * (Math.PI / 180);
  // Only queue a frame when the pose actually moved beyond sensor noise,
  // measured against what is on screen rather than the previous packet so
  // sub-threshold changes accumulate instead of freezing before convergence.
  const qDot = Math.min(1, Math.abs(_renderedQuat.dot(device.quaternion)));
  const angleDelta = 2 * Math.acos(qDot);
  if (angleDelta > 0.0008 || Math.abs(hingePivot.rotation.x - _renderedLid) > 0.001) {
    motionDirty = true;
  }

  // Panel values
  ui.ax.textContent = _sax.toFixed(3);
  ui.ay.textContent = _say.toFixed(3);
  ui.az.textContent = _saz.toFixed(3);
  ui.gx.textContent = _sgx.toFixed(1);
  ui.gy.textContent = _sgy.toFixed(1);
  ui.gz.textContent = _sgz.toFixed(1);
  ui.lid.textContent = lidAngle != null ? lidAngle.toFixed(0) + '°' : '—';
  ui.hb.textContent = hb ?? '—';
  ui.imut.textContent = imut != null ? imut.toFixed(1) + '°C' : '—';
}

/* ── IPC: MotionClient ─────────────────────────────────────── */
// Register with tcmt-server before starting data polling
function setIpcStatus(live) {
  const el = document.getElementById('status');
  if (!el) return;
  el.textContent = live ? 'IPC ● LIVE' : 'IPC ○ OFFLINE';
  el.style.color = live ? '#0f0' : '#f44';
}
setIpcStatus(false);

const motion = new MotionClient();
motion.onData(update);
// Drive the status indicator from the actual motion poll — no separate ping,
// no stale OFFLINE window after data has already arrived.
motion.onStatus(setIpcStatus);
motion.start(33);
console.log('MotionClient started, polling', 'http://127.0.0.1:9876/sensors/motion');

/* ── Render ─────────────────────────────────────────────────── */
// Render on demand: only when the model, camera controls or HUD state changed.
controls.addEventListener('change', () => { dirty = true; });
let lastFrameAt = 0;
(function loop() {
  requestAnimationFrame(loop);
  if (document.hidden) return;
  controls.update();
  if (updateKeys()) dirty = true;
  const now = performance.now();
  // Camera interaction renders immediately; sensor-driven redraws are capped at 30 fps.
  const motionDue = motionDirty && now - lastFrameAt >= 33;
  if (dirty || motionDue) {
    renderer.render(scene, camera);
    _renderedQuat.copy(device.quaternion);
    _renderedLid = hingePivot.rotation.x;
    dirty = false;
    motionDirty = false;
    lastFrameAt = now;
  }
})();

// Default render — model visible even without sensor data
update({ ax: 0, ay: 0, az: -1 });

// Centre the orbit on the whole model (base + lid in its current opening pose)
// instead of the base bottom, keeping the camera's original viewing offset.
{
  device.updateMatrixWorld(true);
  const box = new THREE.Box3().setFromObject(device);
  const sphere = box.getBoundingSphere(new THREE.Sphere());
  const centre = box.getCenter(new THREE.Vector3());
  // Keep the original viewing direction, but pull back far enough for the
  // whole model to fit both the vertical and horizontal field of view.
  const dir = new THREE.Vector3(4.7, 2.1, -5.4).normalize();
  const vFov = THREE.MathUtils.degToRad(camera.fov);
  const hFov = 2 * Math.atan(Math.tan(vFov / 2) * camera.aspect);
  const fitDist = (sphere.radius / Math.sin(Math.min(vFov, hFov) / 2)) * 1.08;
  controls.target.copy(centre);
  camera.position.copy(centre).addScaledVector(dir, Math.min(fitDist, controls.maxDistance));
  controls.update();
  dirty = true;
}
console.log('TCMT Attitude 3D ready — MacBook Air M2');

addEventListener('keydown', e => { keys[e.key] = true; });
addEventListener('keyup', e => { keys[e.key] = false; });
function updateKeys() {
  const spd = 0.08;
  let moved = false;
  if (keys['ArrowUp'])    { controls.target.z -= spd; moved = true; }
  if (keys['ArrowDown'])  { controls.target.z += spd; moved = true; }
  if (keys['ArrowLeft'])  { controls.target.x -= spd; moved = true; }
  if (keys['ArrowRight']) { controls.target.x += spd; moved = true; }
  return moved;
}
// Inject key update into render loop (added below lines)

addEventListener('resize', () => {
  camera.aspect = innerWidth / innerHeight;
  camera.updateProjectionMatrix();
  renderer.setSize(innerWidth, innerHeight);
  dirty = true;
});
