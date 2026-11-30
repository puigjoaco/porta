.pragma library
// Porta · door geometry (B · Volumen). Single source for the QML client and the HTML reference.
//
// Everything is derived from the opening rectangle in the item's own pixels:
//   ox, ot = left and top of the arch, ow = its width, ofl = floor y (foot of the jambs)
// plus the leaf angle in degrees (0 = shut, flush with the back plane; 90 = edge-on).
// The arch head is a semicircle of radius ow/2, the foot is square.
//
// QML:
//   import "DoorGeometry.js" as Geo
//   readonly property var g: Geo.frame(ox, ot, ow, ofl, leafAngle, "scene")
//   ShapePath { PathSvg { path: g.front } }      // every *path* is SVG path data
//
// The HTML reference inlines this same file (build.py strips the pragma line), so the
// screenshots and the client draw from identical numbers.

var PRESET = {
    // big door: panel, settings card, Conectar portal. Wall 40/192 of the width deep,
    // camera 720/192 widths away, eye at 56 % of the opening height.
    scene: { depth: 40 / 192, cam: 720 / 192, eye: 142 / 254, gap: 1.6 / 192, steps: 28 },
    // row icon (opening 28×39 inside a 30×40 box): a deeper reveal so it reads at 20–40 px
    icon: { depth: 7.5 / 28, cam: 98 / 28, eye: 22 / 39, gap: 0, steps: 16 }
};

function r2(v) { return Math.round(v * 100) / 100; }
function pt(p) { return r2(p[0]) + " " + r2(p[1]); }
function poly(pts) { return pts.length ? "M" + pts.map(pt).join("L") + "Z" : ""; }
function line(pts) { return "M" + pts.map(pt).join("L"); }

// closed arch outline (fill) and the same without the floor edge (strokes)
function arch(x, t, w, fl) {
    var r = w / 2;
    return "M" + r2(x) + " " + r2(fl) + "V" + r2(t + r) + "A" + r2(r) + " " + r2(r) + " 0 0 1 " + r2(x + w) + " " + r2(t + r) + "V" + r2(fl) + "Z";
}
function archOpen(x, t, w, fl) { var s = arch(x, t, w, fl); return s.substring(0, s.length - 1); }

// the arch as points, counter-clockwise on screen (y down): foot-left, up, over, down, foot-right
function archPts(x, t, w, fl, steps) {
    var r = w / 2, pts = [[x, fl], [x, t + r]];
    for (var i = 1; i < steps; i++) {
        var a = Math.PI * i / steps;
        pts.push([x + r - r * Math.cos(a), t + r - r * Math.sin(a)]);
    }
    pts.push([x + w, t + r], [x + w, fl]);
    return pts;
}

// one-point perspective; Z is depth away from the viewer, in drawing units
function proj(X, Y, Z, c) { var k = c.D / (c.D + Z); return [c.ex + (X - c.ex) * k, c.ey + (Y - c.ey) * k]; }

// an arched leaf hinged on its left edge in the back plane, swung `deg` away from the viewer
function leaf(x, t, w, fl, deg, depth, c, steps) {
    var r = w / 2, th = deg * Math.PI / 180, cs = Math.cos(th), sn = Math.sin(th);
    function P(u, v) { return proj(x + u * cs, v, depth + u * sn, c); }
    var pts = [P(0, fl), P(0, t + r)];
    for (var i = 1; i < steps; i++) {
        var a = Math.PI * i / steps;
        pts.push(P(r - r * Math.cos(a), t + r - r * Math.sin(a)));
    }
    pts.push(P(w, t + r), P(w, fl));
    return { pts: pts, edge: [P(w, t + r), P(w, fl)], hinge: P(0, fl), knob: P(w * 0.87, t + (fl - t) * 0.58) };
}

