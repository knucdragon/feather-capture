#include "library.h"
#include "gfx.h"
#include "index.h"
#include "settings.h"
#include "store.h"
#include "ocr.h"
#include "ocrq.h"
#include "editor.h"
#include "pin.h"
#include "hwp.h"
#include "docs.h"
#include "imgtools.h"
#include "toast.h"
#include "ui.h"
#include "prompt.h"
#include "util.h"
#include <thread>
#include <deque>
#include <condition_variable>
#include <map>
#include <set>
#include <cmath>

namespace library {

namespace {

using namespace gfx;

const float kHeadH = 112, kCardW = 208, kCardH = 206, kThumbH = 132, kGap = 14, kActH = 60;

enum { FAll = 0, FEvidence, FSteps, FWatch, FCompare, FCount };
const wchar_t* kFilterNames[FCount] = {L"전체", L"증빙", L"단계", L"변화 감지", L"전후 비교"};
const wchar_t* kFilterSrc[FCount] = {L"", L"feather-capture/evidence", L"feather-capture/steps", L"feather-capture/watch", L"feather-capture/compare"};

enum Bid {
    BFilter = 100, BFolder = 200, BReocrAll,
    ACopy = 300, AEdit, APin, AShow, ARestore, AMerge, APdf, AHwp, AReocr, ADelete, AClear,
    MMergeV = 400, MMergeH,
};

struct Item {
    idx::Rec rec;
    std::wstring snippet;
    std::vector<RECT> hits;      // 그림 속 일치한 곳 (그림 좌표)
    bool hitsDone = false;
};

// ── 썸네일 ──
std::mutex g_tmu;
std::condition_variable g_tcv;
std::deque<std::wstring> g_tq;
std::thread g_tthread;
bool g_trun = false;

class Lib;
Lib* g_lib = nullptr;

class Lib : public D2DWindow {
public:
    std::vector<Item> items;
    std::set<std::wstring> sel;
    std::wstring query;
    int filter = FAll;
    float scrollY = 0;
    int anchor = -1;
    std::map<std::wstring, img::Image> thumbs;
    std::map<std::wstring, Com<ID2D1Bitmap>> bitmaps;
    std::set<std::wstring> requested;

    bool Create() {
        POINT c;
        GetCursorPos(&c);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        RECT wa = mi.rcWork;
        int w = std::min((int)((wa.right - wa.left) * 0.8), (int)(1280 * DpiScale(nullptr) * 1.0)), h = (int)((wa.bottom - wa.top) * 0.82);
        w = std::max(w, (int)((wa.right - wa.left) * 0.6));
        if (!CreateTop(L"보관함 — 깃털 캡처", WS_OVERLAPPEDWINDOW, 0, nullptr, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2, w, h))
            return false;
        EnsureGdiFonts();
        font_ = CreateFontW(-PxI(14.f), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, BodyFont());
        search_ = CreateWindowExW(0, L"EDIT", query.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd_, (HMENU)1, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(search_, WM_SETFONT, (WPARAM)font_, TRUE);
        SendMessageW(search_, EM_SETCUEBANNER, TRUE, (LPARAM)L"그림 속 글자·앱·창 제목·주소로 찾기");
        SetWindowSubclass(search_, SearchProc, 1, (DWORD_PTR)this);
        LayoutChildren();
        Refresh();
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        SetFocus(search_);
        return true;
    }

    void Refresh() {
        std::vector<idx::Rec> recs;
        if (util::Trim(query).empty()) recs = idx::Recent(Cfg().keepCount, Cfg().keepDays, kFilterSrc[filter]);
        else {
            recs = idx::Search(util::Trim(query), 600);
            if (filter != FAll) recs.erase(std::remove_if(recs.begin(), recs.end(), [&](const idx::Rec& r) { return r.source != kFilterSrc[filter]; }), recs.end());
        }
        items.clear();
        std::wstring q = util::Lower(util::Trim(query));
        for (auto& r : recs) {
            if (GetFileAttributesW(r.path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            Item it;
            it.rec = std::move(r);
            if (!q.empty()) {
                std::wstring low = util::Lower(it.rec.text);
                size_t p = low.find(q);
                if (p != std::wstring::npos) {
                    size_t a = p > 18 ? p - 18 : 0;
                    std::wstring s = it.rec.text.substr(a, q.size() + 36);
                    for (auto& ch : s) if (ch == L'\n' || ch == L'\r') ch = L' ';
                    it.snippet = (a ? L"…" : L"") + s + L"…";
                }
            }
            items.push_back(std::move(it));
        }
        // 고른 것 가운데 사라진 것은 뺌
        std::set<std::wstring> keep;
        for (auto& it : items) if (sel.count(it.rec.path)) keep.insert(it.rec.path);
        sel.swap(keep);
        scrollY = std::min(scrollY, MaxScroll());
        Invalidate();
    }

    // 썸네일이 도착함
    void ThumbReady(const std::wstring& path, img::Image im) {
        thumbs[path] = std::move(im);
        if (thumbs.size() > 600) { thumbs.clear(); bitmaps.clear(); requested.clear(); }
        Invalidate();
    }

    HWND search_ = nullptr;
    HFONT font_ = nullptr;

    static LRESULT CALLBACK SearchProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
        auto* self = (Lib*)ref;
        if (m == WM_KEYDOWN && w == VK_RETURN) { self->Search(); return 0; }
        if (m == WM_KEYDOWN && w == VK_ESCAPE) {
            if (GetWindowTextLengthW(h) > 0) { SetWindowTextW(h, L""); self->Search(); }
            else PostMessageW(self->hwnd_, WM_CLOSE, 0, 0);
            return 0;
        }
        if (m == WM_KEYDOWN && w == VK_DOWN) { SetFocus(self->hwnd_); return 0; }
        if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE)) return 0;
        return DefSubclassProc(h, m, w, l);
    }

