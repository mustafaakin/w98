#!/usr/bin/env python3
"""List segments and imports of a 16-bit NE executable."""
import struct,sys,collections,json
def ne(p):
    d=open(p,'rb').read(); o=struct.unpack_from('<I',d,0x3c)[0]
    if d[o:o+2]!=b'NE': return None
    H=lambda x:struct.unpack_from('<H',d,o+x)[0]
    flags,nseg,nmod,segt,modt,impt,shift=H(0xc),H(0x1c),H(0x1e),H(0x22),H(0x28),H(0x2a),H(0x32)
    ps=lambda a:d[a+1:a+1+d[a]].decode('latin1')
    mods=[ps(o+impt+struct.unpack_from('<H',d,o+modt+2*i)[0]) for i in range(nmod)]
    imp=collections.defaultdict(set); segs=[]
    for i in range(nseg):
        off,ln,fl,mn=struct.unpack_from('<4H',d,o+segt+8*i); ln=ln or 65536
        segs.append((i+1,ln,hex(fl)))
        if off and fl&0x100:
            r=(off<<shift)+ln; n=struct.unpack_from('<H',d,r)[0]
            for k in range(n):
                st,ft,so,a,b=struct.unpack_from('<BBHHH',d,r+2+8*k)
                if ft&3==1: imp[mods[a-1]].add(b)
                elif ft&3==2: imp[mods[a-1]].add(ps(o+impt+b))
    return {'flags':hex(flags),'segs':segs,'imp':{m:sorted(v,key=str) for m,v in imp.items()}}
if __name__=='__main__':
    for p in sys.argv[1:]:
        i=ne(p)
        if not i: print(p,'not NE'); continue
        print(p,i['flags'],len(i['segs']),'segs',{m:len(v) for m,v in i['imp'].items()})
