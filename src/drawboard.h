// 화면 판서: 바탕 화면 위에 바로 그리기 (발표·회의). 마우스 통과로 그린 채 다른 창을 쓸 수 있음
#pragma once
#include "common.h"

namespace drawboard {

bool Active();
void Start();
void Stop();

bool ShotToolbar(const std::wstring& png);

} // namespace drawboard
