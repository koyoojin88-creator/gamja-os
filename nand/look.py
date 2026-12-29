#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""nand.c 가 떠 온 쪽들을 맥에서 풀어 본다. 내용은 찍지 않고 종류와 개수만 찍는다.

  python3 -I nand/look.py 뜬파일... [--tar 시스템영역.tar]   파일 내용이 든 쪽이 백업의 것과 같은지까지 본다
  python3 -I nand/look.py --selftest

암호를 푸는 열쇠 둘과 시작 값(IV), 꼬리표를 섞는 표는 openiBoot(h2fmi.c)에 공개된 것이고 기기마다 같다.
사용자 영역의 파일은 기기마다 다른 열쇠로 한 번 더 잠겨 있어 여기서 풀리지 않는다.
"""
import collections, hashlib, struct, subprocess, sys, tarfile, zlib

PAGE, HEAD, PER_BLOCK, CHUNK = 8192, 32, 128, 4096
META_KEY = struct.pack("<4I", 0xAB42A792, 0xBF69C908, 0x12946C00, 0xA579CCD3)
DATA_KEY = struct.pack("<4I", 0x95AE5DF6, 0x426C900E, 0x58CC54B2, 0xCEEE78FC)
KINDS = {0x04: "색인", 0x08: "닫힌 블록의 목차", 0x10: "자료", 0x20: "FTL 정리 표시", 0x40: "표지", 0x80: "VFL"}
SIGNS = (b"NANDDRIVERSIGN", b"DEVICEINFOBBT", b"DEVICEUNIQUEINFO")  # 표지의 이름만 찍는다. 뒤따르는 값은 이 폰만의 것일 수 있다
STATE = {0: "읽음", 1: "빈 쪽", 2: "고치지 못함"}


def table():
    v, t = 0x50F4546A, []
    for _ in range(256):
        for _ in range(763):
            v = (0x19660D * v + 0x3C6EF35F) & 0xFFFFFFFF
        t.append(v)
    return t


T = table()
FILL = b"\xa5" * 10  # 끝 블록들의 특수한 쪽은 꼬리표가 모두 a5 다


def whiten(meta, page):  # 한 번 더 하면 되돌아온다
    w = struct.unpack("<3I", (meta + b"\0\0")[:12])
    return struct.pack("<3I", *(x ^ T[(i + page) % 256] for i, x in enumerate(w)))[:10]


def plain_meta(recs):
    """꼬리표를 섞는 칩과 섞지 않는 칩이 있다(표지 쪽의 깃발이 정한다. 이 3GS 는 섞지 않는다). 늘 0 인 아홉째 칸이 0 인 쪽이 많은 편을 고른다"""
    r = [(m, p) for _, p, st, m, _ in recs if st == 0 and m != FILL]
    return sum(m[8] == 0 for m, _ in r) >= sum(whiten(m, p)[8] == 0 for m, p in r)


def iv(n):
    out = b""
    for _ in range(4):
        n = (n >> 1) ^ 0x80000061 if n & 1 else n >> 1
        out += struct.pack("<I", n)
    return out


def ecb(key, data):
    p = subprocess.run(["/usr/bin/openssl", "enc", "-d", "-aes-128-ecb", "-nopad", "-K", key.hex()], input=data, capture_output=True)
    if p.returncode or len(p.stdout) != len(data):
        raise SystemExit("openssl 실패: " + p.stderr.decode())
    return p.stdout


def unlock(key, items):
    """[(번호, 8192바이트)] 를 한꺼번에 푼다. CBC 는 ECB 로 푼 것에 앞 암호문을 더한 것과 같다"""
    if not items:
        return []
    raw, out = ecb(key, b"".join(d for _, d in items)), []
    for i, (n, d) in enumerate(items):
        a, b = int.from_bytes(raw[i * PAGE:(i + 1) * PAGE], "big"), int.from_bytes(iv(n) + d[:-16], "big")
        out.append((a ^ b).to_bytes(PAGE, "big"))
    return out


def records(path):
    b = open(path, "rb").read()
    if not b or len(b) % (HEAD + PAGE):
        raise SystemExit(f"{path}: 크기가 맞지 않는다")
    for o in range(0, len(b), HEAD + PAGE):
        magic, chip, page, state, fixed, _, meta, ecc = struct.unpack_from("<4s3I2B10sI", b, o)
        if magic != b"NPG1" or state > 2:
            raise SystemExit(f"{path}: {o} 에 머리가 없다")
        yield chip, page, state, meta, b[o + HEAD:o + HEAD + PAGE]


def digest(b):
    return hashlib.blake2b(b, digest_size=12).digest()


def tar_chunks(path):
    seen = set()
    with tarfile.open(path) as t:
        for m in t:
            if m.isreg() and m.size >= CHUNK:
                f = t.extractfile(m)
                while len(b := f.read(CHUNK)) == CHUNK:
                    if len(set(b)) > 8:  # 0 으로만 찬 조각은 어디에나 있어 증거가 못 된다
                        seen.add(digest(b))
    return seen


def loose(b):  # 풀린 글이면 다시 눌러 줄어든다. 잠긴 것은 줄지 않는다
    return len(zlib.compress(b, 1)) < len(b) * 0.95


def look(paths, tar=None):
    recs = [r for p in paths for r in records(p)]
    plain = plain_meta(recs)
    r = {"쪽": len(recs), "상태": collections.Counter(), "꼬리표": "그대로" if plain else "섞임", "종류": collections.Counter(), "표지": collections.Counter(), "칩": collections.Counter()}
    data, sysp = [], []
    for chip, page, state, meta, body in recs:
        r["상태"][STATE[state]] += 1
        r["칩"][chip] += state == 0
        if state:
            continue
        if meta == FILL:
            r["종류"]["특수"] += 1
            sysp.append((0, page, body))
            continue
        lpn, usn, _, kind = struct.unpack("<2I2B", meta if plain else whiten(meta, page))
        r["종류"][next((v for k, v in KINDS.items() if kind & k), "모름")] += 1
        (data if kind & 0x10 and not kind & 0x80 else sysp).append((lpn, page, body))
    text = unlock(DATA_KEY, [(n, b) for n, _, b in data])
    other = unlock(META_KEY, [(p, b) for _, p, b in sysp])
    r["표지"].update(n.decode() for b in other for n in SIGNS if b.startswith(n))
    r["풀어서 줄어드는 자료 쪽"] = sum(map(loose, text)), len(text)
    r["안 풀고도 줄어드는 자료 쪽"] = sum(loose(b) for _, _, b in data), len(text)
    r["풀어서 줄어드는 그 밖의 쪽"] = sum(map(loose, other)), len(other)
    if tar:
        seen = tar_chunks(tar)
        hit = [sum(digest(b[i:i + CHUNK]) in seen for i in (0, CHUNK)) for b in text]
        r["백업의 파일과 같은 자료 쪽"] = sum(h > 0 for h in hit), len(text)
        r["두 조각이 다 같은 쪽"] = sum(h == 2 for h in hit), len(text)
    return r


def show(r):
    for k, v in r.items():
        print(f"{k}: " + (", ".join(f"{a} {b}" for a, b in sorted(v.items(), key=str)) if isinstance(v, dict) else
                          f"{v[0]} / {v[1]}" if isinstance(v, tuple) else str(v)))


def selftest(mix):
    import io, os, random, tempfile

    def lock(key, n, d):
        return subprocess.run(["/usr/bin/openssl", "enc", "-e", "-aes-128-cbc", "-nopad", "-K", key.hex(), "-iv", iv(n).hex()],
                              input=d, capture_output=True, check=True).stdout

    # 열쇠의 바이트 차례: 다른 공개 도구(iphone-dataprotection)가 적은 글자와 같아야 한다
    assert META_KEY.hex() == "92a742ab08c969bf006c9412d3cc79a5" and DATA_KEY.hex() == "f65dae950e906c42b254cc58fc78eece"
    assert iv(0) == bytes(16) and iv(1) == struct.pack("<4I", 0x80000061, 0xC0000051, 0xE0000049, 0xF0000045)
    rnd, rows, files = random.Random(3), [], []
    words = [b"potato", b"french", b"fries", b"gamja", b"iphone"]
    text = lambda: b" ".join(rnd.choice(words) for _ in range(3000))[:PAGE]
    for i in range(12):
        body, page, lpn = text(), rnd.randrange(530000), rnd.randrange(1 << 21)
        kind = 0x10 if i < 8 else 0x04 if i < 11 else 0x80
        if i == 11:
            body = b"NANDDRIVERSIGN\0\0" + body[16:]
        if i < 5:
            files.append(body)
        enc = lock(DATA_KEY, lpn, body) if i < 8 else lock(META_KEY, page, body)
        meta = struct.pack("<2I2B", lpn, 7, 0, kind) if i < 11 else FILL
        rows.append(struct.pack("<4s3I2B10sI", b"NPG1", i % 4, page, 0, 1, 0, whiten(meta, page) if mix and i < 11 else meta, 0) + enc)
    rows.append(struct.pack("<4s3I2B10sI", b"NPG1", 0, 5, 1, 0, 0, b"\xff" * 10, 0x40) + b"\xff" * PAGE)
    with tempfile.TemporaryDirectory() as d:
        p, q = os.path.join(d, "p"), os.path.join(d, "t.tar")
        open(p, "wb").write(b"".join(rows))
        with tarfile.open(q, "w") as t:
            m = tarfile.TarInfo("a")
            m.size = PAGE * 5
            t.addfile(m, io.BytesIO(b"".join(files)))
        r = look([p], q)
    show(r)
    assert r["표지"] == {"NANDDRIVERSIGN": 1} and r["꼬리표"] == ("섞임" if mix else "그대로") and r["종류"] == {"자료": 8, "색인": 3, "특수": 1} and r["상태"] == {"읽음": 12, "빈 쪽": 1}
    assert r["두 조각이 다 같은 쪽"] == (5, 8) and r["풀어서 줄어드는 자료 쪽"] == (8, 8) and r["안 풀고도 줄어드는 자료 쪽"] == (0, 8)
    print("됨")


if __name__ == "__main__":
    a = sys.argv[1:]
    if a == ["--selftest"]:
        selftest(False)
        selftest(True)
    elif a and a[0] != "--tar":
        i = a.index("--tar") if "--tar" in a else len(a)
        show(look(a[:i], a[i + 1] if i < len(a) else None))
    else:
        raise SystemExit(__doc__)
