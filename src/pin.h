// 화면 고정(핀): 항상 위, 투명도·크기 조절, 클릭 통과 잠금, 핀 위 글자 선택
#pragma once
#include "gfx.h"
#include "image.h"

namespace pin {

// screen: 처음 놓을 자리 (화면 좌표, 점 단위). 비면 마우스 가까이
void Open(const img::Image& im, RECT screen, const std::wstring& path = L"");
void UnlockAll();   // 클릭 통과 잠금 모두 풀기
void CloseAll();
int Count();
int LockedCount();

// 편집 창으로 보내기 (app이 정함)
void SetEditHandler(std::function<void(const img::Image&, const std::wstring& path)> fn);

bool Shot(const img::Image& im, const std::wstring& png);

} // namespace pin
