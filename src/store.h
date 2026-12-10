// 저장: 실시간 자동 저장(사용자가 고른 폴더·하위 폴더·파일 이름 규칙), 편집 전 원본 보관, PNG 안 정보 기록
#pragma once
#include "image.h"

namespace store {

struct Meta {
    std::wstring app;      // 실행 파일 이름 (예: chrome)
    std::wstring title;    // 창 제목
    std::wstring url;      // 브라우저 주소 (알 때만)
    int64_t timeMs = 0;    // 찍은 시각 (유닉스 밀리초)
    std::wstring source = L"feather-capture";
    RECT region{0, 0, 0, 0}; // 찍은 화면 구역 (가상 화면 좌표, '다시 찍기'용 — 모르면 비어 있음)
    bool HasRegion() const { return region.right - region.left > 1 && region.bottom - region.top > 1; }
};

// 파일 이름 규칙: {날짜} {시각} {앱} {제목} {번호} — 쓸 수 없는 글자는 바꿈
std::wstring FileName(const std::wstring& pattern, const Meta& m, int counter, const wchar_t* ext);
std::wstring CleanName(const std::wstring& s, size_t maxLen = 80);
std::wstring TargetFolder(const Meta& m);
std::wstring FormatTime(int64_t ms, const wchar_t* fmt);   // fmt: L"yyyy-MM-dd HH:mm:ss" 같은 꼴

// 저장 (실패하면 %LOCALAPPDATA%\FeatherCapture\Unsaved에 저장하고 fallback=true)
// 저장 뒤 색인에 올리고 글자 인식 줄에 넣음
std::wstring SaveCapture(const img::Image& im, const Meta& m, bool* fallback = nullptr);
// 편집한 내용을 같은 파일에 바로 반영 (처음 고칠 때 원본을 보관)
bool SaveEdited(const std::wstring& path, const img::Image& im);
bool RestoreOriginal(const std::wstring& path);
std::wstring OriginalOf(const std::wstring& path);

// PNG 안에 넣는 정보
std::string SourceJson(const Meta& m);
bool ReadSource(const std::wstring& path, Meta& m);
// 판독 결과를 PNG 안에 기록 (파일이 그 사이 바뀌지 않았을 때만)
bool EmbedOcr(const std::wstring& path, const std::string& json);
bool ReadEmbeddedOcr(const std::wstring& path, std::string& json);

// 다시 열어도 고칠 수 있게: 바탕 그림(PNG) + 도형 기록을 %LOCALAPPDATA%\FeatherCapture\layers에 따로 보관
bool SaveLayerFile(const std::wstring& path, const img::Image& base, const std::string& data);
bool LoadLayerFile(const std::wstring& path, img::Image& base, std::string& data);
void DropLayers(const std::wstring& path);
bool HasLayers(const std::wstring& path);

// 파일 크기·고친 시각(유닉스 밀리초)
bool FileStamp(const std::wstring& path, int64_t& size, int64_t& mtimeMs);
// 저장 폴더를 바꾸었을 때 원래 폴더의 캡처를 새 폴더로 옮김 (색인 경로도 바꿈). 옮긴 개수
int MoveCaptures(const std::wstring& fromDir, const std::wstring& toDir);

} // namespace store
