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
    for name, mode, asset in (
        ("raw", "custom_raw", "green.png"),
        ("symbol", "container_glyph", "red.svg"),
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
        for name in ("raw", "symbol"):
            wait(
                lambda: (home / "Programs" / "BarStack" / (name + ".lnk")).is_file(),
                "linked " + name,
            )
            data = next((home / "Groups" / name).glob("*.ico")).read_bytes()
            length, offset = struct.unpack_from("<II", data, 14)
            image = home / (name + ".png")
            image.write_bytes(data[offset : offset + length])
            probe = "Add-Type -AssemblyName System.Drawing; $b=[Drawing.Bitmap]::new($env:BS_ICON);foreach($n in 0,128){$p=$b.GetPixel($n,$n);'{0},{1},{2},{3}' -f $p.R,$p.G,$p.B,$p.A};$b.Dispose()"
            colors = (
                subprocess.check_output(
                    ["powershell", "-NoProfile", "-Command", probe],
                    env=dict(env, BS_ICON=str(image)),
                )
                .decode("ascii")
                .splitlines()
            )
            if name == "raw":
                assert colors == ["0,255,0,255"] * 2, colors
            else:
                assert colors[0].endswith(",0") and colors[1] == "255,0,0,255", colors
        print(
            "PASS  transparent container edge, SVG symbol color, custom image without container"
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
