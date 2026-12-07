// 글 입력 대화 상자와 파일·폴더 고르기 (우리 스타일)
#pragma once
#include "ui.h"

namespace ui {

struct AskField {
    std::wstring label, value, placeholder;
    bool password = false;
};
// 글 입력 받기. 확인을 누르면 true (fields[].value에 결과)
bool Ask(HWND owner, const std::wstring& emoji, const std::wstring& title, const std::wstring& body, std::vector<AskField>& fields,
         const std::wstring& okText = L"확인");

// 폴더 고르기 (윈도 기본 창)
bool PickFolder(HWND owner, const std::wstring& title, std::wstring& inout);
// 저장할 파일 고르기. filter 예: L"PNG 그림|*.png|JPG 그림|*.jpg"
bool PickSaveFile(HWND owner, const std::wstring& title, const std::wstring& filter, std::wstring& inout);
// 열 파일 고르기 (여러 개)
bool PickOpenFiles(HWND owner, const std::wstring& title, const std::wstring& filter, std::vector<std::wstring>& out);

void ShotAsk(HWND owner, const std::wstring& png);

} // namespace ui
