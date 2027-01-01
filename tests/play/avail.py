"""Prints the games whose files are installed here. Usage: avail.py game..."""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools'))
import paths

def find(base, rel):
    p = base
    for part in rel.replace('\\', '/').split('/'):
        if not part: continue
        q = os.path.join(p, part)
        if not os.path.exists(q):
            try: m = [n for n in os.listdir(p) if n.lower() == part.lower()]
            except OSError: return False
            if not m: return False
            q = os.path.join(p, m[0])
        p = q
    return True

data = os.path.join(paths.ROOT, 'data'); discs = paths.discs()
for g in sys.argv[1:]:
    c = {}
    try:
        for l in paths.game_text(g).splitlines():
            k, _, v = l.strip().partition('=')
            c[k] = v
    except OSError: continue
    if c.get('dos') == '1': ok = os.path.isdir(os.path.join(data, c.get('dosroot', ''))) and bool(c.get('dosroot'))
    else:
        exe, disc = c.get('exe', ''), c.get('disc', '')
        ok = os.path.isdir(data) and (not disc or bool(paths.find_image(os.path.join(discs, disc))))
        if ok and exe[:2].upper() in ('C:', 'D:'): ok = find(os.path.join(data, exe[0].upper()), exe[2:])
    if ok: print(g)
