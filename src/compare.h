// 전후 비교 캡처: 같은 곳을 다시 찍어 달라진 곳 색 강조·나란히·밀어서 비교
#pragma once
#include "image.h"
#include "store.h"

namespace compare {

bool HasBefore();
void SetBefore(RECT region, const img::Image& im, const store::Meta& meta);
void TakeAfter();           // 같은 곳을 지금 다시 찍어 비교 창을 엶
void Clear();
void OpenWindow(const img::Image& before, const img::Image& after, const store::Meta& meta);

bool Shot(const img::Image& before, const img::Image& after, const std::wstring& png);

} // namespace compare