    void Search() {
        int n = GetWindowTextLengthW(search_);
        std::wstring s(n, L'\0');
        GetWindowTextW(search_, s.data(), n + 1);
        query = s;
        scrollY = 0;
        Refresh();
    }

    D2D1_RECT_F SearchRect() const { return D2D1::RectF(150, 16, std::min(ClientW() - 260, 150.f + 440), 54); }
    void LayoutChildren() {
        if (!search_) return;
        D2D1_RECT_F r = SearchRect();
        MoveWindow(search_, PxI(r.left + 40), PxI(r.top + 9), PxI(r.right - r.left - 52), PxI(r.bottom - r.top - 16), TRUE);
    }

    // ── 배치 ──
    D2D1_RECT_F Grid() const {
        return D2D1::RectF(20, kHeadH, ClientW() - 20, ClientH() - (sel.empty() ? 0 : kActH));
    }
    int Cols() const { D2D1_RECT_F g = Grid(); return std::max(1, (int)((g.right - g.left + kGap) / (kCardW + kGap))); }
    float ContentH() const {
        int rows = ((int)items.size() + Cols() - 1) / Cols();
        return rows * (kCardH + kGap) + 20;
    }
    float MaxScroll() const { D2D1_RECT_F g = Grid(); return std::max(0.f, ContentH() - (g.bottom - g.top)); }
    D2D1_RECT_F CardRect(int i) const {
        D2D1_RECT_F g = Grid();
        int cols = Cols();
        float totalW = cols * kCardW + (cols - 1) * kGap, x0 = g.left + std::max(0.f, (g.right - g.left - totalW) / 2);
        int r = i / cols, c = i % cols;
        float x = x0 + c * (kCardW + kGap), y = g.top + 8 + r * (kCardH + kGap) - scrollY;
        return D2D1::RectF(x, y, x + kCardW, y + kCardH);
    }
    int CardAt(float x, float y) const {
        D2D1_RECT_F g = Grid();
        if (x < g.left || x >= g.right || y < g.top || y >= g.bottom) return -1;
        for (int i = 0; i < (int)items.size(); ++i) {
            D2D1_RECT_F r = CardRect(i);
            if (r.top > g.bottom) break;
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return i;
        }
        return -1;
    }

    struct B { int id; D2D1_RECT_F r; std::wstring t; std::wstring e; };
    std::vector<B> btns_;
    int hover_ = 0, hoverCard_ = -1;

    void Build() {
        btns_.clear();
        auto f = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float x = 20, y = 68;
        for (int i = 0; i < FCount; ++i) {
            float w = MeasureText(f.Get(), kFilterNames[i]) + 26;
            btns_.push_back({BFilter + i, D2D1::RectF(x, y, x + w, y + 30), kFilterNames[i], L""});
            x += w + 6;
        }
        float rx = ClientW() - 20;
        for (auto& p : std::vector<std::pair<int, std::pair<const wchar_t*, const wchar_t*>>>{{BFolder, {L"저장 폴더", L"1F4C2"}}, {BReocrAll, {L"다시 판독", L"1F50D"}}}) {
            float w = MeasureText(f.Get(), p.second.first) + 48;
            btns_.push_back({p.first, D2D1::RectF(rx - w, 18, rx, 52), p.second.first, p.second.second});
            rx -= w + 8;
        }
        if (!sel.empty()) {
            float ay = ClientH() - kActH + 12;
            float ax = 20;
            struct A { int id; const wchar_t* t; const wchar_t* e; };
            std::vector<A> acts = {{ACopy, L"복사", L"1F4CB"}, {AEdit, L"편집", L"270F"}, {APin, L"고정", L"1F4CC"}, {AShow, L"폴더에서 보기", L"1F4C2"},
                                   {AMerge, L"이어 붙이기", L"1F5C2"}, {APdf, L"PDF로 묶기", L"1F4D1"}, {AHwp, L"한글로", L"1F4C4"},
                                   {ARestore, L"원본으로", L"23EA"}, {AReocr, L"다시 판독", L"1F50D"}, {ADelete, L"지우기", L"1F5D1"}};
            for (auto& a : acts) {
                float w = MeasureText(f.Get(), a.t) + 46;
                // 오른쪽 '고르기 풀기'와 'N장 고름' 자리를 남김
                if (ax + w > ClientW() - 20 - 96 - 100) break;
                btns_.push_back({a.id, D2D1::RectF(ax, ay, ax + w, ay + 36), a.t, a.e});
                ax += w + 6;
            }
            btns_.push_back({AClear, D2D1::RectF(ClientW() - 20 - 96, ay, ClientW() - 20, ay + 36), L"고르기 풀기", L""});
        }
    }
    const B* BtnAt(float x, float y) const {
        for (auto& b : btns_) if (x >= b.r.left && x < b.r.right && y >= b.r.top && y < b.r.bottom) return &b;
        return nullptr;
    }

