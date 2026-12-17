"""
Mount for the two air bag pressure sensors (1/8 NPT, 0-100 psi) on a flat surface.

Two printed parts, PETG or ASA:
  base  screws to the surface (2 x M6 with washers through the ears; double-sided
        tape under the flat bottom also works). Holds the lower half of both sensors.
  cap   clamps the upper half of both with 3 x M3x20 into nuts in the base.

Each sensor lies on its side, hex flat down, in a hex pocket that runs the whole
length of the metal body (the round collars are smaller than the hex flats, so
they fit in it too; the fit doesn't depend on where along the body the hex is).
The hex can't turn in it. Two end walls with round notches (the thread passes
one, the connector the other) hold it lengthwise with 0.05 mm per end. The cap
rests 0.4 mm above the base on the top flats, so tightening the screws squeezes the
hex between the flats of base and cap: no play, no turning.
The thread-side wall is only 1.6 mm thick: screw the tee onto the sensor first,
then lay the sensor in with its thread in the notch.

Coordinates: x along the sensors, x = 0 at the thread-side face of the metal body;
y across, sensors at +-PITCH/2; z = 0 at the bottom, sensor axes at ZA.

Print the base bottom down and the cap top down, no supports. The M3 nuts slide
into slots in the connector-side face of the base, so they can go in after
the base is screwed down.

Run:  python sensor_mount.py   -> sensor_mount_base.stl, sensor_mount_cap.stl,
      sensor_mount.step (assembled with the sensors), and a fit check
"""
import os
import cadquery as cq

# ---------------- sensor (check with calipers) ----------------
BODY_D, BODY_L = 24.98, 23.03   # metal body: round collars, thread face to connector face
HEX_AF, HEX_AC = 25.0, 27.0     # hex: flat to flat, corner to corner (corners chamfered)
THREAD_D, THREAD_L = 10.3, 10.0 # 1/8 NPT
CONN_D, CONN_L = 12.5, 16.0     # connector shell and neck; latch tab sticks out ~1.5 more
TAB = 1.5

# ---------------- mount ----------------
PITCH  = 38.0                   # sensor to sensor
CLEAR  = 0.1                    # per flat
POCKET = HEX_AF + 2 * CLEAR     # pocket flat to flat
POCKET_R = POCKET / 3 ** 0.5    # pocket corner radius (corners at +-y)
END    = 0.05                   # lengthwise play at each end
WALL_T, WALL_C = 1.6, 3.0       # end walls: thread side, connector side
NOTCH_T, NOTCH_C = 11.5, 15.5   # notch widths: thread, connector (+ latch tab)
FLOOR, ROOF = 3.0, 3.0
GAP    = 0.4                    # cap above base before tightening = squeeze
ZA     = FLOOR + POCKET / 2     # sensor axis; base top
X0, X1 = -END - WALL_T, BODY_L + END + WALL_C

# screws and ears
SCREW_Y = (-(PITCH / 2 + POCKET_R + 3.5), 0.0, PITCH / 2 + POCKET_R + 3.5)
HALF_W  = SCREW_Y[2] + 5.0
M3, HEAD_D, HEAD_H = 3.4, 6.2, 5.0          # HEAD_H = counterbore depth in the cap
SCREW_L = 20.0
NUT_AF, NUT_T = 5.5, 2.4
SLOT_W, SLOT_Z0, SLOT_Z1 = NUT_AF + 0.3, 6.4, 9.2   # nut slots from the connector-side face
EAR, EAR_T, M6 = 14.0, 5.0, 6.6                     # one M6 per ear, washer up to 12 mm

# cap: rests on the bodies, which rest on the bottom of the base pockets
BODY_Z = ZA - POCKET / 2 + HEX_AF / 2           # body axis when seated on a flat
CAP_C  = BODY_Z + HEX_AF / 2 - POCKET / 2       # cap pocket axis
CAP_Z0 = ZA + GAP
CAP_Z1 = CAP_C + POCKET / 2 + ROOF


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cyl_x(x0, x1, y, z, d):
    return cq.Workplane("YZ").workplane(offset=x0).center(y, z).circle(d / 2).extrude(x1 - x0)


def cyl_z(x, y, d, z0, z1):
    return cq.Workplane("XY").workplane(offset=z0).center(x, y).circle(d / 2).extrude(z1 - z0)


def hex_z(x, y, af, z0, z1):
    return cq.Workplane("XY").workplane(offset=z0).center(x, y).polygon(6, af / 0.866).extrude(z1 - z0)


def hex_x(x0, x1, y, z, af):
    """Hex prism along x, flats at top and bottom, corners at +-y."""
    return cq.Workplane("YZ").workplane(offset=x0).center(y, z).polygon(6, af / 0.866).extrude(x1 - x0)


