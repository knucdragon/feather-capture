// AI 편집 모듈(FeatherCaptureAI.dll, 선택 설치) 불러오기 — 없으면 메뉴를 잠그고 설치 안내
#pragma once
#include "image.h"

namespace ai {

bool Available();
bool RemoveBackground(img::Image& im, int tolerance = 24);
bool Upscale2x(const img::Image& src, img::Image& out);
bool Inpaint(img::Image& im, const std::vector<uint8_t>& mask);   // mask: 1 = 지울 곳

} // namespace ai
