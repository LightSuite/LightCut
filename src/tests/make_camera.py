"""Fabrica videos con la estructura de los de iPhone, Android y GoPro. Uso: make_camera.py carpeta

No son grabaciones: FFmpeg codifica una imagen de prueba y aquí se arma el contenedor a mano con las pistas,
cajas, escalas de tiempo y fotogramas irregulares que escriben esas cámaras. SECRET marca todo dato personal.
"""
import math, os, random, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

SECRET = b"DATO-PRIVADO"
MATRIX = {0: (65536, 0, 0, 0, 65536, 0, 0, 0, 1 << 30)}
u16, u32, u64 = (lambda v: struct.pack(">H", v)), (lambda v: struct.pack(">I", v & 0xFFFFFFFF)), (lambda v: struct.pack(">Q", v))


def box(kind, *body):
    b = b"".join(body)
    return u32(len(b) + 8) + (kind if isinstance(kind, bytes) else kind.encode("latin-1")) + b


def full(kind, flags, *body):
    return box(kind, u32(flags), *body)


# --- lectura -----------------------------------------------------------------

def boxes(d, a=0, b=None):
    b = len(d) if b is None else b
    while a + 8 <= b:
        n, kind, h = struct.unpack_from(">I", d, a)[0], d[a + 4:a + 8], 8
        if n == 1:
            n, h = struct.unpack_from(">Q", d, a + 8)[0], 16
        n = n or b - a
        if n < h or a + n > b:
            return
        yield kind, a + h, a + n
        a += n


def find(d, path, a=0, b=None):
    for kind, x, y in boxes(d, a, b):
        if kind == path[0]:
            return (x, y) if len(path) == 1 else find(d, path[1:], x, y)
    return None


def table(d, stbl, kind, fmt):
    r = find(d, [kind], *stbl)
    if not r:
        return None
    n = struct.unpack_from(">I", d, r[0] + 4)[0]
    return [struct.unpack_from(fmt, d, r[0] + 8 + i * struct.calcsize(fmt)) for i in range(n)]


def read(path):
    """Pistas con sus muestras: (desplazamiento, tamaño, dts, pts, duración, clave) y su lista de edición."""
    d = open(path, "rb").read()
    moov = find(d, [b"moov"])
    out = {"data": d, "moov": moov, "ts": struct.unpack_from(">I", d, find(d, [b"mvhd"], *moov)[0] + 12)[0], "tracks": []}
    for kind, a, b in boxes(d, *moov):
        if kind != b"trak":
            continue
        t = {"id": struct.unpack_from(">I", d, find(d, [b"tkhd"], a, b)[0] + 12)[0], "span": (a, b)}
        t["ts"], t["handler"] = struct.unpack_from(">I", d, find(d, [b"mdia", b"mdhd"], a, b)[0] + 12)[0], d[(h := find(d, [b"mdia", b"hdlr"], a, b)[0] + 8):h + 4]
        st = find(d, [b"mdia", b"minf", b"stbl"], a, b)
        sd = find(d, [b"stsd"], *st)
        t["entry"] = d[sd[0] + 8:sd[1]]
        z = find(d, [b"stsz"], *st)[0]
        fixed, n = struct.unpack_from(">II", d, z + 4)
        sizes = [fixed] * n if fixed else list(struct.unpack_from(f">{n}I", d, z + 12))
        chunks = [c[0] for c in table(d, st, b"stco", ">I") or table(d, st, b"co64", ">Q") or []]
        stsc, stss = table(d, st, b"stsc", ">III"), table(d, st, b"stss", ">I")
        dur = [x for c, v in table(d, st, b"stts", ">II") for x in [v] * c]
        off = [x for c, v in table(d, st, b"ctts", ">Ii") or [] for x in [v] * c] or [0] * n
        keys = {k[0] - 1 for k in stss} if stss is not None else set(range(n))
        t["samples"], i, dts, r = [], 0, 0, 0
        for c, pos in enumerate(chunks):
            while r + 1 < len(stsc) and stsc[r + 1][0] <= c + 1:
                r += 1
            for _ in range(stsc[r][1]):
                t["samples"].append((pos, sizes[i], dts, dts + off[i], dur[i], i in keys))
                pos, dts, i = pos + sizes[i], dts + dur[i], i + 1
        e = find(d, [b"edts", b"elst"], a, b)
        t["edits"] = []
        if e:
            wide = d[e[0]] == 1
            for k in range(struct.unpack_from(">I", d, e[0] + 4)[0]):
                t["edits"].append(struct.unpack_from(">QqI" if wide else ">IiI", d, e[0] + 8 + k * (20 if wide else 12))[:2])
        out["tracks"].append(t)
    return out


