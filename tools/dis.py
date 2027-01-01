import struct,sys,subprocess,re
"""Disassemble a PE executable (needs cstool). Usage: tools/dis.py <exe> <addr> [len] | x <addr> | c <addr> | s <regex>"""
if len(sys.argv)<3: sys.exit(__doc__)
f=sys.argv[1]
d=open(f,'rb').read()
o=struct.unpack_from('<I',d,0x3c)[0]
ns=struct.unpack_from('<H',d,o+6)[0]; osz=struct.unpack_from('<H',d,o+20)[0]
oh=o+24; base=struct.unpack_from('<I',d,oh+28)[0]
secs=[]
for i in range(ns):
    s=oh+osz+40*i
    n=d[s:s+8].rstrip(b'\0').decode('latin1'); vs,va,rs,rp=struct.unpack_from('<IIII',d,s+8)
    secs.append((n,va,vs,rp,rs))
img=bytearray(max(va+max(vs,rs) for n,va,vs,rp,rs in secs)+0x1000)
for n,va,vs,rp,rs in secs:
    k=min(vs,rs) if vs else rs
    if rp: img[va:va+k]=d[rp:rp+k]
D=lambda r:struct.unpack_from('<I',img,r)[0]
def cs(r): return img[r:img.index(b'\0',r)].decode('latin1')
iat={}
ir=struct.unpack_from('<I',d,oh+104)[0]
if ir:
    a=ir
    while D(a+12):
        oft,ft=D(a),D(a+16); t=oft or ft
        while D(t):
            v=D(t); iat[base+ft]='#%d'%(v&0xffff) if v>>31 else cs(v+2); t+=4; ft+=4
        a+=20
def ann(m):
    v=int(m[0],16)
    if v in iat: return m[0]+'<'+iat[v]+'>'
    r=v-base
    if 0<r<len(img)-8:
        s=re.match(rb'[\x20-\x7e\r\n\t]{4,}',bytes(img[r:r+80]))
        if s: return m[0]+repr(s[0].decode())
    return m[0]
if len(sys.argv)<3:
    for s in secs: print(s[0],*[hex(x) for x in s[1:]])
    print('ep',hex(base+struct.unpack_from('<I',d,oh+16)[0]),'stack',hex(struct.unpack_from('<I',d,oh+72)[0]))
    sys.exit()
if sys.argv[2]=='x':
    v=int(sys.argv[3],16); p=struct.pack('<I',v)
    print([hex(base+m.start()) for m in re.finditer(re.escape(p),img)])
    sys.exit()
if sys.argv[2]=='s':
    for m in re.finditer(sys.argv[3].encode(),img): print(hex(base+m.start()),cs(m.start()))
    sys.exit()
if sys.argv[2]=='c':
    t=int(sys.argv[3],16)
    for m in re.finditer(b'\xe8',img):
        i=m.start()
        if i+5<len(img) and (base+i+5+D(i+1))&0xffffffff==t: print(hex(base+i))
    sys.exit()
a=int(sys.argv[2],16); n=int(sys.argv[3],0) if len(sys.argv)>3 else 128
out=subprocess.run(['cstool','x32',img[a-base:a-base+n].hex(),hex(a)],capture_output=True,text=True).stdout
print(re.sub(r'0x[0-9a-f]{6,8}',ann,out))
