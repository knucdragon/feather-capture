// QR 코드 읽기 (quirc) — 영역 안 QR 글(주소)을 바로 복사·열기
#pragma once
#include "image.h"

namespace qr {

struct Code { std::wstring text; RECT rc{}; };
std::vector<Code> Decode(const img::Image& im);
bool IsUrl(const std::wstring& s);

} // namespace qr
