#include "toast.h"
#include "util.h"
#include "settings.h"
#include <dwmapi.h>
#include <shellscalingapi.h>

namespace toast {

static bool g_exclude = true;
void SetExcludeFromCapture(bool on) { g_exclude = on; }
void ExcludeFromCapture(HWND hwnd) {
    if (g_exclude && hwnd) SetWindowDisplayAffinity(hwnd, 0x11 /*WDA_EXCLUDEFROMCAPTURE*/);
}

// 마우스·점이 있는 모니터의 작업 영역과 배율
static RECT WorkArea(POINT p, float* scale) {
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    if (scale) *scale = dx / 96.f;
    return mi.rcWork;
}

// 파일을 끌어 다른 프로그램에 놓기
static void DragFile(HWND hwnd, const std::wstring& path) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) return;
    PCUITEMID_CHILD child = ILFindLastID(pidl);
    PIDLIST_ABSOLUTE parent = ILClone(pidl);
    ILRemoveLastID(parent);
    Com<IDataObject> data;
    if (SUCCEEDED(SHCreateDataObject(parent, 1, &child, nullptr, IID_IDataObject, data.PutVoid()))) {
        DWORD effect = 0;
        SHDoDragDrop(hwnd, data.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    }
    CoTaskMemFree(parent);
    CoTaskMemFree(pidl);
}

// ── 미리보기 ──
class Preview : public gfx::D2DWindow {
public:
    std::wstring path;
    img::Image thumb;
    std::function<void(int)> onAct;
    int pii = 0;
    bool hovering = false;

    void Open(POINT nearPt) {
        float s = 1;
        RECT wa = WorkArea(nearPt, &s);
        // 그림 비율에 맞춘 크기 (DIP)
        float tw = W, th = std::clamp(W * thumb.h / std::max(1.f, (float)thumb.w), 90.f, 220.f);
        thumbH_ = th;
        (void)tw;
        float h = Height();
        int pw = (int)(W * s), ph = (int)(h * s), m = (int)(16 * s);
        int x = wa.right - pw - m, y = wa.bottom - ph - m;
        if (!hwnd_) {
            if (!CreateTop(L"깃털찰칵 미리보기", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, nullptr, x, y, pw, ph)) return;
            ExcludeFromCapture(hwnd_);
        } else {
            SetWindowPos(hwnd_, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE);
        }
        bmp_.Reset();
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        Invalidate();
        Restart();
    }

    float Height() const { return 12 + thumbH_ + 10 + (pii ? 44 : 0) + 56 + 12; }

    void Restart() {
        if (!hwnd_) return;
        int sec = std::max(2, seconds);
        SetTimer(hwnd_, 1, sec * 1000, nullptr);
    }
    int seconds = 6;

    void Relayout() {
        RECT r;
        GetWindowRect(hwnd_, &r);
        float h = Height();
        int ph = (int)(h * scale_);
        SetWindowPos(hwnd_, nullptr, r.left, r.bottom - ph, r.right - r.left, ph, SWP_NOZORDER | SWP_NOACTIVATE);
        Invalidate();
    }

protected:
    static constexpr float W = 300.f;
    float thumbH_ = 160;
    Com<ID2D1Bitmap> bmp_;
    int hover_ = 0;
    bool down_ = false;
    POINT downPt_{};

    struct Btn { int act; const wchar_t* emoji; const wchar_t* label; D2D1_RECT_F r; };
    std::vector<Btn> Buttons() {
        std::vector<Btn> v;
        const struct { int a; const wchar_t* e; const wchar_t* l; } items[] = {
            {ActEdit, L"1F3A8", L"편집"}, {ActPin, L"1F4CC", L"고정"}, {ActOcr, L"1F50D", L"글자"}, {ActHwp, L"1F4C4", L"한글로"}, {ActFolder, L"1F4C2", L"폴더"}};
        float y = 12 + thumbH_ + 10 + (pii ? 44 : 0), bw = (W - 24) / 5;
        for (int i = 0; i < 5; ++i) v.push_back({items[i].a, items[i].e, items[i].l, D2D1::RectF(12 + i * bw, y, 12 + (i + 1) * bw, y + 52)});
        return v;
    }
    D2D1_RECT_F ThumbRect() const { return D2D1::RectF(12, 12, W - 12, 12 + thumbH_); }
    D2D1_RECT_F CloseRect() const { return D2D1::RectF(W - 40, 18, W - 18, 40); }
    D2D1_RECT_F RedactRect() const { float y = 12 + thumbH_ + 10; return D2D1::RectF(W - 12 - 72, y + 6, W - 12 - 8, y + 34); }

