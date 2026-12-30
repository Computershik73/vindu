#!/usr/bin/env bash
# Runs the test programs of tests/win and says which of them give what they should: tools/check.sh [name]...     A few at once; all of them take about a minute.
cd "$(dirname "$0")/.."
mkdir -p build/try
# name, the right answer, whether it is to be an app, more for tools/listen.sh
ALL="hello 5 -
winrt 6 -
align 9 -
once 4 -
zone 7 -
sound 7 -
xaudio 7 1
net 20 -
web 5 1
netinfo 31 1 SCRIPT=20:net:5
http1 1 1
http2 2 1
http4 4 1
http8 8 1
http9 16 1 BESIDE=tests/tls-server.py
vault 15 1"
for k in 1 2 4 8 9; do cp -u build/tests/http.exe build/tests/http$k.exe; done
for k in 1 2 3; do cp -u build/tests/vault.exe build/tests/vault$k.exe; done
[ "${QUICK:-}" ] || wsl.exe -e bash -c 'cd ~/vindu && flock copy.lock rsync -a --delete --exclude=/section-* "$1/build/root/" root/' x "/mnt/c$(pwd | sed 's#^/c##')" 2>/dev/null
in_vault() {  # what the kept file says of itself: its mark, 1 when it is sealed, and whether the password can be read in it
    wsl.exe -e bash -c 'f=~/vindu/root/Data/Users/DefApps/AppData/Local/Packages/Vindu.Test_abcdefghjkmnp/SystemAppData/vault.dat
[ -f "$f" ] || { echo none; exit; }; head -c 4 "$f"; od -An -tu4 -j4 -N4 "$f" | tr -d " \n"; python3 -c "import sys; print(\" plain\" if \"S3cret\".encode(\"utf-16le\") in open(sys.argv[1], \"rb\").read() else \"\")" "$f"' 2>/dev/null
}
vault() {  # three runs, one after another: it is kept, sealed, between them; and a phone that cannot seal keeps nothing
    local a b c
    a=$(run vault1 1) f=$(in_vault) b=$(run vault2 1); [ "$a $f $b" = "f VNDV1 10" ] && a=ok
    b=$(run vault1 1 SCRIPT=0:noseal) c=$(in_vault)-$(run vault3 1)
    [ "$a $b $c" = "ok f none-20" ] && echo "vault: right" || echo "vault: $a, $f, $b, $c"
}
run() {  # the exit code, in hexadecimal
    env QUICK=1 PACKAGED=$([ "$2" = 1 ] && echo 1) LIMIT=75 GUEST=60 $3 bash tools/listen.sh build/tests/$1.exe --snaps --zone "Russia Time Zone 3,240" > build/try/check-$1.log 2>&1
    tr -d "\0" < build/try/check-$1.log | sed -n "s/.*vindu: the process ended with \([0-9a-f]*\).*/\1/p" | tail -1 | sed 's/^0*\(.\)/\1/'
}
one() {
    [ $1 != vault ] || { vault; return; }
    n=$(run $1 $3 $4)
    [ "$n" ] && [ $((16#$n)) = "$2" ] && echo "$1: right" || echo "$1: ${n:-no answer}, not $2 (build/try/check-$1.log)"
}
while read -r n right app more; do
    [ $# = 0 ] || [[ " $* " == *" $n "* ]] || continue
    while [ "$(jobs -rp | wc -l)" -ge "${AT_ONCE:-3}" ]; do sleep 0.3; done
    one $n $right $app $more < /dev/null &
done <<< "$ALL"
wait
