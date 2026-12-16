"""
Sealed outdoor box for the air bag pressure node (../air): XIAO ESP32-C6, MP1584
mini buck converter (22 x 17 mm, adjustable) and a 30 x 20 mm piece of perfboard
for the diode, resistors and capacitors. Wiring: ../docs/air-wiring.svg.

Five printed parts:
  base, lid   PETG or ASA. No opening except the three cable bores.
  clamp       PETG or ASA. Presses the bushings into the bores.
  gasket      TPU. Lies in the groove of the base rim; a ridge on the lid
              presses 0.4 mm into it until lid and rim touch (hard stop).
  bushings    TPU. One around each sensor cable, one with two holes for the 12 V
              and GND wires (the fourth is a spare with one hole, for a 12 V + GND
              feed in a single 4 mm cable). Squeezed lengthwise by the clamp
              they swell against the cable and the bore.
8x M3x12 with nuts: 6 for the lid (nuts slide into slots in the sides), 2 for the
clamp (nuts slide in from below). Every hole and slot is outside the seal. A deep
rib under the lid keeps it from bowing between the screws. Use stainless.

USB has no opening: to flash it, take the lid off and lift the XIAO
out of its corners (only the lid holds it), so leave a few cm of slack in its wires.

Coordinates: x = 0 at the inside of the cable end wall, y = across, XIAO at -y,
buck at +y (its + pads towards the XIAO); z = 0 at the bottom.

Print as exported (base floor down, lid and clamp outer face down), no supports.

Run:  python air_box.py   -> .stl of each part, air_box.step (assembled),
      and a check of fit and seal
"""
import os
import cadquery as cq

# ---------------- bought parts (check with calipers) ----------------
XIAO   = (21.0, 17.8, 1.2)     # length, width, PCB thickness
USB_W, USB_H, USB_OUT = 9.0, 3.2, 1.4   # connector; USB_OUT = past the PCB edge
BUCK   = (22.0, 17.0, 1.6)     # IN end towards the cables
PERF   = (20.0, 30.0, 1.6)
CABLE  = 4.0                   # sensor cables, round jacket
FEED   = 2.5                   # 12 V and GND: two single wires, outside diameter

# ---------------- box ----------------
IN_L, IN_W, IN_R = 61.0, 43.0, 4.0      # cavity
WALL, FLOOR, ROOF = 3.0, 3.0, 4.0
SHELF = 4.5                    # wires and solder joints fit under the boards
ABOVE = 9.5                    # room above the perfboard
BZ    = FLOOR + SHELF          # underside of all boards
TOP   = BZ + PERF[2] + ABOVE   # base rim = lid underside
H     = TOP + ROOF
GAP   = 0.25                   # board to locator, per side

XIAO_C = (48.0, -10.9)
BUCK_C = (45.0, 10.8)
PERF_C = (18.0, 0.0)

# ---------------- lid seal (offsets outward from the cavity) ----------------
GROOVE = (1.4, 4.4)            # inner, outer edge
GROOVE_D = 2.0
GASKET_W, GASKET_H = 2.6, 1.8
RIDGE_W, RIDGE_H = 0.8, 0.6    # squeeze = RIDGE_H - (GROOVE_D - GASKET_H)
FLANGE = 6.0
SEAL_MID = sum(GROOVE) / 2

# ---------------- cable seal ----------------
PORT_Y = {"L": -18.0, "R": 0.0, "12V": 18.0}
PORT_Z = 8.0
BLOCK  = 11.0                  # thickness of the cable end wall
BLOCK_W = 54.0
BORE, BORE_D = 9.0, 8.0
NOSE   = 2.0                   # clamp reaches this far into the bore
BUSH_L = 7.0                   # squeezed to about 6.5
FEED_P = FEED + 0.9             # distance between the two feed wires
CLAMP_T, CLAMP_Z, CLAMP_W = 6.0, (0.5, 16.5), 52.0
CLAMP_Y = (-9.0, 9.0)

# ---------------- screws ----------------
BOSS_R, CLEAR = 3.8, 3.4
SCREW_L = 12.0
NUT_AF, NUT_T = 5.5, 2.4
SLOT_W, SLOT_T = NUT_AF + 0.3, NUT_T + 0.4
NUT_Z = 12.0                   # floor of the lid nut slots
NUT_X = -BLOCK + 2.5           # front of the clamp nut slots
_o, _c = 7.2, 11.2 * 0.7071 - IN_R
SCREWS = ([(-_c, s * (IN_W / 2 + _c + 1.5)) for s in (-1, 1)]     # clear of the cable bores
          + [(IN_L + _c, s * (IN_W / 2 + _c)) for s in (-1, 1)]
          + [(IN_L / 2, s * (IN_W / 2 + _o)) for s in (-1, 1)])