    void OnDeviceLost() override { bitmaps.clear(); }

    void RequestThumb(const std::wstring& p) {
        if (requested.count(p)) return;
        requested.insert(p);
        {
            std::lock_guard<std::mutex> lk(g_tmu);
            g_tq.push_front(p);
            if (g_tq.size() > 200) g_tq.pop_back();
        }
        g_tcv.notify_one();
    }

    void OnPaint(ID2D1DeviceContext* dc) override {
        const auto& c = C();
        Build();
        float W = ClientW(), H = ClientH();
        Fill(D2D1::RectF(0, 0, W, H), c.bgSub);
        Fill(D2D1::RectF(0, 0, W, kHeadH - 8), c.bg);
        LineH(0, W, kHeadH - 8.5f, c.line);
        auto ft = Format(19.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
        Emoji(L"1F5C2", D2D1::RectF(20, 22, 46, 48));
        Text(L"보관함", ft.Get(), D2D1::RectF(54, 16, 150, 54), c.text);
        D2D1_RECT_F sr = SearchRect();
        bool focus = GetFocus() == search_;
        FillRound(sr, 10, c.bgSub);
        StrokeRound(sr, 10, focus ? c.accent : c.line, focus ? 2.f : 1.f);
        Emoji(L"1F50D", D2D1::RectF(sr.left + 12, sr.top + 10, sr.left + 30, sr.top + 28));
        auto f = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        for (auto& b : btns_) {
            if (b.r.top >= kHeadH) continue;
            bool h = hover_ == b.id;
            if (b.id >= BFilter && b.id < BFilter + (int)FCount) {
                bool on = filter == b.id - BFilter;
                FillRound(b.r, 15, on ? c.text : (h ? c.hoverStrong : c.hover));
                Text(b.t, f.Get(), b.r, on ? c.bg : c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                FillRound(b.r, 9, h ? c.hoverStrong : c.hover);
                Emoji(b.e.c_str(), D2D1::RectF(b.r.left + 12, b.r.top + 8, b.r.left + 30, b.r.top + 26));
                Text(b.t, f.Get(), D2D1::RectF(b.r.left + 36, b.r.top, b.r.right - 8, b.r.bottom), c.text);
            }
        }
        // 개수
        wchar_t info[160];
        int pend = ocrq::Pending();
        std::wstring q = util::Trim(query);
        if (q.empty()) swprintf(info, 160, L"%d장%s", (int)items.size(), pend ? (L" · 글자 판독 기다리는 그림 " + std::to_wstring(pend) + L"장").c_str() : L"");
        else swprintf(info, 160, L"'%s' 찾은 그림 %d장", q.c_str(), (int)items.size());
        float lastFilterRight = btns_.empty() ? 20 : btns_[FCount - 1].r.right;
        Text(info, f.Get(), D2D1::RectF(lastFilterRight + 18, 68, W - 20, 98), c.text2);
        // 그림들
        D2D1_RECT_F g = Grid();
        dc->PushAxisAlignedClip(D2D1::RectF(0, g.top, W, g.bottom), D2D1_ANTIALIAS_MODE_ALIASED);
        if (items.empty()) {
            auto fe = Format(14.f);
            Text(q.empty() ? L"아직 캡처한 그림이 없음 — PrtScn이나 Ctrl+Shift+C를 눌러 보기" : L"찾는 글이 든 그림이 없음", fe.Get(),
                 D2D1::RectF(g.left, g.top + 60, g.right, g.top + 100), c.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        auto fn = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fs = Format(11.5f);
        for (int i = 0; i < (int)items.size(); ++i) {
            D2D1_RECT_F r = CardRect(i);
            if (r.bottom < g.top) continue;
            if (r.top > g.bottom) break;
            auto& it = items[i];
            bool s = sel.count(it.rec.path) > 0, h = hoverCard_ == i;
            FillRound(r, 12, c.bg);
            if (s) StrokeRound(D2D1::RectF(r.left - 1, r.top - 1, r.right + 1, r.bottom + 1), 13, c.accent, 2.5f);
            else if (h) StrokeRound(r, 12, c.text3, 1.f);
            else StrokeRound(r, 12, c.line, 1.f);
            D2D1_RECT_F tr = D2D1::RectF(r.left + 8, r.top + 8, r.right - 8, r.top + 8 + kThumbH);
            FillRound(tr, 8, IsDark() ? 0x17171C : 0xF2F4F6);
            auto th = thumbs.find(it.rec.path);
            if (th == thumbs.end()) RequestThumb(it.rec.path);
            else if (!th->second.empty()) {
                auto& bm = bitmaps[it.rec.path];
                if (!bm) bm = img::ToD2D(dc, th->second);
                if (bm) {
                    float k = std::min((tr.right - tr.left) / th->second.w, (tr.bottom - tr.top) / th->second.h);
                    float w = th->second.w * k, hh = th->second.h * k;
                    float x = (tr.left + tr.right - w) / 2, y = (tr.top + tr.bottom - hh) / 2;
                    dc->DrawBitmap(bm.Get(), D2D1::RectF(x, y, x + w, y + hh), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                    // 그림 속 일치한 곳 (형광펜)
                    if (!q.empty() && it.rec.w > 0) {
                        if (!it.hitsDone) Hits(it, q);
                        float kk = w / it.rec.w;
                        for (auto& hr : it.hits)
                            Fill(D2D1::RectF(x + hr.left * kk - 1, y + hr.top * kk - 1, x + hr.right * kk + 1, y + hr.bottom * kk + 1), 0xFFC800, 0.5f);
                    }
                }
            }
            // 글
            std::wstring name = it.rec.title.empty() ? util::FileName(it.rec.path) : it.rec.title;
            Text(name, fn.Get(), D2D1::RectF(r.left + 12, tr.bottom + 6, r.right - 10, tr.bottom + 26), c.text);
            std::wstring sub = store::FormatTime(it.rec.capturedAt, L"MM.dd HH:mm") + (it.rec.app.empty() ? L"" : L" · " + it.rec.app);
            if (!it.snippet.empty()) Text(it.snippet, fs.Get(), D2D1::RectF(r.left + 12, tr.bottom + 26, r.right - 10, tr.bottom + 44), c.accent);
            else Text(sub, fs.Get(), D2D1::RectF(r.left + 12, tr.bottom + 26, r.right - 10, tr.bottom + 44), c.text3);
            if (it.rec.ocrState == idx::OcrPending) {
                D2D1_RECT_F br = D2D1::RectF(tr.right - 62, tr.top + 6, tr.right - 6, tr.top + 26);
                FillRound(br, 10, 0x191F28, 0.72f);
                Text(L"판독 대기", fs.Get(), br, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            if (!it.rec.original.empty()) {
                D2D1_RECT_F br = D2D1::RectF(tr.left + 6, tr.top + 6, tr.left + 50, tr.top + 26);
                FillRound(br, 10, 0x3182F6, 0.85f);
                Text(L"고침", fs.Get(), br, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
        dc->PopAxisAlignedClip();
        // 스크롤 막대
        float ms = MaxScroll();
        if (ms > 0) {
            float gh = g.bottom - g.top, bar = std::max(30.f, gh * gh / ContentH());
            float by = g.top + (gh - bar) * (scrollY / ms);
            FillRound(D2D1::RectF(W - 10, by, W - 5, by + bar), 2.5f, c.text3, 0.6f);
        }
        // 아래 동작 줄
        if (!sel.empty()) {
            D2D1_RECT_F ar = D2D1::RectF(0, H - kActH, W, H);
            Fill(ar, c.bg);
            LineH(0, W, ar.top + 0.5f, c.line);
            for (auto& b : btns_) {
                if (b.r.top < ar.top) continue;
                bool h = hover_ == b.id;
                if (b.id == AClear) {
                    wchar_t cnt[32];
                    swprintf(cnt, 32, L"%d장 고름", (int)sel.size());
                    Text(cnt, f.Get(), D2D1::RectF(b.r.left - 90, b.r.top, b.r.left - 8, b.r.bottom), c.text2, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    FillRound(b.r, 9, h ? c.hoverStrong : c.hover);
                    Text(b.t, f.Get(), b.r, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
                    continue;
                }
                bool danger = b.id == ADelete;
                FillRound(b.r, 9, h ? (danger ? c.dangerSoftHover : c.hoverStrong) : (danger ? c.dangerSoft : c.hover));
                Emoji(b.e.c_str(), D2D1::RectF(b.r.left + 10, b.r.top + 9, b.r.left + 28, b.r.top + 27));
                Text(b.t, f.Get(), D2D1::RectF(b.r.left + 34, b.r.top, b.r.right - 6, b.r.bottom), danger ? c.danger : c.text);
            }
        }
    }

    void Hits(Item& it, const std::wstring& q) {
        it.hitsDone = true;
        idx::Rec full;
        if (!idx::Get(it.rec.path, full) || full.words.empty()) return;
        ocr::Result r;
        if (!ocr::FromJson(full.words, r)) return;
        // 낱말 이어 붙인 글에서 찾아 걸친 낱말들을 표시
        std::vector<std::pair<size_t, int>> starts;
        std::wstring joined;
        for (int i = 0; i < (int)r.words.size(); ++i) {
            if (!joined.empty()) joined += L' ';
            starts.push_back({joined.size(), i});
            joined += util::Lower(r.words[i].text);
        }
        std::wstring lq = util::Lower(q);
        size_t p = 0;
        while ((p = joined.find(lq, p)) != std::wstring::npos && it.hits.size() < 40) {
            size_t end = p + lq.size();
            for (size_t k = 0; k < starts.size(); ++k) {
                size_t ws = starts[k].first, we = ws + r.words[starts[k].second].text.size();
                if (we > p && ws < end) it.hits.push_back(r.words[starts[k].second].rc);
            }
            p = end;
        }
    }

    std::vector<std::wstring> Selected() const {
        std::vector<std::wstring> v;
        for (auto& it : items) if (sel.count(it.rec.path)) v.push_back(it.rec.path);
        return v;
    }
    const Item* ItemOf(const std::wstring& p) const {
        for (auto& it : items) if (it.rec.path == p) return &it;
        return nullptr;
    }

    void Act(int id);

    void ContextMenu(POINT screen) {
        std::vector<ui::MenuItem> m;
        auto add = [&](int id, const wchar_t* e, const wchar_t* t, const wchar_t* hint = L"") {
            ui::MenuItem x;
            x.id = id; x.emoji = e; x.text = t; x.hint = hint;
            m.push_back(x);
        };
        add(ACopy, L"1F4CB", L"복사", L"Ctrl+C");
        add(AEdit, L"270F", L"편집", L"Enter");
        add(APin, L"1F4CC", L"화면에 고정");
        add(AShow, L"1F4C2", L"폴더에서 보기");
        m.push_back(ui::MenuItem::Sep());
        add(MMergeV, L"2195", L"세로로 이어 붙이기");
        add(MMergeH, L"2194", L"가로로 이어 붙이기");
        add(APdf, L"1F4D1", L"PDF로 묶기");
        add(AHwp, L"1F4C4", L"한글로 보내기");
        m.push_back(ui::MenuItem::Sep());
        add(ARestore, L"23EA", L"원본으로 되돌리기");
        add(AReocr, L"1F50D", L"다시 판독");
        add(ADelete, L"1F5D1", L"지우기 (휴지통)", L"Delete");
        int r = ui::PopupMenu(hwnd_, screen, m);
        if (r) Act(r);
    }

    void ClickCard(int i, bool ctrl, bool shift) {
        const std::wstring& p = items[i].rec.path;
        if (shift && anchor >= 0) {
            if (!ctrl) sel.clear();
            for (int k = std::min(anchor, i); k <= std::max(anchor, i); ++k) sel.insert(items[k].rec.path);
        } else if (ctrl) {
            if (sel.count(p)) sel.erase(p); else sel.insert(p);
            anchor = i;
        } else {
            sel.clear();
            sel.insert(p);
            anchor = i;
        }
        LayoutChildren();
        Invalidate();
    }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_SIZE: D2DWindow::OnMessage(msg, wp, lp); LayoutChildren(); scrollY = std::min(scrollY, MaxScroll()); return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == 1 && HIWORD(wp) == EN_CHANGE) SetTimer(hwnd_, 2, 280, nullptr);
            if (LOWORD(wp) == 1 && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)) Invalidate();
            return 0;
        case WM_TIMER:
            KillTimer(hwnd_, (UINT_PTR)wp);
            if (wp == 2) Search();
            if (wp == 3) Refresh();
            return 0;
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            const auto& c = C();
            SetTextColor(dc, RGB((c.text >> 16) & 255, (c.text >> 8) & 255, c.text & 255));
            SetBkColor(dc, RGB((c.bgSub >> 16) & 255, (c.bgSub >> 8) & 255, c.bgSub & 255));
            if (!brush_ || brushCol_ != c.bgSub) {
                if (brush_) DeleteObject(brush_);
                brush_ = CreateSolidBrush(RGB((c.bgSub >> 16) & 255, (c.bgSub >> 8) & 255, c.bgSub & 255));
                brushCol_ = c.bgSub;
            }
            return (LRESULT)brush_;
        }
        case WM_MOUSEWHEEL:
            scrollY = std::clamp(scrollY - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 90.f, 0.f, MaxScroll());
            Invalidate();
            return 0;
        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            const B* b = BtnAt(x, y);
            int h = b ? b->id : 0, hc = b ? -1 : CardAt(x, y);
            if (h != hover_ || hc != hoverCard_) { hover_ = h; hoverCard_ = hc; Invalidate(); }
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE: hover_ = 0; hoverCard_ = -1; Invalidate(); return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (HWND)wp == hwnd_) { SetCursor(LoadCursor(nullptr, hover_ || hoverCard_ >= 0 ? IDC_HAND : IDC_ARROW)); return TRUE; }
            break;
        case WM_LBUTTONDOWN: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            if (const B* b = BtnAt(x, y)) {
                if (b->id >= BFilter && b->id < BFilter + (int)FCount) { filter = b->id - BFilter; scrollY = 0; Refresh(); }
                else if (b->id == BFolder) ShellExecuteW(nullptr, L"open", Cfg().SaveFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                else if (b->id == BReocrAll) {
                    if (ui::Confirm(hwnd_, L"저장 폴더를 다시 판독할까?", L"색인에 없는 그림을 찾아 글자를 읽음. 뒤에서 천천히 진행함", L"판독하기", false, L"1F50D")) {
                        ocrq::ScanFolder(Cfg().SaveFolder());
                        toast::Notice(L"1F50D", L"저장 폴더를 살펴 판독을 시작함");
                    }
                }
                else Act(b->id);
                return 0;
            }
            SetFocus(hwnd_);
            int i = CardAt(x, y);
            if (i >= 0) ClickCard(i, (wp & MK_CONTROL) != 0, (wp & MK_SHIFT) != 0);
            else if (y > kHeadH) { sel.clear(); Invalidate(); }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            int i = CardAt(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_);
            if (i >= 0) editor::OpenFile(items[i].rec.path);
            return 0;
        }
        case WM_RBUTTONUP: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            int i = CardAt(x, y);
            if (i < 0) return 0;
            if (!sel.count(items[i].rec.path)) ClickCard(i, false, false);
            POINT s{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd_, &s);
            ContextMenu(s);
            return 0;
        }
        case WM_KEYDOWN: {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && wp == 'A') { for (auto& it : items) sel.insert(it.rec.path); Invalidate(); return 0; }
            if (ctrl && wp == 'C') { Act(ACopy); return 0; }
            if (ctrl && wp == 'F') { SetFocus(search_); SendMessageW(search_, EM_SETSEL, 0, -1); return 0; }
            if (wp == VK_DELETE) { Act(ADelete); return 0; }
            if (wp == VK_RETURN) { Act(AEdit); return 0; }
            if (wp == VK_ESCAPE) { if (!sel.empty()) { sel.clear(); Invalidate(); } else PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0; }
            if (wp == VK_HOME) { scrollY = 0; Invalidate(); return 0; }
            if (wp == VK_END) { scrollY = MaxScroll(); Invalidate(); return 0; }
            if (wp == VK_NEXT || wp == VK_PRIOR) {
                D2D1_RECT_F g = Grid();
                scrollY = std::clamp(scrollY + (wp == VK_NEXT ? 1 : -1) * (g.bottom - g.top - 40), 0.f, MaxScroll());
                Invalidate();
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            ShowWindow(hwnd_, SW_HIDE);
            RunOnUi([] { delete g_lib; g_lib = nullptr; });
            return 0;
        case WM_NCDESTROY:
            if (font_) { DeleteObject(font_); font_ = nullptr; }
            if (brush_) { DeleteObject(brush_); brush_ = nullptr; }
            break;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }

    HBRUSH brush_ = nullptr;
    UINT32 brushCol_ = 0;
};

void ThumbWorker() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        std::wstring p;
        {
            std::unique_lock<std::mutex> lk(g_tmu);
            g_tcv.wait(lk, [] { return !g_tq.empty() || !g_trun; });
            if (!g_trun) break;
            p = g_tq.front();
            g_tq.pop_front();
        }
        auto im = std::make_shared<img::Image>();
        img::Load(p, *im, 360);
        RunOnUi([p, im] { if (g_lib) g_lib->ThumbReady(p, std::move(*im)); });
    }
    if (SUCCEEDED(hr)) CoUninitialize();
}

void EnsureWorker() {
    if (g_trun) return;
    g_trun = true;
    g_tthread = std::thread(ThumbWorker);
    g_tthread.detach();
}

bool SetFileDrop(HWND owner, const std::vector<std::wstring>& files) {
    size_t chars = 1;
    for (auto& f : files) chars += f.size() + 1;
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + chars * sizeof(wchar_t));
    if (!g) return false;
    auto* df = (DROPFILES*)GlobalLock(g);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    wchar_t* p = (wchar_t*)(df + 1);
    for (auto& f : files) { memcpy(p, f.c_str(), f.size() * sizeof(wchar_t)); p += f.size() + 1; }
    GlobalUnlock(g);
    if (!OpenClipboard(owner)) { GlobalFree(g); return false; }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, g)) GlobalFree(g);
    CloseClipboard();
    return true;
}

void Lib::Act(int id) {
    auto files = Selected();
    if (files.empty()) return;
    switch (id) {
    case ACopy: {
        if (files.size() == 1) {
            img::Image im;
            if (img::Load(files[0], im) && img::ToClipboard(hwnd_, im)) toast::Notice(L"1F4CB", L"그림을 복사함");
        } else if (SetFileDrop(hwnd_, files)) {
            toast::Notice(L"1F4CB", L"파일 " + std::to_wstring(files.size()) + L"개를 복사함 — 탐색기·메신저에 붙여 넣기");
        }
        break;
    }
    case AEdit:
        for (size_t i = 0; i < files.size() && i < 6; ++i) editor::OpenFile(files[i]);
        break;
    case APin:
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            img::Image im;
            if (img::Load(files[i], im)) pin::Open(im, RECT{}, files[i]);
        }
        break;
    case AShow: {
        PIDLIST_ABSOLUTE folder = ILCreateFromPathW(util::Parent(files[0]).c_str());
        std::vector<PIDLIST_ABSOLUTE> kids;
        std::vector<PCUITEMID_CHILD> rel;
        for (auto& f : files) {
            if (!util::PathEquals(util::Parent(f), util::Parent(files[0]))) continue;
            PIDLIST_ABSOLUTE k = ILCreateFromPathW(f.c_str());
            if (k) { kids.push_back(k); rel.push_back(ILFindLastID(k)); }
        }
        if (folder) SHOpenFolderAndSelectItems(folder, (UINT)rel.size(), rel.data(), 0);
        for (auto k : kids) ILFree(k);
        if (folder) ILFree(folder);
        break;
    }
    case ARestore: {
        int n = 0;
        for (auto& f : files) if (!store::OriginalOf(f).empty()) ++n;
        if (!n) { ui::Info(hwnd_, L"되돌릴 원본 없음", L"고른 그림은 고친 적이 없음"); break; }
        if (!ui::Confirm(hwnd_, L"원본으로 되돌릴까?", std::to_wstring(n) + L"장의 고친 내용을 버리고 처음 캡처한 그림으로 되돌림", L"되돌리기", true, L"23EA")) break;
        for (auto& f : files) if (!store::OriginalOf(f).empty()) store::RestoreOriginal(f);
        thumbs.clear(); bitmaps.clear(); requested.clear();
        Refresh();
        break;
    }
    case AMerge: {
        std::vector<ui::MenuItem> m;
        ui::MenuItem v; v.id = MMergeV; v.emoji = L"2195"; v.text = L"세로로 이어 붙이기"; m.push_back(v);
        ui::MenuItem h; h.id = MMergeH; h.emoji = L"2194"; h.text = L"가로로 이어 붙이기"; m.push_back(h);
        POINT p;
        GetCursorPos(&p);
        int r = ui::PopupMenu(hwnd_, p, m);
        if (r) Act(r);
        break;
    }
    case MMergeV: case MMergeH: {
        if (files.size() < 2) { toast::Notice(L"2139", L"두 장 이상 고르면 이어 붙일 수 있음"); break; }
        std::vector<img::Image> list;
        // 보이는 차례(최근 것이 앞)가 아니라 찍은 차례로
        std::vector<std::wstring> ordered(files.rbegin(), files.rend());
        for (auto& f : ordered) { img::Image im; if (img::Load(f, im)) list.push_back(std::move(im)); }
        img::Image merged = fx::Merge(list, id == MMergeV, 12, 0xFFFFFFFF);
        store::Meta m;
        m.timeMs = idx::NowMs();
        m.app = L"이어 붙이기";
        std::wstring p = store::SaveCapture(merged, m);
        if (!p.empty()) { editor::OpenFile(p); Refresh(); }
        break;
    }
    case APdf: {
        bool evidence = false;
        for (auto& f : files) if (const Item* it = ItemOf(f)) evidence |= it->rec.source == kFilterSrc[FEvidence];
        std::vector<ui::AskField> fields = {{L"과제명", Cfg().evidenceProject, L"예: 2026 창업도약패키지"}, {L"항목", Cfg().evidenceItem, L"예: 회의비 증빙"}};
        if (!ui::Ask(hwnd_, L"1F4D1", evidence ? L"증빙 묶음 PDF 만들기" : L"PDF로 묶기", L"파일 이름은 과제명_항목_날짜로 정함. 비워 두면 '깃털 캡처'", fields, L"만들기"))
            break;
        Cfg().evidenceProject = util::Trim(fields[0].value);
        Cfg().evidenceItem = util::Trim(fields[1].value);
        Cfg().Save();
        std::wstring stem;
        if (!Cfg().evidenceProject.empty()) stem += store::CleanName(Cfg().evidenceProject) + L"_";
        if (!Cfg().evidenceItem.empty()) stem += store::CleanName(Cfg().evidenceItem) + L"_";
        if (stem.empty()) stem = L"깃털 캡처_";
        stem += store::FormatTime(0, L"yyyy-MM-dd");
        std::wstring dir = util::Join(Cfg().SaveFolder(), L"묶음");
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        std::wstring path = util::Join(dir, util::UniqueName(dir, stem + L".pdf", false));
        std::vector<std::wstring> ordered(files.rbegin(), files.rend());
        std::vector<img::Image> pages;
        std::string csv = "\xEF\xBB\xBF" "번호,파일,캡처 시각,앱,창 제목,주소,SHA-256(파일),SHA-256(그림 점)\r\n";
        int n = 0;
        for (auto& f : ordered) {
            img::Image im;
            if (!img::Load(f, im)) continue;
            std::string pixSha = fx::PixelSha(im);
            pages.push_back(std::move(im));
            const Item* it = ItemOf(f);
            auto q = [](const std::wstring& s) { std::string u = util::ToUtf8(s), o = "\""; for (char ch : u) { if (ch == '"') o += "\"\""; else o += ch; } return o + "\""; };
            csv += std::to_string(++n) + "," + q(util::FileName(f)) + "," + q(it ? store::FormatTime(it->rec.capturedAt, L"yyyy-MM-dd HH:mm:ss") : L"") + "," +
                   q(it ? it->rec.app : L"") + "," + q(it ? it->rec.title : L"") + "," + q(it ? it->rec.url : L"") + "," + img::Sha256File(f) + "," + pixSha + "\r\n";
        }
        if (!docs::WritePdf(path, pages)) { ui::Info(hwnd_, L"PDF를 만들지 못함", path, true, L"26A0"); break; }
        std::wstring csvPath = util::StripExtension(path) + L"_SHA-256.csv";
        img::WriteFileAtomic(csvPath, std::vector<uint8_t>(csv.begin(), csv.end()));
        toast::Notice(L"1F4D1", L"PDF로 묶음 — " + util::FileName(path) + L" (원본 확인용 SHA-256 목록 함께 저장)", 7, L"열기",
                      [path] { ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        break;
    }
    case AHwp: {
        std::vector<hwp::Item> list;
        std::vector<std::wstring> ordered(files.rbegin(), files.rend());
        for (auto& f : ordered) {
            hwp::Item it;
            if (!img::Load(f, it.image)) continue;
            if (const Item* x = ItemOf(f)) it.caption = x->rec.title;
            list.push_back(std::move(it));
        }
        std::wstring out, err;
        auto r = hwp::Send(list, L"깃털 캡처", &out, &err);
        if (r == hwp::Outcome::Inserted) toast::Notice(L"1F4C4", L"한글 문서에 그림 " + std::to_wstring(list.size()) + L"장을 넣음");
        else if (r == hwp::Outcome::SavedHwpx)
            toast::Notice(L"1F4C4", L"한글이 닫혀 있어 HWPX 파일로 만듦", 6, L"열기", [out] { ShellExecuteW(nullptr, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        else ui::Info(hwnd_, L"한글로 보내지 못함", err, true, L"26A0");
        break;
    }
    case AReocr:
        for (auto& f : files) {
            idx::SetOcr(f, idx::OcrPending, L"", L"", "");
            ocrq::Enqueue(f, true);
        }
        toast::Notice(L"1F50D", std::to_wstring(files.size()) + L"장을 다시 판독함");
        Refresh();
        break;
    case ADelete: {
        if (!ui::Confirm(hwnd_, std::to_wstring(files.size()) + L"장을 지울까?", L"파일은 휴지통으로 옮김. 휴지통에서 되살릴 수 있음", L"지우기", true, L"1F5D1")) break;
        std::wstring list;
        for (auto& f : files) { list += f; list.push_back(L'\0'); }
        list.push_back(L'\0');
        SHFILEOPSTRUCTW op{};
        op.hwnd = hwnd_;
        op.wFunc = FO_DELETE;
        op.pFrom = list.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
        SHFileOperationW(&op);
        for (auto& f : files) if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) idx::Remove(f);
        sel.clear();
        Refresh();
        break;
    }
    case AClear: sel.clear(); Invalidate(); break;
    }
}

} // namespace

void Show(const std::wstring& query) {
    EnsureWorker();
    if (g_lib && g_lib->hwnd()) {
        if (!query.empty()) { SetWindowTextW(g_lib->search_, query.c_str()); g_lib->Search(); }
        ShowWindow(g_lib->hwnd(), SW_RESTORE);
        SetForegroundWindow(g_lib->hwnd());
        return;
    }
    g_lib = new Lib();
    g_lib->query = query;
    if (!g_lib->Create()) { delete g_lib; g_lib = nullptr; }
}

void OnIndexChanged() {
    if (g_lib && g_lib->hwnd() && IsWindowVisible(g_lib->hwnd())) SetTimer(g_lib->hwnd(), 3, 800, nullptr);
}

bool Visible() { return g_lib && g_lib->hwnd() && IsWindowVisible(g_lib->hwnd()); }

bool Shot(const std::wstring& png) {
    Show();
    if (!g_lib) return false;
    if (!g_lib->items.empty()) g_lib->sel.insert(g_lib->items[0].rec.path);
    g_lib->Invalidate();
    MSG m;
    for (int i = 0; i < 60; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    bool ok = gfx::CaptureWindowPng(g_lib->hwnd(), png);
    delete g_lib;
    g_lib = nullptr;
    return ok;
}

} // namespace library
