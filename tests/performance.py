"""Measure a release build on the current interactive Windows desktop."""

import ctypes as c
import os
import statistics
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes as w
from pathlib import Path

from desktop import WM_CLOSE, WM_KEYDOWN, u, wait, window


class ProcessMemoryCounters(c.Structure):
    # PROCESS_MEMORY_COUNTERS_EX2 from psapi.h
    _fields_ = [("cb", w.DWORD), ("PageFaultCount", w.DWORD)] + [
        (name, c.c_size_t)
        for name in [
            "PeakWorkingSetSize",
            "WorkingSetSize",
            "QuotaPeakPagedPoolUsage",
            "QuotaPagedPoolUsage",
            "QuotaPeakNonPagedPoolUsage",
            "QuotaNonPagedPoolUsage",
            "PagefileUsage",
            "PeakPagefileUsage",
            "PrivateUsage",
            "PrivateWorkingSetSize",
            "SharedCommitUsage",
        ]
    ]


def report_memory(process, label):
    counters = ProcessMemoryCounters()
    counters.cb = c.sizeof(counters)
    if not c.windll.psapi.GetProcessMemoryInfo(process, c.byref(counters), counters.cb):
        raise c.WinError()
    print(
        f"{label}: working set {counters.WorkingSetSize / 2**20:.2f} MiB, "
        f"private working set {counters.PrivateWorkingSetSize / 2**20:.2f} MiB, "
        f"private commit {counters.PrivateUsage / 2**20:.2f} MiB",
        flush=True,
    )


def cpu_seconds(process):
    created, exited, kernel, user = (c.c_uint64() for _ in range(4))
    if not c.windll.kernel32.GetProcessTimes(
        process, c.byref(created), c.byref(exited), c.byref(kernel), c.byref(user)
    ):
        raise c.WinError()
    return (kernel.value + user.value) / 10_000_000


def measure(exe, home):
    env = dict(os.environ, BARSTACK_HOME=str(home))
    proc = subprocess.Popen([exe, "--daemon"], env=env)
    hwnd = None
    try:
        hwnd = wait(lambda: window(proc.pid, "BarStack.Flyout"), "daemon")
        wait(lambda: (home / "Programs/BarStack/研发.lnk").exists(), "group shortcuts")
        time.sleep(1)
        handle = w.HANDLE(int(proc._handle))
        report_memory(handle, "Before first open")
        elapsed = []
        for _ in range(8):
            start = time.perf_counter()
            subprocess.run([exe, "--toggle", "daily"], env=env, check=True, timeout=5)
            while not u.IsWindowVisible(hwnd):
                if time.perf_counter() - start > 4:
                    raise TimeoutError("flyout did not open")
                time.sleep(0.001)
            if c.windll.dwmapi.DwmFlush() != 0:
                raise RuntimeError("DwmFlush failed")
            elapsed.append((time.perf_counter() - start) * 1000)
            u.SendMessageW(hwnd, WM_KEYDOWN, 27, 0)
            time.sleep(0.08)
        print(
            f"Client start to DwmFlush: cold {elapsed[0]:.1f} ms, "
            f"warm median {statistics.median(elapsed[1:]):.1f} ms",
            flush=True,
        )
        time.sleep(4)
        report_memory(handle, "Hidden 4 s")
        idle_start, cpu_start = time.perf_counter(), cpu_seconds(handle)
        time.sleep(20)
        idle_cpu = (cpu_seconds(handle) - cpu_start) / (time.perf_counter() - idle_start)
        print(f"Hidden CPU over 20 s: {idle_cpu:.2%} of one core", flush=True)
        report_memory(handle, "Hidden 24 s")
    finally:
        if hwnd:
            u.PostMessageW(hwnd, WM_CLOSE, 0, 0)
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="BarStack-perf-") as directory:
        measure(str(Path(sys.argv[1]).resolve()), Path(directory))
