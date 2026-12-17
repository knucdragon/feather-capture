#include "overlay.h"
#include "settings.h"
#include "settingswnd.h"
#include "util.h"
#include <cmath>
#include <dwmapi.h>
#include <map>

namespace ov {

namespace {

enum Btn : int {
    BNone = 0,
    BToolFirst = 100,   // + (int)annot::Tool
    BUndo = 200, BRedo, BOcr, BPin, BEdit, BHwp, BSave, BCancel, BDone, BTable, BQr, BSettings,
    BColorFirst = 300,  // + 색 번호
    BWidthFirst = 400,  // + 굵기 번호
};

const float kWidths[3] = {2.5f, 4.f, 7.f};
const float kFonts[3] = {18.f, 26.f, 38.f};

class Overlay : public gfx::D2DWindow {
public:
    Overlay(Purpose p, std::shared_ptr<cap::Snapshot> s, Done d) : purpose_(p), snap_(std::move(s)), done_(std::move(d)) {
        pixelExact_ = true;
        doc_.base = snap_->img;   // 그림은 공유하지 않고 한 장 복사 (편집용)
        ia_.doc = &doc_;
        ia_.changed = [this] { Invalidate(); };
        ia_.askText = [this](D2D1_POINT_2F p, float fs, UINT32 c, const std::wstring& init, std::function<void(const std::wstring&)> cb) {
            AskText(p, fs, c, std::move(cb));
            if (edit_ && !init.empty()) {
                std::wstring crlf;
                for (wchar_t ch : init) { if (ch == L'\n') crlf += L"\r\n"; else crlf += ch; }
                SetWindowTextW(edit_, crlf.c_str());
                SendMessageW(edit_, EM_SETSEL, 0, -1);
            }
        };
        ia_.color = annot::kColors[0];
        ia_.width = kWidths[1];
        ia_.fontSize = kFonts[1];
        if (p == Purpose::Fixed) {
            fixedW_ = std::clamp(Cfg().fixedW, 16, std::max(16, snap_->img.w));
            fixedH_ = std::clamp(Cfg().fixedH, 16, std::max(16, snap_->img.h));
        }
    }

    bool Create() {
        const RECT& v = snap_->virt;
        if (!CreateTop(L"깃털찰칵 — 고르기", WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOPMOST | WS_EX_TOOLWINDOW, nullptr, v.left, v.top,
                       v.right - v.left, v.bottom - v.top))
            return false;
        // 둥근 모서리·그림자 없이
        int corner = 1 /*DWMWCP_DONOTROUND*/;
        DwmSetWindowAttribute(hwnd_, 33, &corner, sizeof(corner));
        POINT pt;
        GetCursorPos(&pt);
        mouse_ = snap_->ToImg(pt);
        UpdateHover();
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
        cap::ForceForeground(hwnd_);
        SetCursor(LoadCursor(nullptr, IDC_CROSS));
        return true;
    }

    // 화면 확인용: 고른 상태 만들기
    void Simulate() {
        int w = snap_->img.w, h = snap_->img.h;
        sel_ = {w / 5, h / 5, w / 5 + w / 2, h / 5 + h / 2};
        state_ = State::Adjust;
        annot::Shape r;
        r.kind = annot::Tool::Rect; r.color = annot::kColors[0]; r.width = 4;
        r.pts = {{(float)sel_.left + 40, (float)sel_.top + 40}, {(float)sel_.left + 300, (float)sel_.top + 160}};
        doc_.shapes.push_back(r);
        annot::Shape a;
        a.kind = annot::Tool::Arrow; a.color = annot::kColors[0]; a.width = 4;
        a.pts = {{(float)sel_.left + 420, (float)sel_.top + 260}, {(float)sel_.left + 310, (float)sel_.top + 150}};
        doc_.shapes.push_back(a);
        annot::Shape n;
        n.kind = annot::Tool::Number; n.color = annot::kColors[4]; n.fontSize = 26; n.number = 1;
        n.pts = {{(float)sel_.left + 40, (float)sel_.top + 40}};
        doc_.shapes.push_back(n);
        annot::Shape t;
        t.kind = annot::Tool::Text; t.color = annot::kColors[0]; t.fontSize = 26; t.text = L"여기를 누르세요";
        t.pts = {{(float)sel_.left + 430, (float)sel_.top + 250}};
        doc_.shapes.push_back(t);
        ia_.tool = annot::Tool::Arrow;
        mouse_ = {sel_.right - 60, sel_.bottom - 40};
        Layout();
        Invalidate();
    }

protected:
    enum class State { Select, Drag, Adjust, Moving, Resizing, Lasso };

    void OnDeviceLost() override { bg_.Reset(); painter_.Reset(); }

