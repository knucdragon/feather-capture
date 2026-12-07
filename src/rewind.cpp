#include "rewind.h"
#include "gfx.h"
#include "settings.h"
#include "index.h"
#include "toast.h"
#include <thread>
#include <deque>
#include <condition_variable>
#include <cmath>

namespace replay {

size_t TrimCount(const std::vector<std::pair<int64_t, size_t>>& frames, int64_t now, int seconds, size_t maxBytes) {
    size_t total = 0;
    for (auto& f : frames) total += f.second;
    size_t drop = 0;
    while (drop < frames.size()) {
        bool old = now - frames[drop].first > (int64_t)seconds * 1000;
        if (!old && total <= maxBytes) break;
        total -= frames[drop].second;
        ++drop;
    }
    return drop;
}

namespace {

struct Frame {
    int64_t timeMs;
    RECT virt;
    std::vector<uint8_t> jpg;
};

std::mutex g_mu;
std::condition_variable g_cv;
std::deque<Frame> g_frames;
std::thread g_thread;
std::atomic<bool> g_run{false}, g_pause{false};

void Worker() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    while (g_run) {
        DWORD t0 = GetTickCount();
        if (!g_pause) {
            RECT v = img::VirtualScreen();
            img::Image im = img::GrabScreen(v, false);
            Frame f{idx::NowMs(), v, {}};
            if (!im.empty() && img::Encode(im, img::Format::Jpg, f.jpg, 0.8f)) {
                std::lock_guard<std::mutex> lk(g_mu);
                g_frames.push_back(std::move(f));
                std::vector<std::pair<int64_t, size_t>> info;
                for (auto& x : g_frames) info.push_back({x.timeMs, x.jpg.size()});
                size_t drop = TrimCount(info, idx::NowMs(), Cfg().rewindSeconds, (size_t)Cfg().rewindMemMB * 1024 * 1024);
                for (size_t i = 0; i < drop; ++i) g_frames.pop_front();
            }
        }
        // 초당 3장 정도
        DWORD spent = GetTickCount() - t0;
        std::unique_lock<std::mutex> lk(g_mu);
        g_cv.wait_for(lk, std::chrono::milliseconds(spent >= 330 ? 30 : 330 - spent), [] { return !g_run.load(); });
    }
    if (SUCCEEDED(hr)) CoUninitialize();
}

void StartThread() {
    if (g_run) return;
    g_run = true;
    g_thread = std::thread(Worker);
}
void StopThread() {
    if (!g_run) return;
    g_run = false;
    g_cv.notify_all();
    if (g_thread.joinable()) g_thread.join();
    std::lock_guard<std::mutex> lk(g_mu);
    g_frames.clear();
}

// ── 고르기 창 ──
class Win : public gfx::D2DWindow {
public:
    std::vector<Frame> frames;
    int sel = 0;
    std::function<void(const img::Image&, RECT)> pick;

    bool Create() {
        POINT c;
        GetCursorPos(&c);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        RECT wa = mi.rcWork;
        int w = (int)((wa.right - wa.left) * 0.75), h = (int)((wa.bottom - wa.top) * 0.8);
        sel = (int)frames.size() - 1;
        if (!CreateTop(L"되감기 캡처 — 깃털 캡처", WS_OVERLAPPEDWINDOW, 0, nullptr, wa.left + (wa.right - wa.left - w) / 2,
                       wa.top + (wa.bottom - wa.top - h) / 2, w, h))
            return false;
        Load();
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        return true;
    }

