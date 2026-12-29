#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""맥에서 3GS 리눅스(USB 시리얼 셸)에 명령을 보내고 결과를 받는다.

  python3 -I sh3gs.py --port                 포트 이름만
  python3 -I sh3gs.py --push 맥파일 폰경로 [실행권한이면 x]   파일을 보내고 md5 를 맞춰 본다
  python3 -I sh3gs.py --pull 폰경로 맥파일    파일을 받고 md5 를 맞춰 본다. 맥 파일은 권한 600 이고, 이미 있으면 덮지 않는다
  python3 -I sh3gs.py --wait 100 'uname -a'  포트가 뜰 때까지 기다렸다가 실행. 명령이 끝난 코드로 끝난다.

포트는 USB 제품 이름(iPhone3GS-Linux)으로만 고른다. 같은 맥에 꽂힌 ESP32 보드의 포트는 열기만 해도 보드가 재시작될 수 있다.
"""
import fcntl
import hashlib
import os
import re
import select
import subprocess
import sys
import termios
import time
import tty

PRODUCT = "iPhone3GS-Linux"


def find_port():
    out = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-n", PRODUCT, "-l", "-w0"],
                         capture_output=True, text=True, timeout=20).stdout
    if '"USB Product Name" = "%s"' % PRODUCT not in out:
        return None
    m = re.search(r'"IOCalloutDevice" = "(/dev/cu\.[^"]+)"', out)
    return m.group(1) if m else None


def send(fd, data, limit=30):
    """다 보낼 때까지 쓴다. limit 초 동안 한 바이트도 안 나가면 그만둔다."""
    view = memoryview(data)
    while view:
        if not select.select([], [fd], [], limit)[1]:
            raise OSError("폰이 %d초 동안 데이터를 받지 않는다" % limit)
        view = view[os.write(fd, view[:4096]):]


def read_until(fd, pat, timeout):
    buf, end = b"", time.time() + timeout
    while time.time() < end:
        if select.select([fd], [], [], 0.2)[0]:
            buf += os.read(fd, 65536)
            m = re.search(pat, buf, re.S)
            if m:
                return m
    raise OSError("시간 초과. 받은 것: %r" % buf[-300:])


def push(port, src, dst, mode):
    """tty 를 raw 로 바꾸고 바이트 그대로 보낸다. 임시 이름으로 받아 md5 가 맞을 때만 제자리에 옮긴다."""
    data = open(src, "rb").read()
    want = hashlib.md5(data).hexdigest()
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd, termios.TCSANOW)
        os.write(fd, b"\x03\n")
        time.sleep(0.3)
        cmd = ("stty raw -echo; echo 'RE''ADY'; head -c %d > '%s.part'; stty sane; "
               "m=$(md5sum < '%s.part'); echo \"M=D:$m\"\n" % (len(data), dst, dst))
        send(fd, cmd.encode())
        read_until(fd, rb"READY", 10)
        t = time.time()
        send(fd, data)
        got = read_until(fd, rb"M=D:([0-9a-f]{32})", 60).group(1).decode()
        dt = time.time() - t
    finally:
        os.close(fd)
    if got != want:
        sys.stderr.write("md5 가 다르다: 맥 %s 폰 %s\n" % (want, got))
        return 1
    print("%s %dB %.2f초 (%.0f KB/s) md5 일치" % (dst, len(data), dt, len(data) / 1024 / dt))
    return run(port, "chmod %s '%s.part' && mv -f '%s.part' '%s'" % (mode, dst, dst, dst), 15)


def pull(port, src, dst):
    """tty 를 raw 로 바꾸고 바이트 그대로 받는다. md5 가 맞을 때만 맥에 쓴다. 글자로 바꿔 받으면 몇 MB 부터 몇 분씩 걸린다."""
    if os.path.exists(dst):
        sys.exit("%s 가 이미 있다" % dst)
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd, termios.TCSANOW)
        os.write(fd, b"\x03\n")
        time.sleep(0.3)
        cmd = ("stty raw -echo; m=$(md5sum < '%s'); n=$(wc -c < '%s'); echo \"M=\"\"D:${m%%%% *} N=$n;\"; cat '%s'; stty sane\n" % (src, src, src))
        send(fd, cmd.encode())
        m = read_until(fd, rb"M=D:([0-9a-f]{32}) N=(\d+);\n", 30)
        want, size = m.group(1).decode(), int(m.group(2))
        got, t, last = bytearray(m.string[m.end():]), time.time(), time.time()
        while len(got) < size and time.time() - last < 10:
            if select.select([fd], [], [], 0.5)[0]:
                got += os.read(fd, 65536)
                last = time.time()
        dt = max(time.time() - t, 0.001)
    finally:
        os.close(fd)
    data = bytes(got[:size])
    if hashlib.md5(data).hexdigest() != want:
        sys.stderr.write("md5 가 다르다: %dB 가운데 %dB 를 받았다\n" % (size, len(data)))
        return 1
    with os.fdopen(os.open(dst, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
        f.write(data)
    print("%s %dB %.2f초 (%.0f KB/s) md5 일치" % (dst, size, dt, size / 1024 / dt))
    return 0


def run(port, cmd, timeout):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd, termios.TCSANOW)
        tag = "%08x" % int.from_bytes(os.urandom(4), "little")
        os.write(fd, b"\x03\n")
        time.sleep(0.5)
        while select.select([fd], [], [], 0.3)[0]:
            if not os.read(fd, 4096):
                break
        # 표식을 두 조각으로 나눠 보내, 셸이 되울린 명령 줄을 결과로 잘못 읽지 않게 한다
        line = "stty -echo; echo 'B''%s'; { %s\n} 2>&1; echo 'E''%s' $?; stty echo\n" % (tag, cmd, tag)
        data = line.encode()
        while data:
            select.select([], [fd], [], 5)
            data = data[os.write(fd, data[:64]):]
        buf, end = b"", time.time() + timeout
        pat = re.compile((r"B%s\r?\n(.*?)E%s (\d+)" % (tag, tag)).encode(), re.S)
        while time.time() < end:
            if select.select([fd], [], [], 0.5)[0]:
                buf += os.read(fd, 65536)
                m = pat.search(buf)
                if m:
                    sys.stdout.write(m.group(1).decode("utf-8", "replace").replace("\r\n", "\n"))
                    return int(m.group(2))
        sys.stderr.write("시간 초과. 받은 것: %r\n" % buf[-400:])
        return 124
    finally:
        os.close(fd)


def take_turn(limit=90):
    """포트를 둘이 함께 열면 글자가 섞인다. 다른 sh3gs 가 쓰는 동안 기다린다."""
    # 임시 폴더는 launchd 와 터미널이 다를 수 있어 자리를 고정한다
    f = open(os.path.expanduser("~/Library/Caches/sh3gs.lock"), "w")
    end = time.time() + limit
    while True:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return f
        except OSError:
            if time.time() > end:
                sys.exit("다른 작업이 %d초 넘게 3GS 포트를 쓰고 있다" % limit)
            time.sleep(0.2)


args = sys.argv[1:]
wait, timeout = 0, 30
while args and args[0] in ("--wait", "--timeout"):
    if args[0] == "--wait":
        wait = float(args[1])
    else:
        timeout = float(args[1])
    args = args[2:]
end = time.time() + wait
port = find_port()
while not port and time.time() < end:
    time.sleep(1)
    port = find_port()
if not port:
    sys.exit("3GS 리눅스(%s)의 시리얼 포트가 없다" % PRODUCT)
if args == ["--port"]:
    print(port)
    sys.exit(0)
turn = take_turn()
if args[:1] == ["--push"]:
    sys.exit(push(port, args[1], args[2], "755" if args[3:] == ["x"] else "644"))
if args[:1] == ["--pull"]:
    sys.exit(pull(port, args[1], args[2]))
sys.exit(run(port, " ".join(args), timeout))
