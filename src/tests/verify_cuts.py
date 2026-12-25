"""Verifica cortes reales de LightCut contra el original con FFmpeg.

Uso: python verify_cuts.py LightCut.exe carpeta_de_videos [filtro] [parte/partes]
Por cada corte: MD5 de cada fotograma decodificado, sus tiempos, el desfase de audio por
correlación cruzada, y apertura con ffprobe sin errores. Todo en paralelo.
"""
import json, os, subprocess, sys, tempfile, threading
from concurrent.futures import ThreadPoolExecutor
import numpy as np

EXE, MEDIA = os.path.abspath(sys.argv[1]), sys.argv[2]
ONLY = sys.argv[3] if len(sys.argv) > 3 else ""
PART, PARTS = map(int, sys.argv[4].split("/")) if len(sys.argv) > 4 else (1, 1)
SR = 48000
# Con tiempos de composición negativos y sin lista de edición, FFmpeg retrasa el video lo que
# mide el menor. El estándar no lo pide y Media Foundation no lo hace (ver mf_times.cpp).
FFMPEG_LATE = {"fragmented_neg.mp4": 2 / 30}
lock, cache = threading.Lock(), {}


def run(cmd):
    return subprocess.run(cmd, capture_output=True, stdin=subprocess.DEVNULL)


def frames(path):
    r = run(["ffmpeg", "-v", "error", "-copyts", "-threads", "2", "-i", path, "-map", "0:V:0", "-fps_mode", "passthrough", "-enc_time_base", "demux", "-f", "framemd5", "-"])
    tb, out = 1.0, []
    for line in r.stdout.decode().splitlines():
        if line.startswith("#tb"):
            a, b = line.split(":")[1].split("/")
            tb = int(a) / int(b)
        elif not line.startswith("#"):
            f = [x.strip() for x in line.split(",")]
            out.append((int(f[2]) * tb, f[5]))
    return out, r.stderr.decode().strip()


def audio(path, k):
    r = run(["ffmpeg", "-v", "error", "-copyts", "-i", path, "-map", f"0:a:{k}", "-af",
             f"aresample={SR}:async=1:min_hard_comp=0.0002:first_pts=0", "-ac", "1", "-f", "f32le", "-"])
    return np.frombuffer(r.stdout, np.float32)


def cached(kind, path, *a):
    key = (kind.__name__, path) + a
    with lock:
        ev = cache.get(key)
        mine = ev is None
        if mine:
            ev = cache[key] = [threading.Event(), None]
    if mine:
        ev[1] = kind(path, *a)
        ev[0].set()
    ev[0].wait()
    return ev[1]


def lag_ms(x, y, at_x, at_y, n, span=2400):
    """Desfase de x[at_x:] respecto de y[at_y:], buscando +-50 ms."""
    lo = max(0, at_y - span)
    a, b = x[at_x:at_x + n], y[lo:at_y + n + span]
    if len(a) < 1000 or len(b) < len(a) * 0.8:
        return None
    b = np.pad(b, (0, at_y + n + span - lo - len(b)))
    m = len(a) + len(b)
    c = np.fft.irfft(np.fft.rfft(b, m) * np.conj(np.fft.rfft(a, m)), m)[:len(b) - len(a) + 1]
    q = np.cumsum(np.concatenate(([0.0], b.astype(np.float64) ** 2)))
    e = np.sqrt(np.maximum(q[len(a):] - q[:-len(a)], 0) * np.sum(a.astype(np.float64) ** 2)) + 1e-9
    k = int(np.argmax(c))
    return (k - (at_y - lo)) * 1000.0 / SR, float(c[k] / e[k])


