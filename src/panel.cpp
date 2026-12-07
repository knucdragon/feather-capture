#include "panel.h"
#include "toast.h"
#include <shellscalingapi.h>
#include <dwmapi.h>

namespace panel {

static const float kW = 300;

bool Panel::Open(const std::wstring& emoji, const std::wstring& title, RECT avoid) {
    emoji_ = emoji;
    title_ = title;
    POINT c{(avoid.left + avoid.right) / 2, (avoid.top + avoid.bottom) / 2};
    HMONITOR mon = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    float s = dx / 96.f;
    int w = (int)(kW * s), h = (int)(150 * s), m = (int)(12 * s);
    RECT wa = mi.rcWork;
    // 오른쪽 → 왼쪽 → 아래 → 위 → 모니터 오른쪽 아래 구석
    int x, y;
    if (avoid.right + m + w <= wa.right) { x = avoid.right + m; y = std::clamp((int)avoid.top, (int)wa.top, (int)wa.bottom - h); }
    else if (avoid.left - m - w >= wa.left) { x = avoid.left - m - w; y = std::clamp((int)avoid.top, (int)wa.top, (int)wa.bottom - h); }
    else if (avoid.bottom + m + h <= wa.bottom) { y = avoid.bottom + m; x = std::clamp((int)avoid.right - w, (int)wa.left, (int)wa.right - w); }
    else if (avoid.top - m - h >= wa.top) { y = avoid.top - m - h; x = std::clamp((int)avoid.right - w, (int)wa.left, (int)wa.right - w); }
    else { x = wa.right - w - m; y = wa.bottom - h - m; }
    if (!hwnd_) {
        if (!CreateTop(L"깃털 캡처", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, nullptr, x, y, w, h)) return false;
        toast::ExcludeFromCapture(hwnd_);
        int corner = 2;
        DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));
    } else {
        SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    }
    Relayout();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    Invalidate();
    return true;
}

void Panel::SetStatus(const std::wstring& s) { status_ = s; Invalidate(); }
void Panel::SetButtons(std::vector<Button> b) { buttons_ = std::move(b); Relayout(); Invalidate(); }
void Panel::SetThumb(const img::Image& im) {
    if (im.empty()) { thumb_ = {}; thumbBmp_.Reset(); Relayout(); return; }
    int maxW = 84, maxH = 160;
    double k = std::min({1.0, (double)maxW / im.w, (double)maxH / im.h});
    img::Image src = im;
    if (im.h > im.w * 4) src = img::Crop(im, RECT{0, im.h - im.w * 4, im.w, im.h});   // 긴 그림은 끝부분
    k = std::min({1.0, (double)maxW / src.w, (double)maxH / src.h});
    thumb_ = img::Scale(src, std::max(1, (int)(src.w * k)), std::max(1, (int)(src.h * k)));
    thumbBmp_.Reset();
    Relayout();
    Invalidate();
}
void Panel::Close() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void Panel::Relayout() {
    if (!hwnd_) return;
    float th = thumb_.empty() ? 0.f : std::min(160.f, (float)thumb_.h) + 12;
    float h = 16 + 26 + 4 + 22 + 12 + th + (buttons_.empty() ? 0 : 40 + 14);
    rects_.clear();
    float y = h - 14 - 40, x = kW - 14;
    for (int i = (int)buttons_.size() - 1; i >= 0; --i) {
        auto f = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float w = gfx::MeasureText(f.Get(), buttons_[i].text) + 28;
        rects_.insert(rects_.begin(), D2D1::RectF(x - w, y, x, y + 40));
        x -= w + 8;
    }
    RECT r;
    GetWindowRect(hwnd_, &r);
    SetWindowPos(hwnd_, nullptr, 0, 0, r.right - r.left, (int)(h * scale_), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Panel::OnPaint(ID2D1DeviceContext* dc) {
    const auto& c = gfx::C();
    float W = ClientW(), H = ClientH();
    Fill(D2D1::RectF(0, 0, W, H), c.bg);
    StrokeRound(D2D1::RectF(0.5f, 0.5f, W - 0.5f, H - 0.5f), 10, c.line, 1);
    float x = 16;
    if (!emoji_.empty()) { Emoji(emoji_.c_str(), D2D1::RectF(16, 16, 40, 40)); x = 48; }
    auto ft = gfx::Format(15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, gfx::TitleFont());
    Text(title_, ft.Get(), D2D1::RectF(x, 14, W - 14, 42), c.text);
    auto fs = gfx::Format(12.5f);
    Text(status_, fs.Get(), D2D1::RectF(16, 46, W - 14, 68), c.text2);
    if (!thumb_.empty()) {
        if (!thumbBmp_) thumbBmp_ = img::ToD2D(dc, thumb_);
        float tw = (float)thumb_.w, th = std::min(160.f, (float)thumb_.h);
        D2D1_RECT_F r = D2D1::RectF(16, 76, 16 + tw, 76 + th);
        if (thumbBmp_) dc->DrawBitmap(thumbBmp_.Get(), r, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        Stroke(r, c.line, 1);
    }
    auto fb = gfx::Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    for (size_t i = 0; i < buttons_.size() && i < rects_.size(); ++i) {
        bool h = hover_ == (int)i;
        bool p = buttons_[i].primary;
        FillRound(rects_[i], 9, p ? (h ? c.accentHover : c.accent) : (h ? c.hoverStrong : c.hover));
        Text(buttons_[i].text, fb.Get(), rects_[i], p ? c.onAccent : c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

LRESULT Panel::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
        if (dragging_) {
            POINT s;
            GetCursorPos(&s);
            SetWindowPos(hwnd_, nullptr, s.x - dragFrom_.x, s.y - dragFrom_.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        int h = -1;
        for (size_t i = 0; i < rects_.size(); ++i)
            if (x >= rects_[i].left && x < rects_[i].right && y >= rects_[i].top && y < rects_[i].bottom) h = (int)i;
        if (h != hover_) { hover_ = h; Invalidate(); }
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&t);
        SetCursor(LoadCursor(nullptr, h >= 0 ? IDC_HAND : IDC_SIZEALL));
        return 0;
    }
    case WM_MOUSELEAVE: hover_ = -1; Invalidate(); return 0;
    case WM_LBUTTONDOWN:
        SetCapture(hwnd_);
        if (hover_ >= 0) { press_ = hover_; return 0; }
        dragging_ = true;
        GetCursorPos(&dragFrom_);
        {
            RECT r;
            GetWindowRect(hwnd_, &r);
            dragFrom_.x -= r.left;
            dragFrom_.y -= r.top;
        }
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        dragging_ = false;
        int p = press_;
        press_ = -1;
        if (p >= 0 && p == hover_ && p < (int)buttons_.size() && onClick) {
            int id = buttons_[p].id;
            auto cb = onClick;
            cb(id);
        }
        return 0;
    }
    case WM_SETCURSOR: return TRUE;
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

} // namespace panel
