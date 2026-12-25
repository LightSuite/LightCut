"""Comprueba lo que verify_cuts.py no mira: sensores, subtítulos, sonido poco común, código de tiempo, vínculos y datos privados.

Uso: python verify_camera.py LightCut.exe carpeta_de_make_camera [casos al azar]
En cada instante de la salida, cada pista debe dar la misma muestra que el original en el instante que le corresponde.
"""
import bisect, glob, hashlib, json, os, random, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from make_camera import SECRET, SMHD, VMHD, Track, box, boxes, encode, find, full, read, write

EXE, MEDIA, CASES = os.path.abspath(sys.argv[1]), sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 150
SEEDS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "seeds")
BLANK = hashlib.md5(bytes(2)).digest()  # subtítulo vacío: equivale a no tener nada
cache = {}


class View:
    def __init__(s, path):
        s.m = read(path)
        s.d, s.tracks = s.m["data"], s.m["tracks"]
        for t in s.tracks:
            t["kind"] = (t["handler"], t["entry"][4:8])
            if t["handler"] == b"vide":
                continue
            at, t["seen"] = 0.0, []  # (desde, hasta, huella, comienzo real) en segundos de película
            for dur, media in t["edits"] or [(1 << 40, 0)]:
                end = at + dur / s.m["ts"]
                for pos, size, _, pts, d, _ in t["samples"] if media >= 0 else ():
                    x = at + (pts - media) / t["ts"]
                    if x < end - 1e-9 and x + d / t["ts"] > at + 1e-9:
                        t["seen"].append((max(x, at), min(x + d / t["ts"], end), hashlib.md5(s.d[pos:pos + size]).digest(), x))
                at = end
            t["from"] = [x[0] for x in t["seen"]]

    def at(s, t, x):
        i = bisect.bisect_right(t["from"], x) - 1
        return t["seen"][i] if i >= 0 and x < t["seen"][i][1] + 1e-9 else None

    def around(s, t, a, b):
        """Huellas visibles en algún momento entre a y b; None si en parte no hay nada."""
        out, x = set(), a
        for i in range(max(0, bisect.bisect_right(t["from"], a) - 1), len(t["seen"])):
            u, v, h, _ = t["seen"][i]
            if u >= b:
                break
            if v > a:
                out |= {h} | ({None} if u > x + 1e-6 else set())
                x = max(x, v)
        return out | ({None} if x < b - 1e-6 else set())

    def children(s, kind):
        return [s.d[a:b] for k, a, b in boxes(s.d, *s.m["moov"]) if k == kind]

    def head(s, t):
        h = find(s.d, [b"tkhd"], *t["span"])[0]
        return s.d[h + 1:h + 4], s.d[h + 32:h + 84]  # señales; capa, grupo, volumen, matriz y tamaño

    def refs(s, t):
        by = {x["id"]: x["kind"] for x in s.tracks}
        r = find(s.d, [b"tref"], *t["span"])
        return [(k, by.get(int.from_bytes(s.d[a:a + 4], "big"), "?")) for k, a, b in boxes(s.d, *r)] if r else []


def view(path):
    if path not in cache:
        cache[path] = View(path)
    return cache[path]


