#!/usr/bin/env python3
"""The picture at the top of the README: six screens from the PC preview, as round displays.

Run after tools/preview/build.sh when a screen changed:
    enclosure/.venv/bin/python tools/gen_hero.py
"""
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
SCREENS = ["speed_obd", "dual_warn", "engine",          # top row
           "compare", "power_charging", "air"]          # bottom row
COLUMNS = 3
CELL = 440          # one screen with its margin
DISPLAY = 400       # the round display, drawn from the 480 px preview
BACKGROUND = (11, 15, 20)
SCALE = 4           # the round edge is cut at 4x and scaled down, so it comes out smooth


def round_display(name: str) -> Image.Image:
    screen = Image.open(ROOT / "preview" / f"{name}.png").convert("RGB")
    size = screen.width * SCALE
    mask = Image.new("L", (size, size), 0)
    ImageDraw.Draw(mask).ellipse((SCALE, SCALE, size - SCALE - 1, size - SCALE - 1), fill=255)
    screen.putalpha(mask.resize(screen.size, Image.LANCZOS))
    return screen.resize((DISPLAY, DISPLAY), Image.LANCZOS)


def main() -> None:
    rows = -(-len(SCREENS) // COLUMNS)
    hero = Image.new("RGB", (COLUMNS * CELL, rows * CELL), BACKGROUND)
    for i, name in enumerate(SCREENS):
        display = round_display(name)
        at = ((i % COLUMNS) * CELL + (CELL - DISPLAY) // 2, (i // COLUMNS) * CELL + (CELL - DISPLAY) // 2)
        hero.paste(display, at, display)
    out = ROOT / "docs" / "hero.png"
    hero.save(out, optimize=True)
    print(f"{out.relative_to(ROOT)}: {hero.width} x {hero.height}")


if __name__ == "__main__":
    main()
