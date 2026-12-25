"""Verifica cortes de MP4 fragmentados, muestra por muestra y según ISO 14496-12.

Uso: python verify_frag.py LightCut.exe carpeta_de_videos   (la que crea make_media.sh)
Lee el original y el resultado con un lector propio, que no usa FFmpeg: con tiempos de composición
negativos, FFmpeg retrasa el video de los fragmentados. Comprueba que no falte ninguna muestra de
lo pedido y que cada una quede en su sitio, de modo que imagen y sonido sigan juntos.
"""
import hashlib, json, os, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

EXE, MEDIA = os.path.abspath(sys.argv[1]), sys.argv[2]


def boxes(d, a, b):
    while a + 8 <= b:
        n, kind = struct.unpack_from(">I4s", d, a)
        h = 8
        if n == 1:
            n, h = struct.unpack_from(">Q", d, a + 8)[0], 16
        if n < h or a + n > b:
            return
        yield kind.decode("latin1"), a + h, a + n
        a += n


def u32(d, a, n=1):
    v = struct.unpack_from(f">{n}I", d, a)
    return v if n > 1 else v[0]


def rows(d, a, w):
    return [u32(d, a + 8 + i * w * 4, w) for i in range(u32(d, a + 4))]


def table_samples(d, t):
    """Muestras de las tablas del moov: (duración, composición, posición, tamaño)."""
    a = t["stsz"]
    n, size = u32(d, a + 8), u32(d, a + 4)
    sizes = [size or u32(d, a + 12 + i * 4) for i in range(n)]
    durs = [v for c, v in rows(d, t["stts"], 2) for _ in range(c)]
    cts = [struct.unpack(">i", struct.pack(">I", v))[0] for c, v in (rows(d, t["ctts"], 2) if "ctts" in t else []) for _ in range(c)] or [0] * n
    chunks = [struct.unpack_from(">Q", d, t["co64"] + 8 + i * 8)[0] for i in range(u32(d, t["co64"] + 4))] if "co64" in t else \
             [u32(d, t["stco"] + 8 + i * 4) for i in range(u32(d, t["stco"] + 4))]
    per, out, k = rows(d, t["stsc"], 3), [], 0
    for c, pos in enumerate(chunks, 1):
        for _ in range([p[1] for p in per if p[0] <= c][-1]):
            if k < n:
                out.append((durs[k], cts[k], pos, sizes[k]))
                pos, k = pos + sizes[k], k + 1
    return out


