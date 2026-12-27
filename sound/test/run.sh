#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 흉내 회로(fake.c)로 소리 프로그램을 시험한다. 가상머신 안에서 돈다. 소리는 나지 않는다. 시험을 한꺼번에 돌려 10초쯤 걸린다.
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"; B=$(mktemp -d); export B; trap 'rm -rf "$B"' EXIT
C="gcc -std=gnu11 -D_GNU_SOURCE -g -O1 -Wall -Wextra -pthread"
$C -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$B/sound" "$H/sound.c" "$H/test/fake.c" -lm || exit 1
# 4초짜리 소리(좌우가 다르고 가장 큰 값까지 간다)와, 나간 소리가 그것과 같은지 보는 도구
cat > "$B/t.py" <<'P'
import array, random, sys
R = 44100
def src(n):
    r = random.Random(7); a = array.array("h")
    for i in range(n): a.extend((r.choice((-32768, 32767, r.randrange(-32768, 32768))), r.randrange(-32768, 32768)))
    return a
def div(v): return int(v / 100)
if sys.argv[1] == "make":
    sys.stdout.buffer.write(src(int(sys.argv[2])).tobytes()); raise SystemExit
o = array.array("h", open(sys.argv[2], "rb").read()); n = int(sys.argv[3]); w = array.array("h", map(div, src(n)))
nz = [i for i in range(0, len(o), 2) if o[i] or o[i + 1]]
if sys.argv[1] == "silent": raise SystemExit("소리가 나감 %d" % len(nz) if nz else 0)
if not nz: raise SystemExit("소리가 없음")
f = next(i for i in range(0, len(w), 2) if w[i] or w[i + 1]); at = nz[0] - f
if sys.argv[1] == "same":
    if o[at:at + len(w)] != w: raise SystemExit("나간 소리가 다름")
    if any(o[at + len(w):]): raise SystemExit("끝난 뒤에 소리가 남음")
    print("앞 쉼 %dms, 뒤 쉼 %dms, 표본 %d 쌍 같음" % (at / 2 * 1000 / R, (len(o) - at - len(w)) / 2 * 1000 / R, n))
if sys.argv[1] == "head":      # 도중에 그만둔 것. 나간 데까지는 같아야 한다
    k = nz[-1] + 2 - at
    if k < 2 or o[at:at + k - 200] != w[:k - 200]: raise SystemExit("나간 소리가 다름")
    print("%dms 까지 나감" % (k / 2 * 1000 / R))
if sys.argv[1] == "tail":      # 마지막 1초는 그대로여야 한다
    if o[nz[-1] + 2 - 2 * R:nz[-1] + 2] != w[-2 * R:]: raise SystemExit("끝이 다름")
    print("마지막 1초 같음")
if sys.argv[1] == "gaps":      # 늦게 온 소리. 사이가 비더라도 순서와 값은 그대로여야 하고 되풀이되면 안 된다
    a = [(o[i], o[i + 1]) for i in nz]; b = [(w[i], w[i + 1]) for i in range(0, len(w), 2) if w[i] or w[i + 1]]
    if a != b: raise SystemExit("빠지거나 되풀이됨 %d %d" % (len(a), len(b)))
    print("빈 곳을 빼면 %d 쌍 같음" % len(a))
