#include "ui.h"
#include "util.h"
#include <dwmapi.h>

namespace ui {
using namespace gfx;

namespace {

void Pump(int ms) {
    ULONGLONG until = GetTickCount64() + ms;
    while (GetTickCount64() < until) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
}

bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// 소유 창 위(보이지 않으면 마우스가 있는 화면) 가운데 자리
POINT CenterPos(HWND owner, int w, int h) {
    RECT area{};
    if (owner && IsWindowVisible(owner) && !IsIconic(owner)) {
        GetWindowRect(owner, &area);
    } else {
        POINT cp; GetCursorPos(&cp);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(cp, MONITOR_DEFAULTTONEAREST), &mi);
        area = mi.rcWork;
    }
    POINT p{area.left + ((area.right - area.left) - w) / 2, area.top + ((area.bottom - area.top) - h) / 3};
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST), &mi);
    p.x = std::clamp(p.x, mi.rcWork.left, std::max(mi.rcWork.left, mi.rcWork.right - w));
    p.y = std::clamp(p.y, mi.rcWork.top, std::max(mi.rcWork.top, mi.rcWork.bottom - h));
    return p;
}

void SetClipboardText(HWND owner, const std::wstring& s) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (g) {
        if (void* p = GlobalLock(g)) { memcpy(p, s.c_str(), (s.size() + 1) * sizeof(wchar_t)); GlobalUnlock(g); }
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

// ════════════════ 대화 상자 ════════════════
class DialogWindow : public D2DWindow {
public:
    explicit DialogWindow(DialogSpec& s) : spec_(s) {}
    bool Build(HWND owner);
    int Run();
    int result = 0;

protected:
    void OnPaint(ID2D1DeviceContext*) override;
    LRESULT OnMessage(UINT, WPARAM, LPARAM) override;

private:
    enum Kind { None = 0, Opt, Chk, Btn, Close, Detail };
    struct Hit { int kind = None, index = -1; bool operator==(const Hit& o) const { return kind == o.kind && index == o.index; } };
    void Layout();
    Hit HitAt(float x, float y) const;
    void Activate(const Hit& h);
    int FocusCount() const { return (int)spec_.options.size() + (spec_.checkText.empty() ? 0 : 1) + (int)spec_.buttons.size(); }
    Hit FocusHit(int f) const;
    int FocusOf(const Hit& h) const;
    void Finish(int id) { result = id; done_ = true; }
    void Cancel() { Finish(spec_.cancelId ? spec_.cancelId : (spec_.buttons.empty() ? 0 : spec_.buttons.front().id)); }
    float MaxDetailScroll() const { return std::max(0.f, detailTextH_ - (detailR_.bottom - detailR_.top - 20)); }

    DialogSpec& spec_;
    HWND owner_ = nullptr;
    Com<IDWriteTextFormat> fTitle_, fBody_, fOptTitle_, fOptDesc_, fBtn_, fDetail_, fCheck_;
    float W_ = 420, H_ = 200;
    D2D1_RECT_F emojiR_{}, titleR_{}, bodyR_{}, detailR_{}, checkR_{}, closeR_{};
    std::vector<D2D1_RECT_F> optR_, btnR_;
    std::vector<float> optTitleH_;
    float detailTextH_ = 0, detailScroll_ = 0;
    Hit hover_, press_;
    int focus_ = -1;
    bool done_ = false, keyboard_ = false;
};

bool DialogWindow::Build(HWND owner) {
    owner_ = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    // 띄울 화면에서 바로 만들어야 그 화면의 배율(DPI)로 그려짐
    POINT p0 = CenterPos(owner_, 100, 100);
    if (!CreateTop(APP_NAME, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, 0, owner_, p0.x, p0.y, 100, 100)) return false;
    fTitle_ = WrapFormat(18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
    fBody_ = WrapFormat(13.5f);
    fOptTitle_ = WrapFormat(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    fOptDesc_ = WrapFormat(12.f);
    fBtn_ = Format(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    fDetail_ = WrapFormat(12.f);
    fCheck_ = Format(13.f);
    Layout();
    int w = PxI(W_), h = PxI(H_);
    POINT p = CenterPos(owner_, w, h);
    MARGINS m{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd_, &m);
    SetWindowPos(hwnd_, nullptr, p.x, p.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    // 처음 초점: 기본 단추(또는 기본 선택지)
    focus_ = -1;
    for (int f = 0; f < FocusCount(); ++f) {
        Hit h2 = FocusHit(f);
        int id = h2.kind == Opt ? spec_.options[h2.index].id : h2.kind == Btn ? spec_.buttons[h2.index].id : -999;
        if (id == spec_.defaultId) { focus_ = f; break; }
    }
    if (focus_ < 0 && !spec_.buttons.empty()) focus_ = FocusCount() - 1;
    return true;
}

void DialogWindow::Layout() {
    const float pad = 24;
    W_ = !spec_.detail.empty() ? 540.f : !spec_.options.empty() ? 470.f : 420.f;
    float inner = W_ - pad * 2;
    float y = pad;
    closeR_ = D2D1::RectF(W_ - 44, 12, W_ - 12, 44);
    if (!spec_.emoji.empty()) { emojiR_ = D2D1::RectF(pad, y, pad + 40, y + 40); y += 40 + 14; }
    else { emojiR_ = {}; y += 4; }
    float th = MeasureHeight(fTitle_.Get(), spec_.title, inner);
    titleR_ = D2D1::RectF(pad, y, pad + inner, y + th);
    y += th;
    if (!spec_.body.empty()) {
        y += 8;
        float bh = MeasureHeight(fBody_.Get(), spec_.body, inner);
        bodyR_ = D2D1::RectF(pad, y, pad + inner, y + bh);
        y += bh;
    }
    optR_.clear(); optTitleH_.clear();
    if (!spec_.options.empty()) {
        y += 18;
        for (auto& o : spec_.options) {
            float tw = inner - 60 - 14;
            float t = MeasureHeight(fOptTitle_.Get(), o.title, tw);
            float d = o.desc.empty() ? 0 : MeasureHeight(fOptDesc_.Get(), o.desc, tw) + 2;
            float h = std::max(58.f, 14 + t + d + 14);
            optR_.push_back(D2D1::RectF(pad, y, pad + inner, y + h));
            optTitleH_.push_back(t);
            y += h + 8;
        }
        y -= 8;
    }
    if (!spec_.detail.empty()) {
        y += 16;
        detailTextH_ = MeasureHeight(fDetail_.Get(), spec_.detail, inner - 28);
        float h = std::min(detailTextH_ + 20, 200.f);
        detailR_ = D2D1::RectF(pad, y, pad + inner, y + h);
        y += h;
    }
    if (!spec_.checkText.empty()) {
        y += 16;
        float cw = MeasureText(fCheck_.Get(), spec_.checkText) + 30;
        checkR_ = D2D1::RectF(pad, y, pad + std::min(cw, inner), y + 22);
        y += 22;
    }
    // 단추: 오른쪽 정렬 (주 단추가 맨 오른쪽)
    y += 24;
    btnR_.assign(spec_.buttons.size(), {});
    float x = W_ - pad;
    for (int i = (int)spec_.buttons.size() - 1; i >= 0; --i) {
        float bw = std::max(88.f, MeasureText(fBtn_.Get(), spec_.buttons[i].text) + 36);
        btnR_[i] = D2D1::RectF(x - bw, y, x, y + 42);
        x -= bw + 8;
    }
    // 단추가 많아 넘치면 한 줄씩 아래로 (넓게)
    if (!btnR_.empty() && btnR_.front().left < pad) {
        float yy = y;
        for (size_t i = 0; i < btnR_.size(); ++i) { btnR_[i] = D2D1::RectF(pad, yy, W_ - pad, yy + 42); yy += 50; }
        y = yy - 50;
    }
    y += 42 + pad;
    H_ = y;
}

DialogWindow::Hit DialogWindow::HitAt(float x, float y) const {
    if (spec_.cancelId && In(closeR_, x, y)) return {Close, 0};
    for (int i = 0; i < (int)optR_.size(); ++i) if (In(optR_[i], x, y)) return {Opt, i};
    for (int i = 0; i < (int)btnR_.size(); ++i) if (In(btnR_[i], x, y)) return {Btn, i};
    if (!spec_.checkText.empty() && In(checkR_, x, y)) return {Chk, 0};
    if (!spec_.detail.empty() && In(detailR_, x, y)) return {Detail, 0};
    return {};
}

DialogWindow::Hit DialogWindow::FocusHit(int f) const {
    int n = (int)spec_.options.size();
    if (f < n) return {Opt, f};
    f -= n;
    if (!spec_.checkText.empty()) { if (f == 0) return {Chk, 0}; f -= 1; }
    if (f >= 0 && f < (int)spec_.buttons.size()) return {Btn, f};
    return {};
}

int DialogWindow::FocusOf(const Hit& h) const {
    for (int f = 0; f < FocusCount(); ++f) if (FocusHit(f) == h) return f;
    return -1;
}

void DialogWindow::Activate(const Hit& h) {
    switch (h.kind) {
    case Opt: Finish(spec_.options[h.index].id); break;
    case Btn: Finish(spec_.buttons[h.index].id); break;
    case Chk: spec_.checkValue = !spec_.checkValue; Invalidate(); break;
    case Close: Cancel(); break;
    default: break;
    }
}

void DialogWindow::OnPaint(ID2D1DeviceContext*) {
    const auto& c = C();
    if (!spec_.emoji.empty()) Emoji(spec_.emoji.c_str(), emojiR_);
    if (spec_.cancelId) {
        if (hover_.kind == Close) FillRound(closeR_, 8, c.hover);
        Cross((closeR_.left + closeR_.right) / 2, (closeR_.top + closeR_.bottom) / 2, 10, c.text3, 1.5f);
    }
    TextTop(spec_.title, fTitle_.Get(), titleR_, c.text);
    if (!spec_.body.empty()) TextTop(spec_.body, fBody_.Get(), bodyR_, c.text2);
    for (int i = 0; i < (int)optR_.size(); ++i) {
        const auto& o = spec_.options[i];
        D2D1_RECT_F r = optR_[i];
        bool hov = hover_.kind == Opt && hover_.index == i;
        bool foc = keyboard_ && FocusHit(focus_) == Hit{Opt, i};
        FillRound(r, 12, hov ? c.hover : c.bgSub);
        StrokeRound(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 12, foc ? c.accent : c.line, foc ? 2.f : 1.f);
        float cy = (r.top + r.bottom) / 2;
        if (!o.emoji.empty()) Emoji(o.emoji.c_str(), D2D1::RectF(r.left + 16, cy - 14, r.left + 44, cy + 14));
        float tx = r.left + 60, tw = r.right - 14 - tx;
        float t = optTitleH_[i];
        float d = o.desc.empty() ? 0 : MeasureHeight(fOptDesc_.Get(), o.desc, tw) + 2;
        float top = cy - (t + d) / 2;
        TextTop(o.title, fOptTitle_.Get(), D2D1::RectF(tx, top, tx + tw, top + t + 2), c.text);
        if (!o.desc.empty()) TextTop(o.desc, fOptDesc_.Get(), D2D1::RectF(tx, top + t + 2, tx + tw, top + t + d + 2), c.text3);
        Chevron(r.right - 18, cy, 9, 0, c.text3, 1.4f);
    }
    if (!spec_.detail.empty()) {
        FillRound(detailR_, 10, c.bgSub);
        StrokeRound(detailR_, 10, c.line, 1);
        D2D1_RECT_F inner = D2D1::RectF(detailR_.left + 14, detailR_.top + 10, detailR_.right - 14, detailR_.bottom - 10);
        dc_->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_ALIASED);
        TextTop(spec_.detail, fDetail_.Get(), D2D1::RectF(inner.left, inner.top - detailScroll_, inner.right, inner.top - detailScroll_ + detailTextH_ + 4), c.text2);
        dc_->PopAxisAlignedClip();
        if (MaxDetailScroll() > 0) {
            float track = detailR_.bottom - detailR_.top - 16;
            float total = detailTextH_ + 20;
            float th = std::max(24.f, track * (detailR_.bottom - detailR_.top) / total);
            float ty = detailR_.top + 8 + (track - th) * (detailScroll_ / MaxDetailScroll());
            FillRound(D2D1::RectF(detailR_.right - 8, ty, detailR_.right - 4, ty + th), 2, c.text3, 0.5f);
        }
    }
    if (!spec_.checkText.empty()) {
        D2D1_RECT_F b = D2D1::RectF(checkR_.left, checkR_.top + 2, checkR_.left + 18, checkR_.top + 20);
        bool foc = keyboard_ && FocusHit(focus_).kind == Chk;
        if (spec_.checkValue) {
            FillRound(b, 5, c.accent);
            Check((b.left + b.right) / 2, (b.top + b.bottom) / 2 + 0.5f, 10, c.onAccent, 1.8f);
        } else {
            FillRound(b, 5, c.bg);
            StrokeRound(D2D1::RectF(b.left + 0.75f, b.top + 0.75f, b.right - 0.75f, b.bottom - 0.75f), 5,
                        hover_.kind == Chk ? c.text3 : c.disabled, 1.5f);
        }
        if (foc) StrokeRound(D2D1::RectF(b.left - 3, b.top - 3, b.right + 3, b.bottom + 3), 7, c.accent, 1.5f);
        Text(spec_.checkText, fCheck_.Get(), D2D1::RectF(checkR_.left + 28, checkR_.top, checkR_.right + 200, checkR_.bottom), c.text2);
    }
    for (int i = 0; i < (int)btnR_.size(); ++i) {
        const auto& b = spec_.buttons[i];
        D2D1_RECT_F r = btnR_[i];
        bool hov = hover_.kind == Btn && hover_.index == i;
        bool foc = keyboard_ && FocusHit(focus_) == Hit{Btn, i};
        UINT32 bgc, tc;
        switch (b.style) {
        case BtnStyle::Primary: bgc = hov ? c.accentHover : c.accent; tc = c.onAccent; break;
        case BtnStyle::Danger: bgc = c.danger; tc = 0xFFFFFF; break;
        default: bgc = hov ? c.hoverStrong : c.bgBar; tc = c.text; break;
        }
        FillRound(r, 11, bgc, (b.style == BtnStyle::Danger && hov) ? 0.88f : 1.f);
        if (foc) StrokeRound(D2D1::RectF(r.left - 3, r.top - 3, r.right + 3, r.bottom + 3), 13, c.accent, 1.5f);
        Text(b.text, fBtn_.Get(), r, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

LRESULT DialogWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) return 0; // 창 전체를 그리기 영역으로 (제목 표시줄 없음)
        break;
    case WM_NCACTIVATE: return DefWindowProcW(hwnd_, msg, wp, -1);
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &p);
        Hit h = HitAt(Dip(p.x), Dip(p.y));
        return h.kind == None ? HTCAPTION : HTCLIENT;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p; GetCursorPos(&p); ScreenToClient(hwnd_, &p);
            Hit h = HitAt(Dip(p.x), Dip(p.y));
            SetCursor(LoadCursor(nullptr, (h.kind == Opt || h.kind == Btn || h.kind == Chk || h.kind == Close) ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        Hit h = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        if (!(h == hover_)) { hover_ = h; Invalidate(); }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE: hover_ = {}; Invalidate(); return 0;
    case WM_LBUTTONDOWN:
        press_ = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        SetCapture(hwnd_);
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        Hit h = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        if (h == press_ && h.kind != None && h.kind != Detail) { int f = FocusOf(h); if (f >= 0) focus_ = f; Activate(h); }
        press_ = {};
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (!spec_.detail.empty()) {
            detailScroll_ = std::clamp(detailScroll_ - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 48.f, 0.f, MaxDetailScroll());
            Invalidate();
        }
        return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        int n = FocusCount();
        bool shift = GetKeyState(VK_SHIFT) < 0, ctrl = GetKeyState(VK_CONTROL) < 0;
        switch (wp) {
        case VK_ESCAPE: Cancel(); return 0;
        case VK_TAB: keyboard_ = true; if (n) focus_ = (focus_ + (shift ? n - 1 : 1) + n) % n; Invalidate(); return 0;
        case VK_UP: case VK_LEFT: keyboard_ = true; if (n) focus_ = (focus_ - 1 + n) % n; Invalidate(); return 0;
        case VK_DOWN: case VK_RIGHT: keyboard_ = true; if (n) focus_ = (focus_ + 1) % n; Invalidate(); return 0;
        case VK_SPACE: if (focus_ >= 0) Activate(FocusHit(focus_)); return 0;
        case VK_RETURN: {
            Hit h = focus_ >= 0 ? FocusHit(focus_) : Hit{};
            if (h.kind == Opt || h.kind == Btn) Activate(h);
            else if (spec_.defaultId) Finish(spec_.defaultId);
            return 0;
        }
        case VK_PRIOR: case VK_NEXT:
            if (!spec_.detail.empty()) {
                detailScroll_ = std::clamp(detailScroll_ + (wp == VK_NEXT ? 150.f : -150.f), 0.f, MaxDetailScroll());
                Invalidate();
            }
            return 0;
        case 'C':
            if (ctrl) {
                std::wstring s = spec_.title + L"\r\n" + spec_.body;
                if (!spec_.detail.empty()) s += L"\r\n\r\n" + spec_.detail;
                SetClipboardText(hwnd_, s);
                return 0;
            }
            break;
        }
        if (msg == WM_SYSKEYDOWN) break;
        return 0;
    }
    case WM_CLOSE: Cancel(); return 0;
    case WM_SETTINGCHANGE: case WM_THEMECHANGED: Invalidate(); break;
    case WM_DPICHANGED: {
        // 다른 배율의 화면으로 옮기면 같은 크기(DIP)로 다시 맞춤
        RECT* r = reinterpret_cast<RECT*>(lp);
        D2DWindow::OnMessage(msg, wp, lp);
        SetWindowPos(hwnd_, nullptr, r->left, r->top, PxI(W_), PxI(H_), SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

int DialogWindow::Run() {
    bool reenable = owner_ && IsWindowEnabled(owner_);
    if (reenable) EnableWindow(owner_, FALSE);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    result = spec_.cancelId;
    MSG m;
    while (!done_ && hwnd_) {
        BOOL r = GetMessageW(&m, nullptr, 0, 0);
        if (r == 0) { PostQuitMessage((int)m.wParam); break; }
        if (r < 0) break;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    // 소유 창을 먼저 다시 살린 뒤 닫아야 다른 프로그램으로 초점이 넘어가지 않음
    if (reenable) EnableWindow(owner_, TRUE);
    if (owner_ && IsWindowVisible(owner_)) SetActiveWindow(owner_);
    if (hwnd_) DestroyWindow(hwnd_);
    return result;
}

// ════════════════ 팝업 메뉴 ════════════════
class MenuWindow : public D2DWindow {
public:
    explicit MenuWindow(const std::vector<MenuItem>& items) : items_(items) {}
    bool Build(HWND owner, POINT anchor, bool above);
    int Run();

protected:
    void OnPaint(ID2D1DeviceContext*) override;
    LRESULT OnMessage(UINT, WPARAM, LPARAM) override;

private:
    float ItemH(const MenuItem& m) const {
        return m.kind == ItemKind::Separator ? 9.f : m.kind == ItemKind::Header ? 26.f : 32.f;
    }
    bool Selectable(int i) const {
        return i >= 0 && i < (int)items_.size() && !items_[i].disabled && items_[i].kind != ItemKind::Separator &&
               items_[i].kind != ItemKind::Header;
    }
    int HitAt(float x, float y) const;
    void MoveHover(int dir);
    void EnsureVisible(int i);
    void Key(WPARAM vk);
    std::vector<MenuItem> items_;
    std::vector<float> tops_;
    float W_ = 200, contentH_ = 0, viewH_ = 0, scroll_ = 0;
    int hover_ = -1, result_ = 0;
    bool done_ = false, lead_ = false, armed_ = false;
    POINT openPt_{};
    HWND startFg_ = nullptr;
    UINT32 menuBg_ = 0xFFFFFF;
    Com<IDWriteTextFormat> fText_, fHint_, fHead_;
};

bool MenuWindow::Build(HWND owner, POINT anchor, bool above) {
    if (!CreateTop(L"", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, owner, anchor.x, anchor.y, 1, 1)) return false;
    fText_ = Format(13.f);
    fHint_ = Format(12.f);
    fHead_ = Format(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    menuBg_ = IsDark() ? 0x26262D : 0xFFFFFF;
    float textW = 0, hintW = 0;
    bool anyToggle = false, anyRadio = false;
    for (auto& m : items_) {
        if (!m.emoji.empty()) lead_ = true;
        textW = std::max(textW, MeasureText(m.kind == ItemKind::Header ? fHead_.Get() : fText_.Get(), m.text));
        if (!m.hint.empty()) hintW = std::max(hintW, MeasureText(fHint_.Get(), m.hint));
        if (m.kind == ItemKind::Toggle) anyToggle = true;
        if (m.kind == ItemKind::Radio) anyRadio = true;
    }
    float right = (anyToggle ? 44.f : anyRadio ? 26.f : 0.f);
    W_ = std::clamp(6 + 12 + (lead_ ? 28.f : 0.f) + textW + (hintW > 0 ? 28 + hintW : 0) + right + 14 + 6, 180.f, 460.f);
    float y = 6;
    tops_.clear();
    for (auto& m : items_) { tops_.push_back(y); y += ItemH(m); }
    contentH_ = y + 6;
    // 화면 안에 들어가도록 (넘치면 스크롤)
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &mi);
    float maxH = Dip(mi.rcWork.bottom - mi.rcWork.top) - 16;
    viewH_ = std::min(contentH_, maxH);
    int w = PxI(W_), h = PxI(viewH_);
    int x = anchor.x, yy = above ? anchor.y - h : anchor.y;
    if (!above && yy + h > mi.rcWork.bottom) yy = std::max<int>(mi.rcWork.top, anchor.y - h);
    if (above && yy < mi.rcWork.top) yy = std::min<int>(anchor.y, mi.rcWork.bottom - h);
    if (x + w > mi.rcWork.right) x = mi.rcWork.right - w;
    x = std::max<int>(x, mi.rcWork.left);
    yy = std::clamp<int>(yy, mi.rcWork.top, std::max<int>(mi.rcWork.top, mi.rcWork.bottom - h));
    SetWindowPos(hwnd_, HWND_TOPMOST, x, yy, w, h, SWP_NOACTIVATE);
    GetCursorPos(&openPt_);
    return true;
}

int MenuWindow::HitAt(float x, float y) const {
    if (x < 0 || x >= W_ || y < 0 || y >= viewH_) return -1;
    float cy = y + scroll_;
    for (int i = 0; i < (int)items_.size(); ++i)
        if (cy >= tops_[i] && cy < tops_[i] + ItemH(items_[i])) return i;
    return -1;
}

void MenuWindow::EnsureVisible(int i) {
    if (i < 0) return;
    float top = tops_[i], bot = top + ItemH(items_[i]);
    if (top - 6 < scroll_) scroll_ = std::max(0.f, top - 6);
    else if (bot + 6 > scroll_ + viewH_) scroll_ = std::min(contentH_ - viewH_, bot + 6 - viewH_);
}

void MenuWindow::MoveHover(int dir) {
    int n = (int)items_.size();
    if (!n) return;
    int i = hover_;
    for (int k = 0; k < n; ++k) {
        i = (i < 0) ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
        if (Selectable(i)) { hover_ = i; EnsureVisible(i); Invalidate(); return; }
    }
}

void MenuWindow::Key(WPARAM vk) {
    switch (vk) {
    case VK_UP: MoveHover(-1); break;
    case VK_DOWN: MoveHover(1); break;
    case VK_HOME: hover_ = -1; MoveHover(1); break;
    case VK_END: hover_ = -1; MoveHover(-1); break;
    case VK_PRIOR: for (int k = 0; k < 8; ++k) MoveHover(-1); break;
    case VK_NEXT: for (int k = 0; k < 8; ++k) MoveHover(1); break;
    case VK_RETURN: case VK_SPACE:
        if (Selectable(hover_)) { result_ = items_[hover_].id; done_ = true; }
        break;
    case VK_ESCAPE: case VK_MENU: case VK_LEFT: case VK_F10: done_ = true; break;
    default: break;
    }
}

void MenuWindow::OnPaint(ID2D1DeviceContext*) {
    const auto& c = C();
    Fill(D2D1::RectF(0, 0, W_, viewH_), menuBg_);
    StrokeRound(D2D1::RectF(0.5f, 0.5f, W_ - 0.5f, viewH_ - 0.5f), 8, c.line, 1);
    dc_->PushAxisAlignedClip(D2D1::RectF(1, 1, W_ - 1, viewH_ - 1), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < (int)items_.size(); ++i) {
        const MenuItem& m = items_[i];
        float top = tops_[i] - scroll_, h = ItemH(m);
        if (top + h < 0 || top > viewH_) continue;
        if (m.kind == ItemKind::Separator) { LineH(12, W_ - 12, top + h / 2, c.line); continue; }
        float x = 6 + 12;
        if (m.kind == ItemKind::Header) {
            Text(m.text, fHead_.Get(), D2D1::RectF(x, top + 2, W_ - 12, top + h), c.text3);
            continue;
        }
        if (i == hover_ && !m.disabled) FillRound(D2D1::RectF(5, top + 1, W_ - 5, top + h - 1), 7, c.hoverStrong);
        float alpha = m.disabled ? 0.45f : 1.f;
        if (lead_) {
            if (!m.emoji.empty()) Emoji(m.emoji.c_str(), D2D1::RectF(x, top + h / 2 - 9, x + 18, top + h / 2 + 9), alpha);
            x += 28;
        }
        float right = W_ - 6 - 12;
        if (m.kind == ItemKind::Toggle) {
            Toggle(D2D1::RectF(right - 32, top + h / 2 - 9, right, top + h / 2 + 9), m.checked, i == hover_);
            right -= 44;
        } else if (m.kind == ItemKind::Radio) {
            if (m.checked) Check(right - 7, top + h / 2, 12, c.accent, 1.8f);
            right -= 26;
        }
        if (!m.hint.empty()) {
            Text(m.hint, fHint_.Get(), D2D1::RectF(x, top, right, top + h), c.text3, DWRITE_TEXT_ALIGNMENT_TRAILING);
            right -= MeasureText(fHint_.Get(), m.hint) + 16;
        }
        Text(m.text, fText_.Get(), D2D1::RectF(x, top, std::max(x, right), top + h), m.disabled ? c.disabled : c.text);
    }
    dc_->PopAxisAlignedClip();
    if (contentH_ > viewH_) {
        // 스크롤 위치 표시
        float th = std::max(24.f, viewH_ * viewH_ / contentH_);
        float ty = 4 + (viewH_ - 8 - th) * (scroll_ / (contentH_ - viewH_));
        FillRound(D2D1::RectF(W_ - 5, ty, W_ - 2, ty + th), 1.5f, c.text3, 0.5f);
    }
}

LRESULT MenuWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        POINT cp; GetCursorPos(&cp);
        if (abs(cp.x - openPt_.x) > 2 || abs(cp.y - openPt_.y) > 2) armed_ = true;
        int h = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        if (h >= 0 && !Selectable(h)) h = -1;
        if (h != hover_ && (h >= 0 || armed_)) { hover_ = h; Invalidate(); }
        return 0;
    }
    case WM_LBUTTONUP: case WM_RBUTTONUP: {
        float x = Dip(GET_X_LPARAM(lp)), y = Dip(GET_Y_LPARAM(lp));
        int h = HitAt(x, y);
        if (h >= 0 && Selectable(h) && armed_) { result_ = items_[h].id; done_ = true; }
        armed_ = true;
        return 0;
    }
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: {
        float x = Dip(GET_X_LPARAM(lp)), y = Dip(GET_Y_LPARAM(lp));
        if (x < 0 || y < 0 || x >= W_ || y >= viewH_) done_ = true; // 바깥 클릭 → 닫기
        armed_ = true;
        return 0;
    }
    case WM_CAPTURECHANGED: if ((HWND)lp != hwnd_) done_ = true; return 0;
    case WM_TIMER: {
        // 다른 프로그램으로 넘어가면 닫기 (끌어 놓기처럼 처음부터 다른 프로그램이 앞에 있던 경우는 바뀔 때만)
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid != GetCurrentProcessId() && fg != startFg_) done_ = true;
        return 0;
    }
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

int MenuWindow::Run() {
    startFg_ = GetForegroundWindow();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetCapture(hwnd_);
    SetTimer(hwnd_, 1, 150, nullptr);
    MSG m;
    while (!done_ && hwnd_) {
        BOOL r = GetMessageW(&m, nullptr, 0, 0);
        if (r == 0) { PostQuitMessage((int)m.wParam); break; }
        if (r < 0) break;
        switch (m.message) {
        case WM_KEYDOWN: case WM_SYSKEYDOWN: Key(m.wParam); continue;
        case WM_KEYUP: case WM_SYSKEYUP: case WM_CHAR: case WM_SYSCHAR: continue;
        case WM_MOUSEWHEEL:
            if (contentH_ > viewH_) {
                scroll_ = std::clamp(scroll_ - GET_WHEEL_DELTA_WPARAM(m.wParam) / 120.f * 96.f, 0.f, contentH_ - viewH_);
                Invalidate();
            }
            continue;
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
        if (hwnd_ && !done_ && GetCapture() != hwnd_) done_ = true;
    }
    if (hwnd_) {
        KillTimer(hwnd_, 1);
        if (GetCapture() == hwnd_) ReleaseCapture();
        DestroyWindow(hwnd_);
    }
    return result_;
}

} // namespace

int ShowDialog(HWND owner, DialogSpec& spec) {
    DialogWindow w(spec);
    if (!w.Build(owner)) return spec.cancelId;
    return w.Run();
}

int PopupMenu(HWND owner, POINT anchor, const std::vector<MenuItem>& items, bool above) {
    if (items.empty()) return 0;
    MenuWindow w(items);
    if (!w.Build(owner, anchor, above)) return 0;
    return w.Run();
}

bool Confirm(HWND owner, const std::wstring& title, const std::wstring& body, const std::wstring& yes, bool danger, const std::wstring& emoji) {
    DialogSpec s;
    s.emoji = !emoji.empty() ? emoji : danger ? L"26A0" : L"2753";
    s.title = title;
    s.body = body;
    s.buttons = {{2, L"아니요"}, {1, yes, danger ? BtnStyle::Danger : BtnStyle::Primary}};
    s.defaultId = danger ? 2 : 1;
    s.cancelId = 2;
    return ShowDialog(owner, s) == 1;
}

void Info(HWND owner, const std::wstring& title, const std::wstring& body, bool warn, const std::wstring& emoji) {
    DialogSpec s;
    s.emoji = !emoji.empty() ? emoji : warn ? L"26A0" : L"2139";
    s.title = title;
    s.body = body;
    s.buttons = {{1, L"확인", BtnStyle::Primary}};
    s.defaultId = 1;
    s.cancelId = 1;
    ShowDialog(owner, s);
}

void ShotDialog(HWND owner, DialogSpec& spec, const std::wstring& png) {
    DialogWindow w(spec);
    if (!w.Build(owner)) return;
    ShowWindow(w.hwnd(), SW_SHOW);
    SetForegroundWindow(w.hwnd());
    Pump(500);
    CaptureWindowPng(w.hwnd(), png);
    DestroyWindow(w.hwnd());
}

void ShotMenu(HWND owner, POINT anchor, const std::vector<MenuItem>& items, bool above, const std::wstring& png) {
    MenuWindow w(items);
    if (!w.Build(owner, anchor, above)) return;
    ShowWindow(w.hwnd(), SW_SHOWNOACTIVATE);
    Pump(400);
    CaptureWindowPng(w.hwnd(), png);
    DestroyWindow(w.hwnd());
}

} // namespace ui
