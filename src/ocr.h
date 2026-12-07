// 글자 인식(OCR) — 윈도 내장 엔진(Windows.Media.Ocr), 인터넷 없이 PC 안에서만 처리
#pragma once
#include "image.h"

namespace ocr {

struct Word {
    std::wstring text;
    RECT rc{};      // 그림 좌표(점)
    int line = 0;
};
struct Line {
    std::wstring text;
    RECT rc{};
    int first = 0, count = 0;   // words[first .. first+count)
};
struct Result {
    bool ok = false;
    std::wstring lang;          // 쓴 엔진 언어 (예: ko)
    std::vector<Word> words;
    std::vector<Line> lines;
    std::wstring Text(bool lineBreaks = true) const;
    bool empty() const { return words.empty(); }
};

bool Available();                     // 이 PC에 엔진이 있는지
std::wstring EngineLanguage();        // 엔진 언어 태그 (없으면 빈 문자열)
bool KoreanAvailable();               // 한국어 인식이 설치되어 있는지
// 그림에서 글자 찾기 — 오래 걸릴 수 있으니 작업 스레드에서 부름 (스레드마다 COM 초기화는 여기서 함)
Result Recognize(const img::Image& im);

// 저장 형식 (PNG 안·색인에 같은 모양으로 넣음)
std::string ToJson(const Result& r);
bool FromJson(const std::string& json, Result& r);
void BuildLines(Result& r);           // words의 line 번호로 lines 다시 만들기

// 표로 바꾸기 (줄·칸을 위치로 나눔) — TSV는 엑셀, HTML은 한글·워드에 붙여 넣으면 표가 됨
std::vector<std::vector<std::wstring>> Table(const Result& r);
std::wstring TableTsv(const Result& r);
std::string TableHtml(const Result& r);

} // namespace ocr
