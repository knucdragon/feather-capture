#include "compare.h"
#include "gfx.h"
#include "imgtools.h"
#include "toast.h"
#include "settings.h"
#include "index.h"
#include "util.h"
#include "ui.h"

namespace compare {

namespace {

struct Before {
    bool has = false;
    RECT region{};
    img::Image image;
    store::Meta meta;
} g_before;

enum { MHighlight = 0, MSide, MSlider };
enum { BMode = 10, BSave = 20, BCopy, BRetake, BClose };

class Win : public gfx::D2DWindow {
public:
    img::Image before, after, diff, side;
    double ratio = 0;
    int boxes = 0;
    int mode = MHighlight;
    float split = 0.5f;
    store::Meta meta;

    bool Create() {
        std::vector<RECT> b;
        diff = fx::DiffHighlight(before, after, &ratio, &b);
        boxes = (int)b.size();
        POINT c;
        GetCursorPos(&c);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        RECT wa = mi.rcWork;
        int w = (int)((wa.right - wa.left) * 0.8), h = (int)((wa.bottom - wa.top) * 0.82);
        if (!CreateTop(L"전후 비교 — 깃털 캡처", WS_OVERLAPPEDWINDOW, 0, nullptr, wa.left + (wa.right - wa.left - w) / 2,
                       wa.top + (wa.bottom - wa.top - h) / 2, w, h))
            return false;
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        return true;
    }

    img::Image Current() {
        if (mode == MHighlight) return diff;
        if (mode == MSide) { if (side.empty()) side = fx::SideBySide(before, after); return side; }
        // 밀어서 비교: 나눈 자리를 그대로 한 장으로
        img::Image o = after;
        int sx = (int)(o.w * split);
        img::Blit(o, img::Crop(before, RECT{0, 0, sx, before.h}), 0, 0);
        img::Fill(o, RECT{std::max(0, sx - 1), 0, std::min(o.w, sx + 2), o.h}, 0xFFFFFFFF);
        return o;
    }

protected:
    Com<ID2D1Bitmap> bmpDiff_, bmpBefore_, bmpAfter_, bmpSide_;
    int hover_ = 0;
    bool dragging_ = false;
    struct B { int id; D2D1_RECT_F r; std::wstring t; };
    std::vector<B> btns_;

    void OnDeviceLost() override { bmpDiff_.Reset(); bmpBefore_.Reset(); bmpAfter_.Reset(); bmpSide_.Reset(); }

    D2D1_RECT_F Area() const { return D2D1::RectF(20, 76, ClientW() - 20, ClientH() - 20); }
    D2D1_RECT_F Fit(int w, int h) const {
        D2D1_RECT_F a = Area();
        float k = std::min({1.f / scale_, (a.right - a.left) / w, (a.bottom - a.top) / h});
        float W = w * k, H = h * k, x = (a.left + a.right - W) / 2, y = (a.top + a.bottom - H) / 2;
        return D2D1::RectF(x, y, x + W, y + H);
    }

    void Build() {
        btns_.clear();
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const wchar_t* names[3] = {L"바뀐 곳 표시", L"나란히", L"밀어서 비교"};
        float x = 20;
        for (int i = 0; i < 3; ++i) {
            float w = gfx::MeasureText(f.Get(), names[i]) + 28;
            btns_.push_back({BMode + i, D2D1::RectF(x, 18, x + w, 54), names[i]});
            x += w + 4;
        }
        float rx = ClientW() - 20;
        const std::pair<int, const wchar_t*> right[4] = {{BClose, L"닫기"}, {BSave, L"저장"}, {BCopy, L"복사"}, {BRetake, L"다시 찍기"}};
        for (auto& r : right) {
            float w = gfx::MeasureText(f.Get(), r.second) + 28;
            btns_.push_back({r.first, D2D1::RectF(rx - w, 18, rx, 54), r.second});
            rx -= w + 6;
        }
    }

