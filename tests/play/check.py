#!/usr/bin/env python3
"""Judges play-test runs: did the script finish, does the last screen look like gameplay, was there sound.

  check.py run <outdir> <game> [exitcode]     one line: status, game, fps, mips, secs, diff, audio, note (tab separated)
  check.py ref <game> <png>...                write tests/play/ref/<game>.sig from good screenshots
  check.py add <game> <png>...                add more samples to an existing signature
  check.py reject <game> <png>...             add screens that must fail (menus), useful when gameplay varies a lot
  check.py summary <outdir> [title]           write summary.md and sheet.jpg from <outdir>/*.res
  check.py timeout <game> [scale]             per-game timeout in seconds

A signature holds a few 16x12 thumbnails and a coarse colour histogram per sample. The distance mixes
layout and colour so that camera motion and animation pass while menus and other scenes fail.
Options in a .sig file: limit=N (maximum distance), minfps=N, audio=0 (skip the sound check).
"""
import math, os, re, shutil, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REF = os.path.join(HERE, "ref")
GW, GH = 16, 12
LIMIT = 40.0          # default maximum distance
SILENT = -60.0        # dBFS of the loudest quarter second


def load(png):
    """64x48 RGB pixels of an image."""
    with tempfile.TemporaryDirectory() as t:
        b = os.path.join(t, "s.bmp")
        subprocess.run(["sips", "-s", "format", "bmp", "-z", "48", "64", png, "--out", b], capture_output=True)
        if not os.path.exists(b):
            return None
        d = open(b, "rb").read()
    off, = struct.unpack_from("<I", d, 10)
    w, h, _, bpp = struct.unpack_from("<iiHH", d, 18)
    n = bpp // 8
    stride = (w * n + 3) & ~3
    rows = []
    for y in range(abs(h)):
        r = d[off + y * stride: off + y * stride + w * n]
        rows.append([(r[i + 2], r[i + 1], r[i]) for i in range(0, w * n, n)])
    if h > 0:
        rows.reverse()
    return rows


