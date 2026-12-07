// 한국형 개인정보 찾기 — 주민·외국인등록번호, 휴대폰·전화, 계좌, 카드, 사업자·법인등록번호, 여권, 운전면허, 차량번호, 이메일
#pragma once
#include "ocr.h"

namespace pii {

struct Hit {
    std::wstring kind;      // 화면에 보일 이름 (예: 주민등록번호)
    std::wstring text;      // 찾은 글
    RECT rc{};              // 그림 좌표 (가릴 곳)
};

// 한 줄 글에서 찾기 (시험용) — 찾은 글자 범위 [start, end)
struct Span { std::wstring kind; size_t start, end; };
std::vector<Span> FindInText(const std::wstring& line, const std::wstring& context = L"");

// OCR 결과에서 찾아 그림 위치로
std::vector<Hit> Find(const ocr::Result& r);

} // namespace pii
