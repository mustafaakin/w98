"""Per-machine settings shared by the tools. Mirrors src/games.cpp.

Each setting comes from the environment, then from the untracked <root>/w98.local (KEY=VALUE lines).
"""
import os

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))


def local(key, default=''):
    v = os.environ.get(key)
    if v:
        return v
    try:
        for line in open(os.path.join(ROOT, 'w98.local'), encoding='utf-8'):
            line = line.rstrip('\r\n ')
            if line.startswith(key + '='):
                v = line[len(key) + 1:]
                if len(v) > 1 and v[0] in '"\'' and v[-1] == v[0]:
                    v = v[1:-1]
    except OSError:
        pass
    return v or default


def discs():
    v = local('W98_DISCS')
    if not v:
        return os.path.join(ROOT, 'discs')
    v = os.path.expanduser(v)
    return v if os.path.isabs(v) or os.environ.get('W98_DISCS') else os.path.join(ROOT, v)


# ---------------------------------------------------------------- game catalog
# data/local/<id>.ini (untracked) holds per-machine settings merged over games/<id>.ini.
GAMES = os.path.join(ROOT, 'games')
LOCAL = os.path.join(ROOT, 'data', 'local')


def game_text(gid):
    text = open(os.path.join(GAMES, gid + '.ini'), encoding='utf-8', errors='replace').read()
    loc = os.path.join(LOCAL, gid + '.ini')
    if os.path.isfile(loc):
        text += '\n' + open(loc, encoding='utf-8', errors='replace').read()
    return text


def find_image(base):
    """<base>.cue, <base>.iso, ... or the first image inside the folder <base>. Mirrors src/games.cpp."""
    exts = ('.cue', '.mds', '.iso', '.bin', '.img')
    if os.path.isfile(base):
        return base
    inside = os.path.isdir(base)
    d, stem = (base, None) if inside else os.path.split(base)
    try:
        names = sorted(n for n in os.listdir(d or '.') if not n.startswith('.'))
    except OSError:
        return None
    for x in exts:
        for n in names:
            s, e = os.path.splitext(n)
            if e.lower() == x and (inside or s == stem):
                return os.path.join(d, n)
    return None


def export(out):
    """Write the merged catalog to a folder."""
    os.makedirs(out, exist_ok=True)
    keep = set()
    for n in sorted(os.listdir(GAMES)):
        if not n.endswith('.ini'):
            continue
        keep.add(n)
        text, p = game_text(n[:-4]), os.path.join(out, n)
        # Spell out conventional disc names for readers that only take exact paths.
        for k, base in (('disc', discs()), ('doscd', os.path.join(ROOT, 'data'))):
            v = [l[len(k) + 1:] for l in text.splitlines() if l.startswith(k + '=')]
            if v and v[-1] and not os.path.isabs(v[-1]):
                i = find_image(os.path.join(base, v[-1]))
                if i and os.path.relpath(i, base) != v[-1]:
                    text += f'\n{k}={os.path.relpath(i, base)}\n'
        if not os.path.isfile(p) or open(p, encoding='utf-8', errors='replace').read() != text:
            open(p, 'w', encoding='utf-8').write(text)
    for n in os.listdir(out):
        if n not in keep:
            os.remove(os.path.join(out, n))


if __name__ == '__main__':
    import sys
    if len(sys.argv) == 3 and sys.argv[1] == 'export':
        export(sys.argv[2])
    else:
        sys.exit('usage: tools/paths.py export <dir>')
