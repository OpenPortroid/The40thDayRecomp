// 3D preview of the mask creator: the texture on the mask (or shoulder pad)
// in plain WebGL. The launcher sends the mask mesh from the installed game,
// with the original UVs and eye holes. Without it, an approximate head-shaped
// surface whose UVs match how the game wraps the texture (found from
// screenshots): the top edge goes over the crown, the eye holes sit at y = 134
// of 256, the bottom edge is the chin, and the width wraps about 120 degrees
// each way; what is outside the template's silhouette, and its eye holes, is
// cut out.
'use strict';

const Preview3D = (() => {
  const VS = `
    attribute vec3 aPos; attribute vec3 aNrm; attribute vec2 aUv;
    uniform mat4 uMvp; uniform mat4 uModel;
    varying vec3 vNrm; varying vec2 vUv; varying vec3 vPos;
    void main() {
      vNrm = mat3(uModel) * aNrm; vUv = aUv; vPos = (uModel * vec4(aPos, 1.0)).xyz;
      gl_Position = uMvp * vec4(aPos, 1.0);
    }`;
  const FS = `
    precision mediump float;
    uniform sampler2D uTex; uniform sampler2D uCut; uniform bool uUseCut;
    varying vec3 vNrm; varying vec2 vUv; varying vec3 vPos;
    void main() {
      if (uUseCut && texture2D(uCut, vUv).r < 0.5) discard;
      vec3 n = normalize(vNrm);
      vec3 base = texture2D(uTex, vUv).rgb;
      if (!gl_FrontFacing) { gl_FragColor = vec4(base * 0.18, 1.0); return; }
      vec3 v = normalize(vec3(0.0, 0.0, 4.0) - vPos);
      vec3 l1 = normalize(vec3(0.6, 0.7, 0.9)), l2 = normalize(vec3(-0.8, 0.1, 0.3));
      float d = max(dot(n, l1), 0.0) * 0.85 + max(dot(n, l2), 0.0) * 0.3 + 0.22;
      float s = pow(max(dot(n, normalize(l1 + v)), 0.0), 24.0) * 0.25;
      gl_FragColor = vec4(base * d + s, 1.0);
    }`;

  const GRID = 120;
  const DEFAULT_DISTANCE = 4.1;
  let gl, prog, buf = {}, count = 0, texTex, cutTex, canvas, kind = 'mask', maskMesh = null;
  let yaw = 0.35, pitch = 0.08, dist = DEFAULT_DISTANCE, spin = false, lastT = 0;

  const smooth = (a, b, x) => { const t = Math.min(1, Math.max(0, (x - a) / (b - a))); return t * t * (3 - 2 * t); };
  const bump = (u, v, cu, cv, su, sv) => Math.exp(-(((u - cu) / su) ** 2 + ((v - cv) / sv) ** 2));

  // Surface point for texture coordinates (u, v) in 0..1.
  function maskPoint(u, v) {
    const theta = (u - 0.5) * Math.PI * 1.32;
    const phi = Math.PI * (0.06 + 0.72 * v);
    const jaw = smooth(0.58, 1.0, v);
    let x = Math.sin(phi) * Math.sin(theta) * 0.82 * (1 - 0.28 * jaw);
    let y = Math.cos(phi) * 1.12 + 0.1;
    let z = Math.sin(phi) * Math.cos(theta) * 0.92 * (1 - 0.08 * jaw);
    // face relief, pushed out along the horizontal normal
    const front = Math.max(0, Math.cos(theta));
    const relief =
      0.10 * bump(u, v, 0.5, 0.62, 0.035, 0.09) +           // nose
      0.045 * bump(u, v, 0.40, 0.43, 0.06, 0.035) +          // brows
      0.045 * bump(u, v, 0.60, 0.43, 0.06, 0.035) -
      0.06 * bump(u, v, 0.40, 0.52, 0.05, 0.05) -            // eye sockets
      0.06 * bump(u, v, 0.60, 0.52, 0.05, 0.05) +
      0.04 * bump(u, v, 0.5, 0.80, 0.12, 0.06);              // mouth
    const k = 1 + relief * front;
    return [x * k, y, z * k];
  }

  function padPoint(u, v) {
    const theta = (u - 0.5) * Math.PI * 0.75;
    const bulge = 0.12 * Math.cos((v - 0.5) * Math.PI);
    return [Math.sin(theta) * (1.0 + bulge), (0.5 - v) * 1.9, Math.cos(theta) * (1.0 + bulge) - 0.6];
  }

  // The game's mesh: smooth normals from its triangles (wound outward).
  function gameMesh(m) {
    const pos = m.pos, idx = m.index, nrm = new Array(pos.length).fill(0);
    for (let t = 0; t < idx.length; t += 3) {
      const [a, b, c] = [idx[t] * 3, idx[t + 1] * 3, idx[t + 2] * 3];
      const e1 = [0, 1, 2].map(k => pos[b + k] - pos[a + k]), e2 = [0, 1, 2].map(k => pos[c + k] - pos[a + k]);
      const n = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]];
      for (const v of [a, b, c]) for (let k = 0; k < 3; k++) nrm[v + k] += n[k];
    }
    for (let v = 0; v < nrm.length; v += 3) {
      const l = Math.hypot(nrm[v], nrm[v + 1], nrm[v + 2]) || 1;
      for (let k = 0; k < 3; k++) nrm[v + k] /= l;
    }
    return { pos, nrm, uv: m.uv, idx };
  }

  function buildMesh() {
    const game = kind === 'mask' && maskMesh;
    gl.uniform1i(gl.getUniformLocation(prog, 'uUseCut'), game ? 0 : 1);
    if (game) return upload(gameMesh(game));
    const f = kind === 'mask' ? maskPoint : padPoint;
    const pos = [], nrm = [], uv = [], idx = [];
    const e = 1 / (GRID * 4);
    for (let j = 0; j <= GRID; j++) for (let i = 0; i <= GRID; i++) {
      const u = i / GRID, v = j / GRID, p = f(u, v);
      const du = f(u + e, v).map((c, k) => c - f(u - e, v)[k]);
      const dv = f(u, v + e).map((c, k) => c - f(u, v - e)[k]);
      // normal = dv x du (outward for this parametrisation)
      let n = [dv[1] * du[2] - dv[2] * du[1], dv[2] * du[0] - dv[0] * du[2], dv[0] * du[1] - dv[1] * du[0]];
      const l = Math.hypot(...n) || 1;
      n = n.map(c => c / l);
      if (n[0] * p[0] + n[2] * (p[2] + (kind === 'mask' ? 0 : 0.6)) < 0) n = n.map(c => -c);
      pos.push(...p); nrm.push(...n); uv.push(u, v);
    }
    for (let j = 0; j < GRID; j++) for (let i = 0; i < GRID; i++) {
      const a = j * (GRID + 1) + i, b = a + 1, c = a + GRID + 1, d = c + 1;
      idx.push(a, c, b, b, c, d);
    }
    upload({ pos, nrm, uv, idx });
  }

  function upload({ pos, nrm, uv, idx }) {
    const set = (name, data, size) => {
      if (!buf[name]) buf[name] = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, buf[name]);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(data), gl.STATIC_DRAW);
      const loc = gl.getAttribLocation(prog, name);
      gl.enableVertexAttribArray(loc);
      gl.vertexAttribPointer(loc, size, gl.FLOAT, false, 0, 0);
    };
    set('aPos', pos, 3); set('aNrm', nrm, 3); set('aUv', uv, 2);
    if (!buf.idx) buf.idx = gl.createBuffer();
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, buf.idx);
    const ext = gl.getExtension('OES_element_index_uint');
    gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, ext ? new Uint32Array(idx) : new Uint16Array(idx), gl.STATIC_DRAW);
    buf.type = ext ? gl.UNSIGNED_INT : gl.UNSIGNED_SHORT;
    count = idx.length;
  }

  function compile(type, src) {
    const s = gl.createShader(type);
    gl.shaderSource(s, src); gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
    return s;
  }

  function texture() {
    const t = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([128, 128, 128, 255]));
    return t;
  }

  // column-major 4x4 helpers
  const mul = (a, b) => { const o = new Float32Array(16); for (let c = 0; c < 4; c++) for (let r = 0; r < 4; r++) { let s = 0; for (let k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k]; o[c * 4 + r] = s; } return o; };
  const persp = (fov, asp, n, f) => { const t = 1 / Math.tan(fov / 2); return new Float32Array([t / asp, 0, 0, 0, 0, t, 0, 0, 0, 0, (f + n) / (n - f), -1, 0, 0, 2 * f * n / (n - f), 0]); };
  const rotY = a => new Float32Array([Math.cos(a), 0, -Math.sin(a), 0, 0, 1, 0, 0, Math.sin(a), 0, Math.cos(a), 0, 0, 0, 0, 1]);
  const rotX = a => new Float32Array([1, 0, 0, 0, 0, Math.cos(a), Math.sin(a), 0, 0, -Math.sin(a), Math.cos(a), 0, 0, 0, 0, 1]);
  const trans = (x, y, z) => new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1]);

  function draw() {
    if (!gl) return;
    const w = canvas.width, h = canvas.height;
    gl.viewport(0, 0, w, h);
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    const model = mul(rotX(pitch), rotY(yaw));
    const mvp = mul(persp(0.62, w / h, 0.1, 20), mul(trans(0, 0, -dist), model));
    gl.uniformMatrix4fv(gl.getUniformLocation(prog, 'uMvp'), false, mvp);
    gl.uniformMatrix4fv(gl.getUniformLocation(prog, 'uModel'), false, model);
    gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, texTex);
    gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, cutTex);
    gl.drawElements(gl.TRIANGLES, count, buf.type, 0);
  }

  function loop(t) {
    if (spin) { yaw += (t - (lastT || t)) * 0.0006; draw(); }
    lastT = t;
    requestAnimationFrame(loop);
  }

  function resize() {
    const dpr = window.devicePixelRatio || 1;
    canvas.width = Math.max(1, Math.round(canvas.clientWidth * dpr));
    canvas.height = Math.max(1, Math.round(canvas.clientHeight * dpr));
    draw();
  }

  return {
    // false when WebGL is unavailable (the panel then stays hidden)
    init(c) {
      canvas = c;
      gl = c.getContext('webgl', { antialias: true, premultipliedAlpha: false });
      if (!gl) return false;
      prog = gl.createProgram();
      gl.attachShader(prog, compile(gl.VERTEX_SHADER, VS));
      gl.attachShader(prog, compile(gl.FRAGMENT_SHADER, FS));
      gl.linkProgram(prog);
      gl.useProgram(prog);
      gl.uniform1i(gl.getUniformLocation(prog, 'uTex'), 0);
      gl.uniform1i(gl.getUniformLocation(prog, 'uCut'), 1);
      gl.enable(gl.DEPTH_TEST);
      texTex = texture(); cutTex = texture();
      buildMesh();
      new ResizeObserver(resize).observe(c);
      let drag = null;
      c.addEventListener('pointerdown', e => { drag = { x: e.clientX, y: e.clientY, yaw, pitch }; c.setPointerCapture(e.pointerId); });
      c.addEventListener('pointermove', e => {
        if (!drag) return;
        yaw = drag.yaw + (e.clientX - drag.x) * 0.01;
        pitch = Math.max(-1.2, Math.min(1.2, drag.pitch + (e.clientY - drag.y) * 0.01));
        draw();
      });
      c.addEventListener('pointerup', () => { drag = null; });
      c.addEventListener('wheel', e => { e.preventDefault(); dist = Math.max(2.2, Math.min(7, dist * (e.deltaY > 0 ? 1.08 : 0.93))); draw(); }, { passive: false });
      c.addEventListener('dblclick', () => { yaw = 0.35; pitch = 0.08; dist = DEFAULT_DISTANCE; draw(); });
      requestAnimationFrame(loop);
      return true;
    },
    setKind(k) { if (gl && k !== kind) { kind = k; buildMesh(); draw(); } },
    setMaskMesh(mesh) {
      maskMesh = mesh;
      if (gl && kind === 'mask') { buildMesh(); draw(); }
    },
    hasMaskMesh() { return maskMesh !== null; },
    setSpin(on) { spin = on; draw(); },
    // tex: the finished 256 x 256 texture (canvas); cut: Uint8Array 256 x 256 (255 = keep)
    setTexture(tex) {
      if (!gl) return;
      gl.bindTexture(gl.TEXTURE_2D, texTex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, tex);
      draw();
    },
    setCut(cut, n) {
      if (!gl) return;
      const rgba = new Uint8Array(n * n * 4);
      for (let i = 0; i < n * n; i++) { rgba[i * 4] = cut[i]; rgba[i * 4 + 3] = 255; }
      gl.bindTexture(gl.TEXTURE_2D, cutTex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, n, n, 0, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
      draw();
    },
  };
})();