# --- escritura ---------------------------------------------------------------

class Track:
    """Muestras ya codificadas más lo que cada cámara escribe a su manera."""

    def __init__(s, kind, ts, entry, samples, head, name, **o):
        s.kind, s.ts, s.entry, s.samples, s.head, s.name = kind, ts, entry, samples, head, name  # samples: (bytes, dts, pts, dur, clave)
        s.edits, s.w, s.h, s.matrix = o.get("edits"), o.get("w", 0), o.get("h", 0), o.get("matrix", MATRIX[0])
        s.tref, s.flags, s.extra, s.chunk, s.group, s.cslg = o.get("tref", b""), o.get("flags", 7), o.get("extra", b""), o.get("chunk", 0.5), o.get("group", 0), o.get("cslg", False)


def runs(v):
    out = []
    for x in v:
        if out and out[-1][1] == x:
            out[-1][0] += 1
        else:
            out.append([1, x])
    return out


def write(path, brand, mts, tracks, tail, qt=False, big=False, first=False, before=b""):
    ftyp = box("ftyp", *brand)
    # Trozos de todas las pistas por orden de tiempo.
    chunks = []
    for ti, t in enumerate(tracks):
        cur, start = [], None
        for i, s in enumerate(t.samples):
            if start is not None and (s[1] - start) / t.ts >= t.chunk:
                chunks.append((start / t.ts, ti, cur))
                cur, start = [], None
            start = s[1] if start is None else start
            cur.append(i)
        if cur:
            chunks.append((start / t.ts, ti, cur))
    chunks.sort(key=lambda c: (c[0], c[1]))

    def moov(base):
        pos, where = base, [[] for _ in tracks]
        for _, ti, idx in chunks:
            where[ti].append((pos, len(idx)))
            pos += sum(len(tracks[ti].samples[i][0]) for i in idx)
        traks, longest = [], 0
        for ti, t in enumerate(tracks):
            media = t.samples[-1][1] + t.samples[-1][3]
            edits = t.edits if t.edits is not None else [(round(media * mts / t.ts), 0)]
            dur = sum(e[0] for e in edits)
            longest = max(longest, dur)
            lang = u16(0) if qt else u16(0x55C4)
            tk = full("tkhd", t.flags, u32(3800000000), u32(3800000000), u32(ti + 1), u32(0), u32(dur), bytes(8), u16(0), u16(t.group),
                      u16(0x100 if t.kind == "soun" else 0), u16(0), *[u32(m) for m in t.matrix], u32(t.w << 16), u32(t.h << 16))
            nm = t.name.encode()
            hd = full("hdlr", 0, (b"mhlr" if qt else bytes(4)), t.kind.encode(), (b"appl" if qt else bytes(4)), bytes(8), bytes([len(nm)]) + nm if qt else nm + b"\0")
            st = [full("stsd", 0, u32(1), t.entry)]
            r = runs([s[3] for s in t.samples])
            st.append(full("stts", 0, u32(len(r)), *[u32(x) for c in r for x in c]))
            comp = [s[2] - s[1] for s in t.samples]
            if any(comp):
                r = runs(comp)
                st.append(full("ctts", 0, u32(len(r)), *[u32(x) for c in r for x in c]))
                if t.cslg:
                    st.append(full("cslg", 0, u32(0), u32(min(comp)), u32(max(comp)), u32(0), u32(media + max(comp))))
            keys = [i + 1 for i, s in enumerate(t.samples) if s[4]]
            if len(keys) < len(t.samples):
                st.append(full("stss", 0, u32(len(keys)), *map(u32, keys)))
                if qt:
                    st.append(full("sdtp", 0, bytes(0x20 if s[4] else 0x10 for s in t.samples)))
            sc, last = [], None
            for c, (_, n) in enumerate(where[ti]):
                if n != last:
                    sc.append((c + 1, n, 1))
                    last = n
            st.append(full("stsc", 0, u32(len(sc)), *[u32(x) for c in sc for x in c]))
            st.append(full("stsz", 0, u32(0), u32(len(t.samples)), *[u32(len(s[0])) for s in t.samples]))
            st.append(full("co64" if big else "stco", 0, u32(len(where[ti])), *[(u64 if big else u32)(p) for p, _ in where[ti]]))
            dh = full("hdlr", 0, b"dhlrurl appl", bytes(8), b"\x17Core Media Data Handler") if qt else b""
            minf = box("minf", t.head, dh, box("dinf", full("dref", 0, u32(1), full("url ", 1))), box("stbl", *st))
            mdia = box("mdia", full("mdhd", 0, u32(3800000000), u32(3800000000), u32(t.ts), u32(media), lang, u16(0)), hd, minf)
            ed = box("edts", full("elst", 0, u32(len(edits)), *[u32(e[0]) + u32(e[1]) + u32(65536) for e in edits])) if t.edits is not None else b""
            traks.append(box("trak", tk, ed, t.tref, mdia, t.extra))
        mv = full("mvhd", 0, u32(3800000000), u32(3800000000), u32(mts), u32(longest), u32(65536), u16(256), bytes(10), *[u32(m) for m in MATRIX[0]], bytes(24), u32(len(tracks) + 1))
        return box("moov", mv, *traks, tail)

    size = sum(len(s[0]) for t in tracks for s in t.samples)
    head = (u32(1) + b"mdat" + u64(size + 16)) if big else (u32(size + 8) + b"mdat")
    pre = ftyp + before + (moov(0) if first else b"") + head
    index = moov(len(pre))
    with open(path, "wb") as f:
        f.write(ftyp + before + (index if first else b"") + head)
        for _, ti, idx in chunks:
            for i in idx:
                f.write(tracks[ti].samples[i][0])
        if not first:
            f.write(index)


