#!/bin/bash
# Copy games to the w98 app on the iPad.
#   ios/sync.sh [-n] [-f] [game...]
# Default: every game with status=playable, DOS games included. Files already on the device are skipped.
#   -n  dry run    -f  copy everything again
# W98_DEVICE=<udid> picks the device, W98_SIM=<udid> targets a simulator, W98_DISCS overrides the disc folder (<root>/discs).
set -e
cd "$(dirname "$0")/.."
. ios/env.sh
case " $* " in *" -h "*|*" --help "*) ;; *) [ -n "$W98_SIM" ] || w98_need_device;; esac
exec python3 -B - "$@" <<'PY'
import json, os, re, shutil, subprocess, sys, tempfile, time, unicodedata, atexit

sys.path.insert(0, "tools")
import paths
DEV = os.environ.get("W98_DEVICE", "")
SIM = os.environ.get("W98_SIM")
APP = os.environ["W98_BUNDLE_ID"]
DISCS = paths.discs()
DOM = ["--device", DEV, "--domain-type", "appDataContainer", "--domain-identifier", APP]

args = sys.argv[1:]
dry, force = "-n" in args, "-f" in args
want = [a for a in args if not a.startswith("-")]
if "-h" in args or "--help" in args:
    print(open("ios/sync.sh").read().split("set -e")[0]); sys.exit(0)

def die(m): print("sync: " + m, file=sys.stderr); sys.exit(1)
def mb(n): return f"{n / 1e6:,.0f} MB" if n >= 1e6 else f"{n / 1e3:,.0f} KB"
def norm(p): return unicodedata.normalize("NFC", p)

def ini(g):
    d = {}
    for l in paths.game_text(g).splitlines():
        l = l.rstrip("\r\n ")
        if l and l[0] != "#" and "=" in l:
            k, v = l.split("=", 1); d[k] = v
    return d

def ci(base, rel):
    """Resolve rel under base ignoring case; returns the real relative path or None."""
    out = []
    for part in os.path.normpath(rel).split("/"):
        d = os.path.join(base, *out)
        try: names = os.listdir(d)
        except OSError: return None
        m = part if part in names else next((n for n in names if n.lower() == part.lower()), None)
        if m is None: return None
        out.append(m)
    return "/".join(out)

def disc_files(disc, DISCS=DISCS):
    rel = ci(DISCS, disc) or die(f"disc not found: {DISCS}/{disc}")
    d, name = os.path.split(rel)
    ext = os.path.splitext(name)[1].lower()
    files = []
    if ext == ".cue":
        for l in open(os.path.join(DISCS, rel), encoding="latin-1"):
            m = re.match(r'\s*FILE\s+(?:"(.+)"|(\S+))', l, re.I)
            if m:
                f = (m.group(1) or m.group(2)).replace("\\", "/")
                r = ci(DISCS, os.path.join(d, f)) or die(f"{rel}: missing {f}")
                if r not in files: files.append(r)
    elif ext == ".mds":
        files.append(ci(DISCS, rel[:-4] + ".mdf") or die(f"{rel}: missing .mdf"))
    elif ext == ".ccd":
        files += [r for r in (ci(DISCS, rel[:-4] + e) for e in (".img", ".sub")) if r]
    return files + [rel]  # descriptor last, so the app sees the game only once it is complete

def tree(src):
    if os.path.isfile(src): return {"": os.path.getsize(src)}
    out = {}
    for r, _, fs in os.walk(src):
        for f in fs:
            if f == ".DS_Store": continue
            p = os.path.join(r, f)
            out[norm(os.path.relpath(p, src))] = os.path.getsize(p)
    return out

# ---- plan ----
allg = sorted(f[:-4] for f in os.listdir("games") if f.endswith(".ini"))
for g in want:
    if g not in allg: die(f"unknown game '{g}'. Known: {' '.join(allg)}")
games = want or [g for g in allg if ini(g).get("status") == "playable"]
if not games: die("no games to sync")

items = []  # (src, dst, always-compare-content)
def add(src, dst, check=False):
    if os.path.exists(src) and all(i[1] != dst for i in items): items.append((src, dst, check))
