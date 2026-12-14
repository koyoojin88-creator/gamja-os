# SPDX-License-Identifier: GPL-3.0-or-later
"""시험에서 뜬 그림을 한 장으로 모은다. 인자: 그림 폴더, 무늬, 결과 PNG, 한 줄 개수"""
import glob, sys
from PIL import Image
fs = sorted(glob.glob(sys.argv[1] + "/" + sys.argv[2])); n = int(sys.argv[4])
w = Image.new("RGB", (330 * n, 490 * ((len(fs) + n - 1) // n)), (90, 90, 90))
for i, f in enumerate(fs):
    w.paste(Image.open(f), (330 * (i % n) + 5, 490 * (i // n) + 5))
w.save(sys.argv[3]); print(len(fs), "장")
