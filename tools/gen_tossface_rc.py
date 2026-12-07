"""res/tossface/*.svg 목록으로 리소스 파일(res/tossface.rc)을 만듦.
토스페이스 원본 SVG를 고치지 않고 그대로 실행 파일에 넣음 (라이선스: res/tossface/LICENSE.txt)."""
import os, re, sys
root = os.path.join(os.path.dirname(__file__), '..', 'res')
names = sorted(f for f in os.listdir(os.path.join(root, 'tossface')) if re.fullmatch(r'u[0-9A-F]+\.svg', f))
with open(os.path.join(root, 'tossface.rc'), 'w', encoding='utf-8', newline='\r\n') as out:
    out.write('// 토스페이스 아이콘 (원본 SVG) — tools/gen_tossface_rc.py로 만듦\n')
    for n in names:
        out.write(f'TF_{n[1:-4]} RCDATA "tossface/{n}"\n')
print(len(names), 'icons')
