#include "scroll.h"
#include "stitch.h"
#include "panel.h"
#include "toast.h"
#include "settings.h"

namespace scroll {

namespace {

enum { BtnManual = 1, BtnHorizontal, BtnFinish, BtnCancel };
const UINT_PTR kTimer = 1;
const int kHotEsc = 0x5C01;

struct Frame {
    HWND w[4] = {};
};

struct State {
    bool active = false;
    RECT region{};
    store::Meta meta;
    Done done;
    std::unique_ptr<Stitcher> st;
    bool manual = false, horizontal = false;
    int same = 0, noMatch = 0, notches = 1, steps = 0;
    POINT cursor0{};
    HWND msg = nullptr;
    panel::Panel panel;
    Frame frame;
    DWORD lastThumb = 0;
};
State* g = nullptr;

LRESULT CALLBACK FrameProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

void ShowFrame(const RECT& r) {
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = FrameProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FeatherScrollFrame";
        wc.hbrBackground = CreateSolidBrush(RGB(0x31, 0x82, 0xF6));
        RegisterClassW(&wc);
        reg = true;
    }
    const int t = 3;
    RECT parts[4] = {{r.left - t, r.top - t, r.right + t, r.top}, {r.left - t, r.bottom, r.right + t, r.bottom + t},
                     {r.left - t, r.top, r.left, r.bottom}, {r.right, r.top, r.right + t, r.bottom}};
    for (int i = 0; i < 4; ++i) {
        if (!g->frame.w[i])
            g->frame.w[i] = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED, L"FeatherScrollFrame", L"",
                                            WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        HWND h = g->frame.w[i];
        SetLayeredWindowAttributes(h, 0, 230, LWA_ALPHA);
        toast::ExcludeFromCapture(h);
        SetWindowPos(h, HWND_TOPMOST, parts[i].left, parts[i].top, parts[i].right - parts[i].left, parts[i].bottom - parts[i].top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void HideFrame() {
    for (auto& h : g->frame.w) if (h) { DestroyWindow(h); h = nullptr; }
}

void Wheel(int notches) {
    POINT c{(g->region.left + g->region.right) / 2, (g->region.top + g->region.bottom) / 2};
    SetCursorPos(c.x, c.y);
    INPUT in{};
    in.type = INPUT_MOUSE;
    if (g->horizontal) {
        in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        in.mi.mouseData = (DWORD)(WHEEL_DELTA * notches);
    } else {
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = (DWORD)(-WHEEL_DELTA * notches);
    }
    SendInput(1, &in, sizeof(in));
}

void UpdatePanel() {
    wchar_t buf[160];
    int len = g->st ? g->st->Length() : 0;
    if (g->manual) swprintf(buf, 160, L"직접 스크롤하는 중 · %s %d점 · Esc 끝내기", g->horizontal ? L"너비" : L"길이", len);
    else swprintf(buf, 160, L"자동으로 %s 중 · %s %d점 · Esc 끝내기", g->horizontal ? L"넘기는" : L"내리는", g->horizontal ? L"너비" : L"길이", len);
    g->panel.SetStatus(buf);
    if (g->st && GetTickCount() - g->lastThumb > 600) {
        g->lastThumb = GetTickCount();
        g->panel.SetThumb(g->st->Compose());
    }
}

void Buttons() {
    std::vector<panel::Button> b;
    if (!g->manual) b.push_back({BtnManual, L"직접 스크롤"});
    b.push_back({BtnHorizontal, g->horizontal ? L"세로로" : L"가로로"});
    b.push_back({BtnCancel, L"그만두기"});
    b.push_back({BtnFinish, L"끝내기", true});
    g->panel.SetButtons(b);
}

void Restart() {
    g->st = std::make_unique<Stitcher>(g->horizontal, Cfg().scrollMax);
    g->same = g->noMatch = g->steps = 0;
    int size = g->horizontal ? g->region.right - g->region.left : g->region.bottom - g->region.top;
    g->notches = std::clamp(size / 260, 1, 4);
    Buttons();
    UpdatePanel();
}

void End(bool finish);

void Tick() {
    if (!g || !g->active) return;
    img::Image f = img::GrabScreen(g->region, false);
    int shift = 0;
    auto r = g->st->Feed(f, &shift);
    switch (r) {
    case Stitcher::First: case Stitcher::Moved: case Stitcher::Rewound: g->same = 0; g->noMatch = 0; break;
    case Stitcher::Same: ++g->same; break;
    case Stitcher::NoMatch:
        ++g->noMatch;
        if (!g->manual && g->notches > 1) --g->notches;   // 너무 많이 내려 겹치는 곳이 없으면 조금씩
        break;
    case Stitcher::Full:
        toast::Notice(L"1F4DC", L"최대 길이에 닿아 끝냄 (설정에서 바꿀 수 있음)", 4);
        End(true);
        return;
    }
    UpdatePanel();
    if (g->manual) return;
    if (g->same >= 3) { End(true); return; }      // 더 내려가지 않음 = 끝
    if (g->noMatch >= 4) {
        g->manual = true;
        Buttons();
        toast::Notice(L"26A0", L"자동으로 이어 붙이기 어려워 직접 스크롤로 바꿈", 4);
        return;
    }
    // 첫 장은 찍기만, 다음부터 굴림
    Wheel(g->notches);
    ++g->steps;
}

LRESULT CALLBACK MsgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimer) { Tick(); return 0; }
    if (m == WM_HOTKEY && w == kHotEsc) { End(true); return 0; }
    return DefWindowProcW(h, m, w, l);
}

void End(bool finish) {
    if (!g || !g->active) return;
    g->active = false;
    KillTimer(g->msg, kTimer);
    UnregisterHotKey(g->msg, kHotEsc);
    if (!g->manual) SetCursorPos(g->cursor0.x, g->cursor0.y);
    HideFrame();
    g->panel.Close();
    img::Image out = finish && g->st ? g->st->Compose() : img::Image{};
    Done cb = std::move(g->done);
    store::Meta meta = g->meta;
    RECT region = g->region;
    RunOnUi([cb, out, meta, region, finish] {
        if (finish && !out.empty() && cb) cb(out, meta, region);
    });
}

} // namespace

bool Start(RECT region, store::Meta meta, Done done) {
    if (g && g->active) return false;
    if (region.right - region.left < 40 || region.bottom - region.top < 40) {
        toast::Notice(L"26A0", L"스크롤 캡처할 곳이 너무 작음");
        return false;
    }
    if (!g) g = new State();
    g->active = true;
    g->region = region;
    g->meta = meta;
    g->done = std::move(done);
    g->manual = false;
    g->horizontal = false;
    GetCursorPos(&g->cursor0);
    if (!g->msg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = MsgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FeatherScrollCtl";
        RegisterClassW(&wc);
        g->msg = CreateWindowExW(0, L"FeatherScrollCtl", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    RegisterHotKey(g->msg, kHotEsc, MOD_NOREPEAT, VK_ESCAPE);
    ShowFrame(region);
    g->panel.onClick = [](int id) {
        switch (id) {
        case BtnManual: g->manual = true; Buttons(); UpdatePanel(); break;
        case BtnHorizontal: g->horizontal = !g->horizontal; Restart(); break;
        case BtnFinish: End(true); break;
        case BtnCancel: End(false); break;
        }
    };
    g->panel.Open(L"1F4DC", L"스크롤 캡처", region);
    Restart();
    // 화면이 정리될 틈을 조금 준 뒤 시작
    SetTimer(g->msg, kTimer, 230, nullptr);
    return true;
}

bool Active() { return g && g->active; }
void Finish() { End(true); }
void Cancel() { End(false); }

} // namespace scroll
