// 화면 고정(찍는 순간 화면 전체를 그림으로 붙잡음) + 창·UI 요소 찾기 + 찍은 곳 정보(앱·제목·주소)
#pragma once
#include "image.h"
#include "store.h"
#include <future>

namespace cap {

struct WinRect {
    HWND hwnd = nullptr;
    RECT rc{};          // 가상 화면 좌표
    int depth = 0;      // 0 = 최상위 창
    HWND top = nullptr; // 속한 최상위 창
};

struct Snapshot {
    RECT virt{};                    // 가상 화면 (img의 (0,0) = virt.left/top)
    img::Image img;
    std::vector<RECT> monitors;     // 가상 화면 좌표
    std::vector<WinRect> windows;   // 위에 있는 창부터 (최상위 창과 그 안의 창)
    HWND foreground = nullptr;
    store::Meta meta;               // 앱·제목 (주소는 urlFuture로 따로)
    std::shared_future<std::wstring> url;
    int64_t timeMs = 0;
    // 가상 화면 좌표 ↔ 그림 좌표
    POINT ToImg(POINT p) const { return {p.x - virt.left, p.y - virt.top}; }
    RECT ToImg(RECT r) const { OffsetRect(&r, -virt.left, -virt.top); return r; }
    RECT ToScreen(RECT r) const { OffsetRect(&r, virt.left, virt.top); return r; }
    store::Meta FinalMeta(int waitMs = 400) const;   // 주소까지 (늦으면 기다리지 않음)
};

// 지금 화면을 붙잡음. hideIcons면 바탕 화면 아이콘을 잠깐 숨기고 찍음
std::shared_ptr<Snapshot> Take(bool hideIcons, bool withCursor);
// 이미 있는 그림으로 (되감기·시험용)
std::shared_ptr<Snapshot> FromImage(const img::Image& im, const RECT& virt);

// 창 찾기: pt(가상 화면 좌표) 아래의 가장 안쪽 창. topOnly면 최상위 창만
const WinRect* WindowAt(const Snapshot& s, POINT pt, bool topOnly);

// UI 요소 테두리 (UI 자동화) — 뒤에서 모아 done(UI 스레드)으로 돌려줌
void FetchElements(HWND top, std::function<void(HWND, std::vector<RECT>)> done);
// 한 점 아래 요소 이름 (단계 캡처 설명용, 오버레이가 없을 때)
std::wstring ElementNameAt(POINT pt, std::wstring* role = nullptr);

store::Meta MetaOf(HWND hwnd);              // 앱 이름·창 제목
std::wstring BrowserUrl(HWND hwnd);         // 브라우저 주소 (모르면 빈 문자열, 조금 걸릴 수 있음)
std::wstring ExeNameOf(HWND hwnd);

// 바탕 화면 아이콘 숨기기·되돌리기
void HideDesktopIcons(bool hide);

// 키보드 초점을 확실히 가져옴 (다른 앱이 앞에 있을 때)
void ForceForeground(HWND hwnd);

// 모니터 DPI 배율 (점 → 화면 글자 크기)
float ScaleAt(POINT pt);

} // namespace cap