def read(path):
    """Por pista (vide, soun): [(resumen de los datos, momento en que se ve u oye)]."""
    d = open(path, "rb").read()
    tracks, defaults, scale = {}, {}, 1
    for kind, a, b in boxes(d, 0, len(d)):
        if kind == "moov":
            for k, x, y in boxes(d, a, b):
                if k == "mvhd":
                    scale = u32(d, x + (20 if d[x] else 12))
                elif k == "mvex":
                    defaults = {u32(d, p + 4): u32(d, p + 8, 4) for q, p, _ in boxes(d, x, y) if q == "trex"}
                elif k == "trak":
                    t = {}
                    todo = [(x, y)]
                    while todo:
                        for q, p, e in boxes(d, *todo.pop()):
                            t[q] = p
                            if q in ("mdia", "minf", "stbl", "edts"):
                                todo.append((p, e))
                    v = d[t["mdhd"]]
                    t.update(ts=u32(d, t["mdhd"] + (20 if v else 12)), kind=d[t["hdlr"] + 8:t["hdlr"] + 12].decode())
                    dts, t["s"] = 0, []
                    for dur, cts, pos, size in table_samples(d, t) if "stsz" in t and u32(d, t["stsz"] + 8) else []:
                        t["s"].append((dts + cts, pos, size))
                        dts += dur
                    t["dts"] = dts
                    tracks[u32(d, t["tkhd"] + (20 if d[t["tkhd"]] else 12))] = t
        elif kind == "moof":
            moof = a - 8
            for k, x, y in boxes(d, a, b):
                if k != "traf":
                    continue
                for q, p, _ in boxes(d, x, y):
                    if q == "tfhd":
                        fl, t = u32(d, p) & 0xFFFFFF, tracks[u32(d, p + 4)]
                        _, dur0, size0, _ = defaults[u32(d, p + 4)]
                        p += 8
                        base = struct.unpack_from(">Q", d, p)[0] if fl & 1 else moof
                        p += (8 if fl & 1 else 0) + (4 if fl & 2 else 0)
                        if fl & 8:
                            dur0, p = u32(d, p), p + 4
                        if fl & 16:
                            size0 = u32(d, p)
                    elif q == "tfdt":
                        t["dts"] = struct.unpack_from(">q", d, p + 4)[0] if d[p] else u32(d, p + 4)  # FFmpeg guarda tiempos negativos
                    elif q == "trun":
                        fl, n = u32(d, p) & 0xFFFFFF, u32(d, p + 4)
                        assert fl & 1, "la prueba espera la posición en cada trun"
                        pos = base + struct.unpack_from(">i", d, p + 8)[0]
                        p += 12 + (4 if fl & 4 else 0)
                        for _ in range(n):
                            dur, size, cts = dur0, size0, 0
                            if fl & 0x100:
                                dur, p = u32(d, p), p + 4
                            if fl & 0x200:
                                size, p = u32(d, p), p + 4
                            p += 4 if fl & 0x400 else 0
                            if fl & 0x800:
                                cts, p = struct.unpack_from(">i", d, p)[0], p + 4
                            t["s"].append((t["dts"] + cts, pos, size))
                            t["dts"], pos = t["dts"] + dur, pos + size
    out = {}
    for t in tracks.values():
        start = media = 0
        if "elst" in t:
            p, start = t["elst"], 0
            for i in range(u32(d, p + 4)):
                dur, m = struct.unpack_from(">Qq", d, p + 8 + i * 20) if d[p] else struct.unpack_from(">Ii", d, p + 8 + i * 12)
                if m >= 0:
                    media = m
                    break
                start += dur
        out[t["kind"]] = [(hashlib.md5(d[pos:pos + size]).digest(), start / scale + (pts - media) / t["ts"]) for pts, pos, size in t["s"] if pos + size <= len(d)]
    return out


def patch(src, dst, change):
    """Copia un fragmentado cambiando cada tfdt con change(fragmento, pista, valor)."""
    d, n = bytearray(open(src, "rb").read()), 0
    for kind, a, b in list(boxes(d, 0, len(d))):
        if kind != "moof":
            continue
        for k, x, y in list(boxes(d, a, b)):
            for q, p, _ in list(boxes(d, x, y)) if k == "traf" else []:
                if q == "tfhd":
                    track = u32(d, p + 4)
                elif q == "tfdt":
                    f = ">Q" if d[p] else ">I"
                    struct.pack_into(f, d, p + 4, change(n, track, struct.unpack_from(f, d, p + 4)[0]))
        n += 1
    open(dst, "wb").write(d)


def cut(src, dst, where):
    """Deja un fragmentado a medias: where(moof, mdat), con el comienzo y el final de cada uno."""
    d = open(src, "rb").read()
    top = [(k, a - 8, b) for k, a, b in boxes(d, 0, len(d))]
    i = next(i for i, x in enumerate(top) if x[0] == "moof" and x[1] > len(d) * 0.75)
    open(dst, "wb").write(d[:where(top[i][1:], top[i + 1][1:])])


def check(job):
    name, args, src, like, origin, warn = job
    bad = []
    with tempfile.TemporaryDirectory(prefix="lcf") as tmp:
        out, info = os.path.join(tmp, "o.mp4"), os.path.join(tmp, "i.json")
        code = subprocess.run([EXE, src] + args + ["--o", out, "--json", info], stdin=subprocess.DEVNULL, capture_output=True).returncode
        j = json.load(open(info, encoding="utf-8"))
        if code not in (0, 1):
            return name, [f"código {code}: {j['error']}"]
        if warn and not any(warn in w for w in j["warnings"]):
            bad.append(f"falta el aviso: {j['warnings']}")
        was, got = read(like), read(out)
        for kind, samples in was.items():
            have = {}
            for h, t in got.get(kind, []):
                have.setdefault(h, []).append(t)
            if len({h for h, _ in samples}) != len(samples):
                bad.append(f"{kind}: el video de prueba repite muestras")
            lost, off, base = 0, 0.0, 0.0
            for i, s in enumerate(j["segments"]):
                a, b = s["start"], s["end"]
                # Del sonido, solo lo que cae entero en el tramo. Antes de un empalme, además, el
                # programa puede quitar una muestra para que la siguiente empiece a tiempo.
                tail = 0 if kind == "vide" else 1024 / 48000 * (2 if i + 1 < len(j["segments"]) else 1)
                for h, t in samples:
                    t -= origin
                    if not a - 5e-4 <= t < b - 5e-4 - tail:
                        continue
                    near = min((x - (t - a + base) for x in have.get(h, [])), key=abs, default=None)
                    if near is None:
                        lost += 1
                    else:
                        off = max(off, abs(near))
                base += b - a
            if lost:
                bad.append(f"{kind}: faltan {lost} muestras")
            if off > 0.0011:
                bad.append(f"{kind}: corrido {off * 1000:.1f} ms")
    return name, bad


