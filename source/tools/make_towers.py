#!/usr/bin/env python3
"""Makes barbiecan_towers.h: the T1 page's sculpture, three towers of solid slabs after the owner's picture of it
(reference/skulptur/axis-hvile.jpg), one tower a page (brut, force, barbi), and the small cubes each tower lets out,
planned so that no two pieces ever meet.

Space: u runs into the picture to the lower left, v to the lower right, h up; the camera looks from below, so each
box shows its front (u at its least: grey), its side (v at its least: white) and its underside (h at its least: dark).
Units are pixels of the owner's 2000 x 1125 picture; the page draws them at SCALE.

The pieces cannot meet: each tower keeps to its own band of u (LANE), its slabs only move in v and h and its layers
each keep their own heights, and its cubes move in a plane just in front of the tower's front, checked here against
each other at every step of the way. Run: python3 -I tools/make_towers.py   (checks, then writes the header)
"""
import math
import os
import random

import numpy as np

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "barbiecan_towers.h")

US, VS = (-0.759, 0.651), (0.882, 0.471)     # a unit of u and of v on the picture (h is straight up)
SCALE = 0.18
ORIGIN = (1000, 1000)                         # where u = v = h = 0 is on the picture
SHIFT = (87, 2.5)                               # then on the page, after SCALE
SAFE = (25, 203)                              # the page's rows between the numbers and the tabs

# (u, depth in u, length in v, slabs (top, bottom, slot: (from v, bottom, top) or None), spine (v0, v1) or None)
TOWERS = [
    ("brut", 360, 40, 195, [(801, 541, (38, 585, 615)), (429, 269, (35, 380, 410))], None),
    ("force", 200, 65, 218, [(823, 543, (44, 587, 617)), (418, 243, None)], None),
    ("barbi", 0, 83, 248, [(839, 533, (48, 573, 618)), (400, 203, (48, 339, 375))], (211, 248)),
]
# Spread apart from the owner's picture so more of each shows: each tower further back by SPREAD_U and as much higher as
# keeps it on the same rows, so it only moves left on the page.
SPREAD_U = {"barbi": 0, "force": 140, "brut": 280}


def spread(t):
    name, u0, ud, vl, slabs, spine = t
    du = SPREAD_U[name]
    dh = du * US[1]
    lift = lambda h: int(round(h + dh))
    return (name, u0 + du, ud, vl, [(lift(a), lift(b), (s[0], lift(s[1]), lift(s[2])) if s else None)
                                    for a, b, s in slabs], spine)


TOWERS = [spread(t) for t in TOWERS]
LANE = {"barbi": (-200, 200), "force": (200, 460), "brut": (460, 900)}
# Each chorus mode moves the outer towers a step further from the middle one (brut back, barbi forward), on the same
# rows; the first mode (I, where a new sound has it) leaves them where they are above.
CHORUS_STEP, CHORUS_SIDE = 45, {"brut": 1, "force": 0, "barbi": -1}


def chorus_moved(name, b, mode):
    du = CHORUS_SIDE[name] * CHORUS_STEP * (mode - 1)
    dh = du * US[1]
    return (b[0] + du, b[1] + du, b[2], b[3], b[4] + dh, b[5] + dh)
SLIDE, SPREAD, LAYER_SHIFT, LAYER_GAP = 40, 22, 16, 7
CUBES, SIZES = 6, (28, 40, 56)


def sm(x):
    x = min(1.0, max(0.0, x))
    return x * x * (3 - 2 * x)


def hsh(i):
    i = (i * 2654435761) & 0xffffffff
    i ^= i >> 15
    i = (i * 0x2c1b3c6d) & 0xffffffff
    i ^= i >> 12
    return i


def page_y(u, v, h):
    return ((ORIGIN[1] + u * US[1] + v * VS[1] - h) * SCALE) + SHIFT[1]


def cube_at(c, a):
    t = sm((a * 1.35 - c["late"]) / 0.9)
    s = c["s"] * min(1.0, t * 3)
    v = c["sv"] + (c["ev"] - c["sv"]) * t
    h = c["sh"] + (c["eh"] - c["sh"]) * t
    return (c["u"] - s / 2, c["u"] + s / 2, v - s / 2, v + s / 2, h - s / 2, h + s / 2)


def meet(a, b, gap=0.5):
    return all(min(a[2 * k + 1], b[2 * k + 1]) - max(a[2 * k], b[2 * k]) > gap for k in range(3))


