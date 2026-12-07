// 깃털x 공용 그림 글자 색인 — %LOCALAPPDATA%\FeatherX\search\image-text.db (SQLite, FTS5 trigram)
//  깃털 캡처가 쓰고 깃털 찾기가 읽음. 구조는 docs/IMAGE-TEXT-INDEX.md
#pragma once
#include "common.h"

namespace idx {

enum OcrState { OcrPending = 0, OcrDone = 1, OcrFailed = 2, OcrSkipped = 3 };

struct Rec {
    int64_t id = 0;
    std::wstring path;
    int64_t size = 0, mtime = 0;        // 파일 크기, 고친 시각(유닉스 밀리초)
    int w = 0, h = 0;
    int64_t capturedAt = 0;             // 찍은 시각(유닉스 밀리초)
    std::wstring app, title, url, source;
    int ocrState = OcrPending;
    std::wstring lang, text;
    std::string words;                  // ocr::ToJson 형식
    std::wstring original;              // 편집 전 원본 사본 경로
    std::string sha256;
};

std::wstring DbPath();
bool Open();
bool OpenAt(const std::wstring& path);   // 시험용
void Close();
bool IsOpen();

int64_t Upsert(const Rec& r);          // path 기준으로 넣거나 바꿈 (OCR 결과는 건드리지 않음)
bool SetOcr(const std::wstring& path, int state, const std::wstring& lang, const std::wstring& text, const std::string& words);
bool SetFileInfo(const std::wstring& path, int64_t size, int64_t mtime, const std::string& sha);
bool SetOriginal(const std::wstring& path, const std::wstring& original);
bool Get(const std::wstring& path, Rec& out);
bool Remove(const std::wstring& path);
bool Rename(const std::wstring& from, const std::wstring& to);

// 최근 캡처 (찍은 시각 최신 순). days>0이면 그 기간만
std::vector<Rec> Recent(int limit, int days = 0, const std::wstring& source = L"");
// 검색: 띄어 쓴 검색어도 붙은 그대로(구절) 찾음 — 글자·제목·앱·주소·파일 경로
std::vector<Rec> Search(const std::wstring& query, int limit);
std::vector<std::wstring> PendingOcr(int limit);
int64_t Count();

int64_t NowMs();
int64_t FileTimeMs(const FILETIME& ft);

} // namespace idx