def check(job):
    name, args, strip, silence = job  # silence: segundos de sonido que pueden faltar en cada empalme; None: lo que pida el códec
    with tempfile.TemporaryDirectory(prefix="lc") as d:
        out, info = os.path.join(d, "o" + os.path.splitext(args[0])[1]), os.path.join(d, "i.json")
        r = subprocess.run([EXE] + args + (["--strip-metadata"] if strip else []) + ["--o", out, "--json", info], stdin=subprocess.DEVNULL, capture_output=True)
        j = json.load(open(info, encoding="utf-8"))
        if r.returncode not in (0, 1):
            return name, [] if name.startswith("azar") and j["error"] == "no_key_in_gap" else [f"código {r.returncode}: {j['error']}"], "sin clave para empalmar"
        o, bad, segs = View(out), [], j["segments"]
        src = [view(f) for f in j["input"]]
        a = src[segs[0]["file"]]
        if strip:
            if SECRET in o.d:
                bad.append(f"queda un dato privado en el byte {o.d.index(SECRET)}")
            if any(t["handler"] not in (b"vide", b"soun") for t in o.tracks):
                bad.append("quedan pistas de datos")
        else:
            for k in (b"udta", b"meta"):
                if o.children(k) != a.children(k):
                    bad.append(f"cambia {k.decode()}")
        left = list(a.tracks)
        for t in o.tracks:
            s = next((x for x in left if x["kind"] == t["kind"]), None)
            if not s:
                bad.append(f"pista inesperada {t['kind']}")
                continue
            left.remove(s)
            if o.head(t) != a.head(s):
                bad.append(f"{t['kind']}: cambia tkhd")
            gone = {x["kind"] for x in a.tracks} - {x["kind"] for x in o.tracks}
            if o.refs(t) != [x for x in a.refs(s) if x[1] not in gone]:
                bad.append(f"{t['kind']}: vínculos {o.refs(t)}")
            if len(segs) == 1 and not strip and t["entry"] != s["entry"]:
                bad.append(f"{t['kind']}: cambia la descripción")
            if t["handler"] == b"vide":
                continue
            n = [x for x in a.tracks if x["kind"] == s["kind"]].index(s)
            same = [[x for x in f.tracks if x["kind"] == s["kind"]][n] for f in src]
            sound, base, missing, wrong, shift, last = t["handler"] == b"soun", 0.0, 0.0, [], 0.0, set()
            tol = max(0.001 + 2.1 / min(x["ts"] for x in same + [t]), 0.022 if sound else 0)  # redondeos de pista y película; un paquete de sonido
            for g in segs:
                f, y, k = src[g["file"]], same[g["file"]], tol
                while k < g["end"] - g["start"] - tol:
                    q, x = o.at(t, base + k), g["start"] + k
                    want = f.around(y, x - tol, x + tol)
                    if t["handler"] == b"meta" and None in want:
                        want |= last  # sin datos nuevos, vale seguir con el último
                    else:
                        last = want
                    if t["handler"] in (b"sbtl", b"text") and q and q[2] == BLANK:
                        want |= {q[2]} if None in want else set()
                    if (q and q[2]) not in want and not (sound and None in want):
                        if sound:
                            missing += 0.0031
                        else:
                            wrong.append(base + k)
                    elif t["handler"] == b"tmcd" and q:
                        shift = max(shift, abs((x - f.at(y, x)[3]) - (base + k - q[3])))
                    k += 0.0031
                base += g["end"] - g["start"]
            what = t["kind"][1].decode("latin-1")
            if wrong or shift > 0.002:
                bad.append(f"{what}: {len(wrong)} instantes distintos desde {wrong[0] if wrong else 0:.3f}, corrimiento {shift * 1000:.1f} ms")
            keys = [x[2] for x in s["samples"] if x[5]] + [s["samples"][-1][2]]
            slack = max(q - p for p, q in zip(keys, keys[1:])) / s["ts"] if silence is None else silence
            if missing > (slack + 0.01) * (len(segs) - 1) + 0.004:
                bad.append(f"{what}: faltan {missing:.2f} s de sonido")
            for g, h in zip(segs, segs[1:]):
                if sound and g["file"] == h["file"] and h["start"] > g["end"]:
                    y = same[g["file"]]
                    hole = {x[2] for x in y["seen"] if x[0] >= g["end"] and x[1] <= h["start"]} - {x[2] for x in y["seen"] if x[1] <= g["end"] or x[0] >= h["start"]}
                    if any(x[2] in hole for x in t["seen"]):
                        bad.append(f"{what}: se oye algo de la parte quitada")
        silent = [x["kind"][1].decode() for x in left if not x["seen"] or any(g["start"] < z[1] and z[0] < g["end"] for i, g in enumerate(segs) if src[g["file"]] is a for z in x["seen"])]
        if not strip and len(silent) > len(j["lost_tracks"]):
            bad.append(f"se pierde sin aviso: {silent}, avisadas {j['lost_tracks']}")
        gone = [x["kind"][1].decode() for x in left]
        return name, bad, f"{len(o.tracks)} pistas" + (f", sin {'/'.join(gone)}" if gone else "") + f", código {r.returncode} {j.get('warnings', '')}"


