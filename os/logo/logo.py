# SPDX-License-Identifier: GPL-3.0-or-later
"""감자 OS 로고(한 색 도형). python3 logo.py 결과폴더 → 후보마다 SVG, 견줌표 sheet.png
감자 OS 의 로고는 "나-싹 난 감자"다. mkassets.py 는 투명 바탕 그림 os/logo/logo.png 를 읽는다.
모양을 고치면 이 파일을 다시 돌려 결과폴더의 logo.png 를 os/logo/ 에 옮긴다.
좌표는 200×200 칸. 색은 fill 하나만 바꾸면 된다. 윤곽은 손으로 찍은 점을 푸리에 낮은 차수만 남겨 매끈하게 폈다."""
import cmath, math, pathlib, subprocess, sys

CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
TAN = "#DDA963"


def spline(p, per=40):
    out, n = [], len(p)
    for i in range(n):
        a, b, c, d = p[i - 1], p[i], p[(i + 1) % n], p[(i + 2) % n]
        for k in range(per):
            t = k / per
            out.append(tuple(.5 * (2 * b[j] + (c[j] - a[j]) * t + (2 * a[j] - 5 * b[j] + 4 * c[j] - d[j]) * t * t
                                   + (3 * b[j] - a[j] - 3 * c[j] + d[j]) * t ** 3) for j in (0, 1)))
    return out


def smooth(p, keep, w, cx, cy):
    """점을 이은 윤곽에서 keep 차까지만 남기고, 폭 w 로 맞춰 (cx, cy) 에 놓은 닫힌 베지어 길"""
    s = spline(p)
    d = [0.0]
    for a, b in zip(s, s[1:] + s[:1]):
        d.append(d[-1] + math.dist(a, b))
    z, j = [], 0
    for i in range(360):                            # 길이가 같은 간격으로 다시 찍는다
        t = d[-1] * i / 360
        while d[j + 1] < t:
            j += 1
        a, b, u = s[j], s[(j + 1) % len(s)], (t - d[j]) / (d[j + 1] - d[j] or 1)
        z.append(complex(a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u))
    co = {k: sum(v * cmath.exp(-1j * math.tau * k * i / 360) for i, v in enumerate(z)) / 360 for k in range(-keep, keep + 1)}
    f = lambda t: sum(c * cmath.exp(1j * t * k) for k, c in co.items())
    g = lambda t: sum(1j * k * c * cmath.exp(1j * t * k) for k, c in co.items())
    xs, ys = [f(i / 57).real for i in range(359)], [f(i / 57).imag for i in range(359)]
    m, ox, oy = w / (max(xs) - min(xs)), (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
    q = lambda v: f"{(v.real - ox) * m + cx:.2f} {(v.imag - oy) * m + cy:.2f}"
    n, h = 16, math.tau / 16
    out = "M" + q(f(0))
    for i in range(n):
        a, b = i * h, (i + 1) * h
        out += "C" + " ".join((q(f(a) + g(a) * h / 3), q(f(b) - g(b) * h / 3), q(f(b))))
    return out + "Z"


PTS = [(28, 98), (44, 68), (72, 52), (102, 51), (130, 44), (160, 50), (180, 74), (184, 104), (170, 132), (144, 149), (114, 158), (84, 168), (52, 162), (30, 136)]


def leaf(x, y, l, w, ang):
    return f'<path transform="translate({x} {y}) rotate({ang})" d="M0 0C{l*.16:.2f} {-w} {l*.66:.2f} {-w} {l} 0C{l*.66:.2f} {w*.7:.2f} {l*.22:.2f} {w*.7:.2f} 0 0Z"/>'


def eye(x, y, w, ang, t):
    return f'<path transform="translate({x} {y}) rotate({ang})" d="M{-w} 0Q0 {w*.95:.2f} {w} 0" fill="none" stroke="#000" stroke-width="{t}" stroke-linecap="round"/>'


def mark(b, holes, extra=""):
    return f'<mask id="m" maskUnits="userSpaceOnUse" x="0" y="0" width="200" height="200"><path d="M0 0H200V200H0Z" fill="#fff"/>{holes}</mask><path mask="url(#m)" d="{b}"/>{extra}'


def sprout(x, y, ang):
    return (f'<g transform="translate({x} {y}) rotate({ang})"><path d="M-4 8C-3 -4 -3 -14 -2 -24L4 -24C3 -14 4 -4 6 8Z"/>'
            + leaf(0, -22, 37, 15, -30) + leaf(2, -22, 28, 12, 207) + "</g>")


A, B = smooth(PTS, 3, 176, 100, 100), smooth(PTS, 3, 160, 100, 122)
GIYEOK = '<path d="M72 74H128Q129 112 92 136" fill="none" stroke="#000" stroke-width="16" stroke-linejoin="round" stroke-linecap="round"/>'
MARKS = {
    "가-감자 눈": mark(A, eye(64, 98, 12, -8, 8.5) + eye(132, 82, 12, -18, 8.5) + eye(105, 118, 12, -13, 8.5)),
    "나-싹 난 감자": mark(B, eye(67, 121, 11, -8, 7.8) + eye(129, 106, 11, -18, 7.8) + eye(104.5, 139, 11, -13, 7.8), sprout(122, 68, 4)),
    "다-기역 감자": mark(A, GIYEOK),
}


def svg(v, size, col, uid=""):
    v = v.replace('id="m"', f'id="m{uid}"').replace("url(#m)", f"url(#m{uid})")
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" viewBox="0 0 200 200" fill="{col}">{v}</svg>'


def shot(html, png, w, h):
    f = png.with_suffix(".html")
    f.write_text(html)
    subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--default-background-color=00000000",
                    f"--screenshot={png}", f"--window-size={w},{h}", f.as_uri()], capture_output=True, timeout=90, check=True)


if __name__ == "__main__":
    out = pathlib.Path(sys.argv[1]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    cards = ""
    for i, (k, v) in enumerate(MARKS.items()):
        (out / f"{k}.svg").write_text(svg(v, 200, TAN))
        cards += (f'<div><div class="p"><div style="height:104px"></div>{svg(v, 168, TAN, f"a{i}")}<b>감자 OS</b><i>Gamja OS 1.0 프렌치 프라이</i></div>'
                  f'<div class="r"><span class="w">{svg(v, 84, "#1b1714", f"b{i}")}</span><span class="k">{svg(v, 84, "#f4f1ec", f"c{i}")}</span>'
                  f'<span class="k">{svg(v, 34, TAN, f"d{i}")}</span></div><p>{k}</p></div>')
    shot('<meta charset="utf-8"><style>body{margin:24px;background:#24272e;font:20px "Apple SD Gothic Neo";color:#e6e6e6;display:flex;gap:24px}'
         '.p{width:320px;height:480px;background:#0b0e14;display:flex;flex-direction:column;align-items:center}.p b{font-size:27px;margin-top:20px;color:#f2f2f2}.p i{font-style:normal;font-size:16px;color:#dda963;margin-top:8px}'
         '.r{display:flex}.r span{flex:1;display:flex;align-items:center;justify-content:center;height:110px}.w{background:#f7f4ee}.k{background:#0b0e14}p{margin:12px 0;text-align:center}</style>' + cards,
         out / "sheet.png", 1056, 690)
    shot('<style>html,body{margin:0;background:transparent}svg{display:block}</style>' + svg(MARKS["나-싹 난 감자"], 1024, TAN), out / "logo.png", 1024, 1024)
