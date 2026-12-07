#include "drawboard.h"
#include "annot.h"
#include "gfx.h"
#include "toast.h"
#include "store.h"
#include "index.h"
#include "util.h"
#include <dwmapi.h>

namespace drawboard {

namespace {

using annot::Tool;

enum Bid { BTool = 100, BColor = 200, BClear = 300, BPass, BShot, BUndo, BClose };
const Tool kTools[] = {Tool::Pen, Tool::Marker, Tool::Arrow, Tool::Rect, Tool::Ellipse, Tool::Eraser};
const UINT32 kCols[] = {0xF04452, 0xFFC800, 0x15C47E, 0x3182F6, 0xFFFFFF};

class Board;
class Bar;
Board* g_board = nullptr;
Bar* g_bar = nullptr;

class Board {
public:
    HWND hwnd = nullptr;
    RECT virt{};
    annot::Doc doc;
    annot::Interaction ia;
    annot::Painter painter;
    bool passThrough = false;

    bool Create() {
        virt = img::VirtualScreen();
        static bool reg = false;
        if (!reg) {
            WNDCLASSW wc{};
            wc.lpfnWndProc = Proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"FeatherDrawBoard";
            wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
            RegisterClassW(&wc);
            reg = true;
        }
        hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"FeatherDrawBoard", L"깃털 캡처 화면 판서", WS_POPUP, virt.left, virt.top,
                               virt.right - virt.left, virt.bottom - virt.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd) return false;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)this);
        ia.doc = &doc;
        ia.tool = Tool::Pen;
        ia.color = kCols[0];
        ia.width = 4.f;
        ia.changed = [this] { Dirty(); };
        if (!Surface()) { DestroyWindow(hwnd); hwnd = nullptr; return false; }
        Render();
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        return true;
    }

    ~Board() {
        if (hwnd) { SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); DestroyWindow(hwnd); }
        rt_.Reset();
        if (mem_) { SelectObject(mem_, old_); DeleteDC(mem_); }
        if (dib_) DeleteObject(dib_);
    }

    void Dirty() {
        if (!pending_) { pending_ = true; SetTimer(hwnd, 1, 12, nullptr); }
    }

    void Render() {
        pending_ = false;
        if (!rt_) return;
        int w = virt.right - virt.left, h = virt.bottom - virt.top;
        RECT rc{0, 0, w, h};
        rt_->BindDC(mem_, &rc);
        rt_->BeginDraw();
        // 거의 투명한 바탕: 눈에는 안 보이지만 마우스는 받음
        rt_->Clear(D2D1::ColorF(0, 0, 0, passThrough ? 0.f : 1.f / 255.f));
        rt_->SetTransform(D2D1::Matrix3x2F::Identity());
        painter.Draw(rt_.Get(), doc, ia.Preview(), -1, 1.f);
        rt_->EndDraw();
        POINT src{0, 0}, dst{virt.left, virt.top};
        SIZE sz{w, h};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        HDC screen = GetDC(nullptr);
        UpdateLayeredWindow(hwnd, screen, &dst, &sz, mem_, &src, 0, &bf, ULW_ALPHA);
        ReleaseDC(nullptr, screen);
    }

    void SetPass(bool on) {
        passThrough = on;
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (on) ex |= WS_EX_TRANSPARENT; else ex &= ~(LONG_PTR)WS_EX_TRANSPARENT;
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
        Render();
    }

private:
    HDC mem_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ old_ = nullptr;
    Com<ID2D1DCRenderTarget> rt_;
    bool pending_ = false;

    bool Surface() {
        int w = virt.right - virt.left, h = virt.bottom - virt.top;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        mem_ = CreateCompatibleDC(nullptr);
        dib_ = CreateDIBSection(mem_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib_) return false;
        old_ = SelectObject(mem_, dib_);
        D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                                       D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        return SUCCEEDED(gfx::D2D()->CreateDCRenderTarget(&p, rt_.Put()));
    }

    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        auto* self = (Board*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (!self) return DefWindowProcW(h, m, w, l);
        auto pt = [&] { return D2D1_POINT_2F{(float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l)}; };
        switch (m) {
        case WM_TIMER: KillTimer(h, 1); self->Render(); return 0;
        case WM_LBUTTONDOWN: SetCapture(h); self->ia.Down(pt(), (w & MK_SHIFT) != 0); self->Dirty(); return 0;
        case WM_MOUSEMOVE: if (self->ia.Busy()) self->ia.Move(pt(), (w & MK_SHIFT) != 0); return 0;
        case WM_LBUTTONUP: ReleaseCapture(); self->ia.Up(pt(), (w & MK_SHIFT) != 0); self->Dirty(); return 0;
        case WM_RBUTTONUP: if (self->doc.Undo()) self->Dirty(); return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) { RunOnUi([] { Stop(); }); return 0; }
            if (w == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) { if (self->doc.Undo()) self->Dirty(); return 0; }
            if (w == VK_DELETE) { self->doc.Push(); self->doc.shapes.clear(); self->Dirty(); return 0; }
            return 0;
        case WM_CLOSE: RunOnUi([] { Stop(); }); return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
};

