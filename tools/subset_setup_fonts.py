"""설치 화면에 쓰는 글자만 남긴 작은 글꼴을 만듦 (설치 파일 크기를 줄이려고).
글꼴은 SIL OFL 1.1 이라 일부만 남겨 함께 배포할 수 있음.
  python tools/subset_setup_fonts.py <출력 폴더>"""
import os, re, sys
from fontTools import subset

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "setup-fonts")
os.makedirs(out, exist_ok=True)
src = open(os.path.join(ROOT, "setup", "setup.cpp"), encoding="utf-8").read()
chars = set(ch for ch in src if ord(ch) > 0x7E)
chars |= set(chr(c) for c in range(0x20, 0x7F))
chars |= set("·→…%·")
text = "".join(sorted(chars))
for name in ["Pretendard-Regular.otf", "Pretendard-SemiBold.otf", "Paperlogy-6SemiBold.ttf"]:
    opts = subset.Options()
    opts.layout_features = ["*"]
    opts.name_IDs = ["*"]
    opts.name_languages = ["*"]
    opts.notdef_outline = True
    opts.glyph_names = False
    f = subset.load_font(os.path.join(ROOT, "fonts", name), opts)
    s = subset.Subsetter(opts)
    s.populate(text=text)
    s.subset(f)
    subset.save_font(f, os.path.join(out, name), opts)
    print(name, os.path.getsize(os.path.join(out, name)))
