"""Exercise icon recovery with a real shortcut in an isolated BarStack profile."""

import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

from desktop import WM_CLOSE, u, wait, window
from icons import png


def icon(color):
    frame = png(color)
    return struct.pack("<HHHBBBBHHII", 0, 1, 1, 1, 1, 0, 0, 1, 32, len(frame), 22) + frame


def exercise(exe, home):
    link = home / "sample.lnk"
    art = home / "source.ico"
    env = dict(os.environ, BARSTACK_HOME=str(home))
    subprocess.run(
        ["powershell", "-NoProfile", "-Command",
         "$w=New-Object -ComObject WScript.Shell;$l=$w.CreateShortcut($env:BS_LINK);"
         "$l.TargetPath=$env:ComSpec;$l.IconLocation=$env:BS_ICON+',0';$l.Save()"],
        env=dict(env, BS_LINK=str(link), BS_ICON=str(art)), check=True,
    )
    group = dict(id="qa", name="QA", icon=dict(mode="auto_2x2"), tabs=[
        dict(id="one", name="Apps", items=[dict(type="win32", name="Sample", target=str(link))])
    ])
    art.write_bytes(icon((0, 255, 0, 255)))
    for version in (1, 2, 3):
        group["icon"]["cache_version"] = version
        (home / "config.json").write_text(json.dumps(dict(version=1, groups=[group])))
        proc = subprocess.Popen([exe, "--daemon"], env=env)
        host = None
        try:
            host = wait(lambda: window(proc.pid, "BarStack.Flyout"), "daemon")
            output = home / "Groups" / "qa" / f"icon-{version}.ico"
            wait(output.is_file, "group icon generated")
            if version == 1:
                backup, = (home / "IconCache").glob("*.png")
                initial = backup.read_bytes()
                assert initial.startswith(b"\x89PNG\r\n\x1a\n")
                rendered = output.read_bytes()
                art.unlink()  # Only the fixture loses its icon resource.
            elif version == 2:
                assert output.read_bytes() == rendered and backup.read_bytes() == initial
                backup.write_bytes(initial[:32])
            else:
                assert output.read_bytes() != rendered and backup.read_bytes() == initial[:32]
                subprocess.run([exe, "--toggle", "qa"], env=env, check=True)
                wait(lambda: u.IsWindowVisible(host), "panel open")
                time.sleep(0.4)
                art.write_bytes(icon((25, 55, 240, 255)))
                wait(lambda: backup.stat().st_size > 32, "visible panel repairs corrupt backup", 15)
                assert backup.read_bytes() != initial and u.IsWindowVisible(host)
        finally:
            if host:
                u.PostMessageW(host, WM_CLOSE, 0, 0)
            proc.wait(timeout=5)
    print("PASS custom resource, offline restart, corrupt cache, live recovery after source returns")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="BarStack-icon-recovery-") as directory:
        exercise(str(Path(sys.argv[1]).resolve()), Path(directory))
