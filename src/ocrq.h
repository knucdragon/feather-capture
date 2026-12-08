// 글자 인식 줄 — 저장된 스크린샷을 뒤에서 차례로 판독 (새 캡처 먼저, 밀린 것은 천천히)
#pragma once
#include "common.h"

namespace ocrq {

void Start(HWND notify);                  // 끝날 때마다 notify에 WM_APP_OCR_DONE (lParam = new std::wstring(경로))
void Stop();
void Enqueue(const std::wstring& path, bool urgent);
void ScanFolder(const std::wstring& dir); // 저장 폴더의 색인에 없는 그림을 찾아 줄에 넣음 (뒤에서)
int Pending();
void ProcessNow(const std::wstring& path); // 바로 판독 (자체 시험용, 부른 스레드에서)
bool Busy();

} // namespace ocrq
