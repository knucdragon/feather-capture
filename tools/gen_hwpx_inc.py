"""third_party/hwpx/skeleton(빈 HWPX — python-hwpx, Apache-2.0)을 C++ 배열로 만듦 → src/hwpx_skeleton.inc"""
import os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SK = os.path.join(ROOT, "third_party", "hwpx", "skeleton")
FILES = ["version.xml", "settings.xml", "META-INF/container.xml", "META-INF/container.rdf", "META-INF/manifest.xml",
         "Contents/content.hpf", "Contents/header.xml", "Contents/section0.xml", "Preview/PrvImage.png"]
out = ["// tools/gen_hwpx_inc.py로 만듦 — 빈 HWPX 틀 (python-hwpx Skeleton.hwpx, Apache-2.0, third_party/hwpx/NOTICE)",
       "struct HwpxPart { const char* name; const unsigned char* data; unsigned size; };"]
for i, f in enumerate(FILES):
    data = open(os.path.join(SK, f), "rb").read()
    out.append(f"static const unsigned char kHwpx{i}[] = {{")
    for k in range(0, len(data), 24):
        out.append("  " + ",".join(str(b) for b in data[k:k + 24]) + ",")
    out.append("};")
out.append("static const HwpxPart kHwpxParts[] = {")
for i, f in enumerate(FILES):
    out.append(f'  {{"{f}", kHwpx{i}, sizeof(kHwpx{i})}},')
out.append("};")
open(os.path.join(ROOT, "src", "hwpx_skeleton.inc"), "w", encoding="utf-8", newline="\n").write("\n".join(out) + "\n")
print("ok")