# --- piezas de cada cámara ---------------------------------------------------

VMHD, SMHD = full("vmhd", 1, bytes(8)), full("smhd", 0, bytes(4))
GMIN = full("gmin", 0, u16(0x40), u16(0x8000) * 3, u16(0), u16(0))
ROT90 = lambda h: (0, 65536, 0, -65536 & 0xFFFFFFFF, 0, 0, h << 16, 0, 1 << 30)


def encode(path, w, h, rate, sec, codec, audio, seed=1, hdr=False, kbps=0):
    x = "bframes=%d:keyint=%d:min-keyint=1:scenecut=0" % (codec[1], codec[2])
    pix, color = ("yuv420p10le", "colorprim=bt2020:transfer=arib-std-b67:colormatrix=bt2020nc") if hdr else ("yuvj420p", "colorprim=bt709:transfer=bt709:colormatrix=bt709")
    if codec[0] == "nvenc":
        v = ["-c:v", "hevc_nvenc", "-preset", "p1", "-b:v", f"{kbps}k", "-g", str(codec[2]), "-bf", str(codec[1]), "-tag:v", "hvc1", "-pix_fmt", "p010le" if hdr else "yuv420p"]
    elif codec[0] == "hevc":
        v = ["-c:v", "libx265", "-preset", "ultrafast", "-pix_fmt", pix, "-tag:v", "hvc1", "-x265-params", f"{x}:open-gop={codec[3]}:{color}:log-level=error"]
    else:
        v = ["-c:v", "libx264", "-preset", "veryfast", "-pix_fmt", pix, "-x264-params", f"{x}:{color}"]
    subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-y", "-f", "lavfi", "-i", f"testsrc2=size={w}x{h}:rate={rate}:duration={sec},noise=alls=10:allf=t:all_seed={seed}",
                    "-f", "lavfi", "-i", f"anoisesrc=d={sec}:c=pink:r={audio[0]}:a=0.4:seed={seed}", *v, "-c:a", "aac", "-b:a", "128k", "-ac", str(audio[1]), path], check=True)
    m = read(path)
    return m, next(t for t in m["tracks"] if t["handler"] == b"vide"), next(t for t in m["tracks"] if t["handler"] == b"soun")


