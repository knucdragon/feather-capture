// 번역 덧씌우기용 번역 — 내 PC 번역 서버(LibreTranslate) 우선, 외부 서비스는 동의했을 때만
#pragma once
#include "common.h"

namespace tr {

// 지금 설정으로 번역할 수 있는지 (못 하면 이유)
bool Ready(std::wstring& why);
// 글 여러 줄을 한 번에 번역 (작업 스레드에서 부를 것)
bool Translate(const std::vector<std::wstring>& lines, std::vector<std::wstring>& out, std::wstring& err);
// 바깥 서비스로 글이 나가는지
bool SendsOutside();

// 작은 JSON 도구 (시험에서도 씀)
std::string JsonString(const std::wstring& s);
// key 이름의 문자열 값들을 차례로 (배열이면 배열 안의 값들)
std::vector<std::wstring> JsonStrings(const std::string& json, const std::string& key);

} // namespace tr
