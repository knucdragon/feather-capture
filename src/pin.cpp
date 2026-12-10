#include "pin.h"
#include "ocr.h"
#include "ui.h"
#include "util.h"
#include "toast.h"
#include <thread>
#include <cmath>
#include <dwmapi.h>

namespace pin {

static std::function<void(const img::Image&, const std::wstring&)> g_edit;
void SetEditHandler(std::function<void(const img::Image&, const std::wstring&)> fn) { g_edit = std::move(fn); }

namespace {

enum MenuId { MCopy = 1, MSave, MEdit, MText, MOpacity100, MOpacity80, MOpacity60, MOpacity40, MLock, MActual, MClose, MCloseAll, MShadow };

class Pin;
std::vector<std::unique_ptr<Pin>> g_pins;
int g_nextId = 1;

class Pin : public gfx::D2DWindow {
public:
    int id = 0;
    img::Image image;
    std::wstring path;
    float zoom = 1.f;
    int opacity = 100;
    bool locked = false;
    bool textMode = false;
    bool ocrBusy = false, ocrDone = false;
    ocr::Result ocr;
    int selA = -1, selB = -1;

    Pin() { pixelExact_ = true; }

    bool Create(RECT at) {
        int w = image.w, h = image.h;
        if (at.right <= at.left) {
            POINT p;
            GetCursorPos(&p);
            at = {p.x - w / 2, p.y - h / 2, p.x - w / 2 + w, p.y - h / 2 + h};
        }
        // 너무 크면 모니터 안에 들어오게 줄여서 시작
        HMONITOR mon = MonitorFromPoint({(at.left + at.right) / 2, (at.top + at.bottom) / 2}, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        RECT wa = mi.rcWork;
        float k = std::min({1.f, (float)(wa.right - wa.left) * 0.9f / w, (float)(wa.bottom - wa.top) * 0.9f / h});
        zoom = k;
        int pw = std::max(16, (int)std::lround(w * zoom)), ph = std::max(16, (int)std::lround(h * zoom));
        int x = std::clamp((int)at.left, (int)wa.left, (int)wa.right - pw), y = std::clamp((int)at.top, (int)wa.top, (int)wa.bottom - ph);
        if (!CreateTop(L"깃털찰칵 고정", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, nullptr, x, y, pw, ph)) return false;
        SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
        int corner = 1;
        DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));
        ShowWindow(hwnd_, SW_SHOW);
        return true;
    }

    void SetOpacity(int pct) {
        opacity = std::clamp(pct, 15, 100);
        SetLayeredWindowAttributes(hwnd_, 0, (BYTE)(opacity * 255 / 100), LWA_ALPHA);
        Invalidate();
    }

    void SetLock(bool on) {
        locked = on;
        LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if (on) ex |= WS_EX_TRANSPARENT; else ex &= ~(LONG_PTR)WS_EX_TRANSPARENT;
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (on) {
            if (opacity > 70) SetOpacity(70);
            toast::Notice(L"1F512", L"클릭이 통과되게 잠금 — 알림 영역 깃털찰칵 메뉴에서 풀 수 있음", 4);
        }
        Invalidate();
    }

