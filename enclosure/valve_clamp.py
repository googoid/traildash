"""
Clamp for the U.S. Solid 1/4" 12 V solenoid valve (USS2-00065) in the tire inflation line.

It holds the valve by its black coil, lying on its side on a flat surface. Two printed parts,
ASA (the coil gets warm when it's on for long) or PETG:
  base  screws to the surface (4 x M6 with washers through the foot plate, which runs under
        the whole valve so it doesn't hang off the clamp). Holds the lower half of the coil.
  cap   clamps the upper half with 2 x M3 into nuts in the base.

The clamp covers only the top end of the coil (the acorn-nut end), so the wires, which
leave the coil near the steel body, stay free. A lip at the acorn-nut end overlaps the
coil's top face, so the valve can't slide out that way; the squeeze holds it the other
way. The cap rests GAP above the base on the coil, so the screws squeeze the coil
between the two halves. The coil is round, so the valve can be turned in the clamp to
point the ports any way except straight down.

Coordinates: x along the valve axis, x = 0 at the coil's top face (acorn nut at x < 0,
steel body at x > COIL_H); y across, z = 0 at the bottom, valve axis at about ZA.

Print the base bottom down and the cap top down, no supports. The M3 nuts slide into
slots in the body-side face of the base, so they can go in after the base is screwed down.

Run:  python valve_clamp.py   -> valve_clamp_base.stl, valve_clamp_cap.stl,
      valve_clamp.step (assembled with the valve), and a fit check
"""
import os
import cadquery as cq

# ---------------- valve: PLACEHOLDERS, measure with calipers ----------------
# The U.S. Solid listing gives 3.13 x 1.82 x 1.67 in (79.5 x 46.2 x 42.4 mm) overall;
# everything else is guessed from the product photos.
COIL_D, COIL_H = 42.4, 33.0     # black coil: diameter, length along the axis
NUT_D, NUT_H = 20.0, 14.0       # acorn nut and the washer under it, top of the valve
BODY_D, BODY_H = 32.0, 32.5     # steel body below the coil
PORT_X = 16.0                   # port axis from the coil's bottom face
FIT_D, FIT_L = 22.0, 30.0       # hose fitting in each port: across corners, length from the body
WIRE_X = 8.0                    # wires leave the coil this far from its bottom face (body side)

# ---------------- clamp ----------------
W      = 18.0                   # clamp length along the coil, from its top face
LIP_T  = 2.4                    # lip over the coil's top face
LIP_HOLE = NUT_D + 1.5          # hole in the lip for the acorn nut
CLEAR  = 0.15                   # coil to pocket, per side
R      = COIL_D / 2 + CLEAR     # pocket radius
ROOF = 3.0
GAP    = 0.5                    # cap above the base before tightening = squeeze
EAR_T  = 5.0                    # foot plate thickness
FLOOR  = EAR_T + 2.0            # the coil clears the foot plate beyond the clamp
ZA     = FLOOR + R              # pocket axis; base top
X0, X1 = -LIP_T, W

# screws and ears
SCREW_Y = R + 4.5               # M3 screws at +-SCREW_Y
HALF_W  = SCREW_Y + 5.5
M3, HEAD_D = 3.4, 6.4                       # clearance hole, counterbore for the head
NUT_AF, NUT_T = 5.5, 2.4
SLOT_W = NUT_AF + 0.3
EAR, M6 = 14.0, 6.6                         # foot plate: ear width beside the clamp, M6 holes
FOOT_X1 = COIL_H + BODY_H                  # foot plate runs to the end of the valve

# coil seated on the bottom of the base pocket; cap pocket touches its top
COIL_Z = ZA - R + COIL_D / 2
CAP_C  = COIL_Z + COIL_D / 2 - R
CAP_Z0 = ZA + GAP
CAP_Z1 = CAP_C + R + ROOF

# nut slots: as high as the screw allows, in the base under the cap
SLOT_Z1 = ZA - 3.0
SLOT_Z0 = SLOT_Z1 - NUT_T - 0.4
SCREW_L = 20                    # M3 socket head length (the longest on hand)
# the heads sit in counterbores deep enough that the screw ends 0.5 mm past the nut
HEAD_H  = CAP_Z1 - (SLOT_Z0 - 0.5 + SCREW_L)
FOOT_HOLES_X = ((X0 + X1) / 2, FOOT_X1 - EAR / 2)


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cyl_x(x0, x1, y, z, d):
    return cq.Workplane("YZ").workplane(offset=x0).center(y, z).circle(d / 2).extrude(x1 - x0)


def cyl_y(y0, y1, x, z, d):
    return cq.Workplane("XZ").workplane(offset=-y1).center(x, z).circle(d / 2).extrude(y1 - y0)


def cyl_z(x, y, d, z0, z1):
    return cq.Workplane("XY").workplane(offset=z0).center(x, y).circle(d / 2).extrude(z1 - z0)


def hex_z(x, y, af, z0, z1):
    return cq.Workplane("XY").workplane(offset=z0).center(x, y).polygon(6, af / 0.866).extrude(z1 - z0)


def cuts(axis_z):
    """Coil pocket and the acorn-nut hole in the lip, around an axis at axis_z."""
    return cyl_x(0, X1 + 1, 0, axis_z, 2 * R).union(cyl_x(X0 - 1, 0, 0, axis_z, LIP_HOLE))


