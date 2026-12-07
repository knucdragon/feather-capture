// 깃털 캡처 (FeatherCapture) — 공통 헤더
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WINVER
#define WINVER 0x0A00
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <objbase.h>

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <cstdint>

#define APP_NAME L"깃털 캡처"
#define APP_ID L"FeatherCapture"
// 빌드할 때 CMake가 FE_VERSION="0.1.N"을 넘겨줌
#ifndef FE_VERSION
#define FE_VERSION "0.0.0"
#endif
#define APP_VERSION L"" FE_VERSION

// 최소 COM 스마트 포인터 (MinGW·MSVC 공통)
template <class T>
class Com {
public:
    Com() = default;
    Com(T* p) : p_(p) {}
    Com(const Com& o) : p_(o.p_) { if (p_) p_->AddRef(); }
    Com(Com&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    ~Com() { Reset(); }
    Com& operator=(const Com& o) { if (this != &o) { Reset(); p_ = o.p_; if (p_) p_->AddRef(); } return *this; }
    Com& operator=(Com&& o) noexcept { if (this != &o) { Reset(); p_ = o.p_; o.p_ = nullptr; } return *this; }
    void Reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    T* Get() const { return p_; }
    T** Put() { Reset(); return &p_; }
    void** PutVoid() { Reset(); return reinterpret_cast<void**>(&p_); }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T* Detach() { T* t = p_; p_ = nullptr; return t; }
    template <class U> HRESULT As(Com<U>& out) const { return p_ ? p_->QueryInterface(__uuidof(U), out.PutVoid()) : E_POINTER; }
private:
    T* p_ = nullptr;
};

// DPI 배율
inline float DpiScale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    if (dpi == 0) dpi = 96;
    return dpi / 96.0f;
}
inline int Px(HWND hwnd, float dip) { return (int)(dip * DpiScale(hwnd) + 0.5f); }

// 사용자 정의 메시지
enum : UINT {
    WM_APP_TRAY = WM_APP + 1,
    WM_APP_CALL,             // 다른 스레드 → UI 스레드 호출 (lParam = std::function<void()>*)
    WM_APP_OCR_DONE,         // OCR 한 건 끝 (lParam = new ocrq::Done)
    WM_APP_HOOKKEY,          // 저수준 키보드 후크가 가로챈 키 (wParam = 명령 id)
    WM_APP_STEP_CLICK,       // 단계 캡처: 클릭 (lParam = new POINT)
};

// UI 스레드에서 실행 (다른 스레드에서 부를 때)
void RunOnUi(std::function<void()> fn);
