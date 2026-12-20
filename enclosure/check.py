"""Check every printed part without writing files: one valid solid each, no part inside
another, the fit rules of each script, and closed meshes in the checked-in STLs.

    .venv/bin/python check.py        exits 1 if anything fails (CI runs this)
"""
import contextlib
import glob
import io
import os
import sys

import trimesh

import air_box
import cluster_insert
import enclosure_open
import sensor_mount
import valve_mount

HERE = os.path.dirname(os.path.abspath(__file__))
OVERLAP_MM3 = 1e-3
failed = []


def say(name, good, text=""):
    print(f"  {'ok  ' if good else 'FAIL'} {name}{': ' + text if text else ''}")
    if not good:
        failed.append(name)


def solid(name, part):
    n = part.solids().size()
    say(f"{name} solid", n == 1 and part.val().isValid(), f"{n} solid" + ("" if part.val().isValid() else ", invalid"))


def rules(name, run):
    """The script's own fit check: it returns False or exits when a rule is broken."""
    text = io.StringIO()
    try:
        with contextlib.redirect_stdout(text):
            good = run() is not False
        why = ""
    except SystemExit as e:
        good, why = False, str(e)
    if not good:
        print(text.getvalue(), end="")
    say(f"{name} fit rules", good, why)


print("enclosure")
enclosure = enclosure_open.build()
solid("enclosure_open", enclosure)

print("cluster insert")
insert = cluster_insert.build()
solid("cluster_insert", insert)
overlap = insert.val().intersect(enclosure.val()).Volume()
say("cluster_insert / enclosure_open", overlap < OVERLAP_MM3, f"overlap {overlap:.3f} mm3")
rules("cluster_insert", lambda: cluster_insert.check(insert))

# these check their own solids and overlaps (with the mocked hardware) and return the verdict
print("air box")
rules("air_box", lambda: air_box.check(
    {"base": air_box.base(), "lid": air_box.lid(), "clamp": air_box.clamp(), "gasket": air_box.gasket()},
    air_box.mocks()))
print("sensor mount")
rules("sensor_mount", lambda: sensor_mount.check(
    {"base": sensor_mount.base(), "cap": sensor_mount.cap()}, sensor_mount.mocks()))
print("valve mount")
rules("valve_mount", lambda: valve_mount.check({"bracket": valve_mount.bracket()}, valve_mount.mocks()))

print("meshes")
for path in sorted(glob.glob(os.path.join(HERE, "*.stl"))):
    mesh = trimesh.load(path)
    good = mesh.is_watertight and mesh.is_winding_consistent and mesh.volume > 0
    say(os.path.basename(path), good, "closed" if good else "open or inside out")

if failed:
    print(f"{len(failed)} CAD check(s) failed: " + ", ".join(failed))
    sys.exit(1)
print("CAD checks passed")
