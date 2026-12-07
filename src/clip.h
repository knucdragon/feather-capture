// 클립보드에 글·표 넣기
#pragma once
#include "common.h"

namespace clip {

bool SetText(HWND owner, const std::wstring& text);
// 표: 엑셀·한글에 표로 붙도록 HTML과 탭 구분 글을 함께 넣음
bool SetTable(HWND owner, const std::wstring& tsv, const std::string& htmlUtf8);
// "HTML Format" 머리말을 붙인 조각 (시험용)
std::string HtmlClipboard(const std::string& fragment);

} // namespace clip