def video(m, t, ts, times):
    """Reasigna los tiempos: el fotograma k se ve desde times[k]. Devuelve muestras y retraso inicial."""
    order = {p: i for i, p in enumerate(sorted(s[3] for s in t["samples"]))}
    idx = [order[s[3]] for s in t["samples"]]
    delay = max(times[i] - times[k] for i, k in enumerate(idx))
    return [(m["data"][s[0]:s[0] + s[1]], times[i], times[k] + delay, times[i + 1] - times[i], s[5]) for i, (s, k) in enumerate(zip(t["samples"], idx))], delay


def audio(m, t):
    return [(m["data"][s[0]:s[0] + s[1]], s[2], s[2], s[4], True) for s in t["samples"]]


def with_boxes(entry, *extra):
    b = entry[4:] + b"".join(extra)
    return u32(len(b) + 4) + b


def gpmf(tag, kind, size, rows):
    raw = b"".join(rows)
    return tag + struct.pack(">cBH", kind, size, len(raw) // size if size else 0) + raw + bytes(-len(raw) % 4)


def nest(tag, *parts):
    raw = b"".join(parts)
    return tag + struct.pack(">BBH", 0, 1, len(raw)) + raw


def sensors(n, rnd):
    """Un segundo de telemetría en GPMF, con la numeración dentro."""
    acc = [struct.pack(">3h", *(rnd.randrange(-900, 900) for _ in range(3))) for _ in range(200)]
    gps = [struct.pack(">5i", 488584000 + n * 10 + i, 22945000 + n, 35000, 1200, 1300) for i in range(18)]
    strm = lambda name, tag, k, size, rows: nest(b"STRM", gpmf(b"TSMP", b"L", 4, [u32((n + 1) * len(rows))]), gpmf(b"STNM", b"c", 1, [name]), gpmf(tag, k, size, rows))
    return nest(b"DEVC", gpmf(b"DVID", b"L", 4, [u32(1)]), gpmf(b"DVNM", b"c", 1, [b"Camera " + SECRET]), strm(b"Accelerometer", b"ACCL", b"s", 6, acc), strm(b"GPS " + SECRET, b"GPS5", b"l", 20, gps))


def mdta(items, qt):
    keys = full("keys", 0, u32(len(items)), *[box("mdta", k.encode()) for k, _ in items])
    ilst = box("ilst", *[box(u32(i + 1), box("data", u32(1), u32(0), v)) for i, (_, v) in enumerate(items)])
    hd = full("hdlr", 0, bytes(4), b"mdta", bytes(12), b"" if qt else b"\0")
    return box("meta", hd, keys, ilst) if qt else full("meta", 0, hd, keys, ilst)


def mebx(ts, end, step, key, ref, rnd):
    entry = box("mebx", bytes(6), u16(1), box("keys", box(u32(1), box("keyd", b"mdta", key.encode()), box("dtyp", u32(0), u32(0)))))
    out, t = [], 0
    while t < end:
        d = min(end - t, max(1, round(step * ts * rnd.uniform(0.6, 1.4))))
        body = u32(1) + u32(t) + rnd.randbytes(12) + SECRET
        out.append((u32(len(body) + 4) + body, t, t, d, True))
        t += d
    return Track("meta", ts, entry, out, box("gmhd", GMIN), "Core Media Metadata", tref=box("tref", box("cdsc", u32(ref))))


def iphone(path, codec, hdr, sec=12, spatial=False, w=1280, h=720):
    """MOV de escala 600, vertical, con fotogramas a 19-21 ticks, sonido con «wave» y pistas mebx."""
    rnd = random.Random(path[-9:])
    m, v, a = encode(path + ".base.mov", w, h, 30, sec, codec, (44100, 2), 3, hdr)
    n = len(v["samples"])
    times = [0]
    for i in range(n):
        times.append(times[-1] + 20 + (rnd.choice((-1, 0, 0, 0, 1)) if i % 90 != 50 else 20))  # y de vez en cuando se salta uno
    vs, delay = video(m, v, 600, times)
    entry = with_boxes(v["entry"], box("dvvC", bytes([1, 0, 0x10, 0x25, 0x40]) + bytes(19)), box("amve", u32(3140000), u16(15635), u16(16450))) if hdr else v["entry"]
    au = audio(m, a)
    tracks = [Track("vide", 600, entry, vs, VMHD, "Core Media Video", edits=[(times[-1], delay)], w=w, h=h, matrix=ROT90(h), cslg=True),
              Track("soun", a["ts"], a["entry"], au, SMHD, "Core Media Audio", edits=[(round((sum(s[3] for s in au) - a["edits"][0][1]) * 600 / a["ts"]), a["edits"][0][1])], group=1 if spatial else 0)]
    if spatial:  # sonido espacial del iPhone 16: pista alternativa apagada en un códec que aquí nadie decodifica
        e = box("apac", bytes(6), u16(1), bytes(8), u16(4), u16(16), bytes(4), u32(48000 << 16), box("dapa", bytes(4) + rnd.randbytes(24)))
        tracks.append(Track("soun", 48000, e, [(rnd.randbytes(300 + i % 90), i * 1024, i * 1024, 1024, i % 8 == 0) for i in range(sec * 48000 // 1024)], SMHD, "Core Media Audio", flags=6, group=1))
    for key, step in (("com.apple.quicktime.video-orientation", 99), ("com.apple.quicktime.detected-face", 0.21), ("com.apple.quicktime.camera-motion", 1 / 30)):
        tracks.append(mebx(600, times[-1], step, key, 1, rnd))
    tail = mdta([("com.apple.quicktime.location.ISO6709", b"+48.8584+002.2945+035.000/" + SECRET), ("com.apple.quicktime.make", b"Apple"),
                 ("com.apple.quicktime.model", b"iPhone " + SECRET), ("com.apple.quicktime.creationdate", b"2024-05-06T07:08:09+0200 " + SECRET)], True)
    write(path, (b"qt  ", u32(0), b"qt  "), 600, tracks, tail, qt=True, big=hdr, before=box("wide"))


def android(path, codec, hdr, first, sec=12):
    """MP4 de escala 90000 con el reloj real de la cámara, sonido que empieza después y ubicación en udta."""
    rnd = random.Random(path[-9:])
    m, v, a = encode(path + ".base.mp4", 1280, 720, 30, sec, codec, (48000, 1), 5, hdr)
    times = [0]
    for i in range(len(v["samples"])):
        times.append(times[-1] + round(3000 + rnd.gauss(0, 60)) + (3000 if i % 70 == 33 else 0))
    vs, _ = video(m, v, 90000, times)
    au = audio(m, a)
    late, mts = 0.0437, 10000
    tracks = [Track("vide", 90000, v["entry"], vs, VMHD, "VideoHandle", w=1280, h=720, matrix=ROT90(720), chunk=1.0),
              Track("soun", 48000, a["entry"], au, SMHD, "SoundHandle", edits=[(round(late * mts), -1), (round(sum(s[3] for s in au) * mts / 48000), 0)], chunk=1.0),
              Track("meta", 90000, box("mett", bytes(6), u16(1), b"\0application/motion\0"), [(u32(i) + rnd.randbytes(20) + SECRET, t, t, times[i + 1] - t, True) for i, t in enumerate(times[:-1])],
                    full("nmhd", 0), "MetadHandle", tref=box("tref", box("cdsc", u32(1))))]
    tail = box("udta", box(b"\xa9xyz", u16(18), u16(0x15C7), b"+48.8584+002.2945/", SECRET)) + mdta([("com.android.version", b"15 " + SECRET), ("com.android.capture.fps", b"30.0")], False)
    write(path, (b"mp42", u32(0), b"isommp42"), mts, tracks, tail, first=first, before=box("free", bytes(400)))


def gopro(path, codec, sec=12, chapter=0, size=(1280, 720), kbps=0):
    """MP4 a 59,94 con mdat de 64 bits primero, código de tiempo y telemetría GPMF."""
    rnd = random.Random(chapter)
    m, v, a = encode(path + ".base.mp4", *size, "60000/1001", sec, codec, (48000, 2), 7 + chapter, kbps=kbps)
    n = len(v["samples"])
    vs, delay = video(m, v, 60000, [i * 1001 for i in range(n + 1)])
    vs = [(d, t, p, 1001, k) for d, t, p, _, k in vs]
    au, end = audio(m, a), n * 1001
    tc = box("tmcd", bytes(6), u16(1), u32(0), u32(0), u32(60000), u32(1001), bytes([60, 0]))
    met = [(sensors(chapter * 1000 + i, rnd), i * 60060, i * 60060, min(60060, end - i * 60060), True) for i in range(math.ceil(end / 60060))]
    mts = 60000
    gm = lambda *x: box("gmhd", GMIN, *x)
    tracks = [Track("vide", 60000, v["entry"], vs, VMHD, "GoPro H.265" if codec[0] != "avc" else "GoPro AVC", edits=[(end, delay)] if delay else None, w=size[0], h=size[1], tref=box("tref", box("tmcd", u32(3))), chunk=1.0),
              Track("soun", 48000, a["entry"], au, SMHD, "GoPro AAC", chunk=1.0),
              Track("tmcd", 60000, tc, [(u32(123456 + chapter * n), 0, 0, end, True)], gm(box("tmcd", full("tcmi", 0, bytes(18)))), "GoPro TCD"),
              Track("meta", 60000, box("gpmd", bytes(6), u16(1), bytes(4)), met, gm(box("gpmd", bytes(4))), "GoPro MET", chunk=1.0),
              Track("fdsc", 60000, box("fdsc", bytes(6), u16(1), bytes(4)), [(b"GP" + u16(i) + rnd.randbytes(12) + SECRET, i * 60060, i * 60060, min(60060, end - i * 60060), True) for i in range(len(met))], gm(), "GoPro SOS", chunk=1.0)]
    tail = box("udta", box("FIRM", b"H22.01.02.01.00"), box("LENS", SECRET), box("CAME", SECRET + bytes(4)), box("SETT", bytes(8)), box("MUID", SECRET + bytes(20)),
               box("GPMF", nest(b"DEVC", gpmf(b"DVNM", b"c", 1, [b"Global Settings"]), gpmf(b"CASN", b"c", 1, [b"C3461" + SECRET]))))
    write(path, (b"mp41", u32(0x20130821), b"mp41"), mts, tracks, tail, big=True)


def main():
    d = sys.argv[1]
    os.makedirs(d, exist_ok=True)
    p = lambda f: os.path.join(d, f)
    jobs = {"cam_iphone_hdr.mov": lambda f: iphone(f, ("hevc", 3, 30, 0), True), "cam_iphone_h264.mov": lambda f: iphone(f, ("avc", 1, 30), False),
            "cam_iphone_espacial.mov": lambda f: iphone(f, ("hevc", 2, 30, 1), True, 12, True),
            "cam_android_hdr.mp4": lambda f: android(f, ("hevc", 0, 30, 0), True, False), "cam_android_h264.mp4": lambda f: android(f, ("avc", 0, 30), False, True),
            "cam_gopro_hevc.mp4": lambda f: gopro(f, ("hevc", 0, 30, 0)), "cam_gopro_h264.mp4": lambda f: gopro(f, ("avc", 2, 30)),
            "cam_gopro_cap1.mp4": lambda f: gopro(f, ("hevc", 0, 30, 0), 6, 1), "cam_gopro_cap2.mp4": lambda f: gopro(f, ("hevc", 0, 30, 0), 6, 2)}

    def one(job):
        f = p(job[0])
        job[1](f)
        os.remove(f + ".base" + f[-4:])
        return f"{job[0]}: {os.path.getsize(f) / 1e6:.1f} MB"

    with ThreadPoolExecutor(4) as ex:
        print("\n".join(ex.map(one, jobs.items())))


if __name__ == "__main__":
    main()
