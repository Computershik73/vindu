#!/usr/bin/env bash
# starts the app unpacked in the root at C:\Programs\WindowsApps\Probe and shows what is worth seeing of the trace
cd "$(dirname "$0")/.."
D=build/root/Programs/WindowsApps/Probe
FULL=$(python -c "
import re,hashlib
m=open('$D/AppxManifest.xml',encoding='utf-8-sig').read(); i=re.search(r'<Identity[^>]*>',m,re.S)[0]
g=lambda k,d='':(re.search(k+'=\"([^\"]*)\"',i) or [0,d])[1]
h=hashlib.sha256(g('Publisher').encode('utf-16-le')).digest()[:8]; b=int.from_bytes(h,'big')<<1
print(g('Name')+'_'+g('Version')+'_'+g('ProcessorArchitecture','neutral')+'__'+''.join('0123456789abcdefghjkmnpqrstvwxyz'[b>>5*k&31] for k in range(12,-1,-1)))")
X=$(grep -oE 'Executable="[^"]+"' $D/AppxManifest.xml | head -1 | cut -d'"' -f2)
E=$(tr -d "\n" < $D/AppxManifest.xml | grep -oE 'EntryPoint="[^"]+"' | head -1 | cut -d'"' -f2)
LIMIT=${LIMIT:-25} bash tools/run.sh "$@" --frames vindu/frames --package "$FULL!App!$E" "C:\\Programs\\WindowsApps\\Probe\\$X" "-ServerName:App.AppXvindu.mca" > build/run.log 2>&1; e=$?
mkdir -p build/frames; rm -f build/frames/*.bmp; MSYS_NO_PATHCONV=1 wsl.exe -e bash -c "cp ~/vindu/frames/*.bmp /mnt/c$(pwd | sed 's#^/c##')/build/frames/ 2>/dev/null"  # what it showed
tr -d '\0' < build/run.log | grep -vE "knowndlls|NtOpenSection = |NtQueryAttributesFile = |Apphelp|absent|= c0000034|^  value|^  file|^wsl|^  key|trace control|NtTraceControl" | tail -"${LINES_:-50}" | cut -c1-200; echo "exit $e"
