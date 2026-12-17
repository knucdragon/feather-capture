// 편집 창: 그리기·자르기·꾸미기·글자 뽑기·개인정보 가리기·글자 고쳐 쓰기·번역 덧씌우기·AI 편집
//  고친 내용은 같은 파일에 바로 반영(실시간 자동 저장), 편집 전 원본은 보관함에서 되돌릴 수 있음
#pragma once
#include "annot.h"
#include "store.h"
#include <functional>

namespace editor {

struct Args {
    annot::Doc doc;          // 원본 그림 + 그린 것
    std::wstring path;       // 자동 저장할 파일 (비면 처음 고칠 때 저장 폴더에 새로 저장)
    store::Meta meta;
};

// 편집 창은 하나: 왼쪽 편집 도구 · 가운데 그림 · 오른쪽 캡처 목록(레이어처럼 최신이 맨 위)
//  Open·OpenFile은 열린 편집 창이 있으면 그 목록 맨 위에 올리고 바로 편집으로 바꿈
void Open(Args a);
bool OpenFile(const std::wstring& path);
// 편집 창이 열려 있으면 새 캡처를 목록 맨 위에 올려 둠 (고르지는 않음)
void NoteCapture(const std::wstring& path, const store::Meta& meta, int w, int h);
// 편집 창에서 '새 캡처'를 눌러 창을 내려 두었는데 캡처를 그만두면 다시 올림
void RestoreAfterCapture();
bool IsOpen();
// 편집 창의 '새 캡처'·'보관함' 단추가 부를 명령 (app::Command)
void SetCaptureHandler(std::function<void(int)> fn);
int Count();
void CloseAll();   // 저장할 것은 저장하고 닫음

// 편집 창을 닫으면 부름
void SetClosedHandler(std::function<void()> fn);
// 편집 창(캡처 목록)을 앞으로 — 없으면 가장 최근 캡처로 엶. 캡처가 하나도 없으면 false
bool ShowWorkspace();

// 워터마크 글 (설정의 글 + 날짜)
std::wstring WatermarkText(int64_t timeMs);

// 화면 확인용 (variant 0 기본 · 1 글자 칸 · 2 새 도구·여러 장 묶기)
bool Shot(const img::Image& im, const std::wstring& png, int variant);
bool SelfCheck(const std::wstring& a, const std::wstring& b, std::wstring& why);   // 자체 시험 (캡처 목록)

} // namespace editor
