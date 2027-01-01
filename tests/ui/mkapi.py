# Generates prototypes and .def files for the imports listed in test.c.
import re,sys,os
out=sys.argv[1]; here=os.path.dirname(os.path.abspath(__file__))
spec={'IsCharAlphaA':('user32','stdcall',1),'VkKeyScanA':('user32','stdcall',1)}  # not in apispec.inc
dlls=('user32','gdi32','kernel32','comctl32')
rows=[m for l in open(f'{here}/../../src/apispec.inc') if (m:=re.match(r'\{"(\w+)\.dll","(\w+)",\d+,(-?\d+)\}',l))]
for d in dlls:
    for m in rows:
        if m[1]==d: spec.setdefault(m[2],(d,'varargs' if m[3]=='-1' else 'stdcall',int(m[3])))
src=open(f'{here}/test.c').read()
h=[]; defs={}
for n in sorted(set(re.findall(r'\b([A-Za-z_]\w*)\s*\(',src))):
    if n not in spec: continue
    d,cc,c=spec[n]
    if cc=='varargs': h.append(f'__declspec(dllimport) int __cdecl {n}(int, int, ...);'); defs.setdefault(d,[]).append(n)
    else:
        h.append(f'__declspec(dllimport) int __stdcall {n}({",".join(["int"]*c) or "void"});'); defs.setdefault(d,[]).append(f'_{n}@{c*4}')
open(f'{out}/api.h','w').write('\n'.join(h)+'\n')
for d,v in defs.items(): open(f'{out}/{d}.def','w').write(f'LIBRARY {d}.dll\nEXPORTS\n'+'\n'.join(v)+'\n')