def check(name, args, expect_code=(0, 1), audio_tracks=None):
    with tempfile.TemporaryDirectory(prefix="lc") as d:
        out, info = os.path.join(d, "o" + os.path.splitext(args[0])[1]), os.path.join(d, "i.json")
        r = run([EXE] + args + ["--o", out, "--json", info])
        try:
            j = json.load(open(info, encoding="utf-8"))
        except Exception:
            return name, [f"sin JSON, código {r.returncode}"], 0
        if r.returncode not in expect_code:
            return name, [f"código {r.returncode}: {j['error']}"], 0
        if r.returncode == 2:
            return name, ["no debió crear archivo"] if os.path.exists(out) or len(os.listdir(d)) != 1 else [], 0
        bad, worst = [], 0.0
        p = run(["ffprobe", "-v", "error", "-show_format", "-show_streams", "-of", "json", out])
        if p.stderr.strip():
            bad.append("ffprobe: " + p.stderr.decode()[:160])
        got, err = frames(out)
        if err:
            bad.append("decodificar: " + err.splitlines()[0][:160])
        # Lo que se pidió quitar no puede volver a aparecer.
        for a, b in zip(j["segments"], j["segments"][1:]):
            if a["file"] == b["file"] and b["requested_in"] >= a["requested_out"] and b["start"] < a["end"] - 5e-4:
                bad.append(f"se repite contenido: termina en {a['end']:.3f} y sigue en {b['start']:.3f}")
        want, base = [], 0.0
        for s in j["segments"]:
            src = j["input"][s["file"]]
            late = FFMPEG_LATE.get(os.path.basename(src), 0)
            sel = [(t - late - s["start"] + base, h) for t, h in cached(frames, src)[0] if s["start"] - 5e-4 <= t - late < s["end"] - 5e-4]
            want += sorted(sel)
            base += s["end"] - s["start"]
        if [h for _, h in want] != [h for _, h in got]:
            same = sum(a[1] == b[1] for a, b in zip(want, got))
            bad.append(f"fotogramas: esperados {len(want)}, obtenidos {len(got)}, iguales {same}")
        else:
            off = max((abs(a[0] - b[0]) for a, b in zip(want, got)), default=0)
            if off > 0.0012:
                bad.append(f"tiempos de video: {off * 1000:.2f} ms")
        n = sum(x["codec_type"] == "audio" for x in json.loads(p.stdout or b'{"streams":[]}').get("streams", []))
        if audio_tracks is not None and n != audio_tracks:
            bad.append(f"pistas de audio: {n}")
        for k in range(n):
            a, base = audio(out, k), 0.0
            for s in j["segments"]:
                y, length = cached(audio, j["input"][s["file"]], k), s["end"] - s["start"]
                spots = [0.05, max(0.05, length - 0.45)] if length > 0.6 else [0.04]
                for at in spots:
                    m = lag_ms(a, y, int(round((base + at) * SR)), int(round((s["start"] + at) * SR)), int(min(0.4, length * 0.7) * SR))
                    if m is None:
                        continue
                    if m[1] < 0.6:
                        bad.append(f"audio {k}: correlación {m[1]:.2f} en {base + at:.2f}s")
                    elif abs(m[0]) > 1.0:
                        bad.append(f"audio {k}: desfase {m[0]:.2f} ms en {base + at:.2f}s")
                    else:
                        worst = max(worst, abs(m[0]))
                base += length
        return name, bad, worst


