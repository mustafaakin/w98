"""List the DLLs a PE executable imports. Usage: tools/pe.py [-v] file.exe ...  (-v lists every function)"""
import struct,sys
def pe(p):
    d=open(p,'rb').read()
    o=struct.unpack_from('<I',d,0x3c)[0]
    if d[o:o+4]!=b'PE\0\0': return {'fmt':d[o:o+2].decode('latin1')}
    ns=struct.unpack_from('<H',d,o+6)[0]; osz=struct.unpack_from('<H',d,o+20)[0]
    oh=o+24; ep=struct.unpack_from('<I',d,oh+16)[0]; base=struct.unpack_from('<I',d,oh+28)[0]
    secs=[]
    for i in range(ns):
        s=oh+osz+40*i
        n=d[s:s+8].rstrip(b'\0').decode('latin1'); vs,va,rs,rp=struct.unpack_from('<IIII',d,s+8)
        secs.append((n,va,vs,rp,rs))
    def r2o(r):
        for n,va,vs,rp,rs in secs:
            if va<=r<va+max(vs,rs): return r-va+rp
        return r
    def cs(r):
        a=r2o(r); return d[a:d.index(b'\0',a)].decode('latin1')
    imp={}
    ir=struct.unpack_from('<I',d,oh+104)[0]
    if ir:
        a=r2o(ir)
        while True:
            oft,_,_,nm,ft=struct.unpack_from('<IIIII',d,a)
            if not nm: break
            dll=cs(nm).lower(); t=r2o(oft or ft); l=[]
            while True:
                v=struct.unpack_from('<I',d,t)[0]
                if not v: break
                l.append('#%d'%(v&0xffff) if v>>31 else cs(v+2)); t+=4
            imp[dll]=l; a+=20
    return {'fmt':'PE','base':base,'ep':ep,'secs':[s[0] for s in secs],'imp':imp,'link':(d[oh+2],d[oh+3])}
if __name__=='__main__':
    if len(sys.argv)<2: sys.exit(__doc__)
    for p in [a for a in sys.argv[1:] if a!='-v']:
        try: i=pe(p)
        except Exception as e: print(p,'unreadable:',e); continue
        if i['fmt']!='PE': print(p,i['fmt'] or 'MZ'); continue
        print(f"{p}: PE base={i['base']:#x} entry={i['base']+i['ep']:#x} sections={' '.join(i['secs'])}")
        for k,v in i['imp'].items(): print(f'  {k} ({len(v)})'+(': '+' '.join(v) if '-v' in sys.argv else ''))
