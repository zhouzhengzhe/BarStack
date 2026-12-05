"""Exercise launch, foreground restoration, MRU and forced launches on the current desktop."""
import ctypes as c
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from desktop import WM_CLOSE, WM_KEYDOWN, u, w, wait, window


def fixture(directory):
    # Use Windows' built-in STATIC window class to create a real, owned HWND.
    h=u.CreateWindowExW(0,"STATIC","BarStack test "+str(os.getpid()),0x10CF0000,180,180,240,120,None,None,None,None)
    if not h:
        raise c.WinError()
    Path(directory,str(os.getpid())+".hwnd").write_text(str(h))
    msg=w.MSG()
    while u.IsWindow(h) and u.GetMessageW(c.byref(msg),None,0,0)>0:
        u.TranslateMessage(c.byref(msg))
        u.DispatchMessageW(c.byref(msg))


def exercise(exe,home):
    pythonw=Path(sys.executable).with_name("pythonw.exe")
    assert pythonw.exists()
    args=subprocess.list2cmdline([str(Path(__file__).resolve()),"--fixture",str(home)])
    cfg={"version":1,"settings":{"hover_close_delay_ms":5000},"groups":[{"id":"qa","name":"窗口测试","icon":{"mode":"auto_2x2"},"tabs":[{"id":"main","name":"常用","items":[{"type":"win32","name":"测试窗口","target":str(pythonw),"args":args}]}]}]}
    (home/"config.json").write_text(json.dumps(cfg),encoding="utf-8")
    env=dict(os.environ,BARSTACK_HOME=str(home))
    proc=subprocess.Popen([exe,"--daemon"],env=env)
    host=None
    def handles():
        return [int(file.read_text()) for file in home.glob("*.hwnd") if file.stat().st_size]
    try:
        host=wait(lambda:window(proc.pid,"BarStack.Flyout"),"host")
        wait(lambda:list(home.glob("Groups/*/*.lnk")),"fixture shortcut")
        def click(keys=0):
            subprocess.run([exe,"--toggle","qa"],env=env,timeout=4,check=True)
            wait(lambda:u.IsWindowVisible(host),"open group")
            dpi=u.GetDpiForWindow(host)/96
            point=round(60*dpi)|(round(88*dpi)<<16)
            u.SendMessageW(host,0x201,1|keys,point)
            u.SendMessageW(host,0x202,keys,point)
            wait(lambda:not u.IsWindowVisible(host),"click hides flyout")
        click()
        first=wait(lambda:next(iter(handles()),None),"first launch")
        u.ShowWindow(first,6)
        wait(lambda:u.IsIconic(first),"fixture minimized")
        click()
        wait(lambda:not u.IsIconic(first) and u.GetForegroundWindow()==first,"restore and foreground")
        assert handles()==[first]
        click(8)
        wait(lambda:len(handles())==2,"force second instance")
        click()
        a=wait(lambda:(h if (h:=u.GetForegroundWindow()) in handles() else None),"first rotation target")
        click()
        b=wait(lambda:(h if (h:=u.GetForegroundWindow()) in handles() and h!=a else None),"next rotation target")
        assert a!=b and {a,b}==set(handles()),(a,b,handles())
        print("PASS  launch, minimized restore, foreground activation, Ctrl new instance, two-window rotation")
    finally:
        for hwnd in handles():
            u.PostMessageW(hwnd,WM_CLOSE,0,0)
        if host:
            u.PostMessageW(host,WM_CLOSE,0,0)
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()


if __name__=="__main__":
    if sys.argv[1]=="--fixture":
        fixture(sys.argv[2])
    else:
        with tempfile.TemporaryDirectory(prefix="BarStack-windows-") as directory:
            exercise(str(Path(sys.argv[1]).resolve()),Path(directory))