def main():
    jobs = []
    good = ["h264_b.mp4", "h264_nob.mp4", "h264_open.mp4", "hevc_closed.mp4", "hevc_open.mp4", "av1.mp4", "vfr.mp4",
            "two_audio.mp4", "no_audio.mp4", "opus.mp4", "pcm.mov", "prores.mov", "ntsc.mp4", "long_gop.mp4", "subs.mp4", "rot90.mp4",
            "fragmented.mp4", "fragmented_obs.mp4", "fragmented_neg.mp4", "fragmented_delay.mp4", "fragmented_vfr.mp4",
            "fragmented_opus.mp4", "fragmented_pcm.mov", "fragmented_late_audio.mp4", "fragmented_late_video.mp4",
            "fragmented_moov.mp4", "fragmented_tfdt_audio.mp4", "fragmented_tfdt_video.mp4"]
    good = [f for f in good if os.path.exists(os.path.join(MEDIA, f))] + sorted(f for f in os.listdir(MEDIA) if f.startswith("cam_") and "_cap" not in f)  # make_camera.py
    ranges = [("0", "3.2"), ("2.5", "7.3"), ("4.97", "5.6"), ("7.01", "11.9"), ("0.5", "0.53"), ("9.3", "60")]
    p = lambda f: os.path.join(MEDIA, f)
    for f in good:
        for a, b in ranges:
            for extra in ([], ["--exact"]):
                jobs.append((f"{f} {a}-{b} {' '.join(extra)}", [p(f), "--in", a, "--out", b] + extra, (0, 1)) + ((1,) if f.startswith("fragmented") else ()))
        jobs.append((f"{f} sin metadatos", [p(f), "--in", "3", "--out", "6", "--strip-metadata"], (0, 1)))
        # Quitar el medio: dos y tres segmentos.
        closed = f != "h264_open.mp4" and f != "long_gop.mp4"
        for extra in ([], ["--exact"]):
            jobs.append((f"{f} medio {' '.join(extra)}", [p(f), "--in", "0.4", "--out", "3.1", "--in", "6.6", "--out", "9.2"] + extra, (0, 1) if closed else (0, 1, 2)))
            jobs.append((f"{f} tres {' '.join(extra)}", [p(f), "--in", "0", "--out", "1.55", "--in", "4.3", "--out", "6.03", "--in", "8.5", "--out", "11"] + extra, (0, 1) if closed else (0, 1, 2)))
        if closed:
            jobs.append((f"{f} unido consigo", [p(f), p(f)], (0, 1)))
    # same_b empieza con una parte oculta por su propia edición: se conserva oculta, lo que
    # exige dos ediciones, y FFmpeg desplaza la segunda. Desde un fotograma visible, no.
    jobs.append(("unir escalas distintas", [p("same_a.mp4"), p("same_b.mp4"), "--in", "1.5", "--out", "5.5"], (0, 1)))
    jobs.append(("unir con cortes", [p("same_a.mp4"), "--in", "1", "--out", "3.3", p("same_b.mp4"), "--in", "2.2", "--out", "5"], (0, 1)))
    for f in ("clip.mkv",):
        jobs.append((f"{f} se rechaza", [p(f), "--in", "1", "--out", "2"], (2,)))
    jobs.append(("unir tamaños distintos se rechaza", [p("h264_b.mp4"), p("other_size.mp4")], (2,)))
    jobs.append(("orientación distinta se rechaza", [p("h264_b.mp4"), p("rot90.mp4")], (2,)))
    # Sin una clave empalmable dentro del hueco no se puede quitar: antes se repetía el comienzo.
    jobs.append(("h264_b.mp4 hueco corto se rechaza", [p("h264_b.mp4"), "--in", "0", "--out", "0.5", "--in", "1.0"], (2,)))
    jobs.append(("long_gop.mp4 hueco sin clave se rechaza", [p("long_gop.mp4"), "--in", "0", "--out", "2", "--in", "6"], (2,)))
    jobs.append(("h264_open.mp4 hueco sin clave limpia se rechaza", [p("h264_open.mp4"), "--in", "0", "--out", "2", "--in", "6"], (2,)))
    # La clave del tercer tramo cambia de tipo al empalmar; el primero, que la contiene, no.
    jobs.append(("hevc_open.mp4 tramos desordenados", [p("hevc_open.mp4"), "--in", "0", "--out", "6", "--in", "10", "--out", "11", "--in", "3.2", "--out", "5"], (0, 1)))
    jobs.append(("hevc_open.mp4 dos veces desde la misma clave", [p("hevc_open.mp4"), "--in", "5", "--out", "6", "--in", "5", "--out", "7"], (0, 1)))
    jobs.append(("audio_corto.mp4 exacto tras el audio", [p("audio_corto.mp4"), "--in", "7", "--exact"], (0, 1), 0))
    jobs.append(("audio_corto.mp4 parte sin audio", [p("audio_corto.mp4"), "--in", "7"], (0, 1)))
    jobs.append(("audio_largo.mp4 avisa lo que sobra", [p("audio_largo.mp4")], (1,)))
    jobs.append(("subs.mp4 sin metadatos avisa los subtítulos", [p("subs.mp4"), "--strip-metadata"], (1,)))
    for extra in ([], ["--exact"]):
        jobs.append((f"fragmented_cut.mp4 avisa que falta el final {' '.join(extra)}", [p("fragmented_cut.mp4")] + extra, (1,), 1))
        jobs.append((f"fragmented_cut.mp4 una parte {' '.join(extra)}", [p("fragmented_cut.mp4"), "--in", "2.5", "--out", "7.3"] + extra, (1,), 1))
    jobs.append(("rango vacío se rechaza", [p("h264_b.mp4"), "--in", "50", "--out", "60"], (2,)))
    jobs = [j for j in jobs if ONLY in j[0]]
    # Repartir por video, para que cada proceso aproveche su caché.
    names = sorted({j[0].split()[0] for j in jobs})
    jobs = [j for j in jobs if names.index(j[0].split()[0]) % PARTS == PART - 1]
    fails, worst = 0, 0.0
    with ThreadPoolExecutor(12 if PARTS == 1 else 5) as ex:
        for name, bad, w in ex.map(lambda j: check(*j), jobs):
            worst = max(worst, w)
            if bad:
                fails += 1
                print("FALLA", name, "|", "; ".join(bad))
    print(f"{len(jobs) - fails}/{len(jobs)} bien; peor desfase de audio {worst:.3f} ms")
    print("CUTS_OK" if not fails else "CUTS_FAIL")
    return fails != 0


sys.exit(main())
