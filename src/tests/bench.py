"""Mide exportación frente a CopyFileEx, y RAM privada máxima. Mediana de 7, alternando.

Uso: python bench.py LightCut.exe video_grande video_de_2_horas carpeta_de_salida
"""
import ctypes, os, statistics, subprocess, sys, time
from ctypes import wintypes as w

exe, big, long_, out = [os.path.abspath(a) for a in sys.argv[1:5]]
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.CopyFileExW.argtypes = [w.LPCWSTR, w.LPCWSTR, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, w.DWORD]


class Counters(ctypes.Structure):
    _fields_ = [("cb", w.DWORD), ("faults", w.DWORD)] + [(n, ctypes.c_size_t) for n in
                ("peak_ws", "ws", "qpp", "qp", "qpnp", "qnp", "pagefile", "peak_pagefile")]


def run(args):
    t = time.perf_counter()
    p = subprocess.Popen([exe] + args, stdout=subprocess.DEVNULL)
    p.wait()
    dt = time.perf_counter() - t
    c = Counters(cb=ctypes.sizeof(Counters))
    k32.K32GetProcessMemoryInfo(w.HANDLE(int(p._handle)), ctypes.byref(c), c.cb)
    return dt, c.peak_pagefile / 2**20, p.returncode


a, b = os.path.join(out, "bench_a.mp4"), os.path.join(out, "bench_b.mp4")
for f in (a, b):
    if os.path.exists(f):
        os.remove(f)
cut, copy, mem = [], [], 0
size = os.path.getsize(big)
for i in range(7):
    dt, m, code = run([big, "--in", "0", "--o", a])
    assert code < 2, code
    cut.append(dt)
    mem = max(mem, m)
    os.remove(a)
    t = time.perf_counter()
    assert k32.CopyFileExW(big, b, None, None, None, 0)
    copy.append(time.perf_counter() - t)
    os.remove(b)
c, y = statistics.median(cut), statistics.median(copy)
print(f"exportar {size / 2**30:.2f} GB: {c:.2f} s ({size / c / 2**30:.2f} GB/s); CopyFileEx: {y:.2f} s; relación {y / c * 100:.0f} %; RAM privada máx. {mem:.1f} MB")
ts = [run([long_, "--in", "60", "--out", "7000", "--dry-run"]) for _ in range(7)]
print(f"abrir y planificar 2 h: {statistics.median(t[0] for t in ts) * 1000:.0f} ms; RAM {max(t[1] for t in ts):.1f} MB")
