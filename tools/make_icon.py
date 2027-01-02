"""Draws the phone app's icons: the vault door of VaultView.java, wide open, on Seeed green.

python tools/make_icon.py    (writes android/res/drawable/icon_front.xml, icon_mono.xml, status.xml)
"""
import math
import pathlib

OUT = pathlib.Path(__file__).resolve().parent.parent / "android/res/drawable"
DARK, STEEL, EDGE, FRAME, SPOT = "#14181C", "#CED4DA", "#707880", "#5C646C", "#BEC5CC"
R, THICK = 21, 13


def n(v):
    return f"{v:.2f}".rstrip("0").rstrip(".")


def oval(x, rx, ry):
    return f"M{n(x - rx)},0 a{n(rx)},{n(ry)} 0 1,0 {n(2 * rx)},0 a{n(rx)},{n(ry)} 0 1,0 {n(-2 * rx)},0 z"


def fill(color, d):
    return f'<path android:fillColor="{color}" android:pathData="{d}" />'


def stroke(color, width, d, cap="butt"):
    return (f'<path android:strokeColor="{color}" android:strokeWidth="{n(width)}" android:strokeLineCap="{cap}" '
            f'android:fillColor="#00000000" android:pathData="{d}" />')


def rays(cx, r0, r1, count, start, narrow=1.0):
    out = []
    for i in range(count):
        t = math.radians(start + 360 / count * i)
        u, v = math.cos(t) * narrow, math.sin(t)
        out.append(f"M{n(cx + r0 * u)},{n(r0 * v)} L{n(cx + r1 * u)},{n(r1 * v)}")
    return " ".join(out)


def front():
    c, s = math.cos(math.radians(50)), math.sin(math.radians(50))
    hole, door = 9, -13.5
    back, middle = door + THICK * s, door + THICK * s * 0.55
    p = [fill(DARK, oval(hole, 29.5, 29.5)), fill(FRAME, oval(hole, 28, 28)), fill(DARK, oval(hole, 22.6, 22.6))]
    for r, color in ((R + 1.2, DARK), (R, EDGE)):
        p.append(fill(color, oval(back, r * c, r) + f" M{n(door)},{n(-r)} H{n(back)} V{n(r)} H{n(door)} z"))
    for i in range(12):
        t = math.radians(30 * i + 15)
        u, v = math.cos(t), math.sin(t)
        if u < 0.1:
            continue
        for q, color in ((2.5, DARK), (1.7, SPOT)):
            pts = []
            for j in range(16):
                a, b = q * math.cos(math.pi * j / 8), q * math.sin(math.pi * j / 8)
                pts.append(f"{n(middle + R * u * c - b * v * c + a * s)},{n(R * v + b * u)}")
            p.append(fill(color, "M" + " L".join(pts) + " z"))
    for r, color in ((R + 1.2, DARK), (R, STEEL), (R - 3.2, DARK), (R - 4.5, STEEL), (11.5, DARK), (8.3, STEEL)):
        p.append(fill(color, oval(door, r * c, r)))
    p.append(stroke(DARK, 3, rays(door, 0, 10, 4, 0, c)))
    p += [fill(DARK, oval(door, 4 * c, 4)), fill(STEEL, oval(door, 1.5 * c, 1.5))]
    return p


def plain():
    """The closed door in one colour: Android tints it."""
    w = "#FFFFFFFF"
    return [stroke(w, 4, oval(0, 27, 27)), stroke(w, 4.5, rays(0, 19, 26, 8, 22.5)), stroke(w, 3.5, oval(0, 18, 18)),
            stroke(w, 3.5, rays(0, 0, 12, 4, 0), "round"), fill(w, oval(0, 5, 5))]


def write(name, what, size, scale, dx, parts):
    body = "\n        ".join(parts)
    (OUT / name).write_text(f'''<?xml version="1.0" encoding="utf-8"?>
<!-- {what} Made by tools/make_icon.py. -->
<vector xmlns:android="http://schemas.android.com/apk/res/android"
    android:width="{size}dp" android:height="{size}dp" android:viewportWidth="{size}" android:viewportHeight="{size}">
    <group android:translateX="{n(size / 2 + dx * scale)}" android:translateY="{n(size / 2)}" android:scaleX="{scale}" android:scaleY="{scale}">
        {body}
    </group>
</vector>
''', encoding="utf-8", newline="\n")


write("icon_front.xml", "An open vault door.", 108, 0.88, -5, front())
write("icon_mono.xml", "A closed vault door, for one-colour icons.", 108, 0.95, 0, plain())
write("status.xml", "A closed vault door, for the notification.", 24, 0.38, 0, plain())
