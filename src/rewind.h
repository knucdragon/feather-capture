// 되감기 캡처(타임머신): 켰을 때만 최근 몇 초를 메모리에 보관(디스크 기록 없음) → 지난 장면을 골라 캡처
#pragma once
#include "image.h"

namespace replay {

void Apply();          // 설정에 맞춰 켜거나 끔
bool Running();
// 지난 장면 고르기 창. 고르면 pick(그림, 가상 화면 구역)
void Show(std::function<void(const img::Image&, RECT)> pick);
size_t MemoryBytes();

// 시험용: 보관 개수·메모리 한도에 맞춰 앞에서부터 버릴 개수
size_t TrimCount(const std::vector<std::pair<int64_t, size_t>>& frames, int64_t nowMs, int seconds, size_t maxBytes);

bool Shot(const std::wstring& png);

} // namespace replay
