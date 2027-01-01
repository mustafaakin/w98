import re,sys
t=open(sys.argv[1]).read()
for name in sys.argv[2:]:
    i=t.index('DECLARE_INTERFACE_('+name+',')
    j=t.index('};',i)
    body=t[i:j]
    out=[]
    for m in re.finditer(r'STDMETHOD(?:_\([^,]+,\s*(\w+)\)|\((\w+)\))\s*\((.*?)\)\s*PURE',body,re.S):
        args=m[3].replace('THIS_','').replace('THIS','').strip()
        n=len(args.split(',')) if args else 0
        out.append(f'{m[1] or m[2]}:{n}')
    print(name,' '.join(out))
