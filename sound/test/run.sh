#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 흉내 회로(fake.c)로 소리 프로그램을 시험한다. 가상머신 안에서 돈다. 소리는 나지 않는다. 시험을 한꺼번에 돌려 20초쯤 걸린다.
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"
# 음악은 /tmp 의 정해진 파일로 시키므로 /tmp 를 따로 두고 돈다. 나간 소리의 높낮이와 크기를 잰다
if [ "${1:-}" = --music ]; then
	N=$2 B=$3; export FAKE="$B/$N"; mkdir -p "$FAKE"; mount -t tmpfs none /tmp; chmod 1777 /tmp; L="$FAKE/log"
	fail() { echo "실패 $N: $*"; cat "$L" /tmp/music.state; exit 1; }
	ask() { printf '%d %d\n%s\n' 7 "$2" "$1" > /tmp/music.play; }
	play() { "$B/sound" music > "$L" 2>&1; r=$?; [ $r = "${1:-0}" ] || fail "끝 코드 $r"; }
	st() { read -r i s p t _ < /tmp/music.state; [ "$i $s" = "7 $1" ] || fail "상태 $i $s"; [ "$p" -ge "$2" ] && [ "$p" -le "$3" ] || fail "자리 $p"; [ "$t" -ge "$4" ] && [ "$t" -le "$5" ] || fail "길이 $t"; }
	tone() { python3 -I "$B/tone.py" "$FAKE/out" "$@" || fail "소리가 다름"; }
	M="$H/test/mp3"; echo -20 > /tmp/music.vol
	case $N in
	44k) ask "$M/44k.mp3" 0; play; st done 2450 2700 2450 2700; tone 500 1000 2.4 2.7 ;;
	48k) ask "$M/48k.mp3" 0; play; st done 1450 1700 1450 1700; tone 500 1000 1.4 1.7 ;;
	22k) ask "$M/22k.mp3" 0; play; st done 1450 1750 1450 1750; tone 500 500 1.4 1.75 ;;
	from) ask "$M/44k.mp3" 1500; play; st done 2450 2700 2450 2700; tone 500 1000 0.9 1.2 ;;
	past) ask "$M/44k.mp3" 9000; play; st done 0 9000 2450 2700; [ -e "$FAKE/runs" ] && fail "낼 것이 없는데 회로를 켬" ;;
	vol) echo 0 > /tmp/music.vol; ask "$M/44k.mp3" 0; (sleep 1.2; echo -40 > /tmp/music.vol) & play; [ "$(grep -c 크기 "$L")" = 2 ] && grep -q "^크기 -20$" "$L" && grep -q "^크기 -40$" "$L" || fail "크기" ;;
	badvol) ask "$M/44k.mp3" 0; (sleep 1.2; echo -40 > /tmp/music.vol) & FAKE_BAD=level play 1; st fail 400 2000 2450 2700 ;;
	novol) rm /tmp/music.vol; ask "$M/48k.mp3" 0; play; grep -q "^크기 -40$" "$L" || fail "크기" ;;
	cut) ask "$M/44k.mp3" 0; "$B/sound" music > "$L" 2>&1 & p=$!; sleep 1.5; read -r _ s _ < /tmp/music.state; [ "$s" = play ] || fail "내는 중 상태 $s"
		t=$(date +%s%N); kill $p; wait $p; r=$?; t=$((($(date +%s%N) - t) / 1000000)); [ $r = 0 ] && [ $t -lt 400 ] || fail "끝 코드 $r, ${t}ms"; st cut 500 1500 2450 2700; sleep 0.1; pgrep -P $p && fail "푸는 쪽이 남음" ;;
	tag) python3 -I -c 'import sys; b = open(sys.argv[1], "rb").read(); g = b[:4] * 5000; n = len(g); open("/tmp/a.mp3", "wb").write(b"ID3\3\0\0" + bytes((n >> k) & 127 for k in (21, 14, 7, 0)) + g + b)' "$M/44k.mp3"; ask /tmp/a.mp3 0; play; st done 2450 2700 2450 2700; tone 500 1000 2.4 2.7 ;;
	junk) head -c 300000 /dev/urandom > /tmp/a.mp3; tr -d '\377' < /tmp/a.mp3 > /tmp/b.mp3; ask /tmp/b.mp3 0; play; st bad 0 0 0 0; [ -e "$FAKE/runs" ] && fail "낼 것이 없는데 회로를 켬" ;;
	none) ask /tmp/none.mp3 0; play 1; st bad 0 0 0 0; rm /tmp/music.play; play 1 ;;
	dead) ask "$M/44k.mp3" 0; "$B/sound" music > "$L" 2>&1 & p=$!; sleep 0.15; pkill -9 -P $p; wait $p; r=$?; [ $r = 0 ] || fail "끝 코드 $r"; st bad 0 2700 0 2700 ;;
	fuzz*) for f in 44k 48k 22k; do "$B/fuzz" "$M/$f.mp3" /tmp/f.mp3 150 "${N#fuzz}" > "$L" 2>&1 || fail; cat "$L"; done ;;
	esac
	grep "위반:\|Sanitizer\|runtime error" "$L" && fail "위반이 있음"
	[ ! -f "$FAKE/state" ] || [ "$(cat "$FAKE/state")" = off ] || fail "켜 둔 채 끝남"
	echo "통과 $N"; exit 0
