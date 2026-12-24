"""Abre LightCut.exe, le manda acciones y guarda capturas reales de la ventana.
Uso: shots.py exe salida.png [--theme 0|1|2] [--lang 0|1|2] [--dpi N] [--size WxH] [--keep] [archivos...] [-- acciones...]
Acciones: key:NOMBRE  ctrl:NOMBRE  shift:NOMBRE  click:X,Y  drag:X1,Y1,X2,Y2  wheel:X,Y,N  wait:SEG  shot:archivo.png  mem  (X,Y en DIP)
"""
import ctypes as C
import os
import subprocess
import sys
import time
from ctypes import wintypes as W

from PIL import Image

u, g, k, ps = C.WinDLL("user32"), C.WinDLL("gdi32"), C.WinDLL("kernel32", use_last_error=True), C.WinDLL("psapi")
u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
for f, r, a in [(u.FindWindowExW, W.HWND, [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]), (u.SendMessageW, C.c_ssize_t, [W.HWND, W.UINT, C.c_size_t, C.c_ssize_t]),
                (u.PostMessageW, W.BOOL, [W.HWND, W.UINT, C.c_size_t, C.c_ssize_t]), (u.PrintWindow, W.BOOL, [W.HWND, W.HDC, W.UINT]),
                (u.GetDC, W.HDC, [W.HWND]), (u.ReleaseDC, C.c_int, [W.HWND, W.HDC]), (g.CreateCompatibleDC, W.HDC, [W.HDC]), (g.CreateCompatibleBitmap, W.HBITMAP, [W.HDC, C.c_int, C.c_int]),
                (g.SelectObject, W.HGDIOBJ, [W.HDC, W.HGDIOBJ]), (g.GetDIBits, C.c_int, [W.HDC, W.HBITMAP, W.UINT, W.UINT, C.c_void_p, C.c_void_p, W.UINT]),
                (g.DeleteDC, W.BOOL, [W.HDC]), (g.DeleteObject, W.BOOL, [W.HGDIOBJ]), (k.OpenProcess, W.HANDLE, [W.DWORD, W.BOOL, W.DWORD]),
                (k.VirtualAllocEx, C.c_void_p, [W.HANDLE, C.c_void_p, C.c_size_t, W.DWORD, W.DWORD]),
                (k.WriteProcessMemory, W.BOOL, [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p]),
                (u.GetWindowThreadProcessId, W.DWORD, [W.HWND, C.POINTER(W.DWORD)]), (u.GetDpiForWindow, W.UINT, [W.HWND]),
                (u.SetWindowPos, W.BOOL, [W.HWND, W.HWND, C.c_int, C.c_int, C.c_int, C.c_int, W.UINT]),
                (ps.GetProcessMemoryInfo, W.BOOL, [W.HANDLE, C.c_void_p, W.DWORD]), (u.GetWindowRect, W.BOOL, [W.HWND, C.POINTER(W.RECT)])]:
    f.restype, f.argtypes = r, a

KEYS = {"space": 0x20, "left": 0x25, "right": 0x27, "home": 0x24, "end": 0x23, "tab": 9, "enter": 13, "esc": 27, "up": 0x26, "down": 0x28}
CONFIG = os.path.join(os.environ["APPDATA"], "LightCut", "config.ini")


class Lock:
    """Varias capturas a la vez comparten config.ini: se turnan para abrir y cerrar la app."""
    path = os.path.join(os.environ["TEMP"], "lightcut-shots.lock")

    def __enter__(self):
        for _ in range(600):
            try:
                self.f = os.open(self.path, os.O_CREAT | os.O_EXCL | os.O_TEMPORARY)
                return
            except OSError:
                time.sleep(0.05)
        raise SystemExit("bloqueo ocupado")

    def __exit__(self, *_):
        os.close(self.f)


class Mem(C.Structure):
    _fields_ = [("cb", W.DWORD), ("faults", W.DWORD)] + [(n, C.c_size_t) for n in ("peak_ws", "ws", "a", "b", "c", "d", "pagefile", "peak_pagefile", "private")]


def find_window(pid, timeout=10):
    t = time.time()
    while time.time() - t < timeout:
        h = None
        while h := u.FindWindowExW(None, h, "LightCutWindow", None):
            p = W.DWORD()
            u.GetWindowThreadProcessId(h, C.byref(p))
            if p.value == pid and u.IsWindowVisible(h):
                return h
        time.sleep(0.02)
    raise SystemExit("no aparecio la ventana")