def made(d):
    """Archivos para casos que fallaron alguna vez, y otros al azar con pistas de escalas y duraciones raras."""
    m, v, _ = encode(os.path.join(d, "base.mp4"), 160, 120, 30, 12, ("avc", 0, 10), (48000, 1))
    shots = [(m["data"][s[0]:s[0] + s[1]], s[2], s[3], s[4], s[5]) for s in v["samples"]]
    text = next(t for t in read(os.path.join(SEEDS, "subs.mp4"))["tracks"] if t["handler"] == b"sbtl")["entry"]
    p = lambda f: os.path.join(d, f)

    def file(name, *tracks):
        write(p(name), (b"mp42", bytes(4), b"mp42"), 1000, [Track("vide", v["ts"], v["entry"], shots, VMHD, "V", w=160, h=120), *tracks], b"")
        return p(name)

    def row(ts, items, kind, edits=None):
        out, t = [], 0
        for i, (label, dur, *key) in enumerate(items):
            out.append((struct.pack(">H", len(label)) + label.encode() if kind == "sbtl" else label.encode(), t, t, dur, key[0] if key else True))
            t += dur
        entry = text if kind == "sbtl" else box("mett", bytes(6), struct.pack(">H", 1), b"\0a/b\0")
        return Track(kind, ts, entry, out, full("nmhd", 0), "D", edits=edits or [(t * 1000 // ts, 0)])

    def sound(tag, step):
        entry = box("apac", bytes(6), struct.pack(">H", 1), bytes(8), struct.pack(">HH", 2, 16), bytes(4), struct.pack(">I", 48000 << 16))
        return Track("soun", 48000, entry, [((f"{tag}{i} " * 6).encode(), i * 1024, i * 1024, 1024, i % step == 0) for i in range(562)], SMHD, "A", edits=[(11989, 0)])

    subs, cut = os.path.join(SEEDS, "subs.mp4"), lambda out, *a: subprocess.run([EXE, *a, "--o", p(out)], stdin=subprocess.DEVNULL, capture_output=True) and p(out)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", subs, "-map", "0", "-c", "copy", "-movflags", "+faststart", p("sinfin.mp4")], check=True)
    os.truncate(p("sinfin.mp4"), os.path.getsize(p("sinfin.mp4")) - 1)
    far = file("lejos.mp4", sound("s", 48))
    jobs = [("subtítulos: falta la última muestra vacía", [p("sinfin.mp4"), subs], False, 0),
            ("subtítulos: el primer archivo no trae ninguna vacía", [cut("sintexto.mp4", subs, "--in", "1", "--out", "2"), subs], False, 0),
            ("subtítulos: el primer tramo no tiene texto", [subs, "--in", "1.67", "--out", "2", subs, "--in", "0.34", "--out", "1"], False, 0),
            ("subtítulos: edición que empieza a mitad de una muestra", [file("media.mp4", row(1000, [("X", 3000), ("Y", 1000), ("", 500)], "sbtl", [(2000, -1), (2500, 2000)])), "--in", "0", "--out", "5"], False, 0),
            ("datos que dependen de los anteriores", [file("clave.mp4", row(1000, [(f"d{i}", 20, i % 100 == 0) for i in range(600)], "meta")), "--in", "0", "--out", "2.8", "--in", "5.8", "--out", "9"], False, 0),
            ("datos más finos que la escala de salida", [file("gruesa.mp4", row(600, [(f"a{i}", 20) for i in range(360)], "meta")), "--in", "0", "--out", "2.8",
                                                        file("fina.mp4", row(48000, [(f"b{i}", 48) for i in range(12000)], "meta")), "--in", "1.67", "--out", "5"], False, 0),
            ("sonido: partes contiguas, nada quitado", [far, "--in", "0", "--out", "2.6666", "--in", "2.6667", "--out", "6"], False, 0),
            ("sonido: unir con un corte de inicio exacto", [far, "--in", "0", "--out", "2.8", cut("exacto.mp4", far, "--in", "6.32", "--out", "10", "--exact")], False, 0),
            ("sonido: quitar el medio", [far, "--in", "0", "--out", "2.8", "--in", "6.833", "--out", "10"], False, None)]
    for n in range(CASES):
        rnd = random.Random(n)
        step, files = rnd.choice([1, 1, 5, 40]), []
        for f in "ab"[:rnd.choice([1, 2, 2])]:
            tracks = []
            for kind in ("sbtl", "meta"):
                ts, end, mean, t, items = rnd.choice([100, 600, 1000, 90000, 1000000]), rnd.choice([12, 12, 12, rnd.uniform(3, 11)]), rnd.choice([0.1, 0.5, 2, 5]), 0, []
                while t < end * ts:
                    dur = max(1, min(int(end * ts) - t + 1, max(2, int(rnd.expovariate(1 / mean) * ts))))
                    items.append(("" if kind == "sbtl" and (not t or rnd.random() < 0.3) else f"{f}{kind}{len(items)}", dur))
                    t += dur
                late = rnd.choice([0, 0, 0, rnd.randrange(1500)]) if kind == "meta" else 0
                tracks.append(row(ts, items, kind, [(late, -1), (t * 1000 // ts, 0)] if late else None))
            files += [file(f"azar{n}{f}.mp4", *tracks, sound(f, step))]
            t = rnd.uniform(0, 3)
            for _ in range(rnd.choice([1, 2, 3])):
                o = t + rnd.uniform(0.3, 3)
                files += ["--in", f"{t:.4f}", "--out", f"{o:.4f}"]
                t = o + rnd.uniform(1.2, 2.5)
                if t > 8.5:
                    break
        jobs.append((f"azar {n}", files, False, None))
    return jobs


def main():
    files = sorted(glob.glob(os.path.join(MEDIA, "cam_*.m*")) + glob.glob(os.path.join(MEDIA, "subs.mp4")))
    before = {f: hashlib.sha256(open(f, "rb").read()).digest() for f in files}
    jobs, middle = [], ["--in", "0.4", "--out", "3.1", "--in", "6.6", "--out", "9.2"]
    for f in files:
        n = os.path.basename(f)
        if "_cap" in n:
            continue
        for r in (["0", "3.2"], ["2.51", "7.3"], ["7.01", "11.9"], ["4.97", "5.6"]):
            for x in ([], ["--exact"]):
                jobs.append((f"{n} {'-'.join(r)} {' '.join(x)}", [f, "--in", r[0], "--out", r[1]] + x, False, None))
        jobs += [(f"{n} medio", [f] + middle, False, None), (f"{n} consigo", [f, f], False, None)]
        if n.startswith("cam_"):
            jobs += [(f"{n} sin datos", [f, "--in", "2.51", "--out", "7.3"], True, None), (f"{n} medio sin datos", [f] + middle, True, None)]
    caps = [os.path.join(MEDIA, f"cam_gopro_cap{i}.mp4") for i in (1, 2)]
    if all(map(os.path.exists, caps)):
        jobs += [("capítulos GoPro", caps, False, None), ("capítulos GoPro sin datos", caps, True, None), ("capítulos GoPro con cortes", [caps[0], "--in", "2", caps[1], "--out", "3.3"], False, None)]
    with tempfile.TemporaryDirectory(prefix="lc") as d:
        jobs += made(d)
        fails = 0
        with ThreadPoolExecutor(12) as ex:
            for name, bad, note in ex.map(check, jobs):
                fails += bool(bad)
                print("FALLA" if bad else "bien ", name, "|", "; ".join(bad) if bad else note)
    if any(hashlib.sha256(open(f, "rb").read()).digest() != h for f, h in before.items()):
        print("FALLA: cambió un original")
        fails += 1
    print(f"{len(jobs) - fails}/{len(jobs)} bien")
    print("CAMERA_OK" if not fails else "CAMERA_FAIL")
    return fails != 0


sys.exit(main())
