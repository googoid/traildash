"""
Mount for the U.S. Solid 1/8" 12 V solenoid valve in the air lift (air bag) inflation line.

One printed part, ASA or PETG: an L-bracket. The valve lies on its side along the foot
plate and is screwed by the bottom face of its silver body to the end wall, with 2 x M5x8
pan head screws into the two threaded holes there. Nothing touches the black coil, which
gets hot; it hangs free, COIL_GAP above the foot plate. The foot plate is only as wide as
the wall and screws to the surface with 2 x M6 with washers under the valve, one below the
body and one below the coil. So the bracket goes on the car first and the valve second;
COIL_GAP leaves room for the M6 heads and washers under the valve.

The wall has one upright pair of screw holes. The valve's two holes are in line across
the port axis (the flow arrow on the bottom face), so the ports point sideways. The holes
are oversize, because the hole spacing is worked out from an inner-edge measurement.
The screw heads sit in counterbores in the back of the wall, which leave WALL_SEAT of
plastic under the heads, so the 8 mm screws go 4 mm into the body.

Coordinates: x along the valve axis, x = 0 at the coil's top face (hex nut at x < 0), the
body's bottom face at x = WX0; y across, z = 0 at the bottom, valve axis at ZA.

Print it lying on its side (the STL is turned that way), so the layers run around the
L and its fillets and the wall can't snap off along a layer line. Supports under the
lower quarter of the wall's round top, which overhangs near the bed.

Run:  python valve_mount.py   -> valve_mount.stl, valve_mount.step (with the valve), and
      a fit check
"""
import os
import cadquery as cq

# ---------------- valve: measured with calipers ----------------
# Ports, fittings and the wire exit are still guessed from the product photos.
COIL_D, COIL_H = 42.0, 35.0     # black coil: diameter, length along the axis
HEX_AF, NUT_H = 16.0, 17.0      # hex nut on the coil's top end: across flats, height
NUT_D = HEX_AF / 0.866          # modelled as a cylinder over its corners
BODY_D, BODY_H = 35.0, 27.5     # silver body below the coil
PORT_X = BODY_H / 2             # port axis from the coil's bottom face (guess)
FIT_D, FIT_L = 14.0, 30.0       # hose fitting in each port: across corners, length from the body
WIRE_X = 8.0                    # wires leave the coil this far from its bottom face (body side)
# two M5 threaded holes in the body's bottom face, 18 mm between their inner edges
HOLE_IN = 18.0
HOLE_CC = HOLE_IN + 4.6         # centre to centre: between +4.2 (thread crest) and +5.0

# ---------------- bracket ----------------
EAR_T    = 5.0                  # foot plate thickness
COIL_GAP = 8.0                  # coil above the foot plate: room for an M6 head and washer
M6_HEAD  = 6.0 + 1.6            # tallest head (socket cap) on a washer
ZA       = EAR_T + COIL_GAP + COIL_D / 2
WALL_T   = 8.0                  # end wall
WALL_SEAT = 4.0                 # plastic under the screw heads
WALL_HW  = BODY_D / 2 + 2.5     # wall half width
WX0      = COIL_H + BODY_H      # wall face = the body's bottom face
WX1      = WX0 + WALL_T
WALL_Z1  = ZA + WALL_HW         # top of the wall: a half circle round the valve axis
FIL      = 8.0                  # fillets between the wall and the foot plate, on both sides
BACK     = FIL + 2.0            # foot plate past the back of the wall, for the second fillet
PX0      = 5.0                  # foot plate starts under the coil
M6, M6_WASHER = 6.6, 12.5
PLATE_HW = WALL_HW
FOOT_HOLES_X = (PX0 + 10.0, COIL_H + 12.0)     # on the centre line: under the coil, under the body

SCREW_L  = 8                    # M5 pan head
M5_HOLE  = 6.0                  # oversize: takes HOLE_CC +-1
HEAD_D, HEAD_H = 9.5, 4.0       # pan head
CBORE_D  = 11.0
HOLES_YZ = [(0, -HOLE_CC / 2), (0, HOLE_CC / 2)]    # from the axis: upright pair, ports sideways


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cyl_x(x0, x1, y, z, d):
    return cq.Workplane("YZ").workplane(offset=x0).center(y, z).circle(d / 2).extrude(x1 - x0)


def cyl_y(y0, y1, x, z, d):
    return cq.Workplane("XZ").workplane(offset=-y1).center(x, z).circle(d / 2).extrude(y1 - y0)


def cyl_z(x, y, d, z0, z1):
    return cq.Workplane("XY").workplane(offset=z0).center(x, y).circle(d / 2).extrude(z1 - z0)


def bracket():
    b = box(PX0, WX1 + BACK, -PLATE_HW, PLATE_HW, 0, EAR_T).edges("|Z").fillet(4.0)
    wall = (box(WX0, WX1, -WALL_HW, WALL_HW, EAR_T - 0.1, ZA)
            .union(cyl_x(WX0, WX1, 0, ZA, 2 * WALL_HW)))
    web = (box(WX0 - FIL, WX0 + 0.1, -WALL_HW, WALL_HW, EAR_T - 0.1, EAR_T + FIL)
           .cut(cyl_y(-WALL_HW - 1, WALL_HW + 1, WX0 - FIL, EAR_T + FIL, 2 * FIL)))
    web2 = (box(WX1 - 0.1, WX1 + FIL, -WALL_HW, WALL_HW, EAR_T - 0.1, EAR_T + FIL)
            .cut(cyl_y(-WALL_HW - 1, WALL_HW + 1, WX1 + FIL, EAR_T + FIL, 2 * FIL)))
    b = b.union(wall).union(web).union(web2)
    for y, z in HOLES_YZ:
        b = (b.cut(cyl_x(WX0 - 1, WX1 + 1, y, ZA + z, M5_HOLE))
             .cut(cyl_x(WX0 + WALL_SEAT, WX1 + 1, y, ZA + z, CBORE_D)))
    for x in FOOT_HOLES_X:
        b = b.cut(cyl_z(x, 0, M6, -1, EAR_T + 1))
    return b


