// 깃털 캡처 본체: 알림 영역, 단축키·PrtScn, 캡처 흐름(선택 → 저장·복사·미리보기·편집·핀·한글), 판독 뒤 개인정보 알림
#pragma once
#include "common.h"

namespace app {

int Main(HINSTANCE inst, const std::wstring& cmdline);
HWND Hwnd();
void Command(int cmd);

} // namespace app