fi
B=$(mktemp -d -p /var/tmp); chmod 755 "$B"; export B; trap 'sudo rm -rf "$B"' EXIT
C="gcc -std=gnu11 -D_GNU_SOURCE -g -O1 -Wall -Wextra -pthread"
$C -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$B/sound" "$H/sound.c" "$H/mp3.c" "$H/test/fake.c" -lm || exit 1
$C -fsanitize=address,undefined -fno-sanitize-recover=undefined -o "$B/fuzz" "$H/test/fuzz_mp3.c" "$H/mp3.c" -lm || exit 1
cat > "$B/tone.py" <<'P'
import array, math, sys
o = array.array("h", open(sys.argv[1], "rb").read()); want = list(map(float, sys.argv[2:4])); lo, hi = map(float, sys.argv[4:6])
nz = [i for i in range(0, len(o), 2) if o[i] or o[i + 1]]; a, b = nz[0], nz[-1] + 2; sec = (b - a) / 88200
if not lo <= sec <= hi: raise SystemExit("길이 %.2f초" % sec)
m = (a + b) // 4 * 2; n = 8820; r = []
for ch in (0, 1):
    x = o[m - n + ch:m + n + ch:2]
    def amp(f): return 2 * math.hypot(sum(v * math.cos(2 * math.pi * f * i / 44100) for i, v in enumerate(x)), sum(v * math.sin(2 * math.pi * f * i / 44100) for i, v in enumerate(x))) / len(x)
    s = amp(want[ch]); rest = math.sqrt(max(0, sum(v * v for v in x) / len(x) - s * s / 2)); r.append((s, rest))
    if not 1500 < s < 1750 or rest > 25: raise SystemExit("통로 %d: %g Hz 크기 %.0f, 나머지 %.1f" % (ch, want[ch], s, rest))
print("%.2f초, 크기 %.0f %.0f, 섞인 것 %.1f %.1f" % (sec, r[0][0], r[1][0], r[0][1], r[1][1]))
P
# 4초짜리 소리(좌우가 다르고 가장 큰 값까지 간다)와, 나간 소리가 그것과 같은지 보는 도구
cat > "$B/t.py" <<'P'
import array, random, sys
R = 44100
def src(n):
    r = random.Random(7); a = array.array("h")
    for i in range(n): a.extend((r.choice((-32768, 32767, r.randrange(-32768, 32768))), r.randrange(-32768, 32768)))
    return a
def div(v): return max(-327, min(327, int((v + (50 if v >= 0 else -50)) / 100)))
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
U="44k 48k 22k from past vol badvol novol cut tag junk none dead fuzz1 fuzz2 fuzz3"
for t in $A; do (one $t) > "$B/$t.out" 2>&1 & done
for t in $U; do sudo unshare -m bash "$0" --music $t "$B" > "$B/$t.out" 2>&1 & done; wait
r=0; for t in $A $U; do cat "$B/$t.out"; grep -q "^통과 $t$" "$B/$t.out" || r=1; done
[ $r = 0 ] && echo "모두 통과" || echo "실패가 있음"; exit $r
