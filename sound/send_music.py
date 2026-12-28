#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""MP3 를 USB 로 켜져 있는 3GS 에 넣는다(맥에서 실행). 음악 앱에 바로 보인다.

  python3 -I sound/send_music.py 노래.mp3 ...   넣는다
  python3 -I sound/send_music.py --list        폰에 든 곡과 남은 자리
  python3 -I sound/send_music.py --clear       폰에 든 곡을 모두 지운다

폰의 메모리에만 있어 전원이 끊기거나 커널을 갈아타면 사라진다. 모두 합쳐 100MB 까지 넣는다. 살 때 잠긴 곡(DRM)이나 m4a 는 낼 수 없다.
"""
import pathlib
import subprocess
import sys
import tempfile
import unicodedata

SH = [sys.executable, "-I", str(pathlib.Path(__file__).resolve().parent.parent / "port/boot/sh3gs.py")]
LIMIT = 100 << 20
LONGEST = 200   # 앱이 받는 파일 이름 길이(바이트)


def phone(cmd):
    r = subprocess.run(SH + ["--timeout", "60", cmd], capture_output=True, text=True)
    if r.returncode:
        sys.exit("폰이 답하지 않는다: " + (r.stderr or r.stdout).strip()[-300:])
    return r.stdout


def clean(stem):
    """맥은 한글을 자모로 풀어 적는다. 폰의 글꼴에는 다 붙은 글자만 있다."""
    s = unicodedata.normalize("NFC", stem)
    s = "".join(c for c in s if c.isprintable() and c not in "'/").strip().lstrip(".").strip() or "노래"
    while len((s + ".mp3").encode()) > LONGEST:
        s = s[:-1]
    return s + ".mp3"


def is_mp3(p):
    with open(p, "rb") as f:
        h = f.read(3)
    return h == b"ID3" or (len(h) == 3 and h[0] == 0xFF and h[1] & 0xE6 == 0xE2)


def main(args):
    if not args or args[0] in ("-h", "--help"):
        sys.exit(__doc__)
    if args == ["--list"]:
        print(phone("ls -lh /tmp/music 2>/dev/null | awk 'NR>1{s=$5; $1=$2=$3=$4=$5=$6=$7=$8=\"\"; sub(/^ +/, \"\"); print s, $0}'; df -h /tmp | tail -1 | awk '{print \"남은 자리\", $4}'"), end="")
        return
    if args == ["--clear"]:
        phone("rm -f /tmp/music/*.mp3 /tmp/music/.in-*")
        print("폰의 곡을 모두 지웠다")
        return
    songs = {}
    for a in args:
        p = pathlib.Path(a)
        if not p.is_file():
            sys.exit("파일이 없다: " + a)
        if not is_mp3(p):
            sys.exit("MP3 가 아니다: " + a)
        name = clean(p.stem)
        if name in songs:
            sys.exit("이름이 같은 곡이 둘이다: " + name)
        songs[name] = p
    used = int(phone("mkdir -p /tmp/music; rm -f /tmp/music/.in-*; du -sk /tmp/music | cut -f1").split()[-1]) << 10
    size = sum(p.stat().st_size for p in songs.values())
    if used + size > LIMIT:
        sys.exit("자리가 모자란다. 폰에 %.0fMB 가 있고 넣을 것이 %.0fMB 다. 합쳐 100MB 까지다(--clear 로 비운다)" % (used / 1e6, size / 1e6))
    with tempfile.TemporaryDirectory() as t:
        for i, (name, p) in enumerate(songs.items()):
            # 셸의 줄 편집이 한글을 망칠 수 있어, 짧은 이름으로 보낸 뒤 이름 바꾸는 글을 파일로 보내 돌린다
            print("%d/%d %s" % (i + 1, len(songs), name), flush=True)
            mv = pathlib.Path(t) / "mv.sh"
            mv.write_text("mv -f /tmp/music/.in-0 '/tmp/music/%s'\n" % name)
            for src, dst in ((p, "/tmp/music/.in-0"), (mv, "/tmp/music/.in-mv")):
                r = subprocess.run(SH + ["--push", str(src), dst], capture_output=True, text=True)
                if r.returncode:
                    sys.exit("보내지 못했다: " + (r.stderr or r.stdout).strip()[-300:])
            phone("sh /tmp/music/.in-mv && rm -f /tmp/music/.in-mv")
    print("다 넣었다. 폰의 음악 앱에서 고른다")


main(sys.argv[1:])