P
S="$B/sound"; T="python3 -I $B/t.py"
$T make 176400 > "$B/4s"; $T make 66150 > "$B/1s"
fail() { echo "실패 $N: $*"; cat "$FAKE/log"; exit 1; }
code() { [ "$1" = "$2" ] || fail "끝 코드 $1(맞는 값 $2)"; }
t_same()  { "$S" - < "$B/4s" > "$FAKE/log" 2>&1; code $? 0; $T same "$FAKE/out" 176400 || fail; grep -q "^크기 0$" "$FAKE/log" || fail 크기; }
t_pipe()  { { head -c 70001 "$B/1s"; tail -c +70002 "$B/1s"; } | "$S" - -20 > "$FAKE/log" 2>&1; code $? 0; $T same "$FAKE/out" 66150 || fail; grep -q "^크기 -20$" "$FAKE/log" || fail 크기; }
t_bell()  { "$S" bell > "$FAKE/log" 2>&1; code $? 0; python3 -I -c '
import array, sys
o = array.array("h", open(sys.argv[1], "rb").read()); m = max(map(abs, o)); n = [i for i in range(len(o)) if o[i]]
print("종 가장 큰 값 %d, 길이 %dms" % (m, (n[-1] - n[0]) / 88.2)); raise SystemExit(not (100 < m < 328 and 1000 < (n[-1] - n[0]) / 88.2 < 1300 and o[0::2] == o[1::2]))' "$FAKE/out" || fail 종; }
t_empty() { "$S" - < /dev/null > "$FAKE/log" 2>&1; code $? 0; $T silent "$FAKE/out" 1 || fail; }
t_term()  { "$S" - < "$B/4s" > "$FAKE/log" 2>&1 & p=$!; sleep 2; t=$(date +%s%N); kill $p; wait $p; code $? 0; t=$((($(date +%s%N) - t) / 1000000)); [ $t -lt 400 ] || fail "멈추는 데 ${t}ms"; echo "멈춤 ${t}ms"; $T head "$FAKE/out" 176400 || fail; }
t_slow()  { (head -c 120000 "$B/1s"; sleep 1.7; tail -c +120001 "$B/1s") | "$S" - > "$FAKE/log" 2>&1; code $? 0; $T gaps "$FAKE/out" 66150 || fail; grep -q "끊긴 곳 1$" "$FAKE/log" || fail "끊긴 수"; }
t_froze() { FAKE_FREEZE=800 "$S" - < "$B/4s" > "$FAKE/log" 2>&1; code $? 0; $T gaps "$FAKE/out" 176400 || fail; grep -q "끊긴 곳 1$" "$FAKE/log" || fail "끊긴 수"; }	# 프로그램만 0.8초 멈춘다. 채워 둔 데까지 나가고 조용하다가 이어진다
t_hang()  { FAKE_FREEZE=2300 "$S" - < "$B/4s" > "$FAKE/log" 2>&1; code $? 0; $T tail "$FAKE/out" 176400 || fail; }	# 한 바퀴를 넘겨 멈춘다. 앞의 것이 되풀이되지만 다시 이어져 제대로 끝나야 한다
t_kill()  { "$S" - < "$B/4s" > "$FAKE/log" 2>&1 & p=$!; sleep 1.5; kill -9 $p; wait $p 2>/dev/null; [ "$(cat "$FAKE/state")" = on ] || fail "흉내가 이상함"; "$S" off > "$FAKE/log" 2>&1; code $? 0; grep -q "켜진 채 남아" "$FAKE/log" || fail; }
t_two()   { "$S" - < "$B/1s" > "$FAKE/log" 2>&1 & p=$!; sleep 0.8; "$S" bell > "$FAKE/log2" 2>&1; code $? 1; wait $p; code $? 0; $T same "$FAKE/out" 66150 || fail "두 번째가 앞을 망침"; }
t_usage() { for a in "" "bell 1" "bell -61" "bell x" "ring" "- 0dB"; do "$S" $a > "$FAKE/log" 2>&1 < /dev/null; code $? 2; done; : > "$FAKE/log"; }
for w in on start pos ready unmute stuck mute; do eval "t_bad_$w() { FAKE_BAD=$w timeout 8 \"\$S\" - < \"\$B/4s\" > \"\$FAKE/log\" 2>&1; code \$? $([ $w = mute ] && echo 0 || echo 1); }"; done
t_load()  {	# CPU 를 다 쓰는 프로그램들과 함께
	for i in $(seq 8); do timeout 7 sh -c 'while :; do :; done' & done; "$S" - < "$B/4s" > "$FAKE/log" 2>&1; code $? 0; $T same "$FAKE/out" 176400 || fail; }
one() {
	N=$1; export FAKE="$B/$N"; mkdir -p "$FAKE"; : > "$FAKE/log"; t_$N
	grep "위반:\|Sanitizer\|runtime error" "$FAKE/log" && fail "위반이 있음"
	[ ! -f "$FAKE/state" ] || [ "$(cat "$FAKE/state")" = off ] || fail "켜 둔 채 끝남"
	echo "통과 $N"
}
A="same pipe bell empty term slow froze hang kill two usage bad_on bad_start bad_pos bad_ready bad_unmute bad_stuck bad_mute load"
for t in $A; do (one $t) > "$B/$t.out" 2>&1 & done; wait
r=0; for t in $A; do cat "$B/$t.out"; grep -q "^통과 $t$" "$B/$t.out" || r=1; done
[ $r = 0 ] && echo "모두 통과" || echo "실패가 있음"; exit $r
