"""Mide la ventana: arranque hasta que responde y pintó, memoria, y apertura de un video largo.
Uso: bench_ui.py exe video_largo.mp4 [repeticiones]   (mediana; la app debe estar cerrada)"""
import ctypes as C
import os
import statistics
import subprocess
import sys
import time
from ctypes import wintypes as W

u, k, ps = C.WinDLL("user32"), C.WinDLL("kernel32"), C.WinDLL("psapi")
u.FindWindowExW.restype, u.FindWindowExW.argtypes = W.HWND, [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]
u.SendMessageTimeoutW.argtypes = [W.HWND, W.UINT, C.c_size_t, C.c_ssize_t, W.UINT, W.UINT, C.c_void_p]
u.PostMessageW.argtypes = [W.HWND, W.UINT, C.c_size_t, C.c_ssize_t]
u.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
u.GetWindowTextW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
u.GetUpdateRect.argtypes = [W.HWND, C.c_void_p, W.BOOL]
u.IsWindowVisible.argtypes = [W.HWND]
k.OpenProcess.restype = W.HANDLE
ps.GetProcessMemoryInfo.argtypes = [W.HANDLE, C.c_void_p, W.DWORD]


class Mem(C.Structure):
    _fields_ = [("cb", W.DWORD), ("faults", W.DWORD)] + [(n, C.c_size_t) for n in ("peak_ws", "ws", "a", "b", "c", "d", "pagefile", "peak_pagefile", "private")]


def private(pid):
    p = k.OpenProcess(0x0410, False, pid)
    m = Mem()
    m.cb = C.sizeof(m)
    ps.GetProcessMemoryInfo(p, C.byref(m), m.cb)
    k.CloseHandle(p)
    return m.private / 1048576


def run(args, title=""):
    """Tiempo hasta que la ventana es visible, tiene el título esperado y atendió su cola (WM_NULL)."""
    t = time.perf_counter()
    p = subprocess.Popen(args)
    while True:
        h = None
        while h := u.FindWindowExW(None, h, "LightCutWindow", None):
            q = W.DWORD()
            u.GetWindowThreadProcessId(h, C.byref(q))
            if q.value != p.pid:
                continue
            b = C.create_unicode_buffer(300)
            u.GetWindowTextW(h, b, 300)
            if u.IsWindowVisible(h) and title in b.value:
                r = C.c_size_t()
                u.SendMessageTimeoutW(h, 0, 0, 0, 2, 5000, C.byref(r))
                return p, h, (time.perf_counter() - t) * 1000
        time.sleep(0.0005)


def main():
    exe, long_video = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 7
    for name, args, title in (("ventana vacia", [exe], "LightCut"), ("video de 2 h", [exe, long_video], os.path.basename(long_video))):
        times, mems, late = [], [], []
        for _ in range(n):
            p, h, ms = run(args, title)
            times.append(ms)
            time.sleep(0.4)
            mems.append(private(p.pid))
            time.sleep(1.1 if len(args) > 1 else 0)
            late.append(private(p.pid))
            u.PostMessageW(h, 0x10, 0, 0)
            p.wait(10)
        print(f"{name}: {statistics.median(times):.0f} ms (min {min(times):.0f}, max {max(times):.0f}); privada {statistics.median(mems):.1f} MB, luego {statistics.median(late):.1f} MB")


main()
