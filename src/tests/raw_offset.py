"""Desfase entre video y audio en un reproductor que ignora elst (como Media Foundation).
Uso: raw_offset.py original.mp4 salida.mp4... Muestra cuanto cambia respecto del original, en ms."""
import struct
import sys


def boxes(d, a, b):
    while a + 8 <= b:
        n, t = struct.unpack(">I4s", d[a:a + 8])
        h = 8
        if n == 1:
            n, h = struct.unpack(">Q", d[a + 8:a + 16])[0], 16
        elif n == 0:
            n = b - a
        if n < h:
            return
        yield t, a + h, a + n
        a += n


def find(d, a, b, *path):
    for t, x, y in boxes(d, a, b):
        if t == path[0]:
            return (x, y) if len(path) == 1 else find(d, x, y, *path[1:])


def starts(path):
    d = open(path, "rb").read()
    m = find(d, 0, len(d), b"moov")
    out = {}
    mts = struct.unpack(">I", d[find(d, *m, b"mvhd")[0] + 12:][:4])[0]
    for t, a, b in boxes(d, *m):
        if t != b"trak":
            continue
        kind = d[find(d, a, b, b"mdia", b"hdlr")[0] + 8:][:4]
        x = find(d, a, b, b"mdia", b"mdhd")[0]
        ts = struct.unpack(">I", d[x + (20 if d[x] else 12):][:4])[0]
        media, delay = 0, 0
        e = find(d, a, b, b"edts", b"elst")
        if e:
            v, n = d[e[0]], struct.unpack(">I", d[e[0] + 4:e[0] + 8])[0]
            for i in range(n):
                du, me = struct.unpack(">Qq", d[e[0] + 8 + 20 * i:][:16]) if v else struct.unpack(">Ii", d[e[0] + 8 + 12 * i:][:8])
                if me >= 0:
                    media = me
                    break
                delay += du
        out.setdefault(kind, media / ts - delay / mts)
    return out


base = starts(sys.argv[1])
for f in sys.argv[2:]:
    s = starts(f)
    if b"soun" not in s:
        continue
    print("%-40s %+.1f ms" % (f.replace("\\", "/").split("/")[-1], 1000 * ((s[b"vide"] - s[b"soun"]) - (base[b"vide"] - base[b"soun"]))))