def plan_cubes(tower):
    name, u0, ud, vl, slabs, spine = tower
    top, bot = slabs[0][0], slabs[1][1]
    cv, ch = vl / 2, (top + bot) / 2
    out, i = [], 0
    while len(out) < CUBES and i < 20000:
        i += 1
        r = hsh(len(name) * 101 + i)
        s = SIZES[r % 3]
        ang = ((r >> 4) % 360) * math.pi / 180
        dist = 0.62 + ((r >> 13) % 100) / 160.0
        c = dict(s=s, u=u0 - s / 2 - 2 - ((r >> 20) % 3) * 4,
                 sv=cv + math.cos(ang) * vl * 0.3, sh=ch + math.sin(ang) * (top - bot) * 0.3,
                 ev=cv + math.cos(ang) * (vl * dist + 40), eh=ch + math.sin(ang) * ((top - bot) * dist * 0.62 + 40),
                 late=len(out) * 0.07)
        if c["u"] - s / 2 < LANE[name][0]:
            continue
        ys = [page_y(c["u"] + du, c["ev"] + dv, c["eh"] + dh) for du in (-s / 2, s / 2) for dv in (-s / 2, s / 2)
              for dh in (-s / 2, s / 2)]
        if min(ys) < SAFE[0] or max(ys) > SAFE[1]:
            continue
        if any(meet(cube_at(c, t), cube_at(o, t), -2) for t in np.linspace(0, 1, 160) for o in out):
            continue
        out.append(c)
    assert len(out) == CUBES, name
    return out


def pieces(tower, cubes, a):
    """The reference for the page's own code: a = four amounts 0..1. Returns (piece, box)."""
    name, u0, ud, vl, slabs, spine = tower
    out, pid = [], 0
    for k, (top, bot, slot) in enumerate(slabs):
        side = 1 if k == 0 else -1
        dv, dh = side * SLIDE * sm(a[0]), side * SPREAD * sm(a[3])
        n = 1 + int(round(2 * a[1]))
        cut = sm(a[1]) if n > 1 else 0
        for j in range(n):
            pid += 1
            lo, hi = bot + (top - bot) * j / n, bot + (top - bot) * (j + 1) / n
            lo2, hi2 = lo + (LAYER_GAP * cut / 2 if j else 0), hi - (LAYER_GAP * cut / 2 if j < n - 1 else 0)
            lv = dv + (1 if j % 2 == 0 else -1) * LAYER_SHIFT * cut
            bs = [(lo2, hi2, 0, vl)]
            if slot:
                gv, g0, g1 = slot
                g0, g1 = max(g0, lo2), min(g1, hi2)
                if g1 > g0:
                    bs = [(lo2, hi2, 0, gv)] + ([(lo2, g0, gv, vl)] if g0 > lo2 else []) + \
                         ([(g1, hi2, gv, vl)] if hi2 > g1 else [])
            if spine and k == 0 and j == 0:
                bs.append((slabs[1][0], lo2, spine[0], spine[1]))
            out += [(name + str(pid), (u0, u0 + ud, lv + b[2], lv + b[3], b[0] + dh, b[1] + dh)) for b in bs]
    for i, c in enumerate(cubes):
        b = cube_at(c, a[2])
        if b[1] > b[0]:
            out.append((name + "c%d" % i, b))
    return out


def check(plans):
    random.seed(7)
    worst, most, ys, xs = 0, 0, [], []
    for trial in range(3000):
        a = {t[0]: [random.choice((0.0, 1.0, random.random())) for _ in range(4)] for t in TOWERS}
        ps, mode = [], random.choice((0, 1, 2, 3, random.random() * 3))
        for t in TOWERS:
            ps += [(p, chorus_moved(t[0], b, mode)) for p, b in pieces(t, plans[t[0]], a[t[0]])]
        most = max(most, len(ps))
        xs += [((ORIGIN[0] + b[k] * US[0] + b[2 + m] * VS[0]) * SCALE) + SHIFT[0] for _, b in ps for k in (0, 1) for m in (0, 1)]
        for i in range(len(ps)):
            b = ps[i][1]
            ys += [page_y(b[0], b[2], b[5]), page_y(b[1], b[3], b[4])]
            for j in range(i + 1, len(ps)):
                if ps[i][0] != ps[j][0] and meet(b, ps[j][1]):
                    worst += 1
    print("columns %.1f..%.1f" % (min(xs), max(xs)))
    return worst, most, min(ys), max(ys)


