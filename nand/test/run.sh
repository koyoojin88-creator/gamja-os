#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 흉내 제어기(fake.c)로 저장 칩 도구를 시험한다. 가상머신 안에서 돈다. 10초쯤 걸린다.
set -uo pipefail
H="$(cd "$(dirname "$0")/.." && pwd)"; B="$(mktemp -d)"; trap 'rm -rf "$B"' EXIT; cd "$B" || exit 1
fail() { echo "실패: $*"; cat log 2>/dev/null; exit 1; }
gcc -std=gnu11 -D_GNU_SOURCE -DFAKE -g -O1 -fsanitize=address,undefined -Wall -Wextra -I "$H" -o nand "$H/nand.c" "$H/find.c" || fail "짓기"
gcc -std=gnu11 -D_GNU_SOURCE -DFAKE -O2 -Wall -I "$H" -o guard "$H/test/guard.c" "$H/find.c" 2>warn || { cat warn; fail "guard 짓기"; }
run() { want=$1; shift; "$@" > log 2>&1; r=$?; [ $r = "$want" ] || fail "끝 코드 $r (바람 $want): $*"; }

run 0 ./nand id; [ "$(grep -c '^칩 .: 98 D7 94 32' log)" = 4 ] || fail "번호"
run 0 ./nand sample s 40; grep -q '빈 쪽 [1-9]' log || run 0 ./nand sample s1 400
run 0 ./nand read r 3 530900 5; grep -q '고친 비트는 많아야 5' log || fail "고친 비트"
[ "$(stat -c %a r)" = 600 ] || fail "권한"
run 0 ./nand read e 0 111; grep -q '빈 쪽 1' log || fail "빈 쪽"
run 1 ./nand read r 0 0; grep -q 'File exists' log || fail "있는 파일을 덮음"
run 1 ./nand read x 0 530944; run 1 ./nand read x2 4 0; run 1 ./nand read x3 -1 0
printf '3 530900\n0 7\n2 299008\n3 530900\n' > l; run 0 ./nand list ls l
printf '0 7\n1 5 9\n' > l2; run 2 ./nand list x4 l2; : > l3; run 2 ./nand list x5 l3; run 2 ./nand list x6 none
printf '0 7\n4 0\n' > l4; run 1 ./nand list x7 l4; printf '0 7\n0 -1\n' > l5; run 1 ./nand list x8 l5; printf '1 530944\n' > l6; run 1 ./nand list x9 l6
awk 'BEGIN { for (i = 0; i < 4097; i++) print 0, i }' > l7; run 2 ./nand list x10 l7
run 1 ./nand get g1 usr/x; grep -q '열지 못함: 관리 블록이 없다' log && [ ! -s g1 ] || fail "흉내 칩에는 파일이 없다"
run 2 ./nand; run 2 ./nand read; run 2 ./nand erase; run 2 ./nand read y 0 0 0
python3 -I - <<'P' || fail "내용이 다름"
import struct
def want(c, p, i): return (c * 53 + p * 7 + (p >> 8) * 11 + (p >> 16) * 13 + i * 31 + (i >> 8)) & 255
for f, n in (("s", 40), ("r", 5), ("ls", 4)):
    b = open(f, "rb").read(); assert len(b) == n * 8224, len(b)
    seen = []
    for k in range(n):
        m, c, p, st, fx, _, meta, ecc = struct.unpack_from("<4s3I2B10sI", b, k * 8224)
        assert m == b"NPG1" and st == (p % 128 == 111), (k, st)
        assert st or fx == 5
        assert bytes(want(c, p, i) for i in range(8192)) == b[k * 8224 + 32:(k + 1) * 8224], k
        assert bytes(want(c, p, 9000 + i) for i in range(10)) == meta, k
        seen.append((c, p))
    if f == "ls": assert seen == [(3, 530900), (0, 7), (2, 299008), (3, 530900)]; continue
    assert len(set(seen)) == n
    if f == "r": assert seen == [(3, 530900 + i) for i in range(5)]
    else: assert {c for c, _ in seen} == {0, 1, 2, 3} and max(p for _, p in seen) > 470000
P
# 고장마다 되돌리고 끝나야 한다(되돌리지 않으면 흉내 제어기가 끝 코드 9 로 죽는다)
for b in nodma irq0 irq1 dmabusy gate id dead cmd busy stat nodata dmastuck dmaerr dmashort; do
	run 1 env FAKE_BAD=$b ./nand read "bad-$b" 2 7; grep -q '^실패' log || fail "$b"
	run 1 env FAKE_BAD=$b ./nand get "badg-$b" usr/x; grep -q '^실패' log || fail "$b get"
	[ ! -s "bad-$b" ] || fail "$b: 읽지 못한 쪽을 적음"
done
run 0 env FAKE_BAD=ecc ./nand read ecc 1 7; grep -q '고치지 못함 1' log || fail "ecc"
for k in 0 1 2 3; do ./guard $k > "g$k" 2>&1 & done
for j in $(jobs -p); do wait "$j" || { cat g?; fail "명령 막음"; }; done
cat g? | awk '{ n += $3; c += $5 } END { print "지나간 명령 " n ", 방향 " c; exit n != 5 || c != 4 }' || fail "지나간 명령 수"
echo "통과"
