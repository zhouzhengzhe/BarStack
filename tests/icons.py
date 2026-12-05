"""Inspect synthesized icon pixels using Windows' built-in image decoder."""

import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

from desktop import u, wait, window, WM_CLOSE


def png(color):
    def chunk(kind, value):
        return (
            struct.pack(">I", len(value))
            + kind
            + value
            + struct.pack(">I", zlib.crc32(kind + value))
        )

    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes([0, *color])))
        + chunk(b"IEND", b"")
    )


def exercise(exe, home):
    (home / "green.png").write_bytes(png((0, 255, 0, 255)))
    (home / "red.svg").write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8"><rect width="8" height="8" fill="#f00"/></svg>'
    )
    groups = []
    presets = {
        "terminal": (100, 110),
        "daily": (100, 128),
        "design": (88, 168),
        "media": (128, 128),
    }
    for name, mode, asset in (
        ("raw", "custom_raw", "green.png"),
        ("symbol", "container_glyph", "red.svg"),
        *((name, "container_glyph", f"assets/glyphs/{name}.svg") for name in presets),
        ("default", "container_glyph", ""),
        ("missing", "custom_raw", "absent.png"),
        ("auto", "auto_2x2", ""),
    ):
        groups.append(
            {
                "id": name,
                "name": name,
                "icon": {"mode": mode, "glyph_path": asset, "tint": "#004488"},
                "tabs": [{"id": "t", "name": "T", "items": []}],
            }
        )
    (home / "config.json").write_text(json.dumps({"version": 1, "groups": groups}))
    env = dict(os.environ, BARSTACK_HOME=str(home))
    proc = subprocess.Popen([exe, "--daemon"], env=env)
    h = None
    try:
        h = wait(lambda: window(proc.pid, "BarStack.Flyout"), "icon host")
        frames = {}
        for group in groups:
            name = group["name"]
            wait(
                lambda: (home / "Programs" / "BarStack" / (name + ".lnk")).is_file(),
                "linked " + name,
            )
            data = next((home / "Groups" / name).glob("*.ico")).read_bytes()
            length, offset = struct.unpack_from("<II", data, 14)
            image = home / (name + ".png")
            frames[name] = data[offset : offset + length]
            if name in ("default", "missing", "auto"):
                continue
            image.write_bytes(frames[name])
            x, y = presets.get(name, (128, 128))
            probe = "Add-Type -AssemblyName System.Drawing; $b=[Drawing.Bitmap]::new($env:BS_ICON);foreach($p in $b.GetPixel(0,0),$b.GetPixel([int]$env:BS_X,[int]$env:BS_Y)){'{0},{1},{2},{3}' -f $p.R,$p.G,$p.B,$p.A};$b.Dispose()"
            colors = (
                subprocess.check_output(
                    ["powershell", "-NoProfile", "-Command", probe],
                    env=dict(env, BS_ICON=str(image), BS_X=str(x), BS_Y=str(y)),
                )
                .decode("ascii")
                .splitlines()
            )
            if name == "raw":
                assert colors == ["0,255,0,255"] * 2, colors
            elif name == "symbol":
                assert colors[0].endswith(",0") and colors[1] == "255,0,0,255", colors
            else:
                assert colors[0].endswith(",0") and colors[1] == "255,255,255,255", (
                    name,
                    colors,
                )
        assert len({frames[name] for name in presets}) == len(presets)
        assert frames["default"] == frames["terminal"]
        assert frames["missing"] == frames["auto"]
        print(
            "PASS  four embedded glyphs, legacy default, missing-image fallback, custom SVG and raw PNG"
        )
    finally:
        if h:
            u.PostMessageW(h, WM_CLOSE, 0, 0)
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="BarStack-icons-") as tmp:
        exercise(str(Path(sys.argv[1]).resolve()), Path(tmp))
