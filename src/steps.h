// 단계 캡처: 누를 때마다 그 창을 자동으로 찍고 누른 곳을 표시 → 번호 매뉴얼(한글·PowerPoint·PDF)
#pragma once
#include "common.h"

namespace steps {

bool Active();
void Start();
void Finish();   // 끝내고 내보내기 고르기
void Cancel();

} // namespace steps