def signature(rows):
    grid = []
    for gy in range(GH):
        for gx in range(GW):
            c = [rows[y][x] for y in range(gy * 4, gy * 4 + 4) for x in range(gx * 4, gx * 4 + 4)]
            grid += [sum(p[i] for p in c) // 16 for i in range(3)]
    hist = [0] * 64
    for r in rows:
        for p in r:
            hist[(p[0] >> 6) << 4 | (p[1] >> 6) << 2 | p[2] >> 6] += 1
    tot = sum(hist)
    return grid, [min(255, round(v * 255 * 2 / tot)) for v in hist]


def blank(rows):
    v = [max(p) for r in rows for p in r]
    if sum(x > 40 for x in v) < len(v) * 0.01:
        return "black screen"
    m = sum(v) / len(v)
    if math.sqrt(sum((x - m) ** 2 for x in v) / len(v)) < 3:
        return "blank screen"
    return ""


def distance(a, b):
    ga, ha = a
    gb, hb = b
    cells = sorted(sum(abs(ga[i + k] - gb[i + k]) for k in range(3)) / 3 for i in range(0, len(ga), 3))
    # Ignore the most different fifth of the cells: sprites, HUD flashes, a passing car.
    keep = cells[: len(cells) * 4 // 5]
    lay = sum(keep) / len(keep)
    # Row profile survives horizontal camera motion.
    def prof(g):
        return [sum(g[(y * GW + x) * 3 + k] for x in range(GW)) / GW for y in range(GH) for k in range(3)]
    row = sum(abs(p - q) for p, q in zip(prof(ga), prof(gb))) / (GH * 3)
    ta, tb = sum(ha) or 1, sum(hb) or 1
    col = sum(abs(p / ta - q / tb) for p, q in zip(ha, hb)) * 50
    return 0.35 * lay + 0.35 * row + 0.3 * col


def read_ref(g):
    f = os.path.join(REF, g + ".sig")
    opt, samples, rej = {}, [], []
    if not os.path.exists(f):
        return opt, samples, rej
    for l in open(f):
        l = l.strip()
        if not l or l.startswith("#"):
            continue
        k, _, v = l.partition("=")
        if k in ("sample", "reject"):
            a, b = v.split()
            (samples if k == "sample" else rej).append((list(bytes.fromhex(a)), list(bytes.fromhex(b))))
        else:
            opt[k] = v
    return opt, samples, rej


def write_ref(g, opt, samples, rej):
    os.makedirs(REF, exist_ok=True)
    with open(os.path.join(REF, g + ".sig"), "w") as f:
        f.write("# 16x12 RGB thumbnail and 4x4x4 colour histogram per sample; see tests/play/check.py\n")
        for k, v in opt.items():
            f.write(f"{k}={v}\n")
        for k, l in (("sample", samples), ("reject", rej)):
            for a, b in l:
                f.write(f"{k}={bytes(a).hex()} {bytes(b).hex()}\n")


def judge(out, g, code=0):
    lf, png = os.path.join(out, g + ".log"), os.path.join(out, g + ".png")
    log = open(lf, errors="replace").read() if os.path.exists(lf) else ""
    opt, samples, rej = read_ref(g)
    fps = re.findall(r"\] fps ([\d.]+), (\d+) MIPS", log)
    secs = re.findall(r"\] exit (-?\d+) after ([\d.]+)s", log)
    aud = re.findall(r"\] audio rms (-?[\d.]+) dB peak (-?[\d.]+) dB", log)
    bad, info, diff = [], [], ""
    m = re.search(r"FATAL.*", log)
    if m:
        bad.append(m[0][:100])
    elif code:
        bad.append(f"exit {code}")
    if not log:
        bad.append("no log")
    for m in re.finditer(r"\] ((?:waitf|repeat).*): (timed out|bad command)", log):
        bad.append(f"{m[1]}: {m[2]}")
        break
    m = re.search(r"\] (unknown (?:command|key).*)", log)
    if m:
        bad.append(m[1])
    if re.search(r"\] timeout after", log):
        bad.append("run timed out")
    if len(fps) < 2 and not bad:
        bad.append("script did not finish")
    if os.path.exists(png) and os.path.getsize(png):
        rows = load(png)
        if rows is None:
            bad.append("unreadable screenshot")
        else:
            b = blank(rows)
            if b:
                bad.append(b)
            if samples:
                s = signature(rows)
                d = min(distance(s, r) for r in samples)
                diff = f"{d:.0f}"
                lim = float(opt.get("limit", LIMIT))
                if b:
                    pass
                elif d > lim:
                    bad.append(f"wrong screen ({d:.0f} > {lim:.0f})")
                elif any(distance(s, r) <= d for r in rej):
                    bad.append("wrong screen (looks like a menu)")
            else:
                info.append("no reference")
    elif not bad:
        bad.append("no screenshot")
    if len(fps) >= 2 and float(fps[-1][0]) < float(opt.get("minfps", 1)):
        bad.append("no frames")
    if aud and opt.get("audio", "1") != "0" and float(aud[-1][0]) < SILENT:
        bad.append("silent audio")
    return ["FAIL" if bad else "ok", g, fps[-1][0] if len(fps) >= 2 else "-", fps[-1][1] if len(fps) >= 2 else "-",
            secs[-1][1] if secs else "-", diff or "-", aud[-1][0] if aud else "-", "; ".join(bad + info)]


def timeout(g, scale=1.0):
    """Fixed waits plus room for the conditional ones, with headroom."""
    t, cond = 0.0, []
    for l in open(os.path.join(HERE, g + ".txt")):
        m = re.match(r"#\s*timeout=(\d+)", l)
        if m:
            return int(int(m[1]) * scale)
        if l.strip().startswith("#"):
            continue
        for c in l.split(";"):
            w = c.split()
            if not w:
                continue
            if w[0] == "wait" and len(w) > 1:
                t += float(w[1])
            elif w[0] == "waitfile":
                cond.append(float(w[2]) if len(w) > 2 else 60)
            elif w[0] in ("waitfor", "repeat"):
                m = re.search(r"timeout=([\d.]+)", c)
                cond.append(float(m[1]) if m else 60)
            elif w[0] == "type" and len(w) > 1:
                t += 0.14 * len(w[1])
            elif w[0] in ("key", "click", "rclick"):
                t += 0.3 + (float(w[2]) / 1000 if w[0] == "key" and len(w) > 2 else 0)
    if cond:
        t += max(cond) + 8 * len(cond)
    return int(max(90, min(t * 1.3 + 30, 600)) * scale)


def sheet(out, res):
    tiles = [(r, os.path.join(out, r[1] + ".png")) for r in res]
    tiles = [(r, p) for r, p in tiles if os.path.exists(p)]
    if not tiles:
        return False
    dst = os.path.join(out, "sheet.jpg")
    cols = min(6, max(1, math.ceil(math.sqrt(len(tiles) * 1.3))))
    if shutil.which("magick"):
        a = ["magick", "montage", "-font", "/System/Library/Fonts/Supplemental/Arial.ttf", "-pointsize", "13",
             "-background", "#1c1c1c", "-fill", "white"]
        for r, p in tiles:
            lab = f"{r[1]}  {r[2]} fps" if r[0] == "ok" else f"FAIL {r[1]}"
            a += ["-label", lab, p]
        subprocess.run(a + ["-tile", f"{cols}x", "-geometry", "256x192+3+3", "-quality", "85", dst], capture_output=True)
    elif shutil.which("ffmpeg"):
        a, f, lay = ["ffmpeg", "-loglevel", "error", "-y"], "", []
        for i, (r, p) in enumerate(tiles):
            a += ["-i", p]
            f += f"[{i}]scale=256:192,setsar=1[v{i}];"
            lay.append(f"{i % cols * 256}_{i // cols * 192}")
        if len(tiles) > 1:
            f += "".join(f"[v{i}]" for i in range(len(tiles))) + f"xstack=inputs={len(tiles)}:layout={'|'.join(lay)}"
        else:
            f = f[:-5]
        subprocess.run(a + ["-filter_complex", f, "-frames:v", "1", dst], capture_output=True)
    return os.path.exists(dst)


def summary(out, title=""):
    order = os.path.join(out, "order")
    names = open(order).read().split() if os.path.exists(order) else sorted(f[:-4] for f in os.listdir(out) if f.endswith(".res"))
    res = []
    for g in names:
        f = os.path.join(out, g + ".res")
        if os.path.exists(f):
            res.append((open(f).read().rstrip("\n").split("\t") + [""])[:8])
    ok = sum(r[0] == "ok" for r in res)
    L = [f"# Play tests{': ' + title if title else ''}", "", f"**{ok}/{len(res)} passed**", "",
         "| | Game | fps | MIPS | Time (s) | Diff | Audio (dB) | Notes |", "|---|---|--:|--:|--:|--:|--:|---|"]
    for r in res:
        L.append(f"| {'✅' if r[0] == 'ok' else '❌'} | {r[1]} | {r[2]} | {r[3]} | {r[4]} | {r[5]} | {r[6]} | {r[7].replace('|', '/')} |")
    if sheet(out, res):
        L += ["", "![contact sheet](sheet.jpg)"]
    open(os.path.join(out, "summary.md"), "w").write("\n".join(L) + "\n")
    print(f"{ok}/{len(res)} passed, see {os.path.join(out, 'summary.md')}")
    return 0 if ok == len(res) and res else 1


def main(a):
    if len(a) >= 3 and a[0] == "run":
        r = judge(a[1], a[2], int(a[3]) if len(a) > 3 else 0)
        open(os.path.join(a[1], a[2] + ".res"), "w").write("\t".join(r) + "\n")
        print(f"{r[0]} {r[1]}: fps {r[2]}, {r[3]} MIPS {r[7]}".rstrip())
        return 0 if r[0] == "ok" else 1
    if len(a) >= 3 and a[0] in ("ref", "add", "reject"):
        opt, samples, rej = read_ref(a[1])
        if a[0] == "ref":
            samples = []
        for p in a[2:]:
            rows = load(p)
            if rows is None:
                sys.exit(f"cannot read {p}")
            (rej if a[0] == "reject" else samples).append(signature(rows))
        write_ref(a[1], opt, samples, rej)
        return 0
    if len(a) >= 2 and a[0] == "summary":
        return summary(a[1], " ".join(a[2:]))
    if len(a) >= 2 and a[0] == "timeout":
        print(timeout(a[1], float(a[2]) if len(a) > 2 else 1.0))
        return 0
    sys.exit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