def valve():
    z = ZA
    px = COIL_H + PORT_X
    return (cyl_x(0, COIL_H, 0, z, COIL_D)
            .union(cyl_x(-NUT_H, 0, 0, z, NUT_D))
            .union(cyl_x(COIL_H, COIL_H + BODY_H, 0, z, BODY_D))
            .union(cyl_y(-BODY_D / 2 - FIT_L, BODY_D / 2 + FIT_L, px, z, FIT_D))
            .union(box(COIL_H - WIRE_X - 2.5, COIL_H - WIRE_X + 2.5, -3, 3, z + COIL_D / 2 - 1, z + COIL_D / 2 + 6)))


def mocks():
    m = {"valve": valve()}
    seat = WX0 + WALL_SEAT
    for i, (y, z) in enumerate(HOLES_YZ):
        m[f"screw_{i}"] = (cyl_x(seat - SCREW_L, seat, y, ZA + z, 5.0)
                           .union(cyl_x(seat, seat + HEAD_H, y, ZA + z, HEAD_D)))
    return m


def volume(wp):
    return sum(s.Volume() for s in wp.solids().vals())


def check(parts, m):
    ok = True

    def say(name, good, text):
        nonlocal ok
        ok &= bool(good)
        print(f"  {'ok  ' if good else 'FAIL'} {name}: {text}")

    for i, x in enumerate(FOOT_HOLES_X):
        m[f"m6_{i}"] = cyl_z(x, 0, M6_WASHER, EAR_T, EAR_T + M6_HEAD)
    for n, p in m.items():      # the screws are threaded into the valve, so skip that pair
        for other in ("bracket",) + (("valve",) if n.startswith("m6") else ()):
            v = volume({**parts, **m}[other].intersect(p))
            if v > 0.01:
                say(f"{other} / {n}", False, f"overlap {v:.2f} mm3")
    p = parts["bracket"]
    say("bracket", p.solids().size() == 1 and p.val().isValid(), f"{p.solids().size()} solid")
    say("thread", 3.5 <= SCREW_L - WALL_SEAT <= 5, f"M5x{SCREW_L} goes {SCREW_L - WALL_SEAT:.1f} mm into the body, "
        f"{WALL_SEAT:.1f} mm of wall under the head")
    say("heads", WALL_T - WALL_SEAT >= HEAD_H and CBORE_D >= HEAD_D + 1,
        f"sunk {WALL_T - WALL_SEAT:.1f} mm, flush with the back of the wall")
    say("hole spacing", True, f"{HOLE_CC:.1f} mm centre to centre, the holes take "
        f"{HOLE_CC - (M5_HOLE - 5):.1f}..{HOLE_CC + (M5_HOLE - 5):.1f}")
    say("hole walls", HOLE_CC - CBORE_D >= 5 and WALL_Z1 - ZA - HOLE_CC / 2 - CBORE_D / 2 >= 1.5,
        f"{HOLE_CC - CBORE_D:.1f} mm between counterbores, "
        f"{WALL_Z1 - ZA - HOLE_CC / 2 - CBORE_D / 2:.1f} mm to the top of the wall")
    say("coil", COIL_GAP >= 2, f"touches nothing, {COIL_GAP:.1f} mm above the foot plate")
    say("fillet", ZA - BODY_D / 2 - EAR_T >= FIL, f"R{FIL:.0f} fits under the body, "
        f"which is {ZA - BODY_D / 2 - EAR_T:.1f} mm above the foot plate")
    low = ZA - HOLE_CC / 2 - CBORE_D / 2 - (EAR_T + FIL)
    say("back fillet", low >= 1.5, f"R{FIL:.0f} behind the wall ends {low:.1f} mm below the lower counterbore, "
        f"foot plate {BACK:.0f} mm past the wall")
    low = ZA - FIT_D / 2
    say("fittings", low >= EAR_T + 3, f"ports sideways: fittings {low:.1f} mm above the foot plate")
    say("car screws", COIL_GAP >= M6_HEAD and FOOT_HOLES_X[1] + M6_WASHER / 2 <= WX0 - FIL
        and FOOT_HOLES_X[0] - M6_WASHER / 2 >= PX0 + 3,
        f"2 x M6 under the valve, {FOOT_HOLES_X[1] - FOOT_HOLES_X[0]:.0f} mm apart, {COIL_GAP:.1f} mm for head and washer "
        f"under the coil, {ZA - BODY_D / 2 - EAR_T:.1f} mm under the body")
    print("  fit", "passed" if ok else "FAILED")
    return ok


if __name__ == "__main__":
    out = os.path.dirname(os.path.abspath(__file__))
    parts = {"bracket": bracket()}
    bb = parts["bracket"].val().BoundingBox()
    print(f"outside {bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm, 2 x M5x{SCREW_L} into the valve")
    m = mocks()
    if not check(parts, m):
        raise SystemExit(1)
    flat = parts["bracket"].rotate((0, 0, 0), (1, 0, 0), 90).translate((0, 0, PLATE_HW))
    cq.exporters.export(flat, os.path.join(out, "valve_mount.stl"), tolerance=0.02, angularTolerance=0.1)
    asm = cq.Assembly()
    for name, part in {**parts, "valve": m["valve"]}.items():
        asm.add(part, name=name)
    asm.export(os.path.join(out, "valve_mount.step"))
    print("wrote valve_mount.stl and valve_mount.step")