class Bar : public gfx::D2DWindow {
public:
    bool Create() {
        POINT p;
        GetCursorPos(&p);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
        float s = GetDpiForSystem() / 96.f;
        int w = (int)(W() * s), h = (int)(52 * s);
        int x = (mi.rcWork.left + mi.rcWork.right - w) / 2, y = mi.rcWork.top + (int)(16 * s);
        // 판이 앞으로 와도 단추 막대가 가려지지 않게 판을 주인으로 둠
        HWND owner = g_board ? g_board->hwnd : nullptr;
        if (!CreateTop(L"화면 판서", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, owner, x, y, w, h)) return false;
        toast::ExcludeFromCapture(hwnd_);
        int corner = 2;
        DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        return true;
    }
    static float W() { return 8 + 6 * 38 + 10 + 5 * 30 + 10 + 4 * 38 + 8; }

protected:
    struct B { int id; D2D1_RECT_F r; };
    std::vector<B> btns_;
    int hover_ = 0;
    bool dragging_ = false;
    POINT from_{};

    void Build() {
        btns_.clear();
        float x = 8;
        for (int i = 0; i < 6; ++i) { btns_.push_back({BTool + i, D2D1::RectF(x, 8, x + 36, 44)}); x += 38; }
        x += 10;
        for (int i = 0; i < 5; ++i) { btns_.push_back({BColor + i, D2D1::RectF(x, 13, x + 26, 39)}); x += 30; }
        x += 10;
        for (int id : {BUndo, BPass, BShot, BClose}) { btns_.push_back({id, D2D1::RectF(x, 8, x + 36, 44)}); x += 38; }
    }
    ID2D1SolidColorBrush* Brush(UINT32 col, float a = 1) {
        if (!br_ || brDc_ != dc_) { br_.Reset(); dc_->CreateSolidColorBrush(gfx::Col(col, a), br_.Put()); brDc_ = dc_; }
        br_->SetColor(gfx::Col(col, a));
        return br_.Get();
    }
    Com<ID2D1SolidColorBrush> br_;
    ID2D1DeviceContext* brDc_ = nullptr;

    void OnPaint(ID2D1DeviceContext*) override {
        const auto& c = gfx::C();
        Build();
        Fill(D2D1::RectF(0, 0, ClientW(), ClientH()), c.bg);
        if (!g_board) return;
        for (auto& b : btns_) {
            bool h = hover_ == b.id;
            float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
            D2D1_RECT_F ir = D2D1::RectF(cx - 10, cy - 10, cx + 10, cy + 10);
            if (b.id >= BTool && b.id < BColor) {
                Tool t = kTools[b.id - BTool];
                bool on = g_board->ia.tool == t;
                if (on) FillRound(b.r, 9, c.accentSoft); else if (h) FillRound(b.r, 9, c.hover);
                if (!annot::DrawToolIcon(dc_, Brush(on ? c.accent : c.text), t, b.r, on ? c.accent : c.text, 1.f))
                    Emoji(t == Tool::Pen ? L"270F" : t == Tool::Marker ? L"1F58D" : L"1F9F9", ir);
            } else if (b.id >= BColor && b.id < BClear) {
                UINT32 col = kCols[b.id - BColor];
                float r = (b.r.right - b.r.left) / 2 - 2;
                dc_->FillEllipse(D2D1::Ellipse({cx, cy}, r, r), Brush(col));
                if (col == 0xFFFFFF) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r, r), Brush(0xC9CED4), 1);
                if (g_board->ia.color == col) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r + 3, r + 3), Brush(c.accent), 2);
            } else {
                bool on = b.id == BPass && g_board->passThrough;
                if (on) FillRound(b.r, 9, c.accentSoft); else if (h) FillRound(b.r, 9, c.hover);
                switch (b.id) {
                case BUndo: Emoji(L"21A9", ir, g_board->doc.CanUndo() ? 1.f : 0.3f); break;
                case BPass: Emoji(L"1F5B1", ir); break;
                case BShot: Emoji(L"1F4F7", ir); break;
                case BClose: Cross(cx, cy, 12, c.text, 1.8f); break;
                }
            }
        }
        // 말풍선 대신 간단 안내
    }

    void Click(int id) {
        if (!g_board) return;
        if (id >= BTool && id < BColor) {
            g_board->ia.tool = kTools[id - BTool];
            g_board->ia.width = g_board->ia.tool == Tool::Marker ? 5.f : 4.f;
            if (g_board->passThrough) g_board->SetPass(false);
        } else if (id >= BColor && id < BClear) {
            g_board->ia.color = kCols[id - BColor];
        } else if (id == BUndo) {
            if (g_board->doc.Undo()) g_board->Dirty();
        } else if (id == BPass) {
            g_board->SetPass(!g_board->passThrough);
            toast::Notice(L"1F5B1", g_board->passThrough ? L"마우스가 그림 아래 창으로 통과함 — 다시 누르면 그리기" : L"다시 그리기", 3);
        } else if (id == BShot) {
            Shot();
            return;
        } else if (id == BClose) {
            RunOnUi([] { Stop(); });
            return;
        }
        Invalidate();
    }

    void Shot();
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override;
};

