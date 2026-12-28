"""Draws the program icon with the version number (from CMakeLists.txt) on the leader.

Run it on a Mac after raising the version:  python3 packaging/icon/make_icon.py
Needs only what comes with macOS and the Xcode command line tools: swift and iconutil.
"""
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
VERSION = re.search(r"VERSION (\d+\.\d+)\.\d+ LANGUAGES", (HERE / "../../CMakeLists.txt").read_text()).group(1)
BLUE, ORANGE = "#14639c", "#ff9a1f"


def svg(small):
    """Icons up to 32 px leave out the leader, the number and the thin line."""
    s = '<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">\n'
    s += f'<path d="M264 64H760C870 64 960 154 960 264V760C960 870 870 960 760 960H264C154 960 64 870 64 760V264C64 154 154 64 264 64Z" fill="{BLUE}"/>\n'
    if small:
        s += '<path d="M250 420L560 250L790 700L400 800Z" stroke="#ffffff" stroke-width="74" stroke-linejoin="round" fill="none"/>\n'
        s += f'<circle cx="560" cy="250" r="150" fill="{BLUE}"/>\n<circle cx="560" cy="250" r="112" fill="{ORANGE}"/>\n'
    else:
        size = 200 if len(VERSION) < 4 else 160
        s += '<path d="M343 467L513 827" stroke="#9fd0f0" stroke-width="26" fill="none"/>\n'
        s += '<path d="M205 545L480 390L690 765L330 875Z" stroke="#ffffff" stroke-width="44" stroke-linejoin="round" fill="none"/>\n'
        s += '<path d="M480 390L575 300L885 300" stroke="#ffb454" stroke-width="34" stroke-linejoin="round" stroke-linecap="round" fill="none"/>\n'
        s += f'<text x="735" y="258" font-family="Helvetica" font-weight="bold" font-size="{size}" text-anchor="middle" fill="#ffffff" stroke="#ffffff" stroke-width="9">{VERSION}</text>\n'
        s += f'<circle cx="480" cy="390" r="92" fill="{BLUE}"/>\n<circle cx="480" cy="390" r="66" fill="{ORANGE}"/>\n'
    return s + "</svg>\n"


# Draws an SVG in the given sizes; for every size a PNG and the bare pixels (RGBA, from the top)
RENDER = """
import AppKit
let a = CommandLine.arguments
let image = NSImage(contentsOfFile: a[1])!
for name in a[3...] {
    let n = Int(name)!
    let r = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: n, pixelsHigh: n, bitsPerSample: 8, samplesPerPixel: 4,
                             hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 4 * n, bitsPerPixel: 32)!
    let c = NSGraphicsContext(bitmapImageRep: r)!
    NSGraphicsContext.current = c
    c.imageInterpolation = .high
    image.draw(in: NSRect(x: 0, y: 0, width: n, height: n))
    c.flushGraphics()
    var out = Data()
    for i in 0..<(n * n) { // the bitmap holds colours multiplied by their opacity
        let p = r.bitmapData! + 4 * i
        let o = Int(p[3])
        for k in 0..<3 { out.append(o == 0 ? 0 : UInt8(min(255, (Int(p[k]) * 255 + o / 2) / o))) }
        out.append(p[3])
    }
    try! out.write(to: URL(fileURLWithPath: a[2] + "/" + name + ".rgba"))
    try! r.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: a[2] + "/" + name + ".png"))
}
"""
SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256, 512, 1024)


def render(folder):
    (folder / "render.swift").write_text(RENDER)
    for name, sizes in (("icon-small.svg", [n for n in SIZES if n <= 32]), ("icon.svg", [n for n in SIZES if n > 32])):
        subprocess.run(["swift", folder / "render.swift", HERE / name, folder, *map(str, sizes)], check=True)


def ico(path, folder):
    """Classic bitmaps up to 128 px, PNG for 256."""
    parts = []
    for n in (16, 20, 24, 32, 40, 48, 64, 128, 256):
        if n == 256:
            parts.append((n, (folder / "256.png").read_bytes()))
            continue
        p = (folder / f"{n}.rgba").read_bytes()
        rows = bytearray()
        for y in range(n - 1, -1, -1):
            for x in range(n):
                r, g, b, a = p[4 * (y * n + x) : 4 * (y * n + x) + 4]
                rows += bytes((b, g, r, a))
        mask = bytes((n + 31) // 32 * 4 * n)
        parts.append((n, struct.pack("<IiiHHIIiiII", 40, n, 2 * n, 1, 32, 0, 0, 0, 0, 0, 0) + rows + mask))
    head, at = struct.pack("<HHH", 0, 1, len(parts)), 6 + 16 * len(parts)
    for n, d in parts:
        head += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), at)
        at += len(d)
    path.write_bytes(head + b"".join(d for _, d in parts))


(HERE / "icon.svg").write_text(svg(False))
(HERE / "icon-small.svg").write_text(svg(True))
with tempfile.TemporaryDirectory() as t:
    made = Path(t)
    render(made)
    shutil.copy(made / "256.png", HERE / "icon.png")
    ico(HERE / "GeoSzkic.ico", made)
    folder = made / "GeoSzkic.iconset"
    folder.mkdir()
    for n in (16, 32, 128, 256, 512):
        shutil.copy(made / f"{n}.png", folder / f"icon_{n}x{n}.png")
        shutil.copy(made / f"{2 * n}.png", folder / f"icon_{n}x{n}@2x.png")
    subprocess.run(["iconutil", "-c", "icns", folder, "-o", HERE / "GeoSzkic.icns"], check=True)
print("Icon for version", VERSION)