    void OnPaint(ID2D1DeviceContext* dc) override {
        const auto& c = gfx::C();
        Build();
        Fill(D2D1::RectF(0, 0, ClientW(), ClientH()), gfx::IsDark() ? 0x141418 : 0xE9ECEF);
        Fill(D2D1::RectF(0, 0, ClientW(), 70), c.bg);
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        for (auto& b : btns_) {
            bool on = b.id >= BMode && b.id < BMode + 3 && b.id - BMode == mode;
            bool primary = b.id == BSave;
            bool h = hover_ == b.id;
            FillRound(b.r, 9, primary ? (h ? c.accentHover : c.accent) : on ? c.accentSoft : (h ? c.hoverStrong : c.hover));
            Text(b.t, f.Get(), b.r, primary ? c.onAccent : on ? c.accent : c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        wchar_t info[128];
        swprintf(info, 128, L"바뀐 곳 %d곳 · 점 %.1f%%", boxes, ratio * 100);
        float ix = btns_[2].r.right + 18;
        Text(info, f.Get(), D2D1::RectF(ix, 18, ix + 240, 54), c.text2);
        if (!bmpDiff_) bmpDiff_ = img::ToD2D(dc, diff);
        if (!bmpBefore_) bmpBefore_ = img::ToD2D(dc, before);
        if (!bmpAfter_) bmpAfter_ = img::ToD2D(dc, after);
        if (mode == MHighlight && bmpDiff_) {
            D2D1_RECT_F r = Fit(diff.w, diff.h);
            dc->DrawBitmap(bmpDiff_.Get(), r);
        } else if (mode == MSide) {
            if (side.empty()) side = fx::SideBySide(before, after);
            if (!bmpSide_) bmpSide_ = img::ToD2D(dc, side);
            if (bmpSide_) dc->DrawBitmap(bmpSide_.Get(), Fit(side.w, side.h));
        } else if (bmpAfter_ && bmpBefore_) {
            D2D1_RECT_F r = Fit(after.w, after.h);
            dc->DrawBitmap(bmpAfter_.Get(), r);
            float sx = r.left + (r.right - r.left) * split;
            dc->PushAxisAlignedClip(D2D1::RectF(r.left, r.top, sx, r.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
            D2D1_RECT_F rb = D2D1::RectF(r.left, r.top, r.left + (r.right - r.left) * before.w / std::max(1, after.w),
                                         r.top + (r.bottom - r.top) * before.h / std::max(1, after.h));
            dc->DrawBitmap(bmpBefore_.Get(), rb);
            dc->PopAxisAlignedClip();
            Fill(D2D1::RectF(sx - 1.5f, r.top, sx + 1.5f, r.bottom), 0xFFFFFF);
            dc_->FillEllipse(D2D1::Ellipse({sx, (r.top + r.bottom) / 2}, 16, 16), Brush(0x3182F6));
            Chevron(sx - 5, (r.top + r.bottom) / 2, 5, 2, 0xFFFFFF, 1.8f);
            Chevron(sx + 5, (r.top + r.bottom) / 2, 5, 0, 0xFFFFFF, 1.8f);
            auto fl = gfx::Format(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            FillRound(D2D1::RectF(r.left + 8, r.top + 8, r.left + 88, r.top + 32), 12, 0x191F28, 0.8f);
            Text(L"바꾸기 전", fl.Get(), D2D1::RectF(r.left + 8, r.top + 8, r.left + 88, r.top + 32), 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
            FillRound(D2D1::RectF(r.right - 80, r.top + 8, r.right - 8, r.top + 32), 12, 0x3182F6, 0.9f);
            Text(L"바꾼 뒤", fl.Get(), D2D1::RectF(r.right - 80, r.top + 8, r.right - 8, r.top + 32), 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    Com<ID2D1SolidColorBrush> br_;
    ID2D1DeviceContext* brDc_ = nullptr;
    ID2D1SolidColorBrush* Brush(UINT32 col) {
        if (!br_ || brDc_ != dc_) { br_.Reset(); dc_->CreateSolidColorBrush(gfx::Col(col), br_.Put()); brDc_ = dc_; }
        br_->SetColor(gfx::Col(col));
        return br_.Get();
    }

    void Click(int id);

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            if (dragging_) {
                D2D1_RECT_F r = Fit(after.w, after.h);
                split = std::clamp((x - r.left) / std::max(1.f, r.right - r.left), 0.f, 1.f);
                Invalidate();
                return 0;
            }
            int h = 0;
            for (auto& b : btns_) if (x >= b.r.left && x < b.r.right && y >= b.r.top && y < b.r.bottom) h = b.id;
            if (h != hover_) { hover_ = h; Invalidate(); }
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursor(nullptr, hover_ ? IDC_HAND : mode == MSlider ? IDC_SIZEWE : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            if (hover_) { Click(hover_); return 0; }
            if (mode == MSlider) {
                dragging_ = true;
                SetCapture(hwnd_);
                SendMessageW(hwnd_, WM_MOUSEMOVE, wp, lp);
            }
            return 0;
        case WM_LBUTTONUP: dragging_ = false; ReleaseCapture(); return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { Click(BClose); return 0; }
            if (wp == '1' || wp == '2' || wp == '3') { mode = (int)(wp - '1'); Invalidate(); return 0; }
            if ((GetKeyState(VK_CONTROL) & 0x8000) && wp == 'C') { Click(BCopy); return 0; }
            if ((GetKeyState(VK_CONTROL) & 0x8000) && wp == 'S') { Click(BSave); return 0; }
            if (mode == MSlider && (wp == VK_LEFT || wp == VK_RIGHT)) { split = std::clamp(split + (wp == VK_LEFT ? -0.02f : 0.02f), 0.f, 1.f); Invalidate(); return 0; }
            break;
        case WM_CLOSE: Click(BClose); return 0;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }
};

std::unique_ptr<Win> g_win;

void Win::Click(int id) {
    if (id >= BMode && id < BMode + 3) { mode = id - BMode; Invalidate(); return; }
    switch (id) {
    case BCopy:
        img::ToClipboard(hwnd_, Current());
        toast::Notice(L"1F4CB", L"비교 그림을 복사함");
        break;
    case BSave: {
        store::Meta m = meta;
        m.timeMs = idx::NowMs();
        m.source = L"feather-capture/compare";
        std::wstring p = store::SaveCapture(Current(), m);
        if (!p.empty()) toast::Notice(L"1F4BE", L"저장함 — " + util::FileName(p));
        break;
    }
    case BRetake:
        ShowWindow(hwnd_, SW_HIDE);
        RunOnUi([] {
            Sleep(150);
            TakeAfter();
        });
        break;
    case BClose:
        ShowWindow(hwnd_, SW_HIDE);
        RunOnUi([] { g_win.reset(); });
        break;
    }
}

} // namespace

bool HasBefore() { return g_before.has; }

void SetBefore(RECT region, const img::Image& im, const store::Meta& meta) {
    g_before = {true, region, im, meta};
    std::wstring key = HotkeyText(Cfg().keys[CmdCompare]);
    toast::Notice(L"2696", L"바꾸기 전 화면을 기억함 — 바꾼 뒤 '지금 비교'" + (Cfg().keys[CmdCompare].empty() ? L"" : L" 또는 " + key), 8,
                  L"지금 비교", [] { TakeAfter(); });
}

void TakeAfter() {
    if (!g_before.has) return;
    img::Image after = img::GrabScreen(g_before.region, false);
    OpenWindow(g_before.image, after, g_before.meta);
}

void Clear() { g_before = {}; }

void OpenWindow(const img::Image& before, const img::Image& after, const store::Meta& meta) {
    g_win = std::make_unique<Win>();
    g_win->before = before;
    g_win->after = after;
    g_win->meta = meta;
    if (!g_win->Create()) g_win.reset();
}

bool Shot(const img::Image& before, const img::Image& after, const std::wstring& png) {
    OpenWindow(before, after, {});
    if (!g_win) return false;
    MSG m;
    for (int i = 0; i < 20; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    bool ok = gfx::CaptureWindowPng(g_win->hwnd(), png);
    g_win.reset();
    return ok;
}

} // namespace compare