def capture(h, path):
    r = W.RECT()
    u.GetWindowRect(h, C.byref(r))
    w, hh = r.right - r.left, r.bottom - r.top
    dc = u.GetDC(None)
    m = g.CreateCompatibleDC(dc)
    b = g.CreateCompatibleBitmap(dc, w, hh)
    old = g.SelectObject(m, b)
    u.PrintWindow(h, m, 2)  # contenido completo, tambien el video
    g.SelectObject(m, old)
    head = (C.c_int32 * 10)(40, w, -hh, 1 | 32 << 16, 0, 0, 0, 0, 0, 0)
    buf = C.create_string_buffer(w * hh * 4)
    g.GetDIBits(m, b, 0, hh, buf, head, 0)
    Image.frombuffer("RGB", (w, hh), buf, "raw", "BGRX", 0, 1).save(path)
    g.DeleteObject(b), g.DeleteDC(m), u.ReleaseDC(None, dc)


def memory(pid):
    p = k.OpenProcess(0x0410, False, pid)
    m = Mem()
    m.cb = C.sizeof(m)
    ps.GetProcessMemoryInfo(p, C.byref(m), m.cb)
    return m.private / 1048576, m.ws / 1048576


def main():
    a = sys.argv[1:]
    exe, out = a[0], a[1]
    rest, acts = (a[2:a.index("--")], a[a.index("--") + 1:]) if "--" in a else (a[2:], [])
    opt = {"--theme": "0", "--lang": "0", "--dpi": "0", "--size": "1040x760"}
    files, i = [], 0
    while i < len(rest):
        if rest[i] in opt:
            opt[rest[i]] = rest[i + 1]
            i += 1
        else:
            files.append(rest[i])
        i += 1
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    cw, ch = opt["--size"].split("x")
    with Lock():
        with open(CONFIG, "w") as f:
            f.write(f"[LightCut]\ntheme={opt['--theme']}\nlanguage={opt['--lang']}\nwidth={cw}\nheight={ch}\n")
        p = subprocess.Popen([os.path.abspath(exe)] + [os.path.abspath(x) for x in files])
        h = find_window(p.pid)
    try:
        drive(p, h, opt, files, acts, out)
    finally:
        if p.poll() is None:
            with Lock():
                u.PostMessageW(h, 0x10, 0, 0)
                try:
                    print("codigo de salida", p.wait(15))
                except subprocess.TimeoutExpired:
                    p.kill()
                    print("no cerro: terminado")


def drive(p, h, opt, files, acts, out):
    s = u.GetDpiForWindow(h) / 96
    if opt["--dpi"] != "0":  # exe de prueba compilado con LIGHTCUT_TEST_SCALE
        s = int(opt["--dpi"]) / 96
    time.sleep(1.2 if files else 0.3)
    pt = lambda x, y: (int(float(x) * s) & 0xFFFF) | (int(float(y) * s) & 0xFFFF) << 16
    for act in acts:
        n, _, v = act.partition(":")
        if n in ("key", "ctrl", "shift"):
            if n != "key":
                raise SystemExit("ctrl y shift necesitan teclado real")
            c = KEYS.get(v.lower()) or ord(v.upper())
            u.PostMessageW(h, 0x100, c, 0), u.PostMessageW(h, 0x101, c, 0)
        elif n == "click":
            q = pt(*v.split(","))
            u.PostMessageW(h, 0x201, 1, q), u.PostMessageW(h, 0x202, 0, q)
        elif n == "drag":
            x1, y1, x2, y2 = map(float, v.split(","))
            u.PostMessageW(h, 0x201, 1, pt(x1, y1))
            for j in range(1, 13):
                u.PostMessageW(h, 0x200, 1, pt(x1 + (x2 - x1) * j / 12, y1 + (y2 - y1) * j / 12))
                time.sleep(0.02)
            u.PostMessageW(h, 0x202, 0, pt(x2, y2))
        elif n == "wheel":
            x, y, z = v.split(",")
            q = W.POINT(int(float(x) * s), int(float(y) * s))
            u.ClientToScreen(h, C.byref(q))
            for _ in range(abs(int(z))):
                u.PostMessageW(h, 0x20A, (120 if int(z) > 0 else -120) << 16 & 0xFFFF0000 | 8, (q.x & 0xFFFF) | (q.y & 0xFFFF) << 16)
        elif n == "wait":
            time.sleep(float(v))
        elif n == "shot":
            capture(h, v)
        elif n == "mem":
            print("privada %.1f MB, conjunto de trabajo %.1f MB" % memory(p.pid))
        time.sleep(0.15)
    if p.poll() is not None:
        raise SystemExit(f"la ventana se cerro sola, codigo {p.returncode}")
    capture(h, out)
    print("privada %.1f MB, conjunto de trabajo %.1f MB" % memory(p.pid))


main()
