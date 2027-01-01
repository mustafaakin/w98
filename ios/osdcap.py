#!/usr/bin/env python3
"""Capture full-screen simulator shots (game + overlay) in a menu and in gameplay.
Usage: ios/osdcap.py <outdir> <sim,sim,...> [game | <game>.<tag>.txt ...]
A custom script marks its own captures with "shot cap-<name>". TRAY=g1,g2 also captures the open tray."""
import os, re, subprocess, sys, threading, time, queue, shutil

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = subprocess.run(["bash", "-c", '. "$0/ios/env.sh"; echo "$W98_BUNDLE_ID"', ROOT], capture_output=True, text=True).stdout.strip()
# Index of the command before which the menu shot is taken; default: before the first non-Esc input.
MENU = {"nfs2": None, "roadrash": "repeat enter", "animaniacs": "move", "camelot": "repeat click 520", "daytona": "repeat enter until file arcade", "segarally": "repeat enter until file aselect", "tarzan": "repeat key enter", "bugs": "repeat key enter 250 until file savedata", "rally": 7, "mcm": "move 445", "motoracer": 7, "revolt": 3, "airfix": "type pilot", "caesar3": "click 320 110", "hercules": "repeat key enter", "worms": "repeat click 212", "fifa98": "repeat click 120", "wc98": "repeat click 310", "18wheels": "rmove", "claw": "key enter", "chicken": "key space"}

def cmds(g):
    out = []
    for l in open(g if g.endswith(".txt") else f"{ROOT}/tests/play/{g}.txt"):
        if l.strip().startswith("#"): continue
        out += [c.strip() for c in l.split(";") if c.strip()]
    return out

def menu_at(g, c):
    m = MENU.get(g)
    if isinstance(m, int): return m
    if m and any(x.startswith(m) for x in c): return next(i for i, x in enumerate(c) if x.startswith(m))
    for i, x in enumerate(c):
        if not x.startswith(("wait", "key esc", "repeat esc", "repeat key esc")): return i
    return 1

def script(g):
    c = cmds(g)
    if g.endswith(".txt"): return ";".join(c + ["wait 1", "quit"])  # custom script with its own cap- shots
    m = menu_at(g, c); out = []
    for i, x in enumerate(c):
        if i == m: out.append(f"shot cap-{g}-menu")
        if x.startswith("shot "):
            out.append(f"shot cap-{g}-play")
            if g in os.environ.get("TRAY", "").split(","): out.append(f"shot cap-{g}-tray")
        else: out.append(x)
    return ";".join(out + ["wait 1", "quit"])

def run(*a, **k): return subprocess.run(a, capture_output=True, text=True, **k)

def worker(sim, out, q):
    d = run("xcrun", "simctl", "get_app_container", sim, APP, "data").stdout.strip() + "/Documents"
    b = d + "/logs/bench"; os.makedirs(b, exist_ok=True)
    run("xcrun", "devicectl", "device", "orientation", "set", "--device", sim, "landscapeLeft")
    while True:
        try: g = q.get_nowait()
        except queue.Empty: return
        for f in os.listdir(b): os.remove(os.path.join(b, f))
        env = dict(os.environ, SIMCTL_CHILD_W98_GAME=os.path.basename(g).split(".")[0], SIMCTL_CHILD_W98_SCRIPT=script(g), SIMCTL_CHILD_W98_MUTE="1",
                   SIMCTL_CHILD_W98_FRESH="1", SIMCTL_CHILD_W98_EXIT="1", SIMCTL_CHILD_W98_CAPTURE="1",
                   SIMCTL_CHILD_W98_ARGS="--timeout 300 " + os.environ.get("W98_ARGS", ""))
        p = subprocess.Popen(["xcrun", "simctl", "launch", "--terminate-running-process", "--console-pty", sim, APP],
                             env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        got, end = [], time.time() + 360
        while p.poll() is None and time.time() < end:
            r = b + "/ready"
            if os.path.exists(r):
                n = open(r).read().strip(); f = f"{out}/{n}.png"
                run("xcrun", "simctl", "io", sim, "screenshot", f)
                info = run("sips", "-g", "pixelWidth", "-g", "pixelHeight", f).stdout
                w, h = map(int, re.findall(r": (\d+)", info))
                if h > w: run("sips", "-r", os.environ.get("ROT", "270"), f)
                run("sips", "-Z", "1180", f)
                got.append(n); os.remove(r)
            time.sleep(0.2)
        if p.poll() is None:
            run("xcrun", "simctl", "terminate", sim, APP); p.kill()
        gid = os.path.basename(g).split(".")[0]
        if os.path.exists(f"{d}/logs/{gid}.log"): shutil.copy(f"{d}/logs/{gid}.log", f"{out}/{os.path.basename(g).replace('.txt', '')}.log")
        print(g, " ".join(got) or "FAILED", flush=True)

out, sims = os.path.abspath(sys.argv[1]), sys.argv[2].split(",")
os.makedirs(out, exist_ok=True)
games = sys.argv[3:] or sorted(f[:-4] for f in os.listdir(f"{ROOT}/tests/play") if f.endswith(".txt"))
q = queue.Queue()
for g in games: q.put(g)
ts = [threading.Thread(target=worker, args=(s, out, q)) for s in sims]
for t in ts: t.start()
for t in ts: t.join()
