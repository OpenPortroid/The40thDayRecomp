// Shape library of the mask creator. Every shape is drawn into a Path2D in a
// 100 x 100 box (0..100 on both axes); the editor centres it on the layer.
// `rule` is the fill rule: evenodd shapes cut their holes with inner paths.
'use strict';

const SHAPES = (() => {
  const list = [];
  const add = (key, name, build, rule = 'nonzero') => list.push({ key, name: translate(name), build, rule });

  const circle = (p, cx, cy, r) => { p.moveTo(cx + r, cy); p.arc(cx, cy, r, 0, Math.PI * 2); p.closePath(); };
  const poly = (p, pts) => { p.moveTo(pts[0][0], pts[0][1]); for (const q of pts.slice(1)) p.lineTo(q[0], q[1]); p.closePath(); };
  const ngon = (n, r, rot = -90, cx = 50, cy = 50) =>
    Array.from({ length: n }, (_, i) => {
      const a = (rot + (360 * i) / n) * Math.PI / 180;
      return [cx + Math.cos(a) * r, cy + Math.sin(a) * r];
    });
  const star = (n, r1, r2, rot = -90) =>
    Array.from({ length: n * 2 }, (_, i) => {
      const a = (rot + (180 * i) / n) * Math.PI / 180, r = i % 2 ? r2 : r1;
      return [50 + Math.cos(a) * r, 50 + Math.sin(a) * r];
    });
  const svg = d => p => p.addPath(new Path2D(d));
  const rect = (p, x, y, w, h) => poly(p, [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]);

  // --- Basic shapes
  add('circle', 'Circle', p => circle(p, 50, 50, 48));
  add('ring', 'Ring', p => { circle(p, 50, 50, 48); circle(p, 50, 50, 36); }, 'evenodd');
  add('square', 'Square', p => rect(p, 4, 4, 92, 92));
  add('roundsq', 'Rounded Square', p => p.roundRect(4, 4, 92, 92, 18));
  add('diamond', 'Diamond', p => poly(p, [[50, 2], [98, 50], [50, 98], [2, 50]]));
  add('triangle', 'Triangle', p => poly(p, [[50, 6], [96, 90], [4, 90]]));
  add('pentagon', 'Pentagon', p => poly(p, ngon(5, 49)));
  add('hexagon', 'Hexagon', p => poly(p, ngon(6, 49, 0)));
  add('octagon', 'Octagon', p => poly(p, ngon(8, 49, 22.5)));
  add('halfcircle', 'Semicircle', p => { p.moveTo(2, 70); p.arc(50, 70, 48, Math.PI, 0); p.closePath(); });
  add('quarter', 'Quarter Circle', p => { p.moveTo(4, 96); p.arc(4, 96, 92, -Math.PI / 2, 0); p.closePath(); });
  add('bar', 'Bar', p => rect(p, 0, 40, 100, 20));
  add('slash', 'Slash', p => poly(p, [[70, 0], [96, 0], [30, 100], [4, 100]]));
  add('stripes', 'Stripes', p => { for (let i = 0; i < 4; i++) rect(p, 0, 6 + i * 24, 100, 14); });
  add('checker', 'Checkerboard', p => { for (let y = 0; y < 4; y++) for (let x = 0; x < 4; x++) if ((x + y) % 2 === 0) rect(p, x * 25, y * 25, 25, 25); });
  add('dots', 'Dots', p => { for (let y = 0; y < 4; y++) for (let x = 0; x < 4; x++) circle(p, 12.5 + x * 25, 12.5 + y * 25, 8); });
  add('target', 'Target', p => { for (const r of [48, 40, 32, 24, 16, 8]) circle(p, 50, 50, r); }, 'evenodd');

  // --- Stars and bursts
  add('star5', 'Star', p => poly(p, star(5, 49, 20)));
  add('star4', '4-Point Star', p => poly(p, star(4, 49, 14)));
  add('star6', '6-Point Star', p => poly(p, star(6, 49, 26)));
  add('star8', '8-Point Star', p => poly(p, star(8, 49, 30)));
  add('burst', 'Burst', p => poly(p, star(16, 49, 34)));
  add('sun', 'Sun', p => { circle(p, 50, 50, 22); poly(p, star(12, 49, 26)); });
  add('gear', 'Gear', p => {
    const pts = [];
    for (let i = 0; i < 12; i++) {
      const a = (i * 30 - 90) * Math.PI / 180, w = 0.17;
      for (const [da, r] of [[-w, 36], [-w * 0.6, 48], [w * 0.6, 48], [w, 36]]) pts.push([50 + Math.cos(a + da) * r, 50 + Math.sin(a + da) * r]);
    }
    poly(p, pts); circle(p, 50, 50, 15);
  }, 'evenodd');

  // --- Crosses, arrows
  add('plus', 'Cross', p => poly(p, [[36, 4], [64, 4], [64, 36], [96, 36], [96, 64], [64, 64], [64, 96], [36, 96], [36, 64], [4, 64], [4, 36], [36, 36]]));
  add('ironcross', 'Iron Cross', svg('M38 4 L62 4 L56 34 Q50 40 44 34 Z M96 38 L96 62 L66 56 Q60 50 66 44 Z M62 96 L38 96 L44 66 Q50 60 56 66 Z M4 62 L4 38 L34 44 Q40 50 34 56 Z M38 36 L62 36 L64 50 L62 64 L38 64 L36 50 Z M36 38 L64 38 L64 62 L36 62 Z'));
  add('maltese', 'Maltese Cross', svg('M50 46 L30 4 L50 16 L70 4 Z M54 50 L96 30 L84 50 L96 70 Z M50 54 L70 96 L50 84 L30 96 Z M46 50 L4 70 L16 50 L4 30 Z M40 40 L60 40 L60 60 L40 60 Z'));
  add('x', 'X', p => poly(p, [[16, 4], [50, 38], [84, 4], [96, 16], [62, 50], [96, 84], [84, 96], [50, 62], [16, 96], [4, 84], [38, 50], [4, 16]]));
  add('chevron', 'Chevron', p => poly(p, [[4, 30], [50, 62], [96, 30], [96, 52], [50, 84], [4, 52]]));
  add('chevron2', 'Double Chevron', p => { poly(p, [[4, 14], [50, 40], [96, 14], [96, 32], [50, 58], [4, 32]]); poly(p, [[4, 50], [50, 76], [96, 50], [96, 68], [50, 94], [4, 68]]); });
  add('arrow', 'Arrow', p => poly(p, [[4, 38], [56, 38], [56, 14], [96, 50], [56, 86], [56, 62], [4, 62]]));
  add('crosshair', 'Crosshair', p => {
    circle(p, 50, 50, 40); circle(p, 50, 50, 34); circle(p, 50, 50, 4);
    rect(p, 48, 0, 4, 22); rect(p, 48, 78, 4, 22); rect(p, 0, 48, 22, 4); rect(p, 78, 48, 22, 4);
  }, 'evenodd');

  // --- Emblems
  add('skull', 'Skull', svg('M50 6 C26 6 10 22 10 44 C10 58 17 67 26 72 L26 84 C26 89 29 92 34 92 L66 92 C71 92 74 89 74 84 L74 72 C83 67 90 58 90 44 C90 22 74 6 50 6 Z M34 38 C42 38 46 44 46 50 C46 57 40 60 34 60 C27 60 23 55 23 49 C23 43 27 38 34 38 Z M66 38 C73 38 77 43 77 49 C77 55 73 60 66 60 C60 60 54 57 54 50 C54 44 58 38 66 38 Z M50 61 L56 72 L44 72 Z M38 80 L42 80 L42 92 L38 92 Z M48 80 L52 80 L52 92 L48 92 Z M58 80 L62 80 L62 92 L58 92 Z'), 'evenodd');
  add('heart', 'Heart', svg('M50 90 C20 68 4 52 4 32 C4 17 16 7 29 7 C39 7 46 13 50 21 C54 13 61 7 71 7 C84 7 96 17 96 32 C96 52 80 68 50 90 Z'));
  add('spade', 'Spade', svg('M50 4 C40 24 8 38 8 60 C8 74 20 82 33 79 C39 77 43 73 46 68 C46 80 42 88 33 96 L67 96 C58 88 54 80 54 68 C57 73 61 77 67 79 C80 82 92 74 92 60 C92 38 60 24 50 4 Z'));
  add('club', 'Club', p => { circle(p, 50, 27, 21); circle(p, 27, 58, 21); circle(p, 73, 58, 21); circle(p, 50, 52, 12); poly(p, [[46, 56], [54, 56], [62, 96], [38, 96]]); });
  add('crown', 'Crown', p => { poly(p, [[8, 80], [4, 24], [30, 48], [50, 10], [70, 48], [96, 24], [92, 80]]); rect(p, 8, 84, 84, 12); });
  add('bolt', 'Lightning Bolt', svg('M60 2 L18 56 L46 56 L36 98 L82 38 L54 38 L68 2 Z'));
  add('flame', 'Flame', svg('M50 98 C25 98 12 80 14 61 C16 47 27 39 29 22 C38 31 41 43 39 52 C47 42 50 26 44 2 C63 15 78 33 80 54 C82 44 80 37 75 28 C88 40 90 57 87 68 C84 86 70 98 50 98 Z'));
  add('drop', 'Drop', svg('M50 2 C62 26 82 44 82 64 C82 83 67 98 50 98 C33 98 18 83 18 64 C18 44 38 26 50 2 Z'));
  add('crescent', 'Crescent', p => {
    // Outer circle (50,50,r 46) minus a circle shifted right; the arcs meet where the two circles cross.
    const r1 = 46, cx2 = 68, cy2 = 42, r2 = 38;
    const dx = cx2 - 50, dy = cy2 - 50, d = Math.hypot(dx, dy);
    const a = (r1 * r1 - r2 * r2 + d * d) / (2 * d), h = Math.sqrt(r1 * r1 - a * a);
    const mx = 50 + (dx * a) / d, my = 50 + (dy * a) / d;
    const P1 = [mx + (h * dy) / d, my - (h * dx) / d], P2 = [mx - (h * dy) / d, my + (h * dx) / d];
    const ang = (cx, cy, q) => Math.atan2(q[1] - cy, q[0] - cx);
    p.moveTo(P1[0], P1[1]);
    p.arc(50, 50, r1, ang(50, 50, P1), ang(50, 50, P2), true);
    p.arc(cx2, cy2, r2, ang(cx2, cy2, P2), ang(cx2, cy2, P1), false);
    p.closePath();
  });
  add('shield', 'Shield', svg('M50 3 L92 15 C92 56 77 81 50 97 C23 81 8 56 8 15 Z'));
  add('shield2', 'Striped Shield', svg('M50 3 L92 15 C92 56 77 81 50 97 C23 81 8 56 8 15 Z M44 14 L44 86 C46 87.5 48 88.7 50 89.7 C52 88.7 54 87.5 56 86 L56 14 L50 12.3 Z'), 'evenodd');
  add('wing', 'Wing', svg('M2 30 C30 18 62 16 98 26 C86 33 72 36 57 36 C71 40 81 45 89 52 C73 56 59 54 47 49 C57 57 63 64 69 74 C50 72 34 63 22 53 C13 46 7 39 2 30 Z'));
  add('eye', 'Eye', p => { p.addPath(new Path2D('M2 50 C24 18 76 18 98 50 C76 82 24 82 2 50 Z')); circle(p, 50, 50, 18); circle(p, 50, 50, 8); }, 'evenodd');
  add('bat', 'Bat', svg('M50 36 L46 26 L44 37 C35 30 19 28 2 41 C13 43 17 49 18 57 C24 51 30 51 34 57 C38 51 44 53 50 66 C56 53 62 51 66 57 C70 51 76 51 82 57 C83 49 87 43 98 41 C81 28 65 30 56 37 L54 26 Z'));
  add('radiation', 'Radiation', p => {
    circle(p, 50, 50, 9);
    for (let k = 0; k < 3; k++) {
      const c = (-90 + k * 120) * Math.PI / 180, w = Math.PI / 6;
      p.moveTo(50 + Math.cos(c - w) * 14, 50 + Math.sin(c - w) * 14);
      p.arc(50, 50, 47, c - w, c + w);
      p.arc(50, 50, 14, c + w, c - w, true);
      p.closePath();
    }
  });
  add('biohazard', 'Biohazard', p => {
    for (let k = 0; k < 3; k++) {
      const a = (-90 + k * 120) * Math.PI / 180;
      circle(p, 50 + Math.cos(a) * 20, 50 + Math.sin(a) * 20, 22);
      circle(p, 50 + Math.cos(a) * 27, 50 + Math.sin(a) * 27, 15);
    }
    circle(p, 50, 50, 7);
  }, 'evenodd');
  add('claws', 'Claw Marks', p => {
    for (let i = 0; i < 3; i++) {
      const x = 14 + i * 26;
      p.addPath(new Path2D(`M${x + 14} 2 C${x + 22} 30 ${x + 16} 66 ${x - 2} 98 C${x + 6} 66 ${x + 8} 32 ${x + 14} 2 Z`));
    }
  });
  add('teeth', 'Teeth', p => {
    const pts = [[0, 20], [100, 20], [100, 40]];
    for (let i = 7; i >= 0; i--) pts.push([i * 12.5 + 6.25, 70], [i * 12.5, 40]);
    poly(p, pts);
  });
  add('stitches', 'Stitches', p => { rect(p, 0, 47, 100, 6); for (let i = 0; i < 6; i++) rect(p, 6 + i * 17, 30, 5, 40); });
  add('bullet', 'Bullet', svg('M38 96 L38 44 C38 22 44 8 50 2 C56 8 62 22 62 44 L62 96 Z'));
  add('anchor', 'Anchor', p => {
    circle(p, 50, 14, 10); circle(p, 50, 14, 5);
    p.addPath(new Path2D('M46 24 L54 24 L54 34 L70 34 L70 42 L54 42 L54 86 C66 84 76 76 80 64 L72 62 L90 48 L94 70 L87 66 C82 84 68 96 50 96 C32 96 18 84 13 66 L6 70 L10 48 L28 62 L20 64 C24 76 34 84 46 86 L46 42 L30 42 L30 34 L46 34 Z'));
  }, 'evenodd');
  add('peace', 'Peace Sign', p => {
    circle(p, 50, 50, 48); circle(p, 50, 50, 39);
    p.addPath(new Path2D('M46 11 L54 11 L54 52 L79 77 L73 83 L54 64 L54 89 L46 89 L46 64 L27 83 L21 77 L46 52 Z'));
  }, 'evenodd');
  add('yinyang', 'Yin-Yang', p => {
    p.moveTo(50, 2); p.arc(50, 50, 48, -Math.PI / 2, Math.PI / 2);
    p.arc(50, 74, 24, Math.PI / 2, -Math.PI / 2, true);
    p.arc(50, 26, 24, Math.PI / 2, -Math.PI / 2, false);
    p.closePath();
    circle(p, 50, 26, 7);
    circle(p, 50, 74, 7);
    // outline ring keeps the left half visible
    circle(p, 50, 50, 48); circle(p, 50, 50, 44);
  }, 'evenodd');
  add('diamondsuit', 'Diamond Suit', svg('M50 2 C60 22 74 38 92 50 C74 62 60 78 50 98 C40 78 26 62 8 50 C26 38 40 22 50 2 Z'));
  add('cross', 'Latin Cross', p => poly(p, [[42, 2], [58, 2], [58, 26], [80, 26], [80, 40], [58, 40], [58, 98], [42, 98], [42, 40], [20, 40], [20, 26], [42, 26]]));
  add('splat', 'Ink Splat', p => {
    const pts = [];
    const r = [44, 30, 48, 28, 40, 34, 49, 26, 42, 32, 46, 29, 38, 33, 47, 27];
    for (let i = 0; i < r.length; i++) {
      const a = (i / r.length) * Math.PI * 2;
      pts.push([50 + Math.cos(a) * r[i], 50 + Math.sin(a) * r[i]]);
    }
    p.moveTo((pts[0][0] + pts[1][0]) / 2, (pts[0][1] + pts[1][1]) / 2);
    for (let i = 1; i <= pts.length; i++) {
      const c = pts[i % pts.length], n = pts[(i + 1) % pts.length];
      p.quadraticCurveTo(c[0], c[1], (c[0] + n[0]) / 2, (c[1] + n[1]) / 2);
    }
    p.closePath();
    circle(p, 90, 18, 5); circle(p, 12, 86, 4); circle(p, 86, 88, 3);
  });

  const byKey = Object.fromEntries(list.map(s => [s.key, s]));
  const cache = new Map();
  return {
    list,
    path(key) {
      if (!cache.has(key)) {
        const p = new Path2D();
        (byKey[key] || byKey.circle).build(p);
        cache.set(key, p);
      }
      return cache.get(key);
    },
    rule: key => (byKey[key] || byKey.circle).rule,
  };
})();