    void Load() {
        cur_ = {};
        bmp_.Reset();
        if (sel < 0 || sel >= (int)frames.size()) return;
        // JPG 풀기 (WIC)
        Com<IWICStream> st;
        Com<IWICBitmapDecoder> dec;
        Com<IWICBitmapFrameDecode> fr;
        Com<IWICFormatConverter> cv;
        auto& f = frames[sel];
        if (FAILED(gfx::WIC()->CreateStream(st.Put())) || FAILED(st->InitializeFromMemory((BYTE*)f.jpg.data(), (DWORD)f.jpg.size())) ||
            FAILED(gfx::WIC()->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, dec.Put())) ||
            FAILED(dec->GetFrame(0, fr.Put())) || FAILED(gfx::WIC()->CreateFormatConverter(cv.Put())) ||
            FAILED(cv->Initialize(fr.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
            return;
        UINT w = 0, h = 0;
        cv->GetSize(&w, &h);
        cur_ = img::Image((int)w, (int)h, 0);
        cv->CopyPixels(nullptr, w * 4, (UINT)(cur_.px.size() * 4), (BYTE*)cur_.px.data());
        for (auto& p : cur_.px) p |= 0xFF000000u;
        Invalidate();
    }

protected:
    img::Image cur_;
    Com<ID2D1Bitmap> bmp_;
    int hover_ = 0;
    bool dragging_ = false;
    enum { BPick = 1, BClose };

    void OnDeviceLost() override { bmp_.Reset(); }
    D2D1_RECT_F Timeline() const { return D2D1::RectF(24, ClientH() - 70, ClientW() - 24, ClientH() - 46); }
    D2D1_RECT_F PickR() const { return D2D1::RectF(ClientW() - 24 - 150, 16, ClientW() - 24, 52); }
    D2D1_RECT_F CloseR() const { return D2D1::RectF(ClientW() - 24 - 150 - 8 - 70, 16, ClientW() - 24 - 158, 52); }

    void OnPaint(ID2D1DeviceContext* dc) override {
        const auto& c = gfx::C();
        Fill(D2D1::RectF(0, 0, ClientW(), ClientH()), c.bg);
        auto ft = gfx::Format(17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, gfx::TitleFont());
        Emoji(L"23EA", D2D1::RectF(24, 20, 50, 46));
        Text(L"지난 장면 고르기", ft.Get(), D2D1::RectF(58, 16, 400, 52), c.text);
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        FillRound(PickR(), 9, hover_ == BPick ? c.accentHover : c.accent);
        Text(L"이 장면에서 캡처", f.Get(), PickR(), c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
        FillRound(CloseR(), 9, hover_ == BClose ? c.hoverStrong : c.hover);
        Text(L"닫기", f.Get(), CloseR(), c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        D2D1_RECT_F area = D2D1::RectF(24, 68, ClientW() - 24, ClientH() - 90);
        Fill(area, gfx::IsDark() ? 0x141418 : 0xE9ECEF);
        if (frames.empty()) {
            Text(L"보관한 장면이 없음 — 설정에서 되감기 캡처를 켜야 함", f.Get(), area, c.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }
        if (!bmp_ && !cur_.empty()) bmp_ = img::ToD2D(dc, cur_);
        if (bmp_) {
            float k = std::min((area.right - area.left) / cur_.w, (area.bottom - area.top) / cur_.h);
            float w = cur_.w * k, h = cur_.h * k, x = (area.left + area.right - w) / 2, y = (area.top + area.bottom - h) / 2;
            dc->DrawBitmap(bmp_.Get(), D2D1::RectF(x, y, x + w, y + h));
        }
        // 시간 줄
        D2D1_RECT_F tl = Timeline();
        FillRound(D2D1::RectF(tl.left, (tl.top + tl.bottom) / 2 - 3, tl.right, (tl.top + tl.bottom) / 2 + 3), 3, c.line);
        int n = (int)frames.size();
        for (int i = 0; i < n; ++i) {
            float x = tl.left + (tl.right - tl.left) * (n == 1 ? 1.f : (float)i / (n - 1));
            Fill(D2D1::RectF(x - 0.5f, tl.top + 6, x + 0.5f, tl.bottom - 6), c.text3);
        }
        float sx = tl.left + (tl.right - tl.left) * (n == 1 ? 1.f : (float)sel / (n - 1));
        FillRound(D2D1::RectF(sx - 8, tl.top, sx + 8, tl.bottom), 8, c.accent);
        wchar_t buf[96];
        double ago = (frames.back().timeMs - frames[sel].timeMs) / 1000.0;
        if (ago < 0.05) swprintf(buf, 96, L"부른 순간 · %d장 중 %d번째 · ←→ 고르기 · Enter 캡처", n, sel + 1);
        else swprintf(buf, 96, L"%.1f초 전 · %d장 중 %d번째 · ←→ 고르기 · Enter 캡처", ago, n, sel + 1);
        Text(buf, f.Get(), D2D1::RectF(24, ClientH() - 40, ClientW() - 24, ClientH() - 12), c.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    void Select(int i) {
        i = std::clamp(i, 0, (int)frames.size() - 1);
        if (i != sel) { sel = i; Load(); }
    }
    void SelectAt(float x) {
        D2D1_RECT_F tl = Timeline();
        int n = (int)frames.size();
        if (n <= 1) return;
        Select((int)std::lround((x - tl.left) / (tl.right - tl.left) * (n - 1)));
    }

    void Close(bool doPick);

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        auto in = [](const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
        switch (msg) {
        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            if (dragging_) { SelectAt(x); return 0; }
            int h = in(PickR(), x, y) ? BPick : in(CloseR(), x, y) ? BClose : 0;
            if (h != hover_) { hover_ = h; Invalidate(); }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            if (hover_ == BPick) { Close(true); return 0; }
            if (hover_ == BClose) { Close(false); return 0; }
            D2D1_RECT_F tl = Timeline();
            if (y >= tl.top - 10 && y <= tl.bottom + 10) { dragging_ = true; SetCapture(hwnd_); SelectAt(x); }
            return 0;
        }
        case WM_LBUTTONUP: dragging_ = false; ReleaseCapture(); return 0;
        case WM_MOUSEWHEEL: Select(sel + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1)); return 0;
        case WM_KEYDOWN:
            if (wp == VK_LEFT) { Select(sel - 1); return 0; }
            if (wp == VK_RIGHT) { Select(sel + 1); return 0; }
            if (wp == VK_HOME) { Select(0); return 0; }
            if (wp == VK_END) { Select((int)frames.size() - 1); return 0; }
            if (wp == VK_RETURN) { Close(true); return 0; }
            if (wp == VK_ESCAPE) { Close(false); return 0; }
            break;
        case WM_CLOSE: Close(false); return 0;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }
};

std::unique_ptr<Win> g_win;

void Win::Close(bool doPick) {
    ShowWindow(hwnd_, SW_HIDE);
    img::Image im = doPick ? cur_ : img::Image{};
    RECT v = (sel >= 0 && sel < (int)frames.size()) ? frames[sel].virt : RECT{};
    auto cb = pick;
    RunOnUi([im, v, cb, doPick] {
        g_win.reset();
        g_pause = false;
        if (doPick && cb && !im.empty()) cb(im, v);
    });
}

} // namespace

void Apply() {
    if (Cfg().rewindEnabled) StartThread();
    else StopThread();
}

bool Running() { return g_run; }

size_t MemoryBytes() {
    std::lock_guard<std::mutex> lk(g_mu);
    size_t n = 0;
    for (auto& f : g_frames) n += f.jpg.size();
    return n;
}

void Show(std::function<void(const img::Image&, RECT)> pick) {
    if (g_win) { SetForegroundWindow(g_win->hwnd()); return; }
    if (!g_run) {
        toast::Notice(L"23EA", L"되감기 캡처가 꺼져 있음 — 설정에서 켜면 최근 장면을 보관함", 5);
        return;
    }
    g_pause = true;
    g_win = std::make_unique<Win>();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_win->frames.assign(g_frames.begin(), g_frames.end());
    }
    g_win->pick = std::move(pick);
    if (!g_win->Create()) { g_win.reset(); g_pause = false; }
}

bool Shot(const std::wstring& png) {
    g_win = std::make_unique<Win>();
    // 화면 확인용: 지금 화면 한 장
    RECT v = img::VirtualScreen();
    img::Image im = img::GrabScreen(v, false);
    for (int i = 0; i < 6; ++i) {
        Frame f{idx::NowMs() - (5 - i) * 330, v, {}};
        img::Encode(im.empty() ? img::Image(640, 360, 0xFF3182F6) : im, img::Format::Jpg, f.jpg, 0.7f);
        g_win->frames.push_back(std::move(f));
    }
    bool ok = false;
    if (g_win->Create()) {
        MSG m;
        for (int i = 0; i < 15; ++i) {
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(15);
        }
        ok = gfx::CaptureWindowPng(g_win->hwnd(), png);
    }
    g_win.reset();
    return ok;
}

} // namespace replay
