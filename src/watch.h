// 변화 감지 자동 캡처(슬라이드 모드): 고른 곳이 바뀔 때만 저장, 같은 장 빼기, 끝나면 PDF로 묶기
#pragma once
#include "store.h"

namespace watch {

bool Active();
bool Start(RECT region, store::Meta meta);
void Finish();

// 시험용: 이번 화면을 저장할지 (last: 마지막 저장, prev: 바로 앞 화면)
bool ShouldSave(double changeFromLast, double changeFromPrev, int sensitivity);

} // namespace watch