// Sutherland–Hodgman: clip a polygon to a convex polygon (the back opening), so no clip path is needed
function clip(subject, clipPoly) {
    var n = clipPoly.length, area = 0, i, j;
    for (i = 0; i < n; i++) { var a = clipPoly[i], b = clipPoly[(i + 1) % n]; area += a[0] * b[1] - b[0] * a[1]; }
    var sgn = area > 0 ? 1 : -1;
    function side(A, B, p) { return sgn * ((B[0] - A[0]) * (p[1] - A[1]) - (B[1] - A[1]) * (p[0] - A[0])); }
    function cut(S, E, A, B) {
        var dx = E[0] - S[0], dy = E[1] - S[1], ex = B[0] - A[0], ey = B[1] - A[1];
        var den = dx * ey - dy * ex;
        if (Math.abs(den) < 1e-9) return E;
        var tt = ((A[0] - S[0]) * ey - (A[1] - S[1]) * ex) / den;
        return [S[0] + dx * tt, S[1] + dy * tt];
    }
    var out = subject.slice();
    for (i = 0; i < n && out.length; i++) {
        var A = clipPoly[i], B = clipPoly[(i + 1) % n], inp = out, S = inp[inp.length - 1];
        out = [];
        for (j = 0; j < inp.length; j++) {
            var E = inp[j], eIn = side(A, B, E) >= -1e-6, sIn = side(A, B, S) >= -1e-6;
            if (eIn) { if (!sIn) out.push(cut(S, E, A, B)); out.push(E); }
            else if (sIn) out.push(cut(S, E, A, B));
            S = E;
        }
    }
    return out;
}

// Everything the drawing needs for one opening and one leaf angle.
// u = drawing unit: 1 at the panel's 192-px-wide opening; every size below scales with it.
function frame(ox, ot, ow, ofl, deg, presetName) {
    var p = PRESET[presetName || "scene"];
    var u = ow / 192, h = ofl - ot, cx = ox + ow / 2;
    var c = { ex: cx, ey: ot + h * p.eye, D: ow * p.cam };
    var depth = ow * p.depth, K = c.D / (c.D + depth);
    var bx = c.ex + (ox - c.ex) * K, bt = c.ey + (ot - c.ey) * K, bw = ow * K, bf = c.ey + (ofl - c.ey) * K;
    var g = ow * p.gap;
    var lf = leaf(ox + g, ot + g, ow - 2 * g, ofl, deg, depth, c, p.steps);
    var leafPts = clip(lf.pts, archPts(bx, bt, bw, bf, 48));
    var spillDx = 44 * u * 96 / 112;                    // floor lines toward the viewer diverge from the vanishing point
    return {
        u: u, cx: cx, ex: c.ex, ey: c.ey, depth: depth, K: K,
        ox: ox, ot: ot, ow: ow, ofl: ofl,
        bx: bx, bt: bt, bw: bw, bf: bf,                 // back opening (where the wall ends and the light begins)
        front: arch(ox, ot, ow, ofl),                    // wall-face opening: fill with the reveal gradient
        lip: archOpen(ox, ot, ow, ofl),                  // hairline where the wall face turns into the reveal; also the live ring
        back: arch(bx, bt, bw, bf),                      // the light beyond (sky + sun), the leak rim
        sill: poly([[ox, ofl], [ox + ow, ofl], [bx + bw, bf], [bx, bf]]),
        leaf: poly(leafPts),                             // already clipped to the back opening
        leafX0: lf.hinge[0], leafX1: lf.edge[0][0],      // horizontal gradient span of the leaf
        edge: line(lf.edge),                             // the leaf's free edge, lit
        edgeOpacity: Math.max(0, Math.min(1, (deg - 2) / 6)),
        knob: { x: lf.knob[0], y: lf.knob[1], r: 3.6 * u, opacity: Math.max(0, 1 - deg / 25) },
        under: "M" + r2(bx + 3 * u) + " " + r2(bf - 0.5 * u) + "H" + r2(bx + bw - 3 * u),   // light under a shut leaf
        sun: { x: cx + 14 * u, y: bf + 6 * u, r: 130 * u, sy: 0.78 },
        sky: { y1: bt, y2: bf },
        reveal: { y1: ot, y2: ofl },
        sillGrad: { y1: bf, y2: ofl },
        spillQuad: poly([[ox, ofl], [ox + ow, ofl], [ox + ow + spillDx, ofl + 44 * u], [ox - spillDx, ofl + 44 * u]]),
        // pre-rendered soft light (assets/light/*.png), boxes in item pixels
        halo: { x: cx - 190 * u, y: ofl - 211 * u, w: 380 * u, h: 342 * u },
        spill: { x: ox - 50 * u, y: ofl, w: ow + 100 * u, h: 56 * u },
        leakGlow: { x: cx - 120 * u, y: ofl, w: 240 * u, h: 24 * u },
        floor: { x1: cx - 220 * u, x2: cx + 220 * u, y: ofl },
        ringOrigin: { x: cx, y: ofl }
    };
}