EARS = [(13.0, -1), (48.0, 1)]


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cyl_x(x0, x1, y, z, d):
    return cq.Workplane("YZ").workplane(offset=x0).center(y, z).circle(d / 2).extrude(x1 - x0)


def cyl_z(x, y, r, z0, z1):
    return cq.Workplane("XY").workplane(offset=z0).center(x, y).circle(r).extrude(z1 - z0)


def ring(off, z0, z1):
    """Cavity outline grown by off."""
    return (box(-off, IN_L + off, -IN_W / 2 - off, IN_W / 2 + off, z0, z1)
            .edges("|Z").fillet(IN_R + off))


def band(mid, w, z0, z1):
    return ring(mid + w / 2, z0, z1).cut(ring(mid - w / 2, z0 - 1, z1 + 1))


def corners(c, size, lo, hi, shelf, arm, t=1.2):
    """Corner shelves under a board plus low L-shaped locators around it."""
    x, y = c
    a, b = size[0] / 2, size[1] / 2
    out = None
    for sx in lo:
        for sy in (-1, 1):
            xo, yo = a + GAP, b + GAP
            def q(x0, x1, y0, y1, z0, z1):
                xs, ys = sorted((x + sx * x0, x + sx * x1)), sorted((y + sy * y0, y + sy * y1))
                return box(*xs, *ys, z0, z1)
            p = q(a - shelf, xo + t, b - shelf, yo + t, FLOOR - 0.1, BZ)
            p = p.union(q(xo, xo + t, yo + t - arm, yo + t, FLOOR - 0.1, hi))
            p = p.union(q(xo + t - arm, xo + t, yo, yo + t, FLOOR - 0.1, hi))
            out = p if out is None else out.union(p)
    return out


def buck_clip(side):
    """Shelf and snap clip on the buck's long edge, where the board has no parts:
    beside the inductor on the - side, between resistors and trimmer on the + side."""
    cx, cy = BUCK_C
    cx += 2.5 if side > 0 else -0.9
    e = cy + side * BUCK[1] / 2
    def yz(pts):
        return (cq.Workplane("YZ").workplane(offset=cx - 2.5)
                .polyline([(e + side * u, z) for u, z in pts]).close().extrude(5.0))
    top = BZ + BUCK[2] + 0.15
    arm = yz([(0.2, FLOOR - 0.1), (1.3, FLOOR - 0.1), (1.3, top + 1.5), (0.5, top + 1.5),
              (-0.55, top + 0.3), (-0.55, top), (0.2, top)])
    ys = sorted((e - side * 1.1, e + side * 0.25))
    shelves = box(cx - 5.0, cx - 3.0, *ys, FLOOR - 0.1, BZ).union(
              box(cx + 3.0, cx + 5.0, *ys, FLOOR - 0.1, BZ))
    return arm.union(shelves)


def buck_ends():
    """Stops against sliding lengthwise, between the solder pads."""
    cx, cy = BUCK_C
    out = None
    for s in (-1, 1):
        xs = sorted((cx + s * (BUCK[0] / 2 + GAP), cx + s * (BUCK[0] / 2 + GAP + 1.4)))
        p = box(*xs, cy - 2.0, cy + 2.0, FLOOR - 0.1, BZ + BUCK[2])
        out = p if out is None else out.union(p)
    return out


def passage(x0, x1, name, extra):
    """Hole for what goes through a port: round, or a slot for the two feed wires."""
    y = PORT_Y[name]
    if name != "12V":
        return cyl_x(x0, x1, y, PORT_Z, CABLE + extra)
    h = max(CABLE, FEED) + extra
    return (cq.Workplane("YZ").workplane(offset=x0).center(y, PORT_Z)
            .slot2D(max(FEED_P + FEED + extra, h + 0.01), h).extrude(x1 - x0))


def wires(x0, x1, name):
    y = PORT_Y[name]
    if name != "12V":
        return cyl_x(x0, x1, y, PORT_Z, CABLE)
    return (cyl_x(x0, x1, y - FEED_P / 2, PORT_Z, FEED)
            .union(cyl_x(x0, x1, y + FEED_P / 2, PORT_Z, FEED)))