def main():
    plans = {t[0]: plan_cubes(t) for t in TOWERS}
    worst, most, y0, y1 = check(plans)
    print("3000 settings: %d meetings, at most %d boxes, rows %.1f..%.1f" % (worst, most, y0, y1))
    rest = [b for t in TOWERS for _, b in pieces(t, plans[t[0]], [0, 0, 0, 0])]
    xs = [((ORIGIN[0] + u * US[0] + v * VS[0]) * SCALE) + SHIFT[0] for b in rest for u in b[:2] for v in b[2:4]]
    ry = [page_y(u, v, h) for b in rest for u in b[:2] for v in b[2:4] for h in b[4:6]]
    print("at rest: columns %.1f..%.1f rows %.1f..%.1f" % (min(xs), max(xs), min(ry), max(ry)))
    assert worst == 0 and y0 >= SAFE[0] - 1 and y1 <= SAFE[1] + 1
    q = lambda v: int(round(v))
    with open(OUT, "w") as f:
        f.write("// Generated by tools/make_towers.py (do not edit): the T1 page's three towers (brut, force, barbi) and\n")
        f.write("// the small cubes each lets out, in pixels of the owner's picture; see the tool for the space.\n")
        f.write("enum { TOWERS = 3, TOWER_CUBES = %d, MAX_BOXES = 64, SLIDE = %d, SPREAD = %d, LAYER_SHIFT = %d,\n"
                "       LAYER_GAP = %d, CHORUS_STEP = %d,\n       LIFT = %d };   // LIFT: h per u, in 1/4096, that keeps a tower on its rows\n" % (
            CUBES, SLIDE, SPREAD, LAYER_SHIFT, LAYER_GAP, CHORUS_STEP, q(US[1] * 4096)))
        f.write("// page position of (u, v, h), in 1/256 pixel: x = X0 + (u*UX + v*VX) >> 8, y = Y0 + (u*UY + v*VY - h*HH) >> 8\n")
        f.write("enum { X0 = %d, Y0 = %d, UX = %d, VX = %d, UY = %d, VY = %d, HH = %d };\n" % (
            q(((ORIGIN[0]) * SCALE + SHIFT[0]) * 256), q((ORIGIN[1] * SCALE + SHIFT[1]) * 256),
            q(US[0] * SCALE * 65536), q(VS[0] * SCALE * 65536), q(US[1] * SCALE * 65536), q(VS[1] * SCALE * 65536),
            q(SCALE * 65536)))
        f.write("// how far y moves for a step in x along a u edge and along a v edge, in 1/4096\n")
        f.write("enum { SLOPE_U = %d, SLOPE_V = %d };\n" % (q(US[1] / US[0] * 4096), q(VS[1] / VS[0] * 4096)))
        f.write("struct Tower { short u, depth, length, top[2], bottom[2], slot_v[2], slot_lo[2], slot_hi[2], spine_v0,"
                " spine_v1; };\n")
        f.write("static const Tower TOWER[TOWERS] = {   // slot_v 0: no slot; spine_v1 0: no spine\n")
        for name, u0, ud, vl, slabs, spine in TOWERS:
            sl = [s[2] or (0, 0, 0) for s in slabs]
            f.write("    {%d, %d, %d, {%d, %d}, {%d, %d}, {%d, %d}, {%d, %d}, {%d, %d}, %d, %d},   // %s\n" % (
                u0, ud, vl, slabs[0][0], slabs[1][0], slabs[0][1], slabs[1][1], sl[0][0], sl[1][0], sl[0][1], sl[1][1],
                sl[0][2], sl[1][2], spine[0] if spine else 0, spine[1] if spine else 0, name))
        f.write("};\n")
        f.write("// a cube: its size, its u, where it starts and ends in v and h, how late it sets out (of 256)\n")
        f.write("struct TowerCube { short size, u, v0, h0, v1, h1, late; };\n")
        f.write("static const TowerCube TOWER_CUBE[TOWERS][TOWER_CUBES] = {\n")
        for name, *_ in TOWERS:
            f.write("    {")
            f.write(", ".join("{%d, %d, %d, %d, %d, %d, %d}" % (c["s"], q(c["u"]), q(c["sv"]), q(c["sh"]), q(c["ev"]),
                                                                q(c["eh"]), q(c["late"] * 256)) for c in plans[name]))
            f.write("},\n")
        f.write("};\n")
    print("wrote %s" % OUT)


if __name__ == "__main__":
    main()
