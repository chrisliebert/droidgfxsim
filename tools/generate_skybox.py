#!/usr/bin/env python3
"""Generate a simple procedural gradient skybox (6 cubemap faces) for DroidGfxSim.

License-free: the images are generated entirely by this script (no external assets).

Faces follow the OpenGL cubemap convention and are named:
    px.jpg (+X), nx.jpg (-X), py.jpg (+Y), ny.jpg (-Y), pz.jpg (+Z), nz.jpg (-Z)

Each pixel is mapped to the direction it represents on the cube, then coloured by a
vertical gradient (deep blue zenith -> pale horizon), a soft sun glow around a fixed
sun direction, and a muted ground colour below the horizon (terrain covers most of it).

Usage:
    python3 tools/generate_skybox.py [--size 512] [--out app/src/main/assets/skybox]
"""
import argparse
import math
import os

from PIL import Image

FACES = ("px", "nx", "py", "ny", "pz", "nz")


def face_direction(face, u, v):
    """Direction for face coordinate (u, v) in [-1, 1], per the GL cubemap spec."""
    if face == "px":
        return (1.0, -v, -u)
    if face == "nx":
        return (-1.0, -v, u)
    if face == "py":
        return (u, 1.0, v)
    if face == "ny":
        return (u, -1.0, -v)
    if face == "pz":
        return (u, -v, 1.0)
    if face == "nz":
        return (-u, -v, -1.0)
    raise ValueError(face)


def lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def smoothstep(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


SUN = (0.42, 0.55, 0.72)
ZENITH = (58, 110, 200)
HORIZON = (196, 216, 238)
GROUND = (120, 124, 112)
SUN_COLOR = (255, 244, 214)


def sky_color(d):
    n = math.sqrt(sum(c * c for c in d))
    x, y, z = (c / n for c in d)
    if y >= 0.0:
        t = smoothstep(0.0, 0.75, y)
        col = lerp(HORIZON, ZENITH, t)
    else:
        t = smoothstep(0.0, 0.35, -y)
        col = lerp(HORIZON, GROUND, t)
    sn = math.sqrt(sum(c * c for c in SUN))
    s = tuple(c / sn for c in SUN)
    cosang = x * s[0] + y * s[1] + z * s[2]
    glow = max(0.0, cosang) ** 48
    disk = smoothstep(0.9985, 0.9994, cosang)
    col = lerp(col, SUN_COLOR, min(1.0, 0.55 * glow + disk))
    return tuple(int(round(max(0.0, min(255.0, c)))) for c in col)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", type=int, default=512)
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--out", default=os.path.join(here, "..", "app", "src", "main", "assets", "skybox"))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    n = args.size
    for face in FACES:
        img = Image.new("RGB", (n, n))
        px = img.load()
        for j in range(n):
            v = 2.0 * (j + 0.5) / n - 1.0
            for i in range(n):
                u = 2.0 * (i + 0.5) / n - 1.0
                px[i, j] = sky_color(face_direction(face, u, v))
        path = os.path.join(args.out, face + ".jpg")
        img.save(path, "JPEG", quality=90)
        print("wrote", os.path.normpath(path))


if __name__ == "__main__":
    main()