    void OnDeviceLost() override { bmp_.Reset(); }

    void OnPaint(ID2D1DeviceContext* dc) override {
        const auto& c = gfx::C();
        Fill(D2D1::RectF(0, 0, ClientW(), ClientH()), c.bg);
        D2D1_RECT_F tr = ThumbRect();
        Fill(tr, gfx::IsDark() ? 0x17171C : 0xF2F4F6);
        if (!bmp_ && !thumb.empty()) bmp_ = img::ToD2D(dc, thumb);
        if (bmp_) {
            float sw = (float)thumb.w, sh = (float)thumb.h;
            float k = std::min((tr.right - tr.left) / sw, (tr.bottom - tr.top) / sh);
            float w = sw * k, h = sh * k;
            float x = (tr.left + tr.right - w) / 2, y = (tr.top + tr.bottom - h) / 2;
            dc->DrawBitmap(bmp_.Get(), D2D1::RectF(x, y, x + w, y + h), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        StrokeRound(tr, 8, c.line, 1);
        if (hover_ == ActOpen) {
            FillRound(D2D1::RectF(tr.left + 8, tr.bottom - 30, tr.left + 8 + 196, tr.bottom - 8), 11, 0x191F28, 0.82f);
            auto f = gfx::Format(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(L"눌러서 편집 · 끌어서 다른 곳에 놓기", f.Get(), D2D1::RectF(tr.left + 8, tr.bottom - 30, tr.left + 204, tr.bottom - 8), 0xFFFFFF,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        // 닫기
        D2D1_RECT_F cr = CloseRect();
        FillRound(cr, 11, 0x191F28, hover_ == ActClose ? 0.9f : 0.6f);
        Cross((cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2, 8, 0xFFFFFF, 1.6f);
        // 개인정보 경고
        if (pii) {
            float y = 12 + thumbH_ + 10;
            D2D1_RECT_F wr = D2D1::RectF(12, y, W - 12, y + 40);
            FillRound(wr, 10, c.dangerSoft);
            Emoji(L"26A0", D2D1::RectF(22, y + 10, 42, y + 30));
            wchar_t buf[96];
            swprintf(buf, 96, L"개인정보로 보이는 글자 %d곳", pii);
            auto f = gfx::Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(buf, f.Get(), D2D1::RectF(50, y, W - 92, y + 40), c.danger);
            D2D1_RECT_F rr = RedactRect();
            FillRound(rr, 8, hover_ == ActRedact ? 0xD22030 : c.danger);
            Text(L"가리기", f.Get(), rr, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        auto lf = gfx::Format(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        for (auto& b : Buttons()) {
            bool edit = b.act == ActEdit;   // 편집은 눈에 띄게
            if (edit) {
                FillRound(D2D1::RectF(b.r.left + 2, b.r.top, b.r.right - 2, b.r.bottom), 10, hover_ == b.act ? c.hoverStrong : c.accentSoft);
                StrokeRound(D2D1::RectF(b.r.left + 2, b.r.top, b.r.right - 2, b.r.bottom), 10, c.accent, 1.5f);
            } else if (hover_ == b.act) {
                FillRound(b.r, 10, c.hover);
            }
            float cx = (b.r.left + b.r.right) / 2;
            float e = edit ? 13.f : 11.f;
            Emoji(b.emoji, D2D1::RectF(cx - e, b.r.top + 17 - e, cx + e, b.r.top + 17 + e));
            auto bf = edit ? gfx::Format(12.f, DWRITE_FONT_WEIGHT_BOLD) : Com<IDWriteTextFormat>();
            Text(b.label, edit ? bf.Get() : lf.Get(), D2D1::RectF(b.r.left, b.r.top + 30, b.r.right, b.r.bottom - 2), edit ? c.accent : c.text2,
                 DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        StrokeRound(D2D1::RectF(0.5f, 0.5f, ClientW() - 0.5f, ClientH() - 0.5f), 12, c.line, 1);
    }

    int HitAt(float x, float y) {
        auto in = [&](const D2D1_RECT_F& r) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
        if (in(CloseRect())) return ActClose;
        if (pii && in(RedactRect())) return ActRedact;
        for (auto& b : Buttons()) if (in(b.r)) return b.act;
        if (in(ThumbRect())) return ActOpen;
        return 0;
    }

    void Fire(int act) {
        auto cb = onAct;
        if (act == ActClose || act == ActEdit || act == ActOpen || act == ActPin || act == ActHwp) ShowWindow(hwnd_, SW_HIDE);
        if (act == ActRedact) { pii = 0; Relayout(); }
        if (cb) cb(act == ActOpen ? ActEdit : act);
    }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_TIMER:
            if (wp == 1) {
                if (hovering || down_) return 0;
                KillTimer(hwnd_, 1);
                ShowWindow(hwnd_, SW_HIDE);
            }
            return 0;
        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            if (!hovering) {
                hovering = true;
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&t);
            }
            if (down_ && hover_ == ActOpen && (std::abs(GET_X_LPARAM(lp) - downPt_.x) > 5 || std::abs(GET_Y_LPARAM(lp) - downPt_.y) > 5)) {
                down_ = false;
                ReleaseCapture();
                DragFile(hwnd_, path);
                return 0;
            }
            int h = HitAt(x, y);
            if (h != hover_) { hover_ = h; Invalidate(); }
            SetCursor(LoadCursor(nullptr, h ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            hovering = false;
            hover_ = 0;
            Invalidate();
            Restart();
            return 0;
        case WM_LBUTTONDOWN:
            down_ = true;
            downPt_ = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            SetCapture(hwnd_);
            return 0;
        case WM_LBUTTONUP: {
            if (!down_) return 0;
            down_ = false;
            ReleaseCapture();
            int h = HitAt(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_);
            if (h) Fire(h);
            return 0;
        }
        case WM_RBUTTONUP:
            Fire(ActCopy);
            Notice(L"1F4CB", L"다시 복사함");
            return 0;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }
};

static std::unique_ptr<Preview> g_preview;

void Show(const std::wstring& path, const img::Image& im, POINT nearPt, std::function<void(int)> onAct) {
    if (!g_preview) g_preview = std::make_unique<Preview>();
    auto& p = *g_preview;
    p.path = path;
    p.onAct = std::move(onAct);
    p.pii = 0;
    // 미리보기용으로 줄임 (긴 스크롤 캡처는 위쪽만)
    img::Image src = im;
    if (src.h > src.w * 3) src = img::Crop(src, RECT{0, 0, src.w, src.w * 3 / 2});
    int maxSide = 640;
    if (src.w > maxSide || src.h > maxSide) {
        double k = std::min((double)maxSide / src.w, (double)maxSide / src.h);
        src = img::Scale(src, std::max(1, (int)(src.w * k)), std::max(1, (int)(src.h * k)));
    }
    p.thumb = std::move(src);
    p.seconds = Cfg().toastSeconds;
    p.Open(nearPt);
}

bool SetPii(const std::wstring& path, int count) {
    if (!g_preview || !g_preview->hwnd() || !IsWindowVisible(g_preview->hwnd())) return false;
    if (!util::PathEquals(g_preview->path, path)) return false;
    g_preview->pii = count;
    g_preview->Relayout();
    g_preview->Restart();
    return true;
}

void Hide() {
    if (g_preview && g_preview->hwnd()) ShowWindow(g_preview->hwnd(), SW_HIDE);
}
bool Visible() { return g_preview && g_preview->hwnd() && IsWindowVisible(g_preview->hwnd()); }

// ── 짧은 알림 ──
class NoticeWnd : public gfx::D2DWindow {
public:
    std::wstring emoji, text, actionText;
    std::function<void()> action;
    int seconds = 3;
    bool hoverBtn = false;

    void Open() {
        POINT p;
        GetCursorPos(&p);
        float s = 1;
        RECT wa = WorkArea(p, &s);
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float tw = gfx::MeasureText(f.Get(), text);
        float bw = actionText.empty() ? 0 : gfx::MeasureText(f.Get(), actionText) + 28;
        float w = std::min(560.f, 16 + 22 + 10 + tw + (bw ? 12 + bw : 0) + 18), h = 46;
        int pw = (int)(w * s), ph = (int)(h * s);
        int x = (wa.left + wa.right - pw) / 2, y = wa.bottom - ph - (int)(36 * s);
        if (!hwnd_) {
            if (!CreateTop(L"깃털찰칵 알림", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, nullptr, x, y, pw, ph)) return;
            ExcludeFromCapture(hwnd_);
        } else {
            SetWindowPos(hwnd_, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE);
        }
        int corner = 2; // 둥글게
        DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        Invalidate();
        SetTimer(hwnd_, 1, std::max(1, seconds) * 1000, nullptr);
    }

protected:
    D2D1_RECT_F BtnRect() const {
        if (actionText.empty()) return {};
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float bw = gfx::MeasureText(f.Get(), actionText) + 28;
        return D2D1::RectF(ClientW() - 8 - bw, 8, ClientW() - 8, ClientH() - 8);
    }
    void OnPaint(ID2D1DeviceContext*) override {
        Fill(D2D1::RectF(0, 0, ClientW(), ClientH()), 0x191F28);
        float h = ClientH();
        if (!emoji.empty()) Emoji(emoji.c_str(), D2D1::RectF(16, (h - 22) / 2, 38, (h + 22) / 2));
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        D2D1_RECT_F br = BtnRect();
        float right = actionText.empty() ? ClientW() - 14 : br.left - 8;
        Text(text, f.Get(), D2D1::RectF(emoji.empty() ? 18.f : 48.f, 0, right, h), 0xFFFFFF);
        if (!actionText.empty()) {
            FillRound(br, 8, hoverBtn ? 0x1B64DA : 0x3182F6);
            Text(actionText, f.Get(), br, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_TIMER:
            if (hoverBtn) return 0;
            KillTimer(hwnd_, 1);
            ShowWindow(hwnd_, SW_HIDE);
            return 0;
        case WM_MOUSEMOVE: {
            D2D1_RECT_F r = BtnRect();
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            bool h = !actionText.empty() && x >= r.left && x < r.right && y >= r.top && y < r.bottom;
            if (h != hoverBtn) { hoverBtn = h; Invalidate(); }
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&t);
            SetCursor(LoadCursor(nullptr, h ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE: hoverBtn = false; Invalidate(); SetTimer(hwnd_, 1, 1500, nullptr); return 0;
        case WM_LBUTTONUP:
            if (hoverBtn && action) {
                auto a = action;
                ShowWindow(hwnd_, SW_HIDE);
                a();
            } else {
                ShowWindow(hwnd_, SW_HIDE);
            }
            return 0;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }
};

static std::unique_ptr<NoticeWnd> g_notice;

void Notice(const std::wstring& emoji, const std::wstring& text, int seconds, const std::wstring& actionText, std::function<void()> action) {
    if (!g_notice) g_notice = std::make_unique<NoticeWnd>();
    g_notice->emoji = emoji;
    g_notice->text = text;
    g_notice->seconds = seconds;
    g_notice->actionText = actionText;
    g_notice->action = std::move(action);
    g_notice->hoverBtn = false;
    g_notice->Open();
}

static void Pump(int ms) {
    MSG m;
    DWORD end = GetTickCount() + ms;
    while (GetTickCount() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(10);
    }
}

bool ShotPreview(const img::Image& im, const std::wstring& png) {
    Show(L"C:\\샘플.png", im, POINT{200, 200}, nullptr);
    SetPii(L"C:\\샘플.png", 2);
    Pump(250);
    bool ok = gfx::CaptureWindowPng(g_preview->hwnd(), png);
    Hide();
    return ok;
}

bool ShotNotice(const std::wstring& png) {
    Notice(L"1F4CB", L"글자 12줄을 복사함", 5, L"열기", [] {});
    Pump(250);
    bool ok = gfx::CaptureWindowPng(g_notice->hwnd(), png);
    ShowWindow(g_notice->hwnd(), SW_HIDE);
    return ok;
}

} // namespace toast
