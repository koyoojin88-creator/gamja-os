#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""저장 칩(NAND)에서 iOS 시스템 영역의 파일을 찾아 읽는다. 폰의 nand(nand.c)가 쪽을 읽고 나머지는 맥에서 한다. 쓰지 않는다.

  python3 -I nand/files.py info                    층마다 읽은 결과
  python3 -I nand/files.py ls [앞부분]             파일 이름과 크기
  python3 -I nand/files.py get 경로 맥파일         파일 하나를 꺼낸다(권한 600)
  python3 -I nand/files.py check 시스템영역.tar 쪽수  아무 파일이나 골라 백업과 바이트까지 견준다
  python3 -I nand/files.py --selftest              만든 칩으로 시험한다(폰 없이, 맥에서만)

폰에 /tmp/nand 가 있어야 한다. 층은 아래에서 위로 다섯이다(근거는 docs/hardware.md '저장 칩(NAND)').
  VSVFL 불량 블록을 예비 블록으로 바꿔치기 → YAFTL 논리 쪽 번호를 자리로 → LwVM 파티션 → HFS+ 파일 → 압축(decmpfs)
VSVFL·YAFTL·LwVM 의 꼴은 openiBoot 를 보고 썼고, HFS+ 는 애플의 공개 문서(TN1150)의 꼴이다.
사용자 영역(Data)은 기기마다 다른 열쇠로 한 번 더 잠겨 있어 열지 않는다. 읽은 쪽은 out/nand/cache 에 권한 600 으로 쌓인다.
"""
import collections, concurrent.futures, ctypes, io, os, random, stat, struct, subprocess, sys, tarfile, time, unicodedata, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from look import DATA_KEY, HEAD, META_KEY, PAGE, iv, unlock  # noqa: E402

CHIPS, PPB, BLOCKS = 4, 128, 4148
SPAN = CHIPS * PPB  # 묶음 블록 하나의 쪽 수
ORDER = (0, 2, 1, 3)  # 묶음 안의 차례 → nand.c 의 칩 번호(버스를 번갈아 쓴다)
NONE = 0xFFFFFFFF
INDEX, CLEAN, DATA, VFL = 0x04, 0x20, 0x10, 0x80


def die(s):
    raise SystemExit(s)


class Phone:
    """쪽을 폰에서 읽어 파일로 쌓는다. 칩의 내용이 바뀌면(iOS 를 켜면) 다시 읽도록 folder() 뒤의 것만 다시 쓴다"""

    def __init__(self):
        self.at, self.dir, self.list = {}, None, None
        self.root = os.path.join(HERE, "..", "out", "nand", "cache")
        os.makedirs(self.root, mode=0o700, exist_ok=True)
        self.folder("open")
        for f in os.listdir(self.dir):  # 맨 아래층은 늘 새로 읽는다
            os.unlink(os.path.join(self.dir, f))
        self.at, self.used = {}, False

    def close(self):
        if self.used:
            self.sh("rm -f /tmp/nand.out /tmp/nand.list")

    def folder(self, name):
        self.dir = os.path.join(self.root, name)
        os.makedirs(self.dir, mode=0o700, exist_ok=True)
        for f in sorted(os.listdir(self.dir)):
            if f.endswith(".npg"):
                self.add(os.path.join(self.dir, f))

    def add(self, path):
        with open(path, "rb") as f:
            for i in range(os.path.getsize(path) // (HEAD + PAGE)):
                f.seek(i * (HEAD + PAGE))
                magic, chip, page, state, _, _, meta, _ = struct.unpack("<4s3I2B10sI", f.read(HEAD))
                if magic != b"NPG1":
                    die(f"{path}: 머리가 없다")
                self.at[chip, page] = path, i, state, meta

    def sh(self, *a):
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "..", "port", "boot", "sh3gs.py"), *a], capture_output=True, text=True)
        if r.returncode:
            die("폰과 말하지 못했다: " + r.stdout + r.stderr)
        return r.stdout

    def need(self, spots):
        todo = [s for s in dict.fromkeys(spots) if s not in self.at]
        for i in range(0, len(todo), 4000):
            part, t = todo[i:i + 4000], time.time()
            lst, out = os.path.join(self.dir, "list"), os.path.join(self.dir, f"{time.time_ns()}.npg")
            lines = [f"{c} {p}" for c, p in part]
            make = "printf '%s\\n' '" + "' '".join(lines) + "' >/tmp/nand.list; "
            if len(lines) > 30:  # 폰과 한 번 말하는 데 1초쯤 든다. 짧은 목록은 명령에 실어 한 번을 줄인다
                make = ""
                with open(lst, "w") as f:
                    f.write("\n".join(lines) + "\n")
                self.sh("--push", lst, "/tmp/nand.list")
            said = self.sh("--timeout", "100", make + "rm -f /tmp/nand.out; /tmp/nand list /tmp/nand.out /tmp/nand.list | tail -2")
            if said.split()[-1:] != ["됨"]:
                die("폰의 nand 가 실패했다: " + said)
            self.sh("--pull", "/tmp/nand.out", out)
            self.used = True
            self.add(out)
            print(f"  폰에서 {len(part)}쪽, {time.time() - t:.1f}초", file=sys.stderr, flush=True)

    def get(self, spot):
        path, i, state, meta = self.at[spot]
        with open(path, "rb") as f:
            f.seek(i * (HEAD + PAGE) + HEAD)
            return state, meta, f.read(PAGE)


class Chip:
    """VSVFL 과 YAFTL: 논리 쪽 번호로 읽는다"""

    def __init__(self, src):
        self.src = src
        self.open_vfl()
        self.open_ftl()

    def system(self, spots):
        """관리 쪽 여럿을 푼다. 빈 쪽은 None"""
        self.src.need(spots)
        got = [(s, *self.src.get(s)) for s in spots]
        if any(state == 2 for _, state, _, _ in got):
            die("관리 쪽 가운데 고치지 못한 것이 있다")
        text = iter(unlock(META_KEY, [(s[1], b) for s, state, _, b in got if not state]))
        return [None if state else (struct.unpack("<2I2B", m), next(text)) for _, state, m, _ in got]

    def open_vfl(self):
        self.src.need([(c, b * PPB + p) for c in range(CHIPS) for b in range(1, 5) for p in range(0, PPB, 8)])  # 대개 여기 있다
        first = self.system([(c, b * PPB) for c in range(CHIPS) for b in range(1, 17)])
        self.swap, best = [], None
        for c in range(CHIPS):
            hit = next((x[1] for x in first[c * 16:c * 16 + 16] if x and x[0][3] == VFL), None) or die(f"칩 {c}: 관리 블록이 없다")
            # 같은 글을 여덟 쪽씩 되풀이해 적으므로 여덟째마다 본다
            new = None
            for x in self.system([(c, b * PPB + p) for b in struct.unpack_from("<4H", hit, 0x68E) if b < BLOCKS for p in range(0, PPB, 8)]):
                if x and x[0][3] == VFL:
                    w = struct.unpack_from("<512I", x[1])
                    s = q = 0
                    for v in w[:510]:
                        s, q = s + v, q ^ v
                    if (s + 0xAABBCCDD) & NONE == w[510] and q ^ 0xAABBCCDD == w[511] and (new is None or w[0] > new[0]):
                        new = w[0], x[1]
            if not new:
                die(f"칩 {c}: 검사합이 맞는 관리 정보가 없다")
            if struct.unpack_from("<I", new[1], 0x6DA)[0] != 0x10001:
                die("칩을 묶는 방식이 0x10001 이 아니다. 이 도구는 그것만 안다")
            usable, pool = struct.unpack_from("<2H", new[1], 0x696)
            table = struct.unpack_from(f"<{BLOCKS - pool}H", new[1], 0x26)
            self.swap.append({b: pool + i for i, b in enumerate(table) if b < 0xFFF0})
            if best is None or new[0] > best[0]:
                best = new[0], usable, struct.unpack_from("<3H", new[1], 0x69A)
        _, self.blocks, self.control = best

    def spot(self, v):
        c = ORDER[v % CHIPS]
        b = v // SPAN
        return c, self.swap[c].get(b, b) * PPB + v % SPAN // CHIPS

    def open_ftl(self):
        head = self.system([self.spot(b * SPAN) for b in self.control])
        b = max((x[0][1], b) for x, b in zip(head, self.control) if x and x[0][3] == CLEAN)[1]
        pages = self.system([self.spot(b * SPAN + p) for p in range(SPAN)])
        at = max((p for p, x in enumerate(pages) if x and x[1][:4] == b"CX01"), default=None)
        if at is None:
            die("YAFTL 의 저장된 목록이 없다")
        cx, up = pages[at][1], lambda n: -(-n // PAGE)
        self.total, = struct.unpack_from("<I", cx, 8)
        toc, tp, self.per = struct.unpack_from("<3H", cx, 0x5C)
        n = self.blocks
        size = 2 + 2 * tp + up(toc * 4) + up(n) + up(n * 2) + up(n * 4) + 2 * up(n * 2)
        # iOS 는 저장 칩을 다시 쓰기 시작할 때 목록 바로 뒤에 한 쪽을 더 적는다. 그러면 이 목록은 낡았다
        if any(x is None or x[0][3] != CLEAN for x in pages[at:at + size]) or at + size >= SPAN or pages[at + size] is not None:
            die("YAFTL 의 저장된 목록이 낡았다. 블록을 모두 훑어 다시 만드는 길은 아직 없다")
        t = at + 2 + 2 * tp
        self.index = struct.unpack(f"<{toc}I", b"".join(pages[t + i][1] for i in range(up(toc * 4)))[:toc * 4])
        self.usn, self.toc = pages[at][0][1], {}
        if hasattr(self.src, "folder"):
            self.src.folder(str(self.usn))

    def where(self, lpns):
        want = sorted({n // self.per for n in lpns} - set(self.toc))
        have = [i for i in want if self.index[i] != NONE]
        for i, x in zip(have, self.system([self.spot(self.index[i]) for i in have])):
            if not x or x[0][3] != INDEX or x[0][0] != i:
                die(f"색인 {i} 의 꼬리표가 다르다")
            self.toc[i] = struct.unpack(f"<{self.per}I", x[1][:self.per * 4])
        for i in want:
            self.toc.setdefault(i, (NONE,) * self.per)
        return [self.toc[n // self.per][n % self.per] for n in lpns]

    def read(self, lpns):
        """논리 쪽 여럿. 적힌 적 없는 쪽은 0 이다"""
        if any(n >= self.total for n in lpns):
            die("칩보다 뒤를 읽으려 한다")
        spots = [None if v == NONE else self.spot(v) for v in self.where(lpns)]
        self.src.need([s for s in spots if s])
        todo = []
        for n, s in zip(lpns, spots):
            if s:
                state, meta, body = self.src.get(s)
                lpn, _, _, kind = struct.unpack("<2I2B", meta)
                if state or lpn != n or not kind & DATA:
                    die(f"논리 쪽 {n} 을 읽지 못했다(상태 {state}, 꼬리표 {'같음' if lpn == n else '다름'})")
                todo.append((n, body))
        text = iter(unlock(DATA_KEY, todo))
        return [next(text) if s else bytes(PAGE) for s in spots]


class Disk:
    """LwVM: 파티션 안의 자리로 읽는다"""
    TYPE = bytes.fromhex("6A9088CF8AFD630AE351E24887E0B98B")

    def __init__(self, chip):
        self.chip = chip
        h = chip.read([0])[0]
        if h[:16] != self.TYPE:
            die("파티션 표(LwVM)가 아니다")
        self.size, n = struct.unpack_from("<QI", h, 32)
        self.shift = (self.size - 1 >> 10).bit_length()
        chunk, self.parts = struct.unpack_from("<1024H", h, 2048), []
        for i in range(n):
            o = 512 + 128 * i
            begin, end, attr = struct.unpack_from("<3Q", h, o + 32)
            self.parts.append((h[o + 56:o + 128].decode("utf-16le").split("\0")[0], end - begin, attr, {c & 0x3FF: j for j, c in enumerate(chunk) if j and c >> 12 == i}))

    def pages(self, part, at, n):
        """at 부터 n 바이트가 든 논리 쪽 번호들"""
        m, mask = self.parts[part][3], (1 << self.shift) - 1
        return [(m[x >> self.shift] << self.shift) + (x & mask) >> 13 for x in range(at & -PAGE, at + n, PAGE)]

    def read(self, part, runs):
        """[(자리, 길이)] 를 한꺼번에 읽어 잇는다"""
        runs = [r for r in runs if r[1]]
        lpns = [self.pages(part, *r) for r in runs]
        text = dict(zip(all := list(dict.fromkeys(p for l in lpns for p in l)), self.chip.read(all)))
        return b"".join(b"".join(text[p] for p in l)[at % PAGE:at % PAGE + n] for (at, n), l in zip(runs, lpns))


class Volume:
    """HFS+"""

    def __init__(self, disk, part=0):
        self.disk, self.part = disk, part
        name, _, attr, _ = disk.parts[part]
        if attr:
            die(f"{name} 은 이 폰만의 열쇠로 잠겨 있다")
        self.head = h = disk.read(part, [(1024, 512)])
        if h[:2] not in (b"H+", b"HX"):
            die("HFS+ 가 아니다")
        a, = struct.unpack_from(">I", h, 4)
        self.clean = bool(a & 0x100)
        self.nfile, self.ndir, self.bs, self.nblock, self.free = struct.unpack_from(">5I", h, 32)
        self.more, self.tables = {}, None
        for k, v in self.leaves(192):
            self.more.setdefault((k[0], struct.unpack_from(">I", k, 2)[0]), []).append((struct.unpack_from(">I", k, 6)[0], self.runs(v, 0)))

    @staticmethod
    def runs(b, o):
        e = struct.unpack_from(">16I", b, o)
        return [(e[i], e[i + 1]) for i in range(0, 16, 2) if e[i + 1]]

    def fork(self, b, o, fid=0, kind=0):
        """(크기, [(자리, 길이)])"""
        size, left, out = struct.unpack_from(">Q", b, o)[0], struct.unpack_from(">Q", b, o)[0], []
        for start, n in self.runs(b, o + 16) + [r for _, l in sorted(self.more.get((kind, fid), [])) for r in l]:
            out.append((start * self.bs, min(left, n * self.bs)))
            left -= out[-1][1]
        if left:
            die(f"파일 {fid} 의 조각이 모자라다")
        return size, out

    def leaves(self, at):
        """나무의 잎을 차례로. 머리의 at 자리에 그 파일의 조각이 적혀 있다"""
        size, runs = self.fork(self.head, at, {192: 3, 272: 4, 352: 8}[at])
        if not size:
            return
        b = self.disk.read(self.part, runs)
        n, = struct.unpack_from(">I", b, 24)
        ns, = struct.unpack_from(">H", b, 32)
        while n:
            node = b[n * ns:n * ns + ns]
            n, _, kind, _, cnt = struct.unpack_from(">IIbBH", node)
            if kind != -1:
                die("나무의 잎이 아니다")
            off = struct.unpack_from(f">{cnt + 1}H", node, ns - 2 * cnt - 2)[::-1]
            for i in range(cnt):
                r = node[off[i]:off[i + 1]]
                k, = struct.unpack_from(">H", r)
                yield r[2:2 + k], r[2 + k + (k & 1):]

    def scan(self):
        """{경로: (번호, 겉에 보이는 크기, 압축 머리, 목록의 기록)} 와 폴더 수. 보통 파일만"""
        if self.tables:
            return self.tables
        packed, dirs, files = {}, {}, []
        for k, v in self.leaves(352):
            fid, _, n = struct.unpack_from(">IIH", k, 2)
            if k[12:12 + 2 * n].decode("utf-16be") == "com.apple.decmpfs" and v[:4] == b"\0\0\0\x10":
                packed[fid] = v[16:16 + struct.unpack_from(">I", v, 12)[0]]
        for k, v in self.leaves(272):
            up, n = struct.unpack_from(">IH", k)
            name, kind = k[6:6 + 2 * n].decode("utf-16be"), struct.unpack_from(">H", v)[0]
            if kind == 1:
                dirs[struct.unpack_from(">I", v, 8)[0]] = up, name
            elif kind == 2 and stat.S_ISREG(struct.unpack_from(">H", v, 42)[0]):
                files.append((up, name, v))
        body = {name: v for _, name, v in files if name.startswith("iNode")}
        out = {}
        for up, name, v in files:
            if v[48:56] == b"hlnkhfs+":  # 하드 링크: 내용은 숨은 폴더의 iNode번호 에 있다
                v = body.get("iNode%d" % struct.unpack_from(">I", v, 44)) or die(f"{name}: 링크가 가리키는 파일이 없다")
            fid, way = struct.unpack_from(">I", v, 8)[0], [name]
            while up > 2:
                up, name = dirs[up]
                way.append(name)
            head = None
            if v[41] & 0x20:  # 압축 표시
                head = packed.get(fid)
                if not head or head[:4] != b"fpmc":
                    die(f"파일 {fid} 의 압축 머리가 없다")
            if way[-1].startswith("\0"):  # 그 숨은 폴더 자신
                continue
            out["/".join(reversed(way))] = fid, struct.unpack_from("<Q", head, 8)[0] if head else struct.unpack_from(">Q", v, 88)[0], head, v
        self.tables = out, len(dirs) - 1  # 맨 위 폴더는 세지 않는다
        return self.tables

    def stored(self, f):
        """내용이 실제로 놓인 조각들"""
        fid, _, head, v = f
        if not head:
            return self.fork(v, 88, fid)[1]
        return self.fork(v, 168, fid, 0xFF)[1] if struct.unpack_from("<I", head, 4)[0] == 4 else []

    def read(self, f):
        fid, size, head, _ = f
        raw = self.disk.read(self.part, self.stored(f))
        if head:
            kind, un = struct.unpack_from("<I", head, 4)[0], lambda b: b[1:] if b[0] & 15 == 15 else zlib.decompress(b)
            if kind == 3:  # 내용이 머리 바로 뒤에 있다
                raw = un(head[16:]) if size else b""
            elif kind == 4:  # 64KB 씩 눌러 자원 갈래에 두었다
                n, = struct.unpack_from("<I", raw, 260)
                raw = b"".join(un(raw[260 + a:260 + a + l]) for a, l in struct.iter_unpack("<2I", raw[264:264 + 8 * n]))
            else:
                die(f"파일 {fid}: 모르는 압축 {kind}")
        if len(raw) != size:
            die(f"파일 {fid}: 크기가 맞지 않는다")
        return raw


def info(v):
    c, d = v.disk.chip, v.disk
    print("바꿔치기한 블록(칩마다):", *(sum(b > 4 for b in s) for s in c.swap))  # 0~4 는 관리 블록의 자리라 뺀다
    print(f"묶음 블록 {c.blocks}, 논리 쪽 {c.total}, 저장된 목록은 온전하다")
    for name, size, attr, m in d.parts:
        print(f"파티션 {name}: {size / 1e6:.0f}MB, 조각 {len(m)}" + (", 잠김" if attr else ""))
    files, ndir = v.scan()
    print(f"파일 시스템 {v.head[:2].decode()}: 칸 {v.bs}바이트 × {v.nblock}, 빈칸 {v.free}, " + ("깨끗이 닫혔다" if v.clean else "닫히지 않았다. 일지에만 있는 변경은 보이지 않는다"))
    kinds = collections.Counter(struct.unpack_from("<I", f[2], 4)[0] if f[2] else 0 for f in files.values())
    print(f"보통 파일 {len(files)}(머리에 적힌 수 {v.nfile} 에는 심볼릭 링크와 장치 파일도 든다), 폴더 {ndir}(머리 {v.ndir}), 압축된 파일 {kinds[3] + kinds[4]}(머리 안 {kinds[3]}, 자원 갈래 {kinds[4]})")


def check(v, path, budget, seed):
    files, _ = v.scan()
    with tarfile.open(path) as t:
        back = {m.name.removeprefix("./"): m for m in t if m.isreg()}
        both = sorted(set(back) & set(files))
        print(f"백업의 파일 {len(back)}, 칩에도 있는 것 {len(both)}, 크기까지 같은 것 {sum(back[n].size == files[n][1] for n in both)}")
        random.Random(seed).shuffle(both)
        pick, pages = [], set()
        for n in both:
            p = {x for r in v.stored(files[n]) if r[1] for x in v.disk.pages(v.part, *r)}
            if len(pages | p) <= budget:
                pick.append(n)
                pages |= p
            if len(pick) == 3000:
                break
        v.disk.chip.read(sorted(pages))
        same, kind, size = collections.Counter(), collections.Counter(), 0
        for n in pick:
            b = v.read(files[n])
            ok = b == t.extractfile(back[n]).read()
            same[ok] += 1
            if not ok:
                print("다름:", n)
            kind[struct.unpack_from("<I", files[n][2], 4)[0] if files[n][2] else 0] += 1
            size += len(b)
    print(f"내용을 견준 파일 {len(pick)}({size / 1e6:.1f}MB, 칩에서 {len(pages)}쪽): 같음 {same[True]}, 다름 {same[False]}")
    print(f"그 가운데 그대로 {kind[0]}, 압축 머리 안 {kind[3]}, 압축 자원 갈래 {kind[4]}")
    return not same[False]


def selftest(keep=None):  # keep: 로더 시험(boot/test/run.sh)이 쓸 칩과 파일을 남길 폴더
    import tempfile

    def lock(key, n, d):
        return subprocess.run(["/usr/bin/openssl", "enc", "-e", "-aes-128-cbc", "-nopad", "-K", key.hex(), "-iv", iv(n).hex()], input=d, capture_output=True, check=True).stdout

    libc = ctypes.CDLL(None, use_errno=True)

    def press(path, b, kind):
        """iOS 6 때의 압축(zlib)으로 적는다. 요즘 맥의 ditto 는 다른 압축을 써서 손으로 만든다"""
        def attr(name, x):
            if libc.setxattr(path.encode(), name, x, ctypes.c_size_t(len(x)), 0, 0x20):  # 압축 머리를 숨기지 않게
                raise OSError(ctypes.get_errno(), name)

        squeeze = lambda x: zlib.compress(x, 9) if len(zlib.compress(x, 9)) < len(x) else b"\xff" + x
        open(path, "wb").close()
        attr(b"com.apple.decmpfs", b"fpmc" + struct.pack("<IQ", kind, len(b)) + (squeeze(b) if kind == 3 else b""))
        if kind == 4:
            z = [squeeze(b[i:i + 65536]) for i in range(0, len(b), 65536)]
            t, at = struct.pack("<I", len(z)), 4 + 8 * len(z)
            for x in z:
                t, at = t + struct.pack("<2I", at, len(x)), at + len(x)
            t += b"".join(z)
            attr(b"com.apple.ResourceFork", struct.pack(">4I", 256, 260 + len(t), 4 + len(t), 50).ljust(256, b"\0") + struct.pack(">I", len(t)) + t + bytes(50))
        os.chflags(path, 0x20)

    rnd = random.Random(5)
    words = [b"potato", b"french", b"fries", b"gamja", b"iphone"]
    text = lambda n: b" ".join(rnd.choice(words) for _ in range(n // 4))[:n]
    with tempfile.TemporaryDirectory() as d:
        img, mnt, tar = (os.path.join(d, x) for x in ("a.dmg", "m", "t.tar"))
        run = lambda *a: subprocess.run(a, check=True, capture_output=True)
        run("hdiutil", "create", "-size", "12m", "-fs", "Case-sensitive Journaled HFS+", "-volname", "T", "-layout", "NONE", img)
        os.mkdir(mnt)
        run("hdiutil", "attach", "-nobrowse", "-owners", "off", "-mountpoint", mnt, img)
        try:
            want = {"usr/lib/작은 파일": text(700), "usr/empty": b"", "usr/lib/one": text(8192), "z": text(300000), "small": text(900), "raw": rnd.randbytes(200000), "tiny": rnd.randbytes(40)}
            os.makedirs(os.path.join(mnt, "usr/lib"))
            for i in range(700):  # 사이사이를 비워 조각난 파일을 만든다
                open(os.path.join(mnt, f"f{i}"), "wb").write(b"x")
            for i in range(0, 700, 2):
                os.unlink(os.path.join(mnt, f"f{i}"))
            for n in range(1, 700, 2):
                want[f"f{n}"] = b"x"
            for n in ("usr/lib/작은 파일", "usr/empty", "usr/lib/one"):
                open(os.path.join(mnt, n), "wb").write(want[n])
            for n, kind in (("z", 4), ("raw", 4), ("small", 3), ("tiny", 3)):
                press(os.path.join(mnt, n), want[n], kind)
                # 자원 갈래에 든 옛 압축(4)은 요즘 맥이 읽지 못한다(EINVAL). 그 꼴이 맞는지는 폰의 실제 파일로 봤다
                assert kind == 4 or open(os.path.join(mnt, n), "rb").read() == want[n], "맥이 다르게 읽는다"
            os.link(os.path.join(mnt, "usr/lib/one"), os.path.join(mnt, "usr/two"))
            want["usr/two"] = want["usr/lib/one"]

            def put(n):
                with open(os.path.join(mnt, n), "wb") as f:
                    f.write(want[n])
                run("sync")

            extra = sorted(n for n in os.listdir(keep) if n.startswith("boot-")) if keep else []  # 로더 시험(boot/test)이 넣어 둔 묶음들
            want.update((n, open(os.path.join(keep, n), "rb").read()) for n in extra)
            late = [n for n in extra if n == "boot-good"]
            for n in extra:
                if n not in late:
                    put(n)
            run("sync")
            want["big"] = bytes((os.statvfs(mnt).f_bfree - 300) * 4096)  # 이어진 빈 자리를 다 쓰면 다음 파일은 틈새에 놓인다
            want["frag"] = text(800000)
            for n in ("big", "frag", *late):
                put(n)
            os.symlink("z", os.path.join(mnt, "link"))
            with tarfile.open(tar, "w") as t:
                for n, b in want.items():
                    m = tarfile.TarInfo(unicodedata.normalize("NFD", n))
                    m.size = len(b)
                    t.addfile(m, io.BytesIO(b))
        finally:
            run("hdiutil", "detach", mnt)
        vol = open(img, "rb").read()
        vol = vol[:12 << 20]

        # 파티션 표: 조각 번호를 뒤섞는다. Data 는 잠긴 것으로 적는다
        size, parts = 40 << 20, []
        shift = (size - 1 >> 10).bit_length()
        n0 = -(-len(vol) >> shift)
        slots = list(range(1, 600))
        rnd.shuffle(slots)
        chunk = [0xF000] + [0xFFFF] * 1023
        for i, j in enumerate(slots[:n0]):
            chunk[j] = i
        for i, j in enumerate(slots[n0:n0 + 5]):
            chunk[j] = 1 << 12 | i
        rec = lambda name, a, b, e: bytes(32) + struct.pack("<3Q", a, b, e) + name.encode("utf-16le").ljust(72, b"\0")
        head = (Disk.TYPE + bytes(16) + struct.pack("<QII", size, 2, 0)).ljust(512, b"\0") + rec("System", 0, len(vol), 0) + rec("Data", len(vol), size, 1 << 48)
        logical = {0: head.ljust(2048, b"\0") + struct.pack("<1024H", *chunk) + bytes(4096)}
        for i in range(0, len(vol), PAGE):
            if any(b := vol[i:i + PAGE]):  # 0 뿐인 쪽은 적지 않는다: 적힌 적 없는 쪽도 읽어 봐야 한다
                logical[(slots[i >> shift] << shift) + (i & (1 << shift) - 1) >> 13] = b

        # 칩: 자료는 20 번 묶음 블록부터, 색인은 10 번, 관리는 5·6·7 번. 몇 블록은 바꿔치기한다
        blocks, pool, usn = 3904, 3904, 100
        swap = [{0: 3904, 21: 3909}, {22: 3905}, {10: 3906, 7: 3907}, {6: 3904}]
        chips = {}

        def put(v, meta, body, key, n=None):
            c = ORDER[v % 4]
            b = v // SPAN
            spot = c, swap[c].get(b, b) * PPB + v % SPAN // 4
            chips[spot] = 0, struct.pack("<2I2B", *meta), body if key is None else lock(key, spot[1] if n is None else n, body)

        where = {}
        with concurrent.futures.ThreadPoolExecutor(8) as ex:
            for i, (n, b) in enumerate(zip(logical, ex.map(lambda x: lock(DATA_KEY, *x), logical.items()))):
                where[n] = 20 * SPAN + i
                put(where[n], (n, 7, 0, DATA), b, None)
        per, toc = 2048, 4
        index = [NONE] * toc
        for i in sorted({n // per for n in where}):
            index[i] = 10 * SPAN + i
            put(index[i], (i, 9, 0, INDEX), struct.pack(f"<{per}I", *(where.get(i * per + k, NONE) for k in range(per))), META_KEY)

        def context(at, u, table):
            cx = bytearray(PAGE)
            cx[:4] = b"CX01"
            struct.pack_into("<I", cx, 8, 6000)
            struct.pack_into("<3H", cx, 0x5C, toc, 1, per)
            for i in range(11):
                b = bytes(cx) if i == 0 else struct.pack(f"<{toc}I", *table).ljust(PAGE, b"\xff") if i == 4 else bytes(PAGE)
                put(at + i, (0, u, 0, CLEAN), b, META_KEY)

        put(5 * SPAN, (0, 40, 0, CLEAN), bytes(PAGE), META_KEY)
        put(6 * SPAN, (0, 30, 0, CLEAN), bytes(PAGE), META_KEY)
        context(7 * SPAN, 50, [NONE] * toc)  # 낡은 목록
        put(7 * SPAN + 11, (0, 51, 0, CLEAN), bytes(PAGE), META_KEY)
        context(7 * SPAN + 12, 52, index)
        for c in range(CHIPS):
            for step, (p, good) in enumerate(((0, True), (8, True), (16, c != 1))):  # 칩 1 은 마지막 것이 상했다
                w = bytearray(PAGE)
                struct.pack_into("<3I", w, 0, 10 + step * 4 + c, 100 - step, 0)
                table = [0xFFF0] * 820
                for b, r in swap[c].items() if step else ():
                    table[r - pool] = b
                struct.pack_into("<820H", w, 0x26, *table)
                struct.pack_into("<4H", w, 0x68E, 1, 2, 3, 4)
                struct.pack_into("<2H3H", w, 0x696, blocks, pool, *((5, 6, 7) if step else (0, 1, 2)))
                struct.pack_into("<I", w, 0x6DA, 0x10001)
                s = q = 0
                for x in struct.unpack_from("<510I", w):
                    s, q = s + x, q ^ x
                struct.pack_into("<2I", w, 0x7F8, s + 0xAABBCCDD + (not good) & NONE, q ^ 0xAABBCCDD)
                chips[c, PPB + p] = 0, struct.pack("<2I2B", 100 - step, NONE, 0, VFL), lock(META_KEY, PPB + p, bytes(w))

        class Fake:
            def need(self, spots):
                assert all(0 <= c < CHIPS and 0 <= p < BLOCKS * PPB for c, p in spots)

            def get(self, spot):
                return chips.get(spot, (1, b"\xff" * 10, b"\xff" * PAGE))

        v = Volume(Disk(Chip(Fake())))
        info(v)
        files, _ = v.scan()
        assert {n for n in files if not n.startswith(".")} == {unicodedata.normalize("NFD", n) for n in want}, "이름"
        kinds = {n: struct.unpack_from("<I", files[n][2], 4)[0] if files[n][2] else 0 for n in ("z", "raw", "small", "tiny", "frag")}
        assert kinds == {"z": 4, "raw": 4, "small": 3, "tiny": 3, "frag": 0}, kinds
        assert len(v.stored(files["frag"])) > 8, "조각"
        for n, b in want.items():
            assert v.read(files[unicodedata.normalize("NFD", n)]) == b, n
        assert check(v, tar, 100000, 1)

        # 폰에서 도는 find.c 도 같은 칩을 읽게 한다
        prog, dump, got = (os.path.join(d, x) for x in ("find", "dump", "got"))
        os.mkdir(got)
        run("cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-o", prog,
            os.path.join(HERE, "find.c"), os.path.join(HERE, "test", "find_test.c"))

        def find(*names, **env):
            with open(dump, "wb") as f:
                for (c, p), (state, meta, body) in chips.items():
                    f.write(struct.pack("<4s3I2B10sI", b"NPG1", c, p, state, 0, 0, meta, 0) + body)
            r = subprocess.run([prog, dump, *(x for i, n in enumerate(names) for x in (n, os.path.join(got, str(i))))], capture_output=True, text=True, env={**os.environ, **env})
            assert r.returncode in (0, 1), r.stdout + r.stderr
            return r.returncode, r.stdout

        stale = lambda: put(7 * SPAN + 23, (0, 53, 0, CLEAN), bytes(PAGE), META_KEY)  # iOS 가 다시 쓰기 시작했다는 표시
        plain = [n for n in want if n not in ("z", "raw", "small", "tiny")]
        code, said = find(*(unicodedata.normalize("NFD", n) for n in plain))
        assert code == 0, said
        for i, n in enumerate(plain):
            assert open(os.path.join(got, str(i)), "rb").read() == want[n], n
        print("find.c 로 읽은 파일", len(plain), said.strip())
        if keep:
            for n, b in (("chip", open(dump, "rb").read()), ("frag", want["frag"])):
                open(os.path.join(keep, n), "wb").write(b)
            stale()
            find()
            os.replace(dump, os.path.join(keep, "chip-old"))
            return
        for n, why in (("z", "눌러 담은"), ("link", "보통 파일이"), ("usr", "보통 파일이"), ("", "보통 파일이"), ("usr/none", "없다"), ("f1/x", "없다"), ("USR/two", "없다"), ("/usr//two", None), ("\xff", "없다")):
            code, said = find(n)
            assert code == (why is not None) and (why or "") in said, (n, said)

        def fails(why, change):
            saved = dict(chips)
            change()
            code, said = find(*plain)
            assert code == 1 and why in said, (why, said)
            try:
                x = Volume(Disk(Chip(Fake())))
                for f in x.scan()[0].values():
                    x.read(f)
            except SystemExit as e:
                assert why in str(e), (why, e)
            else:
                raise AssertionError("걸러야 했다: " + why)
            finally:
                chips.clear()
                chips.update(saved)

        fails("낡았다", stale)
        saved = dict(chips)  # 낡은 목록을 받겠다고 하면 마지막 목록으로 읽는다. 목록이 하나도 없으면 그래도 거절한다
        assert "낡은 목록" not in find("frag", OLD="1")[1]
        stale()
        os.unlink(os.path.join(got, "0"))
        code, said = find("frag", OLD="1")
        assert code == 0 and "낡은 목록" in said and open(os.path.join(got, "0"), "rb").read() == want["frag"], said
        put(7 * SPAN, (0, 50, 0, CLEAN), bytes(PAGE), META_KEY)
        code, said = find("frag", OLD="1")
        assert code == 1 and "낡았다" in said, said
        chips.clear()
        chips.update(saved)
        fails("검사합", lambda: [chips.pop((2, PPB + p)) for p in (0, 8, 16)] and chips.update({(2, PPB): (0, struct.pack("<2I2B", 1, 1, 0, VFL), lock(META_KEY, PPB, struct.pack("<I", 1).ljust(PAGE, b"\1")))}))
        some = where[max(where)]
        fails("읽지 못했다", lambda: put(some, (1, 7, 0, DATA), bytes(PAGE), DATA_KEY, 1))
        fails("색인", lambda: put(index[0], (3, 9, 0, INDEX), bytes(PAGE), META_KEY))
        # 상한 자료에도 죽지 않는지: 아무 쪽이나 엉뚱한 글로 바꾼다. 검사기(ASAN)가 넘치는 읽기를 잡는다
        saved = dict(chips)
        tree = sorted(where)[:40]
        for _ in range(60):
            n = rnd.choice(tree)
            b = bytearray(logical[n])
            for _ in range(rnd.choice((1, 4, 40))):
                b[rnd.randrange(PAGE)] = rnd.choice((0, 1, 127, 128, 255, rnd.randrange(256)))
            put(where[n], (n, 7, 0, DATA), bytes(b), DATA_KEY, n)
            find("usr/two", "frag", "f699")
            chips.clear()
            chips.update(saved)
        try:
            Volume(Disk(Chip(Fake())), 1)
        except SystemExit as e:
            assert "잠겨" in str(e)
        else:
            raise AssertionError("잠긴 파티션을 열었다")
    print("됨")


def main(a):
    if a[:1] == ["--selftest"] and len(a) < 3:
        return selftest(*a[1:])
    if not (a == ["info"] or a[:1] == ["ls"] and len(a) < 3 or a[:1] in (["get"], ["check"]) and len(a) == 3):
        die(__doc__)
    os.umask(0o077)
    phone = Phone()
    try:
        return do(Volume(Disk(Chip(phone))), a)
    finally:
        phone.close()


def do(v, a):
    if a[0] == "info":
        info(v)
    elif a[0] == "ls":
        for n, f in sorted(v.scan()[0].items()):
            if n.startswith("".join(a[1:]).lstrip("/")):
                print(f"{f[1]:>10} {n}")
    elif a[0] == "get":
        f = v.scan()[0].get(a[1].lstrip("/")) or die("그런 파일이 없다")
        b = v.read(f)
        with open(a[2], "xb") as o:
            o.write(b)
        print(f"{len(b)}바이트")
    elif not check(v, a[1], int(a[2]), time.time_ns()):
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