def pillars(z0, z1):
    """Screw bosses with webs to the wall, full height: nothing overhangs."""
    out = None
    for x, y in SCREWS:
        p = cyl_z(x, y, BOSS_R, z0, z1)
        nx, ny = min(max(x, 2.0), IN_L - 2.0), min(max(y, -IN_W / 2 + 2), IN_W / 2 - 2)
        if abs(x - nx) > 1 and abs(y - ny) > 1:          # corner: web on the diagonal
            web = (cq.Workplane("XY").workplane(offset=z0).rect(7.0, 2 * BOSS_R).extrude(z1 - z0)
                   .rotate((0, 0, 0), (0, 0, 1), 45 if (x - nx) * (y - ny) > 0 else -45)
                   .translate(((x + nx) / 2, (y + ny) / 2, 0)))
        elif abs(x - nx) > 1:
            web = box(*sorted((x, nx)), y - BOSS_R, y + BOSS_R, z0, z1)
        else:
            web = box(x - BOSS_R, x + BOSS_R, *sorted((y, ny)), z0, z1)
        p = p.union(web)
        out = p if out is None else out.union(p)
    return out


def block(z0, z1):
    return (box(-BLOCK, 0, -BLOCK_W / 2, BLOCK_W / 2, z0, z1)
            .edges("|Z and <X").fillet(2.0))


def base():
    b = ring(WALL, 0, TOP)
    # flange for the gasket groove, carried by a 45 deg slope
    b = b.union(ring(FLANGE, TOP - 4.5, TOP))
    r = FLANGE - WALL
    b = b.union(ring(FLANGE, TOP - 4.5 - r, TOP - 4.5).faces("<Z").edges().chamfer(r - 0.01))
    b = b.union(pillars(0, TOP)).union(block(0, TOP))
    # ears: 4.5 mm slot, M4 screw or zip tie
    for ex, s in EARS:
        y0, y1 = sorted((s * (IN_W / 2 + 1), s * (IN_W / 2 + 18)))
        b = b.union(box(ex - 10, ex + 10, y0, y1, 0, 4.0).edges("|Z").fillet(3.0)
                    .cut(cq.Workplane("XY").center(ex, s * (IN_W / 2 + 12.0))
                         .slot2D(11, 4.5).extrude(4.0)))
    b = b.cut(ring(0, FLOOR, TOP + 1))
    b = b.cut(band(SEAL_MID, GROOVE[1] - GROOVE[0], TOP - GROOVE_D, TOP + 1))

    b = b.union(corners(XIAO_C, XIAO, (-1, 1), BZ + XIAO[2], 1.6, 2.8))
    b = b.union(corners(PERF_C, PERF, (-1, 1), BZ + PERF[2], 2.0, 3.5))
    b = b.union(buck_clip(-1)).union(buck_clip(1)).union(buck_ends())

    for name, y in PORT_Y.items():
        b = b.cut(cyl_x(-BLOCK - 1, -BLOCK + BORE_D, y, PORT_Z, BORE))
        b = b.cut(passage(-BLOCK, 2.0, name, 0.5))
        b = b.cut(cq.Workplane("YZ").workplane(offset=-BLOCK - 0.01).center(y, PORT_Z)
                  .circle(BORE / 2 + 0.6).workplane(offset=0.61).circle(BORE / 2).loft())
    for y in CLAMP_Y:
        b = b.cut(cyl_x(-BLOCK - 1, -BLOCK + SCREW_L - CLAMP_T + 0.8, y, PORT_Z, CLEAR))
        b = b.cut(box(NUT_X, NUT_X + SLOT_T, y - SLOT_W / 2, y + SLOT_W / 2, -1, PORT_Z + 3.3))
    for x, y in SCREWS:
        b = b.cut(cyl_z(x, y, CLEAR / 2, H - SCREW_L - 0.8, TOP + 1))
        ys = sorted((y - (3.3 if y > 0 else -3.3), y + (10 if y > 0 else -10)))
        b = b.cut(box(x - SLOT_W / 2, x + SLOT_W / 2, *ys, NUT_Z, NUT_Z + SLOT_T))
    return b


