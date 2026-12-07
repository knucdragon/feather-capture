// 캡처 직후 화면 구석의 미리보기(끌어 놓기·복사·편집·핀)와 짧은 알림
#pragma once
#include "gfx.h"
#include "image.h"

namespace toast {

enum Act { ActEdit = 1, ActPin, ActOcr, ActHwp, ActFolder, ActCopy, ActRedact, ActOpen, ActClose };

// 캡처 미리보기 — near: 캡처한 곳(화면 좌표)이 있는 모니터 오른쪽 아래에 띄움
void Show(const std::wstring& path, const img::Image& im, POINT nearPt, std::function<void(int act)> onAct);
// 개인정보로 보이는 글자를 찾았을 때 (미리보기가 그 파일이면 경고 줄을 보임). 보였으면 true
bool SetPii(const std::wstring& path, int count);
void Hide();
bool Visible();

// 짧은 알림 (emoji: 토스페이스 코드). action이 있으면 단추 하나
void Notice(const std::wstring& emoji, const std::wstring& text, int seconds = 3, const std::wstring& actionText = L"",
            std::function<void()> action = nullptr);

// 화면 녹화·다른 캡처에 미리보기가 찍히지 않게 (화면 확인용 찍기 때는 끔)
void SetExcludeFromCapture(bool on);
void ExcludeFromCapture(HWND hwnd);

// 화면 확인용
bool ShotPreview(const img::Image& im, const std::wstring& png);
bool ShotNotice(const std::wstring& png);

} // namespace toast