def cuts(axis_z):
    """Pockets and end notches for both sensors, around an axis at axis_z."""
    c = None
    for y in (-PITCH / 2, PITCH / 2):
        s = (hex_x(-END, BODY_L + END, y, axis_z, POCKET)
             .union(cyl_x(X0 - 1, 0, y, axis_z, NOTCH_T))
             .union(cyl_x(BODY_L, X1 + 1, y, axis_z, NOTCH_C)))
        c = s if c is None else c.union(s)
    return c


def base():
    xm = (X0 + X1) / 2
    b = box(X0, X1, -HALF_W, HALF_W, 0, ZA).edges("|Z").fillet(0.8)
    b = b.union(box(X0, X1, -HALF_W - EAR, HALF_W + EAR, 0, EAR_T).edges("|Z").fillet(2.0))
    b = b.cut(cuts(ZA))
    for y in SCREW_Y:
        b = (b.cut(cyl_z(xm, y, M3, -1, ZA + 1))
             .cut(hex_z(xm, y, SLOT_W, SLOT_Z0, SLOT_Z1))
             .cut(box(xm, X1 + 1, y - SLOT_W / 2, y + SLOT_W / 2, SLOT_Z0, SLOT_Z1)))
    for s in (-1, 1):
        b = b.cut(cyl_z(xm, s * (HALF_W + EAR / 2), M6, -1, EAR_T + 1))
    return b


def cap():
    xm = (X0 + X1) / 2
    c = box(X0, X1, -HALF_W, HALF_W, CAP_Z0, CAP_Z1).edges("|Z").fillet(0.8)
    c = c.cut(cuts(CAP_C))
    for y in SCREW_Y:
        c = c.cut(cyl_z(xm, y, M3, CAP_Z0 - 1, CAP_Z1 + 1)).cut(cyl_z(xm, y, HEAD_D, CAP_Z1 - HEAD_H, CAP_Z1 + 1))
    return c


def sensor(y):
    z = BODY_Z
    # whole body as the hex (worst case: the collars are smaller)
    s = (hex_x(0, BODY_L, y, z, HEX_AF).intersect(cyl_x(0, BODY_L, y, z, HEX_AC))
         .union(cyl_x(-THREAD_L, 0, y, z, THREAD_D))
         .union(cyl_x(BODY_L, BODY_L + CONN_L, y, z, CONN_D))
         .union(box(BODY_L + CONN_L - 7, BODY_L + CONN_L - 1, y - 2, y + 2, z, z + CONN_D / 2 + TAB)))
    return s


def mocks():
    m = {"sensor_L": sensor(-PITCH / 2), "sensor_R": sensor(PITCH / 2)}
    xm = (X0 + X1) / 2
    for i, y in enumerate(SCREW_Y):
        top = CAP_Z1 - HEAD_H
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
    say("screw", SLOT_Z1 - NUT_T >= tip >= 0, f"M3x{SCREW_L:.0f} tip at z {tip:.1f}, through the nut, above the surface")
    say("ears", EAR / 2 - M6 / 2 >= 3, f"{EAR / 2 - M6 / 2:.1f} mm around the M6 holes, {EAR_T:.0f} mm thick")
    lip = (BODY_D - NOTCH_T) / 2, (BODY_D - NOTCH_C) / 2
    say("no turning", HEX_AC > POCKET, f"hex corners {HEX_AC:.1f} > pocket flats {POCKET:.1f}")
    say("lengthwise", END <= 0.05, f"{END:.2f} mm play per end")
    say("end walls", min(lip) > 3, f"overlap the body face by {lip[0]:.1f} / {lip[1]:.1f} mm")
    print("  fit", "passed" if ok else "FAILED")
    return ok


if __name__ == "__main__":
    out = os.path.dirname(os.path.abspath(__file__))
    parts = {"base": base(), "cap": cap()}
    bb = parts["base"].union(parts["cap"]).val().BoundingBox()
    print(f"outside {bb.xlen:.1f} x {bb.ylen:.1f} (ears) x {bb.zlen:.1f} mm")
    m = mocks()
    if not check(parts, m):
        raise SystemExit(1)
    flat = {"base": parts["base"],
            "cap": parts["cap"].rotate((0, 0, 0), (1, 0, 0), 180).translate((0, 0, CAP_Z1))}
    for name, part in flat.items():
        cq.exporters.export(part, os.path.join(out, f"sensor_mount_{name}.stl"), tolerance=0.02, angularTolerance=0.1)
    asm = cq.Assembly()
    for name, part in {**parts, "sensor_L": m["sensor_L"], "sensor_R": m["sensor_R"]}.items():
        asm.add(part, name=name)
    asm.export(os.path.join(out, "sensor_mount.step"))
    print("wrote sensor_mount_*.stl and sensor_mount.step")
