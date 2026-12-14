#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# 전광판 앱에 넣어 볼 보기 자료를 찍는다(모두 지어낸 값). 줄 형식은 app.c 머리글에 있다.
#   sh board-demo.sh > board.txt && python3 -I port/boot/sh3gs.py --push board.txt /tmp/board.txt
now=$(date +%s)
printf 'TIME\t%s\nHOME\t22.4\t45\t%s\n' "$now" "$now"
cat <<'EOF'
WX	구름 조금	-3	6	10	-1	5
CARD	통근버스 · 평일
BUS	출근	06:10 06:40 07:10 07:40 08:20	06:10
BUS	퇴근	17:10 18:10 19:10 20:10 21:40 22:40 23:50	17:10
CARD	집 서버
BIG	ok	잘 돌고 있어요
EV	켜진 지	12일
EV	디스크	여유 48%
CARD	다가오는 일정
EV	오늘 19:00	감자 캐기
EV	12/20 10:00	감자 요리 모임
CARD	오늘의 소식
P	감자에 싹이 나면 잎이 나고, 잎이 나면 감자가 난다
P	프렌치 프라이는 두 번 튀기면 더 바삭하다
CARD	시세 · 지어낸 값
Q	감자 1kg	3,200	+1.6%	up
Q	고구마 1kg	4,500	-0.8%	down
Q	당근 1kg	2,900	0.0%	flat
CARD	오늘의 영어
P	Small potatoes.
SUB	별것 아닌 일이에요.
FOOT	보기용으로 지어낸 값이에요
EOF