    // ── 그리기 ──
    void OnPaint(ID2D1DeviceContext* dc) override {
        const auto& im = snap_->img;
        if (bg_.empty()) bg_.Build(dc, im);
        D2D1_RECT_F full = D2D1::RectF(0, 0, (float)im.w, (float)im.h);
        bg_.Draw(dc, full, nullptr, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        // 그린 것
        RECT clip = HasSel() ? sel_ : RECT{0, 0, im.w, im.h};
        dc->PushAxisAlignedClip(D2D1::RectF((float)clip.left, (float)clip.top, (float)clip.right, (float)clip.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        painter_.Draw(dc, doc_, ia_.Preview(), ia_.selected, 1.f);
        dc->PopAxisAlignedClip();

        // 어둡게 (고른 곳 밖)
        const float dim = 0.42f;
        if (HasSel()) {
            DimOutside(sel_, dim);
            for (auto& m : multi_) Fill(D2D1::RectF((float)m.left, (float)m.top, (float)m.right, (float)m.bottom), 0x000000, 0.f);
        } else if (state_ == State::Lasso) {
            Fill(full, 0x000000, 0.25f);
        } else {
            RECT h = hover_;
            if (purpose_ == Purpose::Fixed) h = FixedRect();
            if (h.right > h.left) DimOutside(h, 0.30f);
            else Fill(full, 0x000000, 0.30f);
        }
        // 다중 영역 (이미 고른 곳)
        for (auto& m : multi_) {
            D2D1_RECT_F r = D2D1::RectF((float)m.left, (float)m.top, (float)m.right, (float)m.bottom);
            bg_.Draw(dc, r, &r, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            Stroke(r, 0x3182F6, 2.f);
        }
        const auto& c = gfx::C();
        (void)c;
        // 마우스 아래 후보
        if (state_ == State::Select) {
            RECT h = purpose_ == Purpose::Fixed ? FixedRect() : hover_;
            if (h.right > h.left) {
                D2D1_RECT_F r = D2D1::RectF((float)h.left + 1, (float)h.top + 1, (float)h.right - 1, (float)h.bottom - 1);
                Stroke(r, 0x3182F6, 2.f);
                SizeBadge(h);
            }
        }
        // 자유형 선
        if (state_ == State::Lasso || (purpose_ == Purpose::Freeform && lasso_.size() > 2)) DrawLasso(dc);
        // 고른 곳 테두리·손잡이
        if (HasSel()) {
            D2D1_RECT_F r = D2D1::RectF((float)sel_.left, (float)sel_.top, (float)sel_.right, (float)sel_.bottom);
            Stroke(D2D1::RectF(r.left - 0.5f, r.top - 0.5f, r.right + 0.5f, r.bottom + 0.5f), 0x3182F6, 1.5f);
            if (state_ != State::Drag && WantsToolbar()) {
                float hs = 4.f * u_;
                for (auto& p : HandlePoints()) {
                    D2D1_RECT_F hr = D2D1::RectF(p.x - hs, p.y - hs, p.x + hs, p.y + hs);
                    Fill(hr, 0xFFFFFF);
                    Stroke(hr, 0x3182F6, 1.5f);
                }
            }
            SizeBadge(sel_);
        }
        // 도구 막대
        if (state_ == State::Adjust || state_ == State::Moving || state_ == State::Resizing) DrawToolbar(dc);
        // 돋보기
        bool loupe = (Cfg().magnifier || purpose_ == Purpose::Color) && (state_ == State::Select || state_ == State::Drag ||
                                                                          state_ == State::Resizing || state_ == State::Lasso);
        if (loupe) DrawLoupe(dc);
        // 안내
        if (state_ == State::Select) Hint();
    }

    void DimOutside(const RECT& s, float a) {
        float W = (float)snap_->img.w, H = (float)snap_->img.h;
        Fill(D2D1::RectF(0, 0, W, (float)s.top), 0x000000, a);
        Fill(D2D1::RectF(0, (float)s.bottom, W, H), 0x000000, a);
        Fill(D2D1::RectF(0, (float)s.top, (float)s.left, (float)s.bottom), 0x000000, a);
        Fill(D2D1::RectF((float)s.right, (float)s.top, W, (float)s.bottom), 0x000000, a);
    }

    void DrawLasso(ID2D1DeviceContext* dc) {
        if (lasso_.size() < 2) return;
        Com<ID2D1PathGeometry> g;
        Com<ID2D1GeometrySink> sk;
        if (FAILED(gfx::D2D()->CreatePathGeometry(g.Put())) || FAILED(g->Open(sk.Put()))) return;
        sk->BeginFigure(lasso_[0], D2D1_FIGURE_BEGIN_HOLLOW);
        for (size_t i = 1; i < lasso_.size(); ++i) sk->AddLine(lasso_[i]);
        sk->EndFigure(state_ == State::Lasso ? D2D1_FIGURE_END_OPEN : D2D1_FIGURE_END_CLOSED);
        sk->Close();
        Com<ID2D1SolidColorBrush> b;
        dc->CreateSolidColorBrush(gfx::Col(0xFFFFFF), b.Put());
        dc->DrawGeometry(g.Get(), b.Get(), 3.f);
        b->SetColor(gfx::Col(0x3182F6));
        dc->DrawGeometry(g.Get(), b.Get(), 1.6f);
    }

    void SizeBadge(const RECT& r) {
        wchar_t buf[64];
        swprintf(buf, 64, L"%ld × %ld", r.right - r.left, r.bottom - r.top);
        auto f = gfx::Format(12.f * u_, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float w = gfx::MeasureText(f.Get(), buf) + 16 * u_, h = 22 * u_;
        float x = (float)r.left, y = (float)r.top - h - 6 * u_;
        if (y < 2) y = (float)r.top + 6 * u_, x += 6 * u_;
        D2D1_RECT_F b = D2D1::RectF(x, y, x + w, y + h);
        FillRound(b, h / 2, 0x191F28, 0.85f);
        Text(buf, f.Get(), b, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    void Hint() {
        const wchar_t* msg = nullptr;
        switch (purpose_) {
        case Purpose::Window: msg = L"캡처할 창을 누르세요 · Esc 그만두기"; break;
        case Purpose::Element: msg = L"캡처할 부분을 누르거나 끌어서 고르세요 · Esc 그만두기"; break;
        case Purpose::Freeform: msg = L"모양대로 그려서 고르세요 · Esc 그만두기"; break;
        case Purpose::Fixed: msg = L"정한 크기로 찍을 자리를 누르세요 · 휠로 크기 바꾸기 · Esc 그만두기"; break;
        case Purpose::Multi: msg = L"여러 곳을 끌어서 고르세요 · Enter 끝내기 · Esc 그만두기"; break;
        case Purpose::Ocr: msg = L"글자를 뽑을 곳을 고르세요 · Esc 그만두기"; break;
        case Purpose::Color: msg = L"색을 고를 곳을 누르세요 (Shift: RGB) · Esc 그만두기"; break;
        case Purpose::Scroll: msg = L"스크롤할 창이나 칸을 고르세요 · Esc 그만두기"; break;
        case Purpose::Watch: msg = L"바뀔 때마다 찍을 곳을 고르세요 · Esc 그만두기"; break;
        case Purpose::Compare: msg = L"비교할 곳을 고르세요 · Esc 그만두기"; break;
        case Purpose::Evidence: msg = L"증빙으로 남길 곳을 고르세요 · Esc 그만두기"; break;
        default: msg = L"끌어서 고르거나 창을 누르세요 · Ctrl+끌기 여러 곳 · Esc 그만두기"; break;
        }
        // 마우스가 있는 모니터 위쪽 가운데
        POINT sp{mouse_.x + snap_->virt.left, mouse_.y + snap_->virt.top};
        RECT mon = snap_->ToImg(MonitorRect(sp));
        float u = cap::ScaleAt(sp);
        auto f = gfx::Format(13.f * u, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float w = gfx::MeasureText(f.Get(), msg) + 32 * u, h = 34 * u;
        float x = (mon.left + mon.right) / 2.f - w / 2, y = mon.top + 18 * u;
        // 마우스가 안내 가까이 오면 아래로 비킴
        if (mouse_.y < y + h + 30 * u && mouse_.x > x - 20 && mouse_.x < x + w + 20) y = mon.bottom - h - 24 * u;
        D2D1_RECT_F b = D2D1::RectF(x, y, x + w, y + h);
        FillRound(b, h / 2, 0x191F28, 0.88f);
        Text(msg, f.Get(), b, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    RECT MonitorRect(POINT screenPt) const {
        for (auto& m : snap_->monitors) if (PtInRect(&m, screenPt)) return m;
        return snap_->monitors.empty() ? snap_->virt : snap_->monitors[0];
    }

    void DrawLoupe(ID2D1DeviceContext* dc) {
        if (bg_.empty()) return;
        const int N = 15;                // 15×15 점
        float zoom = 8.f * u_, size = N * zoom;
        float x = mouse_.x + 24 * u_, y = mouse_.y + 24 * u_;
        POINT sp{mouse_.x + snap_->virt.left, mouse_.y + snap_->virt.top};
        RECT mon = snap_->ToImg(MonitorRect(sp));
        float infoH = 52 * u_;
        if (x + size > mon.right) x = mouse_.x - 24 * u_ - size;
        if (y + size + infoH > mon.bottom) y = mouse_.y - 24 * u_ - size - infoH;
        D2D1_RECT_F box = D2D1::RectF(x, y, x + size, y + size);
        FillRound(D2D1::RectF(box.left - 3, box.top - 3, box.right + 3, box.bottom + infoH + 3), 8 * u_, 0x191F28, 0.92f);
        D2D1_RECT_F src = D2D1::RectF((float)mouse_.x - N / 2, (float)mouse_.y - N / 2, (float)mouse_.x + N / 2 + 1, (float)mouse_.y + N / 2 + 1);
        dc->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_ALIASED);
        Fill(box, 0x000000);
        bg_.Draw(dc, box, &src, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        // 가운데 점 표시
        float cx = x + (N / 2) * zoom, cy = y + (N / 2) * zoom;
        Fill(D2D1::RectF(x, cy + zoom / 2 - 0.5f, x + size, cy + zoom / 2 + 0.5f), 0x3182F6, 0.5f);
        Fill(D2D1::RectF(cx + zoom / 2 - 0.5f, y, cx + zoom / 2 + 0.5f, y + size), 0x3182F6, 0.5f);
        Stroke(D2D1::RectF(cx, cy, cx + zoom, cy + zoom), 0xFFFFFF, 1.5f);
        dc->PopAxisAlignedClip();
        // 정보: 좌표 · 색
        uint32_t px = PixelAt(mouse_);
        wchar_t l1[64], l2[64];
        if (HasSelOrDrag()) swprintf(l1, 64, L"%ld × %ld", sel_.right - sel_.left, sel_.bottom - sel_.top);
        else swprintf(l1, 64, L"%ld, %ld", mouse_.x + snap_->virt.left, mouse_.y + snap_->virt.top);
        swprintf(l2, 64, L"#%02X%02X%02X  C 복사", img::R(px), img::G(px), img::B(px));
        auto f = gfx::Format(12.f * u_, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float ty = box.bottom + 4 * u_;
        Text(l1, f.Get(), D2D1::RectF(x + 8 * u_, ty, box.right, ty + 22 * u_), 0xFFFFFF);
        FillRound(D2D1::RectF(x + 8 * u_, ty + 26 * u_, x + 22 * u_, ty + 40 * u_), 3, px & 0xFFFFFF);
        StrokeRound(D2D1::RectF(x + 8 * u_, ty + 26 * u_, x + 22 * u_, ty + 40 * u_), 3, 0xFFFFFF, 1.f, 0.6f);
        Text(l2, f.Get(), D2D1::RectF(x + 28 * u_, ty + 22 * u_, box.right, ty + 44 * u_), 0xFFFFFF);
    }

    uint32_t PixelAt(POINT p) const {
        const auto& im = snap_->img;
        if (p.x < 0 || p.y < 0 || p.x >= im.w || p.y >= im.h) return 0;
        return im.at(p.x, p.y);
    }

    // ── 도구 막대 ──
    struct Button { int id; D2D1_RECT_F r; std::wstring tip; };
    std::vector<Button> buttons_;
    std::wstring editLabel_ = L"편집 창에서 고치기";
    D2D1_RECT_F barRect_{}, bar2Rect_{};

    bool WantsToolbar() const {
        return purpose_ == Purpose::Capture || purpose_ == Purpose::Element || purpose_ == Purpose::Window || purpose_ == Purpose::Fixed ||
               purpose_ == Purpose::Multi || purpose_ == Purpose::Evidence || purpose_ == Purpose::Freeform;
    }

    void Layout() {
        buttons_.clear();
        POINT c{(sel_.left + sel_.right) / 2 + snap_->virt.left, (sel_.top + sel_.bottom) / 2 + snap_->virt.top};
        u_ = cap::ScaleAt(c);
        float bs = 34 * u_, gap = 2 * u_, sepW = 10 * u_, pad = 6 * u_;
        struct Item { int id; std::wstring tip; bool sep; float w = 0; };
        std::vector<Item> items;
        using T = annot::Tool;
        // 맨 앞: 편집 창에서 고치기 (이름까지 보이는 큰 단추)
        RECT monR = snap_->ToImg(MonitorRect(c));
        editLabel_ = L"편집 창에서 고치기";
        auto fe = gfx::Format(14 * u_, DWRITE_FONT_WEIGHT_BOLD);
        float editW = 12 * u_ + 26 * u_ + 8 * u_ + gfx::MeasureText(fe.Get(), editLabel_) + 14 * u_;
        items.push_back({BEdit, L"편집 창에서 고치기 (Ctrl+E) — 말풍선·돋보기·자르기 등 모든 편집 도구", false, editW});
        items.push_back({0, L"", true});
        for (T t : {T::Rect, T::Ellipse, T::Arrow, T::Line, T::Pen, T::Marker, T::Text, T::Number, T::Mosaic, T::Blur, T::Ruler})
            items.push_back({BToolFirst + (int)t, annot::ToolName(t), false});
        items.push_back({0, L"", true});
        items.push_back({BUndo, L"되돌리기 (Ctrl+Z)", false});
        items.push_back({BRedo, L"다시 하기 (Ctrl+Y)", false});
        items.push_back({0, L"", true});
        items.push_back({BOcr, L"글자 뽑기 (Ctrl+T)", false});
        items.push_back({BPin, L"화면에 고정 (Ctrl+P)", false});
        items.push_back({BHwp, L"한글 문서로 보내기 (Ctrl+H)", false});
        items.push_back({BSave, L"다른 이름으로 저장 (Ctrl+S)", false});
        items.push_back({0, L"", true});
        items.push_back({BSettings, L"설정 — 영역을 고르면·캡처하면·단축키", false});
        items.push_back({BCancel, L"그만두기 (Esc)", false});
        items.push_back({BDone, L"끝내기 — 복사·자동 저장 (Enter)", false});
        float W = pad * 2;
        for (auto& it : items) W += it.sep ? sepW : (it.w > 0 ? it.w : bs) + gap;
        // 화면이 좁으면 이름을 줄임
        if (W > (float)(monR.right - monR.left) - 8) {
            editLabel_ = L"편집";
            float nw = 12 * u_ + 26 * u_ + 8 * u_ + gfx::MeasureText(fe.Get(), editLabel_) + 14 * u_;
            W -= items[0].w - nw;
            items[0].w = nw;
        }
        float H = bs + pad * 2;
        // 자리: 고른 곳 아래 오른쪽 → 위 → 안쪽 아래
        RECT mon = snap_->ToImg(MonitorRect(c));
        float x = (float)sel_.right - W, y = (float)sel_.bottom + 8 * u_;
        bool second = ia_.Draws();
        float H2 = second ? 30 * u_ + pad * 2 : 0;
        if (y + H + H2 + 4 > mon.bottom) y = (float)sel_.top - H - H2 - 8 * u_;
        if (y < mon.top) y = (float)sel_.bottom - H - H2 - 8 * u_;
        x = std::clamp(x, (float)mon.left + 4, (float)mon.right - W - 4);
        y = std::clamp(y, (float)mon.top + 4, (float)mon.bottom - H - H2 - 4);
        barRect_ = D2D1::RectF(x, y, x + W, y + H);
        float bx = x + pad;
        for (auto& it : items) {
            if (it.sep) { bx += sepW; continue; }
            float bw = it.w > 0 ? it.w : bs;
            buttons_.push_back({it.id, D2D1::RectF(bx, y + pad, bx + bw, y + pad + bs), it.tip});
            bx += bw + gap;
        }
        // 둘째 줄: 색·굵기(또는 글자 크기)
        bar2Rect_ = {};
        if (second) {
            float y2 = y + H + 4 * u_, sw = 22 * u_, h2 = 30 * u_ + pad * 2;
            float W2 = pad * 2 + 8 * (sw + 6 * u_) + sepW + 3 * (sw + 8 * u_);
            float x2 = x + W - W2;
            bar2Rect_ = D2D1::RectF(x2, y2, x2 + W2, y2 + h2);
            float cx = x2 + pad;
            for (int i = 0; i < 8; ++i) {
                buttons_.push_back({BColorFirst + i, D2D1::RectF(cx, y2 + pad + 4 * u_, cx + sw, y2 + pad + 4 * u_ + sw), L"색"});
                cx += sw + 6 * u_;
            }
            cx += sepW;
            for (int i = 0; i < 3; ++i) {
                buttons_.push_back({BWidthFirst + i, D2D1::RectF(cx, y2 + pad + 4 * u_, cx + sw, y2 + pad + 4 * u_ + sw),
                                    ia_.tool == annot::Tool::Text || ia_.tool == annot::Tool::Number ? L"글자 크기" : L"굵기"});
                cx += sw + 8 * u_;
            }
        }
    }

    const Button* ButtonAt(POINT p) const {
        for (auto& b : buttons_)
            if (p.x >= b.r.left && p.x < b.r.right && p.y >= b.r.top && p.y < b.r.bottom) return &b;
        return nullptr;
    }
    bool InBars(POINT p) const {
        auto in = [&](const D2D1_RECT_F& r) { return r.right > r.left && p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; };
        return in(barRect_) || in(bar2Rect_);
    }

    void ToolIcon(annot::Tool t, D2D1_RECT_F r, UINT32 col) {
        float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, s = 8 * u_, w = 1.7f * u_;
        using T = annot::Tool;
        switch (t) {
        case T::Rect: StrokeRound(D2D1::RectF(cx - s, cy - s * 0.75f, cx + s, cy + s * 0.75f), 2 * u_, col, w); break;
        case T::Ellipse: dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, s, s * 0.78f), Brush(col), w); break;
        case T::Line: Line({cx - s, cy + s}, {cx + s, cy - s}, col, w); break;
        case T::Arrow:
            Line({cx - s, cy + s}, {cx + s, cy - s}, col, w);
            Line({cx + s, cy - s}, {cx + s - 6 * u_, cy - s}, col, w);
            Line({cx + s, cy - s}, {cx + s, cy - s + 6 * u_}, col, w);
            break;
        case T::Pen: Emoji(L"270F", D2D1::RectF(cx - 10 * u_, cy - 10 * u_, cx + 10 * u_, cy + 10 * u_)); break;
        case T::Marker: Emoji(L"1F58D", D2D1::RectF(cx - 10 * u_, cy - 10 * u_, cx + 10 * u_, cy + 10 * u_)); break;
        case T::Text: {
            auto f = gfx::Format(16 * u_, DWRITE_FONT_WEIGHT_BOLD);
            Text(L"가", f.Get(), r, col, DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        }
        case T::Number: {
            dc_->FillEllipse(D2D1::Ellipse({cx, cy}, s + 1, s + 1), Brush(col));
            auto f = gfx::Format(11 * u_, DWRITE_FONT_WEIGHT_BOLD);
            Text(L"1", f.Get(), r, gfx::IsDark() ? 0x191F28 : 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        }
        case T::Mosaic:
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    Fill(D2D1::RectF(cx - s + i * s * 0.67f, cy - s + j * s * 0.67f, cx - s + (i + 1) * s * 0.67f - 1, cy - s + (j + 1) * s * 0.67f - 1),
                         col, (i + j) % 2 ? 0.35f : 0.9f);
            break;
        case T::Ruler: Emoji(L"1F4CF", D2D1::RectF(cx - 10 * u_, cy - 10 * u_, cx + 10 * u_, cy + 10 * u_)); break;
        case T::Blur:
            dc_->FillEllipse(D2D1::Ellipse({cx, cy}, s, s), Brush(col, 0.25f));
            dc_->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.62f, s * 0.62f), Brush(col, 0.45f));
            dc_->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.3f, s * 0.3f), Brush(col, 0.9f));
            break;
        default: break;
        }
    }

    ID2D1SolidColorBrush* Brush(UINT32 col, float a = 1.f) {
        if (!br_ || brRt_ != dc_) { br_.Reset(); dc_->CreateSolidColorBrush(gfx::Col(col, a), br_.Put()); brRt_ = dc_; }
        br_->SetColor(gfx::Col(col, a));
        return br_.Get();
    }

    void DrawToolbar(ID2D1DeviceContext* dc) {
        (void)dc;
        if (!WantsToolbar()) return;
        const bool dark = gfx::IsDark();
        UINT32 bg = dark ? 0x202027 : 0xFFFFFF, fg = dark ? 0xECEEF1 : 0x333D4B, hov = dark ? 0x30323A : 0xF2F4F6;
        // 그림자
        FillRound(D2D1::RectF(barRect_.left, barRect_.top + 2 * u_, barRect_.right, barRect_.bottom + 3 * u_), 12 * u_, 0x000000, 0.18f);
        FillRound(barRect_, 12 * u_, bg);
        if (bar2Rect_.right > bar2Rect_.left) {
            FillRound(D2D1::RectF(bar2Rect_.left, bar2Rect_.top + 2 * u_, bar2Rect_.right, bar2Rect_.bottom + 3 * u_), 12 * u_, 0x000000, 0.18f);
            FillRound(bar2Rect_, 12 * u_, bg);
        }
        const Button* hover = ButtonAt(mouse_);
        for (auto& b : buttons_) {
            bool isTool = b.id >= BToolFirst && b.id < BUndo;
            bool on = isTool && (int)ia_.tool == b.id - BToolFirst;
            if (b.id == BDone) {
                FillRound(b.r, 9 * u_, hover == &b ? 0x1B64DA : 0x3182F6);
                Check((b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2, 14 * u_, 0xFFFFFF, 2.2f * u_);
                continue;
            }
            if (b.id == BEdit) {
                // 눈에 띄게: 파란 테두리 + 큰 아이콘 + 이름
                bool hv = hover == &b;
                FillRound(b.r, 9 * u_, dark ? (hv ? 0x24406A : 0x1B2A44) : (hv ? 0xD6E8FF : 0xE8F3FF));
                StrokeRound(b.r, 9 * u_, 0x3182F6, 1.6f * u_);
                float cy = (b.r.top + b.r.bottom) / 2;
                Emoji(L"1F3A8", D2D1::RectF(b.r.left + 12 * u_, cy - 13 * u_, b.r.left + 38 * u_, cy + 13 * u_));
                auto fe = gfx::Format(14 * u_, DWRITE_FONT_WEIGHT_BOLD);
                Text(editLabel_, fe.Get(), D2D1::RectF(b.r.left + 46 * u_, b.r.top, b.r.right - 6 * u_, b.r.bottom), dark ? 0x90C2FF : 0x1B64DA);
                continue;
            }
            if (b.id >= BColorFirst && b.id < BWidthFirst) {
                UINT32 col = annot::kColors[b.id - BColorFirst];
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2, rr = (b.r.right - b.r.left) / 2;
                dc_->FillEllipse(D2D1::Ellipse({cx, cy}, rr, rr), Brush(col));
                if (col == 0xFFFFFF) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rr, rr), Brush(0xC9CED4), 1.f);
                if (col == ia_.color) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rr + 3 * u_, rr + 3 * u_), Brush(0x3182F6), 2.f * u_);
                continue;
            }
            if (b.id >= BWidthFirst) {
                int i = b.id - BWidthFirst;
                bool textish = ia_.tool == annot::Tool::Text || ia_.tool == annot::Tool::Number;
                bool sel = textish ? std::fabs(ia_.fontSize - kFonts[i]) < 0.5f : std::fabs(ia_.width - kWidths[i]) < 0.1f;
                if (sel || hover == &b) FillRound(b.r, 6 * u_, sel ? 0xE8F3FF : hov);
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
                if (textish) {
                    auto f = gfx::Format((10 + i * 4) * u_, DWRITE_FONT_WEIGHT_BOLD);
                    Text(L"가", f.Get(), b.r, sel ? 0x3182F6 : fg, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    float d = (2 + i * 2.5f) * u_;
                    dc_->FillEllipse(D2D1::Ellipse({cx, cy}, d, d), Brush(sel ? 0x3182F6 : fg));
                }
                continue;
            }
            if (on) FillRound(b.r, 9 * u_, dark ? 0x1B2A44 : 0xE8F3FF);
            else if (hover == &b) FillRound(b.r, 9 * u_, hov);
            UINT32 col = on ? 0x3182F6 : fg;
            D2D1_RECT_F ir = D2D1::RectF((b.r.left + b.r.right) / 2 - 10 * u_, (b.r.top + b.r.bottom) / 2 - 10 * u_,
                                         (b.r.left + b.r.right) / 2 + 10 * u_, (b.r.top + b.r.bottom) / 2 + 10 * u_);
            bool disabled = (b.id == BUndo && !doc_.CanUndo()) || (b.id == BRedo && !doc_.CanRedo());
            switch (b.id) {
            case BUndo: Emoji(L"21A9", ir, disabled ? 0.3f : 1.f); break;
            case BRedo: Emoji(L"21AA", ir, disabled ? 0.3f : 1.f); break;
            case BOcr: Emoji(L"1F50D", ir); break;
            case BPin: Emoji(L"1F4CC", ir); break;
            case BHwp: Emoji(L"1F4C4", ir); break;
            case BSave: Emoji(L"1F4BE", ir); break;
            case BSettings: Emoji(L"2699", ir); break;
            case BCancel: Cross((b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2, 12 * u_, fg, 1.8f * u_); break;
            default:
                if (b.id >= BToolFirst && b.id < BUndo) ToolIcon((annot::Tool)(b.id - BToolFirst), b.r, col);
            }
        }
        // 말풍선 (마우스를 올린 단추)
        if (hover && !hover->tip.empty()) {
            auto f = gfx::Format(12 * u_, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            float w = gfx::MeasureText(f.Get(), hover->tip) + 20 * u_, h = 26 * u_;
            float x = (hover->r.left + hover->r.right) / 2 - w / 2;
            bool above = barRect_.top > sel_.bottom ? false : true;
            float y = above ? barRect_.top - h - 6 * u_ : std::max(barRect_.bottom, bar2Rect_.bottom) + 6 * u_;
            if (hover->id >= BColorFirst) y = bar2Rect_.bottom + 6 * u_;
            D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
            FillRound(r, 7 * u_, 0x191F28, 0.92f);
            Text(hover->tip, f.Get(), r, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    // ── 고르기 ──
    bool HasSel() const { return (state_ == State::Adjust || state_ == State::Moving || state_ == State::Resizing || state_ == State::Drag) &&
                                 sel_.right > sel_.left && sel_.bottom > sel_.top; }
    bool HasSelOrDrag() const { return state_ == State::Drag || state_ == State::Resizing; }

    RECT FixedRect() const {
        RECT r{mouse_.x - fixedW_ / 2, mouse_.y - fixedH_ / 2, 0, 0};
        r.right = r.left + fixedW_;
        r.bottom = r.top + fixedH_;
        // 화면 밖으로 나가지 않게
        int W = snap_->img.w, H = snap_->img.h;
        if (r.left < 0) OffsetRect(&r, -r.left, 0);
        if (r.top < 0) OffsetRect(&r, 0, -r.top);
        if (r.right > W) OffsetRect(&r, W - r.right, 0);
        if (r.bottom > H) OffsetRect(&r, 0, H - r.bottom);
        return r;
    }

    void UpdateHover() {
        RECT old = hover_;
        hover_ = {};
        POINT sp{mouse_.x + snap_->virt.left, mouse_.y + snap_->virt.top};
        if (purpose_ == Purpose::Fixed || purpose_ == Purpose::Freeform || purpose_ == Purpose::Color) { if (!EqualRect(&old, &hover_)) Invalidate(); return; }
        bool detect = Cfg().autoDetect || purpose_ == Purpose::Window || purpose_ == Purpose::Element;
        if (detect) {
            const cap::WinRect* top = cap::WindowAt(*snap_, sp, true);
            if (top) {
                RECT best = top->rc;
                if (purpose_ != Purpose::Window) {
                    long long bestArea = Area(best);
                    if (const cap::WinRect* inner = cap::WindowAt(*snap_, sp, false)) {
                        if (Area(inner->rc) < bestArea) { best = inner->rc; bestArea = Area(best); }
                    }
                    auto it = elements_.find(top->hwnd);
                    if (it == elements_.end()) {
                        elements_[top->hwnd] = {};   // 가져오는 중
                        HWND self = hwnd_;
                        cap::FetchElements(top->hwnd, [self](HWND h, std::vector<RECT> rects) {
                            if (g_cur && g_cur->hwnd_ == self) g_cur->ElementsReady(h, std::move(rects));
                        });
                    } else {
                        for (auto& e : it->second) {
                            if (!PtInRect(&e, sp)) continue;
                            RECT c;
                            if (!IntersectRect(&c, &e, &top->rc)) continue;
                            long long a = Area(c);
                            if (a < bestArea && a >= 64) { best = c; bestArea = a; }
                        }
                    }
                }
                RECT clip;
                IntersectRect(&clip, &best, &snap_->virt);
                hover_ = snap_->ToImg(clip);
            }
        }
        if (hover_.right <= hover_.left && purpose_ != Purpose::Window) hover_ = snap_->ToImg(MonitorRect(sp));
        if (!EqualRect(&old, &hover_)) Invalidate();
    }
    static long long Area(const RECT& r) { return (long long)(r.right - r.left) * (r.bottom - r.top); }

public:
    void ElementsReady(HWND h, std::vector<RECT> rects) {
        elements_[h] = std::move(rects);
        if (state_ == State::Select) UpdateHover();
    }
    static Overlay* g_cur;

protected:
    std::vector<POINT> HandlePoints() const {
        int cx = (sel_.left + sel_.right) / 2, cy = (sel_.top + sel_.bottom) / 2;
        return {{sel_.left, sel_.top}, {cx, sel_.top}, {sel_.right, sel_.top}, {sel_.right, cy},
                {sel_.right, sel_.bottom}, {cx, sel_.bottom}, {sel_.left, sel_.bottom}, {sel_.left, cy}};
    }
    int HandleAt(POINT p) const {
        auto hp = HandlePoints();
        float tol = 7 * u_;
        for (int i = 0; i < 8; ++i)
            if (std::abs(hp[i].x - p.x) <= tol && std::abs(hp[i].y - p.y) <= tol) return i;
        return -1;
    }

    void BeginAdjust() {
        NormalizeSel();
        if (sel_.right - sel_.left < 2 || sel_.bottom - sel_.top < 2) { state_ = State::Select; return; }
        if (!WantsToolbar()) { Finish(purpose_ == Purpose::Ocr ? Action::Ocr : Action::Region); return; }
        // '영역을 고르면' 설정: 도구 막대 없이 바로 편집 창 또는 바로 저장
        bool simple = purpose_ == Purpose::Capture || purpose_ == Purpose::Element || purpose_ == Purpose::Window || purpose_ == Purpose::Fixed ||
                      purpose_ == Purpose::Freeform;
        if (simple && Cfg().afterSelect == 1) { Finish(Action::Edit); return; }
        if (simple && Cfg().afterSelect == 2) { Finish(Action::Done); return; }
        state_ = State::Adjust;
        if (Cfg().beforeMarkup == false) ia_.tool = annot::Tool::None;
        Layout();
        Invalidate();
    }

    void NormalizeSel() {
        RECT r = sel_;
        sel_ = {std::min(r.left, r.right), std::min(r.top, r.bottom), std::max(r.left, r.right), std::max(r.top, r.bottom)};
        RECT img{0, 0, snap_->img.w, snap_->img.h};
        IntersectRect(&sel_, &sel_, &img);
    }

    void SetTool(annot::Tool t) {
        ia_.tool = ia_.tool == t ? annot::Tool::None : t;
        ia_.selected = -1;
        if (t == annot::Tool::Text || t == annot::Tool::Number) {
            if (ia_.fontSize < kFonts[0]) ia_.fontSize = kFonts[1];
        }
        Layout();
        Invalidate();
    }

    void Click(int id) {
        if (id >= BToolFirst && id < BUndo) { SetTool((annot::Tool)(id - BToolFirst)); return; }
        if (id >= BColorFirst && id < BWidthFirst) { ia_.color = annot::kColors[id - BColorFirst]; Invalidate(); return; }
        if (id >= BWidthFirst) {
            int i = id - BWidthFirst;
            if (ia_.tool == annot::Tool::Text || ia_.tool == annot::Tool::Number) ia_.fontSize = kFonts[i];
            else ia_.width = kWidths[i];
            Invalidate();
            return;
        }
        switch (id) {
        case BUndo: doc_.Undo(); Invalidate(); break;
        case BRedo: doc_.Redo(); Invalidate(); break;
        case BOcr: Finish(Action::Ocr); break;
        case BPin: Finish(Action::Pin); break;
        case BEdit: Finish(Action::Edit); break;
        case BHwp: Finish(Action::Hwp); break;
        case BSave: Finish(Action::SaveAs); break;
        case BCancel: Finish(Action::Cancel); break;
        case BSettings:
            // 고르기 화면을 닫고 설정 창 (화면 맨 위를 덮고 있으면 설정 창이 가려짐)
            Finish(Action::Cancel);
            RunOnUi([] { settingswnd::Show(settingswnd::PageBasic); });
            break;
        case BDone: Finish(Action::Done); break;
        }
    }

    // ── 글자 입력 ──
    HWND edit_ = nullptr;
    HFONT editFont_ = nullptr;
    std::function<void(const std::wstring&)> editDone_;
    static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
        auto* self = (Overlay*)ref;
        if (m == WM_KEYDOWN && w == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) { self->EndText(true); return 0; }
        if (m == WM_KEYDOWN && w == VK_ESCAPE) { self->EndText(false); return 0; }
        if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE) && !(GetKeyState(VK_SHIFT) & 0x8000)) return 0;
        if (m == WM_KILLFOCUS) { LRESULT r = DefSubclassProc(h, m, w, l); PostMessageW(self->hwnd_, WM_APP + 50, 0, 0); return r; }
        return DefSubclassProc(h, m, w, l);
    }
    void AskText(D2D1_POINT_2F p, float fs, UINT32 color, std::function<void(const std::wstring&)> cb) {
        EndText(true);
        (void)color;
        gfx::EnsureGdiFonts();
        editFont_ = CreateFontW(-(int)std::lround(fs), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, gfx::BodyFont());
        int w = (int)(fs * 14), h = (int)(fs * 1.6f) + 8;
        edit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_MULTILINE | ES_WANTRETURN, (int)p.x - 3, (int)p.y - 3,
                                w, h, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(edit_, WM_SETFONT, (WPARAM)editFont_, TRUE);
        SetWindowSubclass(edit_, EditProc, 1, (DWORD_PTR)this);
        editDone_ = std::move(cb);
        SetFocus(edit_);
    }
    void EndText(bool commit) {
        if (!edit_) return;
        HWND e = edit_;
        edit_ = nullptr;
        wchar_t buf[2048] = {};
        GetWindowTextW(e, buf, 2048);
        std::wstring t = buf;
        // 줄바꿈 정리 (\r\n → \n)
        std::wstring clean;
        for (wchar_t ch : t) if (ch != L'\r') clean += ch;
        RemoveWindowSubclass(e, EditProc, 1);
        DestroyWindow(e);
        if (editFont_) { DeleteObject(editFont_); editFont_ = nullptr; }
        auto cb = std::move(editDone_);
        editDone_ = nullptr;
        if (cb) cb(commit ? util::Trim(clean) : std::wstring());
        SetFocus(hwnd_);
        Invalidate();
    }

    // ── 끝내기 ──
    void Finish(Action a) {
        EndText(true);
        Result res;
        res.action = a;
        res.purpose = purpose_;
        res.snap = snap_;
        if (a == Action::Cancel) { Close(res); return; }
        if (a == Action::Color) {
            uint32_t px = PixelAt(mouse_);
            res.color = px & 0xFFFFFF;
            res.colorRgb = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            res.screen = {mouse_.x + snap_->virt.left, mouse_.y + snap_->virt.top, mouse_.x + snap_->virt.left + 1, mouse_.y + snap_->virt.top + 1};
            Close(res);
            return;
        }
        NormalizeSel();
        RECT r = sel_;
        // 다중 영역: 모두 감싸는 네모에 고른 곳만 (나머지는 투명)
        std::vector<RECT> parts = multi_;
        if (r.right > r.left) parts.push_back(r);
        if (parts.empty()) { Close(res); return; }
        RECT u = parts[0];
        for (auto& p : parts) UnionRect(&u, &u, &p);
        res.screen = snap_->ToScreen(u);
        float dx = -(float)u.left, dy = -(float)u.top;
        annot::Doc out;
        if (parts.size() == 1 && purpose_ != Purpose::Freeform) {
            out.base = img::Crop(doc_.base, u);
        } else {
            out.base = img::Image(u.right - u.left, u.bottom - u.top, 0x00FFFFFF);
            for (auto& p : parts) img::Blit(out.base, img::Crop(doc_.base, p), p.left - u.left, p.top - u.top);
        }
        // 자유형: 그린 모양 밖은 투명
        if (purpose_ == Purpose::Freeform && lasso_.size() > 2) {
            std::vector<POINT> poly;
            for (auto& q : lasso_) poly.push_back({(LONG)std::lround(q.x + dx), (LONG)std::lround(q.y + dy)});
            std::vector<uint8_t> mask = PolygonMask(out.base.w, out.base.h, poly);
            for (size_t i = 0; i < out.base.px.size() && i < mask.size(); ++i)
                if (!mask[i]) out.base.px[i] = 0x00FFFFFF;
        }
        for (auto s : doc_.shapes) {
            s.Offset(dx, dy);
            out.shapes.push_back(s);
        }
        out.nextNumber = doc_.nextNumber;
        res.image = out.Flatten();
        if (purpose_ == Purpose::Freeform && lasso_.size() > 2) {
            // 그린 것도 모양 밖은 지움
            for (size_t i = 0; i < res.image.px.size(); ++i) if (img::A(out.base.px[i]) == 0) res.image.px[i] = 0x00FFFFFF;
        }
        res.doc = std::move(out);
        Cfg().lastRegion = snap_->ToScreen(r.right > r.left ? r : u);
        Close(res);
    }

    // 다각형 안쪽 = 1 (GDI로 한 번에 칠함)
    static std::vector<uint8_t> PolygonMask(int w, int h, const std::vector<POINT>& poly) {
        std::vector<uint8_t> m((size_t)w * h, 0);
        if (w <= 0 || h <= 0 || poly.size() < 3) return m;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(dc); std::fill(m.begin(), m.end(), 1); return m; }
        HGDIOBJ old = SelectObject(dc, bmp);
        memset(bits, 0, (size_t)w * h * 4);
        HRGN rgn = CreatePolygonRgn(poly.data(), (int)poly.size(), WINDING);
        HBRUSH white = (HBRUSH)GetStockObject(WHITE_BRUSH);
        FillRgn(dc, rgn, white);
        GdiFlush();
        const uint32_t* p = (const uint32_t*)bits;
        for (size_t i = 0; i < m.size(); ++i) m[i] = (p[i] & 0xFF) ? 1 : 0;
        DeleteObject(rgn);
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
        return m;
    }

    void Close(Result& res) {
        ShowWindow(hwnd_, SW_HIDE);
        auto cb = std::move(done_);
        auto r = std::make_shared<Result>(std::move(res));
        // 창을 닫은 뒤에 알림 (다른 창이 앞으로 올 수 있게)
        RunOnUi([cb, r]() {
            Destroy();
            if (cb) cb(*r);
        });
    }

public:
    static void Destroy();

protected:
    // ── 입력 ──
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) { UpdateCursor(); return TRUE; }
            break;
        case WM_MOUSEMOVE: OnMove({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, wp); return 0;
        case WM_LBUTTONDOWN: SetCapture(hwnd_); OnDown({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, wp); return 0;
        case WM_LBUTTONUP: ReleaseCapture(); OnUp({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, wp); return 0;
        case WM_LBUTTONDBLCLK: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (state_ == State::Adjust && PtInRect(&sel_, p) && !ia_.Draws() && !InBars(p)) Finish(Action::Done);
            return 0;
        }
        case WM_RBUTTONUP:
            if (edit_) return 0;
            if (state_ == State::Adjust && ia_.tool != annot::Tool::None) { SetTool(ia_.tool); return 0; }
            if (state_ == State::Adjust && purpose_ != Purpose::Fixed) { Reselect(); return 0; }
            Finish(Action::Cancel);
            return 0;
        case WM_MOUSEWHEEL:
            if (purpose_ == Purpose::Fixed && state_ == State::Select) {
                int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
                double k = d > 0 ? 1.1 : 1 / 1.1;
                fixedW_ = std::clamp((int)std::lround(fixedW_ * k), 32, snap_->img.w);
                fixedH_ = std::clamp((int)std::lround(fixedH_ * k), 32, snap_->img.h);
                Invalidate();
            }
            return 0;
        case WM_KEYDOWN: if (OnKey((UINT)wp)) return 0; break;
        case WM_APP + 50: if (edit_ && GetFocus() != edit_) EndText(true); return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !edit_ && !lp) {
                // 다른 창이 앞으로 오면(알림 등) 다시 앞으로 — 사용자가 Alt+Tab 하면 그만둠
            }
            break;
        case WM_CLOSE: Finish(Action::Cancel); return 0;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }

    void UpdateCursor() {
        LPCWSTR c = IDC_CROSS;
        if (state_ == State::Adjust) {
            if (InBars(mouse_)) c = IDC_HAND;
            else if (ia_.Draws() && PtInRect(&sel_, mouse_)) c = ia_.tool == annot::Tool::Text ? IDC_IBEAM : IDC_CROSS;
            else {
                int h = HandleAt(mouse_);
                if (h == 0 || h == 4) c = IDC_SIZENWSE;
                else if (h == 2 || h == 6) c = IDC_SIZENESW;
                else if (h == 1 || h == 5) c = IDC_SIZENS;
                else if (h == 3 || h == 7) c = IDC_SIZEWE;
                else if (PtInRect(&sel_, mouse_)) c = annot::HitTest(doc_, Pt(mouse_), 4) >= 0 ? IDC_HAND : IDC_SIZEALL;
            }
        }
        SetCursor(LoadCursor(nullptr, c));
    }

    static D2D1_POINT_2F Pt(POINT p) { return {(float)p.x, (float)p.y}; }

    void Reselect() {
        state_ = State::Select;
        sel_ = {};
        lasso_.clear();
        ia_.tool = annot::Tool::None;
        ia_.selected = -1;
        UpdateHover();
        Invalidate();
    }

    void OnDown(POINT p, WPARAM keys) {
        mouse_ = p;
        if (edit_) { EndText(true); return; }
        bool ctrl = (keys & MK_CONTROL) != 0;
        if (purpose_ == Purpose::Color) { Finish(Action::Color); return; }
        if (state_ == State::Adjust) {
            if (const Button* b = ButtonAt(p)) { Click(b->id); return; }
            if (InBars(p)) return;
            if (ia_.Draws() && PtInRect(&sel_, p)) { ia_.Down(Pt(p), (keys & MK_SHIFT) != 0); return; }
            int h = HandleAt(p);
            if (h >= 0) { state_ = State::Resizing; handle_ = h; anchor_ = sel_; lassoBase_ = lasso_; return; }
            if (PtInRect(&sel_, p)) {
                // 도형을 누르면 옮김, 아니면 고른 곳을 옮김
                ia_.tool = annot::Tool::None;
                if (annot::HitTest(doc_, Pt(p), 4) >= 0) { ia_.Down(Pt(p), false); Invalidate(); return; }
                state_ = State::Moving;
                down_ = p;
                anchor_ = sel_;
                return;
            }
            if (ctrl || purpose_ == Purpose::Multi) { multi_.push_back(sel_); }
            else {
                // 밖을 끌면 새로 고름 (앞에서 그린 것은 지움)
                doc_.shapes.clear();
                doc_.nextNumber = 1;
                doc_.ClearHistory();
                lasso_.clear();
            }
            state_ = State::Select;
        }
        if (state_ != State::Select) return;
        down_ = p;
        if (purpose_ == Purpose::Freeform) {
            state_ = State::Lasso;
            lasso_ = {Pt(p)};
            Invalidate();
            return;
        }
        if (purpose_ == Purpose::Fixed) {
            sel_ = FixedRect();
            BeginAdjust();
            return;
        }
        multiPending_ = ctrl || purpose_ == Purpose::Multi;
        state_ = State::Drag;
        sel_ = {p.x, p.y, p.x, p.y};
        dragged_ = false;
        Invalidate();
    }

    void OnMove(POINT p, WPARAM keys) {
        POINT old = mouse_;
        mouse_ = p;
        switch (state_) {
        case State::Select:
            UpdateHover();
            Invalidate();
            break;
        case State::Drag:
            if (std::abs(p.x - down_.x) > 3 || std::abs(p.y - down_.y) > 3) dragged_ = true;
            // 늘 바른 네모로 (위·왼쪽으로 끌어도 어둡게 칠하기·크기 표시가 맞도록)
            sel_ = {std::min(down_.x, p.x), std::min(down_.y, p.y), std::max(down_.x, p.x) + 1, std::max(down_.y, p.y) + 1};
            Invalidate();
            break;
        case State::Lasso: {
            D2D1_POINT_2F q = lasso_.back();
            if (std::abs(q.x - p.x) + std::abs(q.y - p.y) >= 2) lasso_.push_back(Pt(p));
            Invalidate();
            break;
        }
        case State::Moving: {
            int dx = p.x - down_.x, dy = p.y - down_.y;
            RECT r = anchor_;
            OffsetRect(&r, dx, dy);
            int W = snap_->img.w, H = snap_->img.h;
            if (r.left < 0) OffsetRect(&r, -r.left, 0);
            if (r.top < 0) OffsetRect(&r, 0, -r.top);
            if (r.right > W) OffsetRect(&r, W - r.right, 0);
            if (r.bottom > H) OffsetRect(&r, 0, H - r.bottom);
            // 그린 것·자유형 선도 함께 옮김
            int mx = r.left - sel_.left, my = r.top - sel_.top;
            if (mx || my) {
                for (auto& s : doc_.shapes) s.Offset((float)mx, (float)my);
                for (auto& q : lasso_) { q.x += mx; q.y += my; }
            }
            sel_ = r;
            Layout();
            Invalidate();
            break;
        }
        case State::Resizing: {
            RECT r = anchor_;
            switch (handle_) {
            case 0: r.left = p.x; r.top = p.y; break;
            case 1: r.top = p.y; break;
            case 2: r.right = p.x; r.top = p.y; break;
            case 3: r.right = p.x; break;
            case 4: r.right = p.x; r.bottom = p.y; break;
            case 5: r.bottom = p.y; break;
            case 6: r.left = p.x; r.bottom = p.y; break;
            case 7: r.left = p.x; break;
            }
            r = {std::min(r.left, r.right), std::min(r.top, r.bottom), std::max(r.left, r.right), std::max(r.top, r.bottom)};
            // 자유형 선은 새 크기에 맞춰 늘이고 줄임
            if (!lasso_.empty() && !lassoBase_.empty() && anchor_.right > anchor_.left && anchor_.bottom > anchor_.top) {
                float kx = (float)(r.right - r.left) / (anchor_.right - anchor_.left), ky = (float)(r.bottom - r.top) / (anchor_.bottom - anchor_.top);
                for (size_t i = 0; i < lasso_.size() && i < lassoBase_.size(); ++i)
                    lasso_[i] = {r.left + (lassoBase_[i].x - anchor_.left) * kx, r.top + (lassoBase_[i].y - anchor_.top) * ky};
            }
            sel_ = r;
            Invalidate();
            break;
        }
        case State::Adjust:
            if (ia_.Busy()) ia_.Move(Pt(p), (keys & MK_SHIFT) != 0);
            if (ButtonAt(old) != ButtonAt(p) || ia_.Busy()) Invalidate();
            break;
        }
    }

    void OnUp(POINT p, WPARAM keys) {
        mouse_ = p;
        switch (state_) {
        case State::Drag:
            if (!dragged_) {
                // 누르기만: 마우스 아래 창·요소
                sel_ = hover_;
                if (sel_.right <= sel_.left) { state_ = State::Select; Invalidate(); return; }
            }
            if (multiPending_ && purpose_ == Purpose::Multi) {
                NormalizeSel();
                if (sel_.right - sel_.left > 2) multi_.push_back(sel_);
                sel_ = {};
                state_ = State::Select;
                Invalidate();
                return;
            }
            BeginAdjust();
            break;
        case State::Lasso: {
            if (lasso_.size() < 3) { Reselect(); return; }
            float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
            for (auto& q : lasso_) { l = std::min(l, q.x); t = std::min(t, q.y); r = std::max(r, q.x); b = std::max(b, q.y); }
            sel_ = {(LONG)l, (LONG)t, (LONG)r + 1, (LONG)b + 1};
            BeginAdjust();
            break;
        }
        case State::Moving:
        case State::Resizing:
            NormalizeSel();
            state_ = State::Adjust;
            Layout();
            Invalidate();
            break;
        case State::Adjust:
            if (ia_.Busy()) ia_.Up(Pt(p), (keys & MK_SHIFT) != 0);
            break;
        default: break;
        }
    }

    bool OnKey(UINT vk) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (vk == VK_ESCAPE) {
            if (state_ == State::Adjust && ia_.Busy()) { ia_.Cancel(); Invalidate(); return true; }
            Finish(Action::Cancel);
            return true;
        }
        if (vk == 'C' && !ctrl && (state_ == State::Select || purpose_ == Purpose::Color)) {
            // 마우스 아래 색 복사
            Finish(Action::Color);
            return true;
        }
        if (state_ == State::Select && vk == VK_RETURN && purpose_ == Purpose::Multi && !multi_.empty()) {
            sel_ = multi_.back();
            multi_.pop_back();
            BeginAdjust();
            return true;
        }
        // 화살표: 점 단위로 움직이기
        if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN) {
            int dx = vk == VK_LEFT ? -1 : vk == VK_RIGHT ? 1 : 0, dy = vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : 0;
            if (state_ == State::Adjust) {
                if (shift) { sel_.right = std::max(sel_.left + 1, sel_.right + dx); sel_.bottom = std::max(sel_.top + 1, sel_.bottom + dy); }
                else {
                    OffsetRect(&sel_, dx, dy);
                    for (auto& s : doc_.shapes) s.Offset((float)dx, (float)dy);
                    for (auto& q : lasso_) { q.x += dx; q.y += dy; }
                }
                NormalizeSel();
                Layout();
            } else {
                POINT sp;
                GetCursorPos(&sp);
                SetCursorPos(sp.x + dx, sp.y + dy);
            }
            Invalidate();
            return true;
        }
        if (state_ != State::Adjust) return false;
        if (vk == VK_RETURN) { Finish(Action::Done); return true; }
        if (vk == VK_DELETE) { ia_.DeleteSelected(); return true; }
        if (ctrl) {
            switch (vk) {
            case 'Z': doc_.Undo(); Invalidate(); return true;
            case 'Y': doc_.Redo(); Invalidate(); return true;
            case 'C': Finish(Action::Done); return true;
            case 'S': Finish(Action::SaveAs); return true;
            case 'T': Finish(Action::Ocr); return true;
            case 'P': Finish(Action::Pin); return true;
            case 'E': Finish(Action::Edit); return true;
            case 'H': Finish(Action::Hwp); return true;
            }
        }
        // 도구 단축키 (한 글자)
        using T = annot::Tool;
        switch (vk) {
        case 'R': SetTool(T::Rect); return true;
        case 'O': SetTool(T::Ellipse); return true;
        case 'A': SetTool(T::Arrow); return true;
        case 'L': SetTool(T::Line); return true;
        case 'P': SetTool(T::Pen); return true;
        case 'H': SetTool(T::Marker); return true;
        case 'T': SetTool(T::Text); return true;
        case 'N': SetTool(T::Number); return true;
        case 'M': SetTool(T::Mosaic); return true;
        case 'B': SetTool(T::Blur); return true;
        case 'U': SetTool(T::Ruler); return true;
        }
        return false;
    }

    Purpose purpose_;
    std::shared_ptr<cap::Snapshot> snap_;
    Done done_;
    State state_ = State::Select;
    RECT sel_{}, hover_{}, anchor_{};
    std::vector<RECT> multi_;
    std::vector<D2D1_POINT_2F> lasso_, lassoBase_;
    POINT mouse_{}, down_{};
    bool dragged_ = false, multiPending_ = false;
    int handle_ = -1;
    int fixedW_ = 1280, fixedH_ = 720;
    float u_ = 1.f;
    annot::Doc doc_;
    annot::Interaction ia_;
    annot::Painter painter_;
    img::TiledBitmap bg_;
    Com<ID2D1SolidColorBrush> br_;
    ID2D1DeviceContext* brRt_ = nullptr;
    std::map<HWND, std::vector<RECT>> elements_;
};

Overlay* Overlay::g_cur = nullptr;
std::unique_ptr<Overlay> g_overlay;

void Overlay::Destroy() {
    g_cur = nullptr;
    g_overlay.reset();
}

} // namespace

bool Start(Purpose p, std::shared_ptr<cap::Snapshot> snap, Done done) {
    if (g_overlay || !snap || snap->img.empty()) return false;
    g_overlay = std::make_unique<Overlay>(p, std::move(snap), std::move(done));
    Overlay::g_cur = g_overlay.get();
    if (!g_overlay->Create()) { Overlay::Destroy(); return false; }
    return true;
}

bool Active() { return g_overlay != nullptr; }

bool Shot(std::shared_ptr<cap::Snapshot> snap, const std::wstring& png) {
    if (g_overlay) return false;
    g_overlay = std::make_unique<Overlay>(Purpose::Capture, std::move(snap), nullptr);
    Overlay::g_cur = g_overlay.get();
    if (!g_overlay->Create()) { Overlay::Destroy(); return false; }
    g_overlay->Simulate();
    MSG m;
    for (int i = 0; i < 20; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    bool ok = gfx::CaptureWindowPng(g_overlay->hwnd(), png);
    Overlay::Destroy();
    return ok;
}

} // namespace ov