    void ZoomAt(float nz, POINT anchorClient) {
        nz = std::clamp(nz, 0.1f, 8.f);
        RECT wr;
        GetWindowRect(hwnd_, &wr);
        float ax = anchorClient.x / (float)std::max<LONG>(1, wr.right - wr.left), ay = anchorClient.y / (float)std::max<LONG>(1, wr.bottom - wr.top);
        int nw = std::max(16, (int)std::lround(image.w * nz)), nh = std::max(16, (int)std::lround(image.h * nz));
        int nx = wr.left + anchorClient.x - (int)std::lround(ax * nw), ny = wr.top + anchorClient.y - (int)std::lround(ay * nh);
        zoom = nz;
        SetWindowPos(hwnd_, nullptr, nx, ny, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
        Invalidate();
    }

    void StartOcr() {
        if (ocrBusy || ocrDone) return;
        ocrBusy = true;
        Invalidate();
        int myId = id;
        auto im = std::make_shared<img::Image>(image);
        std::thread([myId, im] {
            auto res = std::make_shared<ocr::Result>(ocr::Recognize(*im));
            RunOnUi([myId, res] {
                for (auto& p : g_pins)
                    if (p->id == myId) {
                        p->ocr = std::move(*res);
                        p->ocrBusy = false;
                        p->ocrDone = true;
                        if (p->ocr.words.empty()) toast::Notice(L"1F50D", L"이 그림에서 글자를 찾지 못함");
                        p->Invalidate();
                    }
            });
        }).detach();
    }

    std::wstring SelectedText() const {
        if (selA < 0 || selB < 0) return L"";
        int a = std::min(selA, selB), b = std::max(selA, selB);
        std::wstring out;
        int lastLine = -1;
        for (int i = a; i <= b && i < (int)ocr.words.size(); ++i) {
            const auto& w = ocr.words[i];
            if (lastLine >= 0) out += w.line != lastLine ? L"\r\n" : L" ";
            out += w.text;
            lastLine = w.line;
        }
        return out;
    }

    int WordAt(POINT client) const {
        float x = client.x / zoom, y = client.y / zoom;
        int best = -1;
        float bestD = 1e9f;
        for (int i = 0; i < (int)ocr.words.size(); ++i) {
            const RECT& r = ocr.words[i].rc;
            float dx = x < r.left ? r.left - x : x > r.right ? x - r.right : 0;
            float dy = y < r.top ? r.top - y : y > r.bottom ? y - r.bottom : 0;
            float d = dx + dy * 3;
            if (d < bestD) { bestD = d; best = i; }
        }
        return bestD < 40 ? best : -1;
    }

protected:
    img::TiledBitmap bmp_;
    bool dragging_ = false, selecting_ = false, hover_ = false;
    POINT dragFrom_{};

    void OnDeviceLost() override { bmp_.Reset(); }

    void OnPaint(ID2D1DeviceContext* dc) override {
        if (bmp_.empty()) bmp_.Build(dc, image);
        float W = ClientW(), H = ClientH();
        bmp_.Draw(dc, D2D1::RectF(0, 0, W, H), nullptr, 1.f,
                  zoom >= 2.f ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        // 고른 글자
        if (textMode && ocrDone && selA >= 0 && selB >= 0) {
            int a = std::min(selA, selB), b = std::max(selA, selB);
            for (int i = a; i <= b && i < (int)ocr.words.size(); ++i) {
                const RECT& r = ocr.words[i].rc;
                Fill(D2D1::RectF(r.left * zoom - 1, r.top * zoom - 1, r.right * zoom + 1, r.bottom * zoom + 1), 0x3182F6, 0.35f);
            }
        }
        // 테두리 (잠금이면 점선 느낌 대신 주황)
        UINT32 border = locked ? 0xFF8A00 : textMode ? 0x15C47E : 0x3182F6;
        Stroke(D2D1::RectF(0.5f, 0.5f, W - 0.5f, H - 0.5f), border, hover_ || textMode || locked ? 2.f : 1.f);
        if (textMode && (ocrBusy || (ocrDone && selA < 0))) {
            auto f = gfx::Format(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            const wchar_t* msg = ocrBusy ? L"글자 읽는 중…" : L"끌어서 글자 고르기 · Ctrl+C 복사";
            float w = gfx::MeasureText(f.Get(), msg) + 20;
            D2D1_RECT_F r = D2D1::RectF(6, 6, 6 + w, 30);
            FillRound(r, 12, 0x191F28, 0.85f);
            Text(msg, f.Get(), r, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (hover_ && opacity < 100) {
            wchar_t buf[32];
            swprintf(buf, 32, L"%d%%", opacity);
            auto f = gfx::Format(11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            D2D1_RECT_F r = D2D1::RectF(W - 52, H - 26, W - 6, H - 6);
            FillRound(r, 10, 0x191F28, 0.8f);
            Text(buf, f.Get(), r, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    void Copy() {
        if (textMode && selA >= 0) {
            std::wstring t = SelectedText();
            if (OpenClipboard(hwnd_)) {
                EmptyClipboard();
                size_t bytes = (t.size() + 1) * sizeof(wchar_t);
                HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (g) {
                    memcpy(GlobalLock(g), t.c_str(), bytes);
                    GlobalUnlock(g);
                    SetClipboardData(CF_UNICODETEXT, g);
                }
                CloseClipboard();
            }
            toast::Notice(L"1F4CB", L"고른 글자를 복사함");
            return;
        }
        img::ToClipboard(hwnd_, image);
        toast::Notice(L"1F4CB", L"그림을 복사함");
    }

    void Menu(POINT screen) {
        std::vector<ui::MenuItem> items;
        auto add = [&](int id, const wchar_t* e, const wchar_t* t, const wchar_t* hint = L"", ui::ItemKind k = ui::ItemKind::Normal, bool chk = false) {
            ui::MenuItem m;
            m.id = id; m.emoji = e; m.text = t; m.hint = hint; m.kind = k; m.checked = chk;
            items.push_back(m);
        };
        add(MEdit, L"1F3A8", L"편집 창에서 고치기", L"Ctrl+E");
        items.push_back(ui::MenuItem::Sep());
        add(MCopy, L"1F4CB", L"복사", L"Ctrl+C");
        add(MSave, L"1F4BE", L"다른 이름으로 저장", L"Ctrl+S");
        add(MText, L"1F50D", L"글자 고르기", L"T", ui::ItemKind::Toggle, textMode);
        items.push_back(ui::MenuItem::Sep());
        items.push_back(ui::MenuItem::Head(L"투명도 (Ctrl+휠)"));
        add(MOpacity100, L"", L"100%", L"", ui::ItemKind::Radio, opacity == 100);
        add(MOpacity80, L"", L"80%", L"", ui::ItemKind::Radio, opacity == 80);
        add(MOpacity60, L"", L"60%", L"", ui::ItemKind::Radio, opacity == 60);
        add(MOpacity40, L"", L"40%", L"", ui::ItemKind::Radio, opacity == 40);
        items.push_back(ui::MenuItem::Sep());
        add(MLock, L"1F512", L"클릭 통과 잠금", L"L");
        add(MActual, L"1F50E", L"원래 크기", L"1");
        items.push_back(ui::MenuItem::Sep());
        add(MClose, L"274C", L"닫기", L"Esc");
        if (g_pins.size() > 1) add(MCloseAll, L"1F9F9", L"고정 창 모두 닫기");
        int r = ui::PopupMenu(hwnd_, screen, items);
        Command(r);
    }

    void Command(int r);

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_NCHITTEST: {
            if (locked) return HTTRANSPARENT;
            break;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, textMode ? IDC_IBEAM : IDC_SIZEALL)); return TRUE; }
            break;
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd_);
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            SetCapture(hwnd_);
            if (textMode && ocrDone) {
                selA = selB = WordAt(p);
                selecting_ = true;
                Invalidate();
                return 0;
            }
            dragging_ = true;
            GetCursorPos(&dragFrom_);
            RECT wr;
            GetWindowRect(hwnd_, &wr);
            dragFrom_.x -= wr.left;
            dragFrom_.y -= wr.top;
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!hover_) {
                hover_ = true;
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&t);
                Invalidate();
            }
            if (selecting_) {
                int w = WordAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
                if (w >= 0 && w != selB) { selB = w; if (selA < 0) selA = w; Invalidate(); }
                return 0;
            }
            if (dragging_) {
                POINT s;
                GetCursorPos(&s);
                SetWindowPos(hwnd_, nullptr, s.x - dragFrom_.x, s.y - dragFrom_.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }
        case WM_MOUSELEAVE: hover_ = false; Invalidate(); return 0;
        case WM_LBUTTONUP: ReleaseCapture(); dragging_ = selecting_ = false; return 0;
        case WM_LBUTTONDBLCLK: if (!textMode) Command(MClose); return 0;
        case WM_RBUTTONUP: {
            POINT s{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd_, &s);
            Menu(s);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            int d = GET_WHEEL_DELTA_WPARAM(wp);
            if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) { SetOpacity(opacity + (d > 0 ? 10 : -10)); return 0; }
            POINT s{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &s);
            ZoomAt(zoom * (d > 0 ? 1.1f : 1 / 1.1f), s);
            return 0;
        }
        case WM_KEYDOWN: {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wp == VK_ESCAPE) { if (textMode) { textMode = false; selA = selB = -1; Invalidate(); } else Command(MClose); return 0; }
            if (ctrl && wp == 'C') { Copy(); return 0; }
            if (ctrl && wp == 'S') { Command(MSave); return 0; }
            if (ctrl && wp == 'E') { Command(MEdit); return 0; }
            if (ctrl && wp == 'A' && textMode && ocrDone && !ocr.words.empty()) { selA = 0; selB = (int)ocr.words.size() - 1; Invalidate(); return 0; }
            if (wp == 'T') { Command(MText); return 0; }
            if (wp == 'L') { Command(MLock); return 0; }
            if (wp == '1') { Command(MActual); return 0; }
            if (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN) {
                RECT wr;
                GetWindowRect(hwnd_, &wr);
                int dx = wp == VK_LEFT ? -1 : wp == VK_RIGHT ? 1 : 0, dy = wp == VK_UP ? -1 : wp == VK_DOWN ? 1 : 0;
                SetWindowPos(hwnd_, nullptr, wr.left + dx, wr.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
                return 0;
            }
            break;
        }
        case WM_NCDESTROY: {
            LRESULT r = D2DWindow::OnMessage(msg, wp, lp);
            return r;
        }
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }
};

void Remove(int pid) {
    // 메시지 처리 중에 지우지 않도록 다음 차례에
    RunOnUi([pid] {
        for (size_t i = 0; i < g_pins.size(); ++i)
            if (g_pins[i]->id == pid) { g_pins.erase(g_pins.begin() + i); break; }
    });
}

void Pin::Command(int r) {
    switch (r) {
    case MCopy: Copy(); break;
    case MSave: {
        wchar_t file[MAX_PATH] = L"깃털찰칵.png";
        OPENFILENAMEW of{sizeof(of)};
        of.hwndOwner = hwnd_;
        of.lpstrFilter = L"PNG 그림\0*.png\0JPG 그림\0*.jpg\0BMP 그림\0*.bmp\0";
        of.lpstrFile = file;
        of.nMaxFile = MAX_PATH;
        of.lpstrDefExt = L"png";
        of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (GetSaveFileNameW(&of)) {
            if (img::Save(image, file, img::FormatFromName(file), 0.92f)) toast::Notice(L"1F4BE", L"저장함 — " + util::FileName(file));
            else toast::Notice(L"26A0", L"저장하지 못함");
        }
        break;
    }
    case MEdit: if (g_edit) g_edit(image, path); break;
    case MText:
        textMode = !textMode;
        selA = selB = -1;
        if (textMode) StartOcr();
        Invalidate();
        break;
    case MOpacity100: SetOpacity(100); break;
    case MOpacity80: SetOpacity(80); break;
    case MOpacity60: SetOpacity(60); break;
    case MOpacity40: SetOpacity(40); break;
    case MLock: SetLock(true); break;
    case MActual: {
        RECT wr;
        GetWindowRect(hwnd_, &wr);
        ZoomAt(1.f, {(wr.right - wr.left) / 2, (wr.bottom - wr.top) / 2});
        break;
    }
    case MClose: ShowWindow(hwnd_, SW_HIDE); Remove(id); break;
    case MCloseAll: CloseAll(); break;
    }
}

} // namespace

void Open(const img::Image& im, RECT screen, const std::wstring& path) {
    if (im.empty()) return;
    auto p = std::make_unique<Pin>();
    p->id = g_nextId++;
    p->image = im;
    p->path = path;
    if (!p->Create(screen)) return;
    g_pins.push_back(std::move(p));
}

void UnlockAll() {
    for (auto& p : g_pins) if (p->locked) { p->SetLock(false); p->SetOpacity(100); }
}
void CloseAll() {
    for (auto& p : g_pins) if (p->hwnd()) ShowWindow(p->hwnd(), SW_HIDE);
    RunOnUi([] { g_pins.clear(); });
}
int Count() { return (int)g_pins.size(); }
int LockedCount() {
    int n = 0;
    for (auto& p : g_pins) n += p->locked ? 1 : 0;
    return n;
}

bool Shot(const img::Image& im, const std::wstring& png) {
    Open(im, RECT{120, 120, 120 + im.w, 120 + im.h});
    if (g_pins.empty()) return false;
    Pin* p = g_pins.back().get();
    p->textMode = true;
    p->ocrDone = true;
    p->ocr = ocr::Result{};
    p->selA = -1;
    p->Invalidate();
    MSG m;
    for (int i = 0; i < 15; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    bool ok = gfx::CaptureWindowPng(p->hwnd(), png);
    g_pins.pop_back();
    return ok;
}

} // namespace pin