add("data/registry.tsv", "data/registry.tsv", True)
add("data/models", "data/models", True)
add("data/C", "data/C")
for g in games:
    c = ini(g)
    if c.get("dos") == "1":
        # DOS games keep their layout under data/; the disc usually sits inside the game folder.
        for k in ("dosroot", "doscd"):
            v = c.get(k, "")
            if not v: continue
            if v.startswith("/"): die(f"{g}: {k} must be relative to data/")
            r = ci("data", v)
            if k == "doscd":
                i = paths.find_image("data/" + (r or v))
                if i: r = os.path.relpath(i, "data")
            r = r or die(f"{g}: data/{v} not found")
            if k == "doscd" and os.path.isfile("data/" + r):
                root = ci("data", c.get("dosroot", ".")) or ""
                for f in disc_files(r, "data"):
                    if not (root and f.startswith(root + "/")): add("data/" + f, "data/" + f, f.lower().endswith((".cue", ".mds")))
            else: add("data/" + r, "data/" + r)
        continue
    for k in ("exe", "alt"):
        p = c.get(k, "").replace("\\", "/").split("/")
        if len(p) > 2 and p[0].upper() == "D:":
            r = ci("data", "D/" + p[1]) or die(f"{g}: data/D/{p[1]} not found")
            add("data/" + r, "data/" + r)
    if c.get("disc"):
        i = paths.find_image(os.path.join(DISCS, c["disc"]))
        for f in disc_files(os.path.relpath(i, DISCS) if i else c["disc"]):
            add(os.path.join(DISCS, f), "discs/" + f, f.lower().endswith((".cue", ".mds")))

# ---- device access ----
tmp = tempfile.mkdtemp(prefix="w98sync"); atexit.register(shutil.rmtree, tmp, True)
def ctl(*a):
    r = subprocess.run(["xcrun", "devicectl", "device", *a, *DOM], capture_output=True, text=True)
    return r.returncode, (r.stdout + r.stderr).strip()

remote = {}  # path under Documents -> size
if SIM:
    r = subprocess.run(["xcrun", "simctl", "get_app_container", SIM, APP, "data"], capture_output=True, text=True)
    if r.returncode: die("w98 is not installed on that simulator")
    root = os.path.join(r.stdout.strip(), "Documents")
    remote = tree(root) if os.path.isdir(root) else {}
else:
    j = os.path.join(tmp, "ls.json")
    for attempt in range(3):
        rc, out = ctl("info", "files", "--subdirectory", "Documents", "--json-output", j)
        if rc == 0: break
        time.sleep(3)
    if rc: die("cannot read the app container (is w98 installed and the iPad unlocked?)\n" + out)
    for f in json.load(open(j)).get("result", {}).get("files", []):
        if f.get("resources", {}).get("isDirectory"): continue
        p = f.get("relativePath") or f.get("name")
        remote[norm(p.removeprefix("Documents/"))] = f.get("metadata", {}).get("size", -1)

def fetch(dst):
    if SIM: return open(os.path.join(root, dst), "rb").read()
    o = os.path.join(tmp, "f")
    if os.path.exists(o): os.remove(o)
    rc, _ = ctl("copy", "from", "--source", "Documents/" + dst, "--destination", o)
    return open(o, "rb").read() if rc == 0 and os.path.exists(o) else None

def send(src, dst):
    if SIM:
        t = os.path.join(root, dst)
        os.makedirs(os.path.dirname(t), exist_ok=True)
        if os.path.isdir(src):
            os.makedirs(t, exist_ok=True); subprocess.run(["cp", "-cR", src + "/.", t], check=True)
        else: subprocess.run(["cp", "-cf", src, t], check=True)
        return
    for attempt in range(3):
        rc, out = ctl("copy", "to", "--source", src, "--destination", "Documents/" + dst)
        if rc == 0: return
        print(f"  retrying after error: {out.splitlines()[0] if out else rc}", file=sys.stderr); time.sleep(5)
    die(f"copy failed: {src}\n{out}")

todo, skipped = [], 0
for src, dst, check in items:
    local = tree(src)
    key = lambda f: norm(dst + ("/" + f if f else ""))
    missing = [f for f, n in local.items() if force or remote.get(key(f)) != n]
    if check and not missing:
        missing = [f for f in local if fetch(key(f)) != open(os.path.join(src, f) if f else src, "rb").read()]
    if not missing: skipped += 1; continue
    size = sum(local[f] for f in missing)
    if os.path.isdir(src) and len(missing) <= 8 and len(missing) < len(local):
        todo += [(os.path.join(src, f), dst + "/" + f, local[f]) for f in missing]
    else: todo.append((src, dst, size))

print(f"games: {' '.join(games)}")
print(f"{skipped} item(s) already on the device, {len(todo)} to copy ({mb(sum(t[2] for t in todo))})")
for i, (src, dst, n) in enumerate(todo, 1):
    print(f"[{i}/{len(todo)}] {dst} ({mb(n)})", flush=True)
    if not dry: send(src, dst)
print("dry run" if dry else "done")
PY