// 판서한 화면 그대로 찍어 저장
void Bar::Shot() {
    ShowWindow(hwnd_, SW_HIDE);
    RunOnUi([] {
        Sleep(80);
        if (!g_board) return;
        img::Image im = img::GrabScreen(g_board->virt, false);
        store::Meta m;
        m.timeMs = idx::NowMs();
        m.app = L"화면 판서";
        std::wstring p = store::SaveCapture(im, m);
        if (g_bar && g_bar->hwnd()) ShowWindow(g_bar->hwnd(), SW_SHOWNOACTIVATE);
        img::ToClipboard(nullptr, im);
        if (!p.empty()) toast::Notice(L"1F4F7", L"판서한 화면을 찍어 저장·복사함", 4);
    });
}

LRESULT Bar::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
        if (dragging_) {
            POINT s;
            GetCursorPos(&s);
            SetWindowPos(hwnd_, nullptr, s.x - from_.x, s.y - from_.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        int h = 0;
        for (auto& b : btns_) if (x >= b.r.left && x < b.r.right && y >= b.r.top && y < b.r.bottom) h = b.id;
        if (h != hover_) { hover_ = h; Invalidate(); }
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, hover_ ? IDC_HAND : IDC_SIZEALL)); return TRUE; }
        break;
    case WM_MOUSELEAVE: hover_ = 0; Invalidate(); return 0;
    case WM_LBUTTONDOWN:
        if (hover_) { Click(hover_); return 0; }
        dragging_ = true;
        SetCapture(hwnd_);
        GetCursorPos(&from_);
        {
            RECT r;
            GetWindowRect(hwnd_, &r);
            from_.x -= r.left;
            from_.y -= r.top;
        }
        return 0;
    case WM_LBUTTONUP: dragging_ = false; ReleaseCapture(); return 0;
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

} // namespace

bool Active() { return g_board != nullptr; }

void Start() {
    if (g_board) { Stop(); return; }
    g_board = new Board();
    if (!g_board->Create()) { delete g_board; g_board = nullptr; return; }
    g_bar = new Bar();
    if (!g_bar->Create()) { delete g_bar; g_bar = nullptr; }
    toast::Notice(L"1F58A", L"화면 판서 — 오른쪽 단추 되돌리기 · Delete 모두 지우기 · Esc 끝내기", 4);
}

void Stop() {
    delete g_bar;
    g_bar = nullptr;
    delete g_board;
    g_board = nullptr;
}

bool ShotToolbar(const std::wstring& png) {
    Board fake;
    g_board = &fake;   // 단추 상태만 그리려고 (판은 띄우지 않음)
    fake.ia.tool = Tool::Pen;
    fake.ia.color = kCols[0];
    Bar bar;
    bool ok = false;
    if (bar.Create()) {
        MSG m;
        for (int i = 0; i < 15; ++i) {
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
            Sleep(15);
        }
        ok = gfx::CaptureWindowPng(bar.hwnd(), png);
    }
    g_board = nullptr;
    return ok;
}

} // namespace drawboard