def lid():
    d = ring(FLANGE, TOP, H).union(pillars(TOP, H)).union(block(TOP, H))
    d = d.union(band(SEAL_MID, RIDGE_W, TOP - RIDGE_H, TOP + 0.1))
    # rib: centres the lid in the cavity and stiffens its edge
    d = d.union(band(-1.3, 2.0, TOP - 5.0, TOP + 0.1))

    # hold-down posts on the board corners (0.2 mm above the boards)
    for c, size in ((XIAO_C, XIAO), (PERF_C, PERF)):
        for sx in (-1, 1):
            for sy in (-1, 1):
                x = c[0] + sx * (size[0] / 2 + 0.4)
                y = c[1] + sy * (size[1] / 2 - 0.2)
                d = d.union(box(x - 2, x + 2, y - 2, y + 2, BZ + size[2] + 0.2, TOP + 0.1)
                            .intersect(ring(-0.4, 0, H)))
    for x, y in SCREWS:
        d = d.cut(cyl_z(x, y, CLEAR / 2, TOP - 3, H + 1))
    for name, y in PORT_Y.items():
        d = d.cut(cq.Workplane("XY").workplane(offset=H - 0.4).center(3.0, y)
                  .text(name, 6.0, 1.0, font="Arial", kind="bold"))
    d = d.cut(cq.Workplane("XY").workplane(offset=H - 0.4).center(18.5, PORT_Y["12V"])
              .text("GND", 6.0, 1.0, font="Arial", kind="bold"))
    return d


def clamp():
    x0 = -BLOCK - CLAMP_T
    c = box(x0, -BLOCK, -CLAMP_W / 2, CLAMP_W / 2, *CLAMP_Z).edges("|X").fillet(3.0)
    for name, y in PORT_Y.items():
        c = c.union(cyl_x(-BLOCK - 0.1, -BLOCK + NOSE, y, PORT_Z, BORE - 0.5))
        c = c.cut(passage(x0 - 1, 0, name, 0.6))
    for y in CLAMP_Y:
        c = c.cut(cyl_x(x0 - 1, 0, y, PORT_Z, CLEAR))
    return c


def gasket():
    z = TOP - GROOVE_D
    return band(SEAL_MID, GASKET_W, z, z + GASKET_H)


def bushing(feed=False):
    """Standing on the bed. Holes 0.1 mm over the cable or wire so it slides on."""
    b = (cq.Workplane("XY").circle(BORE / 2 - 0.1).extrude(BUSH_L)
         .faces("<Z or >Z").edges().chamfer(0.4))
    for x, d in ((-FEED_P / 2, FEED), (FEED_P / 2, FEED)) if feed else ((0, CABLE),):
        b = b.cut(cyl_z(x, 0, d / 2 + 0.05, -1, BUSH_L + 1))
    return b


def mocks():
    """Boards and cables as simple solids, for the fit check and the renders."""
    x, y = XIAO_C
    m = {}
    m["xiao"] = box(x - XIAO[0] / 2, x + XIAO[0] / 2, y - XIAO[1] / 2, y + XIAO[1] / 2, BZ, BZ + XIAO[2])
    m["xiao_parts"] = box(x - 8.0, x + 2.5, y - 6, y + 6, BZ + XIAO[2], BZ + XIAO[2] + 2.2)
    xe = x + XIAO[0] / 2
    m["usb"] = box(xe + USB_OUT - 7.4, xe + USB_OUT, y - USB_W / 2, y + USB_W / 2,
                   BZ + XIAO[2], BZ + XIAO[2] + USB_H)
    x, y = BUCK_C
    m["buck"] = box(x - BUCK[0] / 2, x + BUCK[0] / 2, y - BUCK[1] / 2, y + BUCK[1] / 2, BZ, BZ + BUCK[2])
    # inductor, chip, diode, trimmer from the photo (IN end at -x, + side at -y)
    z = BZ + BUCK[2]
    m["buck_l"] = box(x + 0.8, x + 7.4, y - 1.4, y + 6.5, z, z + 3.0)
    m["buck_parts"] = (box(x - 5.5, x - 1.0, y - 4.0, y + 3.5, z, z + 1.6)
                       .union(box(x - 7.5, x - 0.5, y + 4.4, y + 7.8, z, z + 2.2))
                       .union(box(x + 1.8, x + 6.3, y - 7.8, y - 4.4, z, z + 1.8)))
    x, y = PERF_C
    m["perf"] = box(x - PERF[0] / 2, x + PERF[0] / 2, y - PERF[1] / 2, y + PERF[1] / 2, BZ, BZ + PERF[2])
    z = BZ + PERF[2]
    m["perf_parts"] = box(x - 7.5, x + 7.5, y - 12, y + 12, z, z + 7.0)
    # screws and nuts, the nuts pulled against their slots
    top, n = H, 0
    for x, y in SCREWS:
        nz = NUT_Z + SLOT_T - NUT_T
        m[f"screw_{n}"] = (cyl_z(x, y, 1.5, top - SCREW_L, top).union(cyl_z(x, y, 2.75, top, top + 3))
                           .union(cq.Workplane("XY").workplane(offset=nz).center(x, y)
                                  .polygon(6, NUT_AF / 0.866).extrude(NUT_T)
                                  .rotate((x, y, 0), (x, y, 1), 90)))
        n += 1
    x0 = -BLOCK - CLAMP_T
    for y in CLAMP_Y:
        m[f"screw_{n}"] = (cyl_x(x0, x0 + SCREW_L, y, PORT_Z, 3.0).union(cyl_x(x0 - 3, x0, y, PORT_Z, 5.5))
                           .union(cq.Workplane("YZ").workplane(offset=NUT_X).center(y, PORT_Z)
                                  .polygon(6, NUT_AF / 0.866).extrude(NUT_T)
                                  .rotate((0, y, PORT_Z), (1, y, PORT_Z), 90)))
        n += 1
    for n, yc in PORT_Y.items():
        m["cable_" + n] = wires(-30, 4.0, n)
        # bushing as it ends up: swollen to fill the bore
        m["bush_" + n] = (cyl_x(-BLOCK + NOSE, -BLOCK + BORE_D, yc, PORT_Z, BORE)
                          .cut(wires(-BLOCK, 0, n)))
    return m