def base():
    xm = (X0 + X1) / 2
    b = box(X0, X1, -HALF_W, HALF_W, 0, ZA).edges("|Z").fillet(0.8)
    b = b.union(box(X0, FOOT_X1, -HALF_W - EAR, HALF_W + EAR, 0, EAR_T).edges("|Z").fillet(4.0))
    b = b.cut(cuts(ZA))
    for y in (-SCREW_Y, SCREW_Y):
        b = (b.cut(cyl_z(xm, y, M3, -1, ZA + 1))
             .cut(hex_z(xm, y, SLOT_W, SLOT_Z0, SLOT_Z1))
             .cut(box(xm, X1 + 1, y - SLOT_W / 2, y + SLOT_W / 2, SLOT_Z0, SLOT_Z1)))
    for x in FOOT_HOLES_X:
        for s in (-1, 1):
            b = b.cut(cyl_z(x, s * (HALF_W + EAR / 2), M6, -1, EAR_T + 1))
    return b


def cap():
    xm = (X0 + X1) / 2
    c = box(X0, X1, -HALF_W, HALF_W, CAP_Z0, CAP_Z1).edges("|Z").fillet(0.8)
    c = c.edges("|X and >Z").fillet(1.5)
    c = c.cut(cuts(CAP_C))
    for y in (-SCREW_Y, SCREW_Y):
        c = c.cut(cyl_z(xm, y, M3, CAP_Z0 - 1, CAP_Z1 + 1)).cut(cyl_z(xm, y, HEAD_D, CAP_Z1 - HEAD_H, CAP_Z1 + 1))
    return c


def valve():
    z = COIL_Z
    px = COIL_H + PORT_X
    v = (cyl_x(0, COIL_H, 0, z, COIL_D)
         .union(cyl_x(-NUT_H, 0, 0, z, NUT_D))
         .union(cyl_x(COIL_H, COIL_H + BODY_H, 0, z, BODY_D))
         .union(cyl_y(-BODY_D / 2 - FIT_L, BODY_D / 2 + FIT_L, px, z, FIT_D))
         .union(box(COIL_H - WIRE_X - 2.5, COIL_H - WIRE_X + 2.5, -3, 3, z + COIL_D / 2 - 1, z + COIL_D / 2 + 6)))
    return v


def mocks():
    m = {"valve": valve()}
    xm = (X0 + X1) / 2
    top = CAP_Z1 - HEAD_H
    for i, y in enumerate((-SCREW_Y, SCREW_Y)):
        m[f"screw_{i}"] = cyl_z(xm, y, 3.0, top - SCREW_L, top).union(cyl_z(xm, y, 5.5, top, top + 3))
        m[f"nut_{i}"] = hex_z(xm, y, NUT_AF, SLOT_Z1 - NUT_T, SLOT_Z1)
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
            if a.startswith(("screw", "nut")) and c.startswith(("screw", "nut")):
                continue
            v = volume(allp[a].intersect(allp[c]))
            if v > 0.01:
                say(f"{a} / {c}", False, f"overlap {v:.2f} mm3")
    for n, p in parts.items():
        say(n, p.solids().size() == 1 and p.val().isValid(), f"{p.solids().size()} solid")
    say("squeeze", GAP > 0, f"cap {GAP:.1f} mm above the base before tightening")
    tip = CAP_Z1 - HEAD_H - SCREW_L
    say("screw", SLOT_Z1 - NUT_T >= tip >= 0, f"M3x{SCREW_L} tip at z {tip:.1f}, through the nut, above the surface")
    seat = CAP_Z1 - HEAD_H - CAP_Z0
    say("heads", HEAD_H > 0 and seat >= 3, f"counterbores {HEAD_H:.1f} mm deep, {seat:.1f} mm of cap under the heads")
    wall = (R ** 2 - (SLOT_Z1 - ZA) ** 2) ** 0.5
    say("nut wall", SCREW_Y - SLOT_W / 0.866 / 2 - wall >= 1.2,
        f"{SCREW_Y - SLOT_W / 0.866 / 2 - wall:.1f} mm between the nut slots and the pocket")
    say("wires free", W <= COIL_H - WIRE_X - 3, f"clamp ends {COIL_H - WIRE_X - W:.1f} mm before the wire exit")
    lip = (COIL_D - LIP_HOLE) / 2
    say("lip", lip >= 4, f"overlaps the coil's top face by {lip:.1f} mm")
    say("coil", COIL_Z - COIL_D / 2 - EAR_T >= 1.5, f"{COIL_Z - COIL_D / 2 - EAR_T:.1f} mm above the foot plate beyond the clamp")
    low = COIL_Z - FIT_D / 2
    say("fittings", low >= EAR_T + 3, f"ports sideways: fittings {low:.1f} mm above the surface")
    say("ears", EAR / 2 - M6 / 2 >= 3, f"{EAR / 2 - M6 / 2:.1f} mm around the M6 holes, {EAR_T:.0f} mm thick")
    print("  fit", "passed" if ok else "FAILED")
    return ok


if __name__ == "__main__":
    out = os.path.dirname(os.path.abspath(__file__))
    parts = {"base": base(), "cap": cap()}
    bb = parts["base"].union(parts["cap"]).val().BoundingBox()
    print(f"outside {bb.xlen:.1f} x {bb.ylen:.1f} (ears) x {bb.zlen:.1f} mm, M3x{SCREW_L} screws")
    m = mocks()
    if not check(parts, m):
        raise SystemExit(1)
    flat = {"base": parts["base"],
            "cap": parts["cap"].rotate((0, 0, 0), (1, 0, 0), 180).translate((0, 0, CAP_Z1))}
    for name, part in flat.items():
        cq.exporters.export(part, os.path.join(out, f"valve_clamp_{name}.stl"), tolerance=0.02, angularTolerance=0.1)
    asm = cq.Assembly()
    for name, part in {**parts, "valve": m["valve"]}.items():
        asm.add(part, name=name)
    asm.export(os.path.join(out, "valve_clamp.step"))
    print("wrote valve_clamp_*.stl and valve_clamp.step")