def main():
    p = lambda f: os.path.join(MEDIA, f)
    plain, neg = p("fragmented_obs.mp4"), p("fragmented_neg.mp4")
    with tempfile.TemporaryDirectory(prefix="lcf") as tmp:
        t = lambda f: os.path.join(tmp, f)
        video = lambda n, track, v: v + 23040 if track == 1 else v  # 1,5 s a 15360 por segundo
        patch(plain, t("hueco_sonido.mp4"), lambda n, track, v: v + 48000 if track == 2 and n >= 4 else v)
        patch(plain, t("hueco_imagen.mp4"), lambda n, track, v: v + 15360 if track == 1 and n >= 4 else v)
        patch(plain, t("imagen_despues.mp4"), video)
        patch(plain, t("retrocede.mp4"), lambda n, track, v: v if n < 5 else v // 4)
        cut(plain, t("corta_datos.mp4"), lambda moof, mdat: (mdat[0] + mdat[1]) // 2)
        cut(plain, t("corta_indice.mp4"), lambda moof, mdat: (moof[0] + moof[1]) // 2)
        cut(plain, t("corta_justo.mp4"), lambda moof, mdat: moof[1])
        # archivo, con qué tiempos se compara, comienzo que se descuenta, aviso obligado
        files = [(p(f), None, 0, None) for f in ("fragmented.mp4", "fragmented_obs.mp4", "fragmented_neg.mp4", "fragmented_delay.mp4", "fragmented_moov.mp4",
                                                 "fragmented_late_audio.mp4", "fragmented_late_video.mp4", "fragmented_tfdt_audio.mp4", "fragmented_tfdt_video.mp4",
                                                 "fragmented_opus.mp4", "frag_every.mp4", "frag_one.mp4", "frag_dash.mp4")]
        files += [(p("frag_live.mp4"), None, 5000, None), (t("retrocede.mp4"), plain, 0, "mismatched")]
        files += [(t(f), None, 0, None) for f in ("hueco_sonido.mp4", "hueco_imagen.mp4", "imagen_despues.mp4")]
        files += [(t(f), None, 0, "interrupted") for f in ("corta_datos.mp4", "corta_indice.mp4", "corta_justo.mp4")]
        ranges = {"todo": ["--in", "0", "--out", "99"], "medio": ["--in", "2.6", "--out", "7.3"], "exacto": ["--in", "4.9", "--out", "8", "--exact"],
                  "quitar": ["--in", "0", "--out", "2.2", "--in", "7.5", "--out", "10"]}
        jobs, bad = [], 0
        for f, like, origin, warn in files:
            name, was = os.path.basename(f), read(like or f)
            want = (27, 40) if name == "frag_one.mp4" else (240, 380) if warn == "interrupted" else (360, 560)
            if len(was["vide"]) < want[0] or (name != "frag_dash.mp4" and len(was["soun"]) < want[1]):
                bad += 1
                print(f"FALLA {name}: el video de prueba no tiene lo esperado")
            for r, args in ranges.items():
                if name != "frag_one.mp4" or r == "todo":
                    jobs.append((f"{name} {r}", args, f, like or f, origin, warn))
        with ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as pool:
            for name, errors in pool.map(check, jobs):
                bad += bool(errors)
                if errors:
                    print(f"FALLA {name}: " + "; ".join(errors), flush=True)
    print(f"{len(jobs) - bad}/{len(jobs)} bien")
    print("FRAG_FAIL" if bad else "FRAG_OK")
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
