#!/bin/bash
# Builds a small Win32 GUI test and runs it headless. Needs clang and lld-link.
cd "$(dirname "$0")"; R=../..
O=${OUT:-/tmp/w98uitest}; mkdir -p $O/data/D $O/shots
LLD=$(command -v lld-link || ls /opt/homebrew/opt/lld/bin/lld-link /opt/homebrew/opt/llvm/bin/lld-link /usr/local/opt/lld/bin/lld-link \
    ~/.rustup/toolchains/*/lib/rustlib/*/bin/gcc-ld/lld-link 2>/dev/null | head -1)
[ -n "$LLD" ] || { echo "ui tests skipped: lld-link not found (brew install lld)"; exit 0; }
command -v python3 >/dev/null || { echo "ui tests skipped: python3 not found"; exit 0; }
$R/tests/metal.sh || { echo "ui tests skipped: no Metal device"; exit 0; }
rm -f $O/*.def $O/*.lib
python3 mkapi.py $O || exit 1
for d in $O/*.def; do $LLD /lib /machine:x86 /def:$d /out:${d%.def}.lib || exit 1; done
clang -target i686-pc-windows-msvc -O1 -march=pentium -mno-sse -mno-mmx -ffreestanding -fno-builtin -fno-stack-protector -Wno-int-conversion -Wno-incompatible-pointer-types -I$O -c test.c -o $O/test.obj || exit 1
$LLD /entry:start /subsystem:windows /nodefaultlib /safeseh:no /out:$O/data/D/uitest.exe $O/test.obj $O/*.lib || exit 1
# Drop stdcall decoration from the import names.
python3 -c "import re,sys;p=sys.argv[1];d=open(p,'rb').read();open(p,'wb').write(re.sub(rb'_(\w+)@(\d+)\0',lambda m:m[1]+b'\0'*(len(m[0])-len(m[1])),d))" $O/data/D/uitest.exe
${BIN:-$R/build/w98} --exe 'D:\uitest.exe' --data $O/data --saves $O/saves --shots $O/shots --headless --timeout 20 \
  --script "1.5 shot ui; 1.6 click 104 95; 2.2 click 104 125; 2.8 type hi; 3.5 click 80 170; 4.2 click 314 100; 5 shot ui2; 5.2 click 314 132; 6 click 30 42; 6.8 shot ui3; 7 key down; 7.4 key enter; 8 key enter" > $O/log 2>&1
r=$?
grep -E 'debug|FATAL|unimplemented' $O/log | grep -v 'debug: ok'
echo "exit $r, log $O/log, shots $O/shots"
exit $r