def volume(wp):
    return sum(s.Volume() for s in wp.solids().vals())


def check(parts, m):
    ok = True

    def say(name, good, text):
        nonlocal ok
        ok &= bool(good)
        print(f"  {'ok  ' if good else 'FAIL'} {name}: {text}")

    allp = {**parts, **m}
    names = list(allp)
    for i, a in enumerate(names):
        for c in names[i + 1:]:
            v = volume(allp[a].intersect(allp[c]))
            if {a, c} == {"lid", "gasket"}:
                want = RIDGE_H - (GROOVE_D - GASKET_H)
                length = volume(band(SEAL_MID, 1.0, 0, 1))
                say("lid ridge in gasket", abs(v / (length * RIDGE_W) - want) < 0.03,
                    f"{v / (length * RIDGE_W):.2f} mm all round")
            elif v > 0.01:
                say(f"{a} / {c}", False, f"overlap {v:.2f} mm3")
    for n, p in parts.items():
        say(n, p.solids().size() == 1 and p.val().isValid(), f"{p.solids().size()} solid")

    # Seal: take everything away from a big block. The air inside must be left
    # as a piece of its own, not joined to the air outside.
    air = box(-40, IN_L + 20, -60, 60, -10, H + 10)
    for p in [parts[k] for k in ("base", "lid", "gasket")] + [m[k] for k in m if k[:5] in ("cable", "bush_")]:
        air = air.cut(p)
    probe = cq.Vector(IN_L / 2, 0, TOP - 3)
    inside = [s for s in air.solids().vals() if s.isInside(probe)]
    v = inside[0].Volume() / 1000 if inside else 0
    say("seal", len(inside) == 1 and v < IN_L * IN_W * (TOP - FLOOR) / 1000, f"inside air {v:.1f} cm3, closed off")
    print("  fit and seal", "passed" if ok else "FAILED")
    return ok


if __name__ == "__main__":
    out = os.path.dirname(os.path.abspath(__file__))
    parts = {"base": base(), "lid": lid(), "clamp": clamp(), "gasket": gasket()}
    bb = parts["base"].union(parts["lid"]).union(parts["clamp"]).val().BoundingBox()
    print(f"outside {bb.xlen:.0f} x {bb.ylen:.0f} (ears) x {bb.zlen:.1f} mm")
    if not check(parts, mocks()):
        raise SystemExit(1)
    flat = {
        "base": parts["base"],
        "lid": parts["lid"].rotate((0, 0, 0), (1, 0, 0), 180).translate((0, 0, H)),
        "clamp": parts["clamp"].rotate((0, 0, 0), (0, 1, 0), -90).translate((0, 0, 0)),
        "gasket": parts["gasket"].translate((0, 0, GROOVE_D - TOP)),
        "bushings": cq.Workplane(obj=cq.Compound.makeCompound(
            [bushing(i == 2).translate((14 * i, 0, 0)).val() for i in range(4)])),
    }
    f = flat["clamp"]
    flat["clamp"] = f.translate((0, 0, -f.val().BoundingBox().zmin))
    for name, part in flat.items():
        cq.exporters.export(part, os.path.join(out, f"air_box_{name}.stl"), tolerance=0.02, angularTolerance=0.1)
    asm = cq.Assembly()
    for name, part in parts.items():
        asm.add(part, name=name)
    asm.export(os.path.join(out, "air_box.step"))
    print("wrote air_box_*.stl and air_box.step")
