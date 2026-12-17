#include "editor.h"
#include "settings.h"
#include "util.h"
#include "ui.h"
#include "prompt.h"
#include "toast.h"
#include "pin.h"
#include "hwp.h"
#include "qr.h"
#include "pii.h"
#include "ocr.h"
#include "clip.h"
#include "imgtools.h"
#include "translate.h"
#include "aitools.h"
#include "index.h"
#include "capture.h"
#include "settingswnd.h"
#include "docs.h"
#include "pptx.h"
#include <dwmapi.h>
#include <thread>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <cmath>
#include <shellscalingapi.h>

namespace editor {

namespace {

using annot::Tool;
using namespace gfx;

// 화면 배치: 위 막대(새 캡처·내보내기) · 왼쪽 편집 도구 · 가운데 그림 · 오른쪽 캡처 목록 · 아래 상태 줄
const float kBarH = 56, kLeftW = 196, kListW = 244, kStatusH = 30, kPanelW = 300, kBulkH = 84;
const float kWidths[3] = {2.5f, 4.f, 7.f};
const float kFonts[3] = {18.f, 26.f, 38.f};

enum class Mode { Draw, Crop, Rewrite, AiErase };

enum Id : int {
    IToolFirst = 100,       // + (int)Tool
    IUndo = 200, IRedo, IPanel, IDecor, IMore, IPin, IHwp, ICopy, ISaveAs, ISettings,
    IColorFirst = 300, IWidthFirst = 320, IFill = 330,
    ICropApply = 340, ICropCancel, IModeDone, IEraseApply,
    IZoomOut = 360, IZoomFit, IZoomIn, IZoomLabel, IStatusFile,
    IPanelClose = 380, ICopyAll, ICopyFlat, ICopyTable, IPii, IQr, ITranslate,
    // 더 보기 메뉴
    MRewrite = 500, MSimplify, MPii, MTranslate, MQr, MTable, MRotL, MRotR, MFlip, MHalf, MDouble,
    MAiBg, MAiUp, MAiErase, MEvidence, MRestore, MFolder, MSaveAs, MAiInfo, MWatermark, MWmSettings, MRecapture, MSettings,
    // 꾸미기 메뉴
    DBg = 600, DPadS = 620, DPadM, DPadL, DRad0 = 630, DRadS, DRadM, DRadL, DShadow = 640, DBalance, DApply,
    // 새 캡처 (위 막대)
    ICapRegion = 700, ICapWindow, ICapFull, ICapScroll, ICapMore, IListLibrary,
    MCapElement = 720, MCapFreeform, MCapMulti, MCapFixed, MCapMonitor, MCapLast, MCapDelay,
    // 캡처 목록 오른쪽 단추 메뉴
    LCopy = 740, LPin, LHwp, LFolder, LLibrary, LRemove, LRecapture, LPick,
    // 여러 장 묶기 (목록에서 Ctrl·Shift로 고른 그림)
    BPdf = 760, BHwp, BPpt, BMergeV, BMergeH, BMerge, BClear,
    // 한글로 보내기 너비 (+ hwp::kWidthChoices 번호)
    HWidth0 = 780,
    // 목록 아래 묶기 막대
    IBulkPdf = 790, IBulkHwp, IBulkPpt, IBulkMerge, IBulkClear,
    // 스타일 즐겨찾기
    IFavFirst = 800, IFavAdd = 820, FRemove = 830,
};

const wchar_t* const kColorNames[8] = {L"빨강", L"주황", L"노랑", L"초록", L"파랑", L"보라", L"검정", L"흰색"};

// 스타일 즐겨찾기: 도구 + 색 + 굵기(글자 크기) + 채우기
struct Fav {
    Tool tool = Tool::Rect;
    UINT32 color = 0xF04452;
    float width = 4.f, font = 26.f;
    bool fill = false;
};
std::vector<std::wstring> SplitBy(const std::wstring& s, wchar_t d) {
    std::vector<std::wstring> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t e = s.find(d, i);
        if (e == std::wstring::npos) e = s.size();
        if (e > i) out.push_back(s.substr(i, e - i));
        i = e + 1;
    }
    return out;
}
std::vector<Fav> LoadFavs() {
    std::vector<Fav> out;
    for (auto& part : SplitBy(Cfg().styleFavs, L';')) {
        auto f = SplitBy(part, L',');
        if (f.size() < 5) continue;
        Fav v;
        int t = _wtoi(f[0].c_str());
        if (t <= (int)Tool::Select || t >= annot::kToolCount || t == (int)Tool::Eraser || t == (int)Tool::Crop || t == (int)Tool::Watermark) continue;
        v.tool = (Tool)t;
        v.color = (UINT32)wcstoul(f[1].c_str(), nullptr, 16) & 0xFFFFFF;
        v.width = std::clamp(_wtoi(f[2].c_str()) / 100.f, 1.f, 40.f);
        v.font = std::clamp(_wtoi(f[3].c_str()) / 100.f, 8.f, 120.f);
        v.fill = _wtoi(f[4].c_str()) != 0;
        out.push_back(v);
        if (out.size() >= 7) break;
    }
    return out;
}
void SaveFavs(const std::vector<Fav>& v) {
    std::wstring s;
    for (auto& f : v) {
        wchar_t b[96];
        swprintf(b, 96, L"%d,%06X,%d,%d,%d", (int)f.tool, (unsigned)f.color, (int)std::lround(f.width * 100), (int)std::lround(f.font * 100), f.fill ? 1 : 0);
        if (!s.empty()) s += L";";
        s += b;
    }
    Cfg().styleFavs = s;
    Cfg().Save();
}
bool TextKind(Tool k) { return k == Tool::Text || k == Tool::Number || k == Tool::Callout || k == Tool::Watermark; }
// 그린 그림을 파일에 저장하고, 도형은 다시 고칠 수 있게 따로 보관
bool SaveDocTo(const std::wstring& path, const annot::Doc& d) {
    if (path.empty()) return false;
    img::Image flat = d.Flatten();
    if (!store::SaveEdited(path, flat)) return false;
    annot::SaveLayers(path, d, flat);
    return true;
}
// 다시 찍기: 같은 앱·제목·크기의 창이 옮겨 갔으면 그 자리
bool FindSameWindow(const store::Meta& m, const RECT& old, RECT& out) {
    if (m.app.empty() || m.title.empty()) return false;
    struct Ctx { const store::Meta* m; LONG w, h; RECT found; bool ok; DWORD self; } c{&m, old.right - old.left, old.bottom - old.top, {}, false, GetCurrentProcessId()};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == c->self) return TRUE;
        RECT r;
        if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(h, &r);
        if (r.right - r.left != c->w || r.bottom - r.top != c->h) return TRUE;
        store::Meta wm = cap::MetaOf(h);
        if (util::Lower(wm.app) != util::Lower(c->m->app) || wm.title != c->m->title) return TRUE;
        c->found = r;
        c->ok = true;
        return FALSE;
    }, (LPARAM)&c);
    if (c.ok) out = c.found;
    return c.ok;
}

// 편집 창에서 '새 캡처'를 누르면 부름 (app이 정함)
std::function<void(int)> g_capture;
std::function<void()> g_closed;          // 편집 창을 닫으면 ('창을 모두 닫으면 끝내기')

// 파일을 끌어 다른 프로그램(카톡·메일·한글·탐색기)에 놓기
void DragFile(HWND hwnd, const std::wstring& path) {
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

// 캡처 목록 작은 그림: 따로 띄운 스레드 하나에서 읽음 (편집 창 번호, 파일)
std::mutex g_tmu;
std::condition_variable g_tcv;
std::deque<std::pair<int, std::wstring>> g_tq;
bool g_trun = false;
void ThumbRequest(int editorId, const std::wstring& path);

class Editor;
std::vector<std::unique_ptr<Editor>> g_eds;
int g_next = 1;
Editor* Find(int id);

class Editor : public D2DWindow {
public:
    int id = 0;
    annot::Doc doc;
    std::wstring path;
    store::Meta meta;

    Editor() {
        ia_.doc = &doc;
        ia_.color = annot::kColors[0];
        ia_.width = kWidths[1];
        ia_.fontSize = kFonts[1];
        ia_.changed = [this] { OnDocChanged(); };
        ia_.askText = [this](D2D1_POINT_2F p, float fs, UINT32 c, const std::wstring& init, std::function<void(const std::wstring&)> cb) {
            AskText(p, fs, c, std::move(cb), init);
        };
    }

    bool Create() {
        POINT cur;
        GetCursorPos(&cur);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST), &mi);
        RECT wa = mi.rcWork;
        UINT dx = 96, dy = 96;
        if (FAILED(GetDpiForMonitor(MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
        float s = dx / 96.f;
        int maxW = (int)((wa.right - wa.left) * 0.86), maxH = (int)((wa.bottom - wa.top) * 0.88);
        int w = std::clamp((int)(doc.base.w + (kLeftW + kListW + 80) * s), std::min((int)(1180 * s), maxW), maxW);
        int h = std::clamp((int)(doc.base.h + (kBarH + kStatusH + 80) * s), std::min((int)(720 * s), maxH), maxH);
        int x = wa.left + (wa.right - wa.left - w) / 2, y = wa.top + (wa.bottom - wa.top - h) / 2;
        if (!CreateTop(L"깃털찰칵", WS_OVERLAPPEDWINDOW, 0, nullptr, x, y, w, h)) return false;
        InitList();
        UpdateTitle();
        Fit();
        LoadEmbeddedOcr();
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        return true;
    }

    // ── 상태 ──
    Mode mode_ = Mode::Draw;
    bool panel_ = false;
    float zoom_ = 1.f, panX_ = 0, panY_ = 0;
    int baseRev_ = 0, ocrRev_ = -1;
    bool ocrBusy_ = false;
    ocr::Result ocr_;
    std::vector<std::function<void()>> afterOcr_;
    bool dirty_ = false;
    int seenRev_ = 0;
    std::wstring status_;

    void UpdateTitle() {
        std::wstring t = path.empty() ? L"새 그림" : util::FileName(path);
        SetWindowTextW(hwnd_, (t + L" — 깃털찰칵").c_str());
    }

    // ── 보기 ──
    D2D1_RECT_F Canvas() const {
        return D2D1::RectF(kLeftW, kBarH, ClientW() - kListW - (panel_ ? kPanelW : 0), ClientH() - kStatusH);
    }
    D2D1_RECT_F ListRect() const { return D2D1::RectF(ClientW() - kListW, kBarH, ClientW(), ClientH() - kStatusH); }
    float K() const { return zoom_ / scale_; }   // 그림 점 하나 = DIP
    D2D1_POINT_2F Origin() const {
        D2D1_RECT_F c = Canvas();
        float k = K();
        return {(c.left + c.right) / 2 - doc.base.w * k / 2 + panX_, (c.top + c.bottom) / 2 - doc.base.h * k / 2 + panY_};
    }
    D2D1_POINT_2F ToImg(float x, float y) const {
        D2D1_POINT_2F o = Origin();
        float k = K();
        return {(x - o.x) / k, (y - o.y) / k};
    }
    D2D1_POINT_2F ToView(float x, float y) const {
        D2D1_POINT_2F o = Origin();
        float k = K();
        return {o.x + x * k, o.y + y * k};
    }
    bool fitMode_ = true;   // 창 크기가 바뀌면 다시 맞춤
    void Fit() {
        fitMode_ = true;
        D2D1_RECT_F c = Canvas();
        float aw = (c.right - c.left - 40) * scale_, ah = (c.bottom - c.top - 40) * scale_;
        if (doc.base.empty() || aw <= 0 || ah <= 0) { zoom_ = 1; return; }
        zoom_ = std::min(1.f, std::min(aw / doc.base.w, ah / doc.base.h));
        panX_ = panY_ = 0;
        Invalidate();
    }
    void ZoomAt(float nz, float vx, float vy) {
        fitMode_ = false;
        nz = std::clamp(nz, 0.05f, 16.f);
        D2D1_POINT_2F ip = ToImg(vx, vy);
        zoom_ = nz;
        D2D1_POINT_2F nv = ToView(ip.x, ip.y);
        panX_ += vx - nv.x;
        panY_ += vy - nv.y;
        Invalidate();
    }

    // ── 바뀜·저장 ──
    void OnDocChanged() {
        if (doc.rev != seenRev_) { seenRev_ = doc.rev; ScheduleSave(); }
        Invalidate();
    }
    void BaseChanged(bool refit = false) {
        ++baseRev_;
        tiles_.Reset();
        painter_.Reset();
        ia_.selected = -1;
        if (refit) Fit();
        seenRev_ = doc.rev;
        ScheduleSave();
        Invalidate();
    }
    void ScheduleSave() {
        dirty_ = true;
        status_ = L"저장 기다리는 중…";
        SetTimer(hwnd_, 1, 700, nullptr);
        Invalidate();
    }
    void SaveNow() {
        KillTimer(hwnd_, 1);
        if (!dirty_) return;
        if (ia_.Busy() || edit_) { SetTimer(hwnd_, 1, 500, nullptr); return; }
        img::Image im = doc.Flatten();
        bool ok;
        if (path.empty()) {
            bool fb = false;
            path = store::SaveCapture(im, meta, &fb);
            ok = !path.empty();
            if (fb) toast::Notice(L"26A0", L"저장 폴더에 쓸 수 없어 임시 폴더에 저장함", 5);
            if (cur_ >= 0 && cur_ < (int)items_.size()) items_[cur_]->path = path;
            UpdateTitle();
        } else {
            ok = store::SaveEdited(path, im);
        }
        // 도형은 다시 열어도 고칠 수 있게 따로 보관 (없으면 지움)
        if (ok) annot::SaveLayers(path, doc, im);
        dirty_ = !ok;
        if (ok) {
            SetCurThumb(im);
            if (cur_ >= 0 && cur_ < (int)items_.size()) items_[cur_]->layered = !doc.shapes.empty();
        }
        status_ = ok ? L"자동 저장함 " + store::FormatTime(0, L"HH:mm:ss") : L"저장하지 못함 — 다시 시도함";
        if (!ok) SetTimer(hwnd_, 1, 3000, nullptr);
        Invalidate();
    }

    // ── 글자 인식 ──
    void LoadEmbeddedOcr() {
        if (path.empty() || !doc.shapes.empty()) return;
        std::string j;
        ocr::Result r;
        if (store::ReadEmbeddedOcr(path, j) && ocr::FromJson(j, r)) { ocr_ = std::move(r); ocrRev_ = baseRev_; }
    }
    void NeedOcr(std::function<void()> then) {
        if (ocrRev_ == baseRev_) { if (then) then(); return; }
        if (then) afterOcr_.push_back(std::move(then));
        if (ocrBusy_) return;
        if (!ocr::Available()) {
            afterOcr_.clear();
            ui::Info(hwnd_, L"글자 인식을 쓸 수 없음", L"이 PC에는 윈도 글자 인식(OCR) 엔진이 없음. 윈도 설정 → 시간 및 언어 → 언어에서 한국어 언어 팩을 설치하면 쓸 수 있음.", true, L"26A0");
            return;
        }
        ocrBusy_ = true;
        Invalidate();
        int rev = baseRev_, myId = id;
        auto im = std::make_shared<img::Image>(doc.base);
        std::thread([rev, myId, im] {
            auto r = std::make_shared<ocr::Result>(ocr::Recognize(*im));
            RunOnUi([rev, myId, r] {
                Editor* e = Find(myId);
                if (!e) return;
                e->ocrBusy_ = false;
                if (rev != e->baseRev_) { e->NeedOcr(nullptr); return; }
                e->ocr_ = std::move(*r);
                e->ocrRev_ = rev;
                e->UpdatePanelText();
                auto cbs = std::move(e->afterOcr_);
                e->afterOcr_.clear();
                for (auto& cb : cbs) if (cb) cb();
                e->Invalidate();
            });
        }).detach();
    }

    // ── 오른쪽 글자 칸 ──
    HWND text_ = nullptr;
    HFONT textFont_ = nullptr;
    void TogglePanel(bool on) {
        panel_ = on;
        if (on && !text_) {
            EnsureGdiFonts();
            textFont_ = CreateFontW(-PxI(13.5f), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, BodyFont());
            text_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | ES_NOHIDESEL, 0, 0, 10, 10, hwnd_,
                                    nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(text_, WM_SETFONT, (WPARAM)textFont_, TRUE);
        }
        if (text_) ShowWindow(text_, on ? SW_SHOW : SW_HIDE);
        LayoutChildren();
        if (fitMode_) Fit();
        if (on) NeedOcr([this] { UpdatePanelText(); });
        Invalidate();
    }
    D2D1_RECT_F PanelRect() const { return D2D1::RectF(ClientW() - kListW - kPanelW, kBarH, ClientW() - kListW, ClientH() - kStatusH); }
    D2D1_RECT_F PanelTextRect() const {
        D2D1_RECT_F p = PanelRect();
        return D2D1::RectF(p.left + 16, p.top + 150, p.right - 16, p.bottom - 16);
    }
    void LayoutChildren() {
        if (!text_) return;
        D2D1_RECT_F r = PanelTextRect();
        MoveWindow(text_, PxI(r.left + 8), PxI(r.top + 8), PxI(r.right - r.left - 16), PxI(r.bottom - r.top - 16), TRUE);
    }
    void UpdatePanelText() {
        if (!text_) return;
        std::wstring t = ocr_.Text(true);
        std::wstring crlf;
        for (wchar_t c : t) { if (c == L'\n') crlf += L"\r\n"; else crlf += c; }
        SetWindowTextW(text_, crlf.c_str());
    }

    // ── 캡처 목록 (오른쪽, 레이어처럼 최신이 맨 위) ──
    //  누르면 그 그림을 바로 편집. 앞 그림은 자동 저장하고, 이번에 고친 것은 도형·되돌리기 기록째 들고 있다가 다시 고르면 이어서 고침
    struct Item {
        std::wstring path;
        store::Meta meta;
        int w = 0, h = 0;
        std::unique_ptr<annot::Doc> doc;   // 이번에 고친 그림 (없으면 파일에서 읽음)
        bool dirty = false;                // 저장하지 못한 채 맡겨 둠
        int64_t used = 0;                  // 마지막으로 고른 순서 (오래된 것부터 기록을 내려놓음)
        img::Image thumb;
        Com<ID2D1Bitmap> bmp;
        bool asked = false;
        bool layered = false;              // 고칠 수 있는 도형 기록이 있음
        bool picked = false;               // 여러 장 묶기로 고름
    };
    std::vector<std::unique_ptr<Item>> items_;
    int cur_ = -1;
    int64_t useTick_ = 0;
    float listScroll_ = 0, listContentH_ = 0;
    int listHover_ = -1, listPress_ = -1;
    POINT listPressPt_{};
    struct ListCell { int index; D2D1_RECT_F card, thumb; };
    std::vector<ListCell> cells_;
    bool capturing_ = false;
    int pendingCap_ = 0;
    static constexpr int kListMax = 100;
    static constexpr int kKeepDocs = 8;    // 도형째 들고 있을 그림 수

    int FindItem(const std::wstring& p) const {
        if (p.empty()) return -1;
        for (int i = 0; i < (int)items_.size(); ++i)
            if (util::PathEquals(items_[i]->path, p)) return i;
        return -1;
    }
    // 목록 맨 위에 넣음 (이미 있으면 그 자리 번호)
    int AddItem(const std::wstring& p, const store::Meta& m, int w, int h) {
        int i = FindItem(p);
        if (i >= 0) return i;
        auto it = std::make_unique<Item>();
        it->path = p;
        it->meta = m;
        it->w = w;
        it->h = h;
        items_.insert(items_.begin(), std::move(it));
        if (cur_ >= 0) ++cur_;
        if (listHover_ >= 0) ++listHover_;
        while ((int)items_.size() > kListMax && (int)items_.size() - 1 != cur_) {
            auto& last = items_.back();
            if (last->doc && last->dirty && !last->path.empty()) SaveDocTo(last->path, *last->doc);
            items_.pop_back();
        }
        return 0;
    }
    void InitList() {
        items_.clear();
        for (auto& r : idx::Recent(kListMax)) {
            if (GetFileAttributesW(r.path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            auto it = std::make_unique<Item>();
            it->path = r.path;
            it->meta.app = r.app;
            it->meta.title = r.title;
            it->meta.url = r.url;
            it->meta.timeMs = r.capturedAt ? r.capturedAt : r.mtime;
            it->meta.source = r.source;
            it->w = r.w;
            it->h = r.h;
            it->layered = store::HasLayers(r.path);
            items_.push_back(std::move(it));
        }
        cur_ = path.empty() ? -1 : FindItem(path);
        if (cur_ < 0) {
            auto it = std::make_unique<Item>();
            it->path = path;
            it->meta = meta;
            items_.insert(items_.begin(), std::move(it));
            cur_ = 0;
        }
        items_[cur_]->w = doc.base.w;
        items_[cur_]->h = doc.base.h;
        items_[cur_]->used = ++useTick_;
        listScroll_ = 0;
    }
    // 편집한 모습을 목록 작은 그림에 반영
    void SetCurThumb(const img::Image& flat) {
        if (cur_ < 0 || cur_ >= (int)items_.size() || flat.empty()) return;
        Item& it = *items_[cur_];
        float k = std::min(1.f, 440.f / std::max(flat.w, flat.h));
        it.thumb = k < 1.f ? img::Scale(flat, std::max(1, (int)(flat.w * k)), std::max(1, (int)(flat.h * k))) : flat;
        it.bmp.Reset();
        it.asked = true;
        it.w = flat.w;
        it.h = flat.h;
    }
    void ThumbReady(const std::wstring& p, img::Image&& im) {
        int i = FindItem(p);
        if (i < 0 || im.empty()) return;
        Item& it = *items_[i];
        if (!it.thumb.empty()) return;   // 그사이 편집한 모습이 들어옴
        it.thumb = std::move(im);
        it.bmp.Reset();
        if (!it.w || !it.h) { it.w = it.thumb.w; it.h = it.thumb.h; }
        Invalidate();
    }
    // 지금 그림을 목록에 맡김: 고친 것은 저장하고, 도형·되돌리기 기록은 들고 있음
    void Stash() {
        if (cur_ < 0 || cur_ >= (int)items_.size()) return;
        EndText(true);
        if (mode_ != Mode::Draw) SetMode(Mode::Draw);
        ia_.Cancel();
        SaveNow();
        KillTimer(hwnd_, 1);
        Item& it = *items_[cur_];
        it.path = path;
        it.meta = meta;
        it.dirty = dirty_;
        it.w = doc.base.w;
        it.h = doc.base.h;
        it.layered = !doc.shapes.empty();
        if (it.dirty || doc.CanUndo() || doc.CanRedo() || !doc.shapes.empty()) it.doc = std::make_unique<annot::Doc>(std::move(doc));
        else it.doc.reset();
        doc = annot::Doc{};
        dirty_ = false;
        // 들고 있는 기록이 많으면 오래 안 고른 것부터 내려놓음 (그림은 파일에 이미 저장됨)
        for (;;) {
            int n = 0, oldest = -1;
            for (int i = 0; i < (int)items_.size(); ++i) {
                if (!items_[i]->doc || items_[i]->dirty) continue;
                ++n;
                if (oldest < 0 || items_[i]->used < items_[oldest]->used) oldest = i;
            }
            if (n <= kKeepDocs || oldest < 0) break;
            items_[oldest]->doc.reset();
        }
    }
    // 맡겨 둔 그림(또는 파일)을 꺼내 편집
    void Bring(int i, annot::Doc&& d) {
        Item& it = *items_[i];
        doc = std::move(d);
        ia_.doc = &doc;
        path = it.path;
        meta = it.meta;
        cur_ = i;
        it.used = ++useTick_;
        dirty_ = it.dirty;
        it.dirty = false;
        seenRev_ = doc.rev;
        ++baseRev_;
        tiles_.Reset();
        painter_.Reset();
        ia_.selected = -1;
        mode_ = Mode::Draw;
        eraseDots_.clear();
        hoverLine_ = -1;
        ocr_ = ocr::Result{};
        ocrRev_ = -1;
        afterOcr_.clear();
        LoadEmbeddedOcr();
        if (panel_) { UpdatePanelText(); NeedOcr([this] { UpdatePanelText(); }); }
        status_ = dirty_ ? L"저장 기다리는 중…" : L"";
        if (dirty_) SetTimer(hwnd_, 1, 700, nullptr);
        UpdateTitle();
        Fit();
        ScrollToItem(i);
        Invalidate();
    }
    void Select(int i) {
        if (i < 0 || i >= (int)items_.size() || i == cur_) return;
        annot::Doc d;
        Item& it = *items_[i];
        std::unique_ptr<annot::Doc> kept = std::move(it.doc);   // 맡겨 둔 기록 (Stash가 정리하며 내려놓지 않게 먼저 꺼냄)
        if (!kept) {
            if (it.path.empty() || !img::Load(it.path, d.base)) {
                toast::Notice(L"26A0", L"그림을 열지 못함 — " + util::FileName(it.path), 5);
                items_.erase(items_.begin() + i);
                if (cur_ > i) --cur_;
                listHover_ = -1;
                Invalidate();
                return;
            }
            // 예전에 그린 도형을 다시 고칠 수 있게 되살림
            it.layered = annot::LoadLayers(it.path, d);
        }
        Stash();
        if (kept) d = std::move(*kept);
        Bring(i, std::move(d));
    }
    // 새 캡처나 다른 데서 연 그림을 목록 맨 위에 올리고 바로 편집
    void Show(Args a) {
        Stash();
        int i = a.path.empty() ? -1 : FindItem(a.path);
        if (i < 0) {
            auto it = std::make_unique<Item>();
            it->path = a.path;
            it->meta = a.meta;
            items_.insert(items_.begin(), std::move(it));
            if (cur_ >= 0) ++cur_;
            i = 0;
        } else {
            items_[i]->doc.reset();   // 새로 받은 그림이 우선
        }
        items_[i]->meta = a.meta;
        items_[i]->thumb = img::Image{};
        items_[i]->bmp.Reset();
        items_[i]->asked = false;
        items_[i]->w = a.doc.base.w;
        items_[i]->h = a.doc.base.h;
        Bring(i, std::move(a.doc));
        listScroll_ = 0;
        RestoreWindow();
    }
    void RestoreWindow() {
        capturing_ = false;
        KillTimer(hwnd_, 5);
        if (IsIconic(hwnd_) || !IsWindowVisible(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
    }
    // 편집 창에서 새 캡처: 창을 내려 두고 찍음 (취소하면 다시 올라옴)
    void StartCapture(int cmd) {
        if (!g_capture) return;
        EndText(true);
        SaveNow();
        capturing_ = true;
        pendingCap_ = cmd;
        ShowWindow(hwnd_, SW_MINIMIZE);
        SetTimer(hwnd_, 5, 320, nullptr);   // 내려가는 움직임이 끝난 뒤 찍음
    }
    void CaptureMenu() {
        std::vector<ui::MenuItem> items;
        auto add = [&](int mid, const wchar_t* e, const wchar_t* t) {
            ui::MenuItem m;
            m.id = mid; m.emoji = e; m.text = t;
            items.push_back(m);
        };
        add(MCapElement, L"1F3AF", L"단위 영역 캡처");
        add(MCapFreeform, L"2702", L"자유형 캡처");
        add(MCapMulti, L"1F5C2", L"다중 영역 캡처");
        add(MCapFixed, L"1F4D0", L"지정 크기 캡처");
        add(MCapMonitor, L"1F5A5", L"모니터 하나 캡처");
        add(MCapLast, L"1F501", L"직전 영역 캡처");
        add(MCapDelay, L"23F1", L"지연 캡처");
        switch (ui::PopupMenu(hwnd_, BtnScreenPoint(ICapMore), items)) {
        case MCapElement: StartCapture(CmdElement); break;
        case MCapFreeform: StartCapture(CmdFreeform); break;
        case MCapMulti: StartCapture(CmdMulti); break;
        case MCapFixed: StartCapture(CmdFixed); break;
        case MCapMonitor: StartCapture(CmdMonitor); break;
        case MCapLast: StartCapture(CmdLast); break;
        case MCapDelay: StartCapture(CmdDelay); break;
        }
    }
    // 목록 칸 배치 (스크롤 반영). 작은 그림 높이는 그림 비율대로
    int PickCount() const {
        int n = 0;
        for (auto& it : items_) if (it->picked) ++n;
        return n;
    }
    void ClearPicks() {
        for (auto& it : items_) it->picked = false;
        pickAnchor_ = -1;
        Invalidate();
    }
    // 목록 칸 아래 끝 (묶기 막대가 있으면 그 위)
    float ListBottom() const { return ListRect().bottom - (PickCount() >= 2 ? kBulkH : 0); }
    int pickAnchor_ = -1;
    // 목록 누르기: Ctrl은 하나씩 더하기·빼기, Shift는 사이를 모두 — 그냥 누르면 그 그림을 편집
    void ListClick(int i, bool ctrl, bool shift) {
        if (i < 0 || i >= (int)items_.size()) return;
        if (!ctrl && !shift) {
            if (PickCount()) ClearPicks();
            Select(i);
            return;
        }
        // 고르기를 처음 시작하면 지금 편집 중인 그림도 함께
        if (!PickCount() && cur_ >= 0 && cur_ < (int)items_.size() && cur_ != i) items_[cur_]->picked = true;
        if (shift) {
            int a = pickAnchor_ >= 0 && pickAnchor_ < (int)items_.size() ? pickAnchor_ : (cur_ >= 0 ? cur_ : i);
            for (int k = std::min(a, i); k <= std::max(a, i); ++k) items_[k]->picked = true;
        } else {
            items_[i]->picked = !items_[i]->picked;
            pickAnchor_ = i;
        }
        Invalidate();
    }
    void LayoutList() {
        cells_.clear();
        D2D1_RECT_F lr = ListRect();
        float top = lr.top + 52, bottom = ListBottom();
        float x = lr.left + 12, w = kListW - 24, y = top - listScroll_;
        for (int i = 0; i < (int)items_.size(); ++i) {
            const Item& it = *items_[i];
            float th = it.w > 0 && it.h > 0 ? std::clamp((w - 16) * it.h / it.w, 44.f, 150.f) : 96.f;
            float ch = 8 + th + 6 + 36;
            if (y + ch >= top && y <= bottom) {
                D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + ch);
                cells_.push_back({i, card, D2D1::RectF(x + 8, y + 8, x + w - 8, y + 8 + th)});
            }
            y += ch + 8;
        }
        listContentH_ = y + listScroll_ - top;
        float maxScroll = std::max(0.f, listContentH_ - (bottom - top));
        if (listScroll_ > maxScroll) { listScroll_ = maxScroll; LayoutList(); }
    }
    int ListAt(float x, float y) const {
        D2D1_RECT_F lr = ListRect();
        if (x < lr.left || x >= lr.right || y < lr.top + 52 || y >= ListBottom()) return -1;
        for (auto& c : cells_)
            if (x >= c.card.left && x < c.card.right && y >= c.card.top && y < c.card.bottom) return c.index;
        return -1;
    }
    bool InList(float x, float y) const {
        D2D1_RECT_F lr = ListRect();
        return x >= lr.left && x < lr.right && y >= lr.top && y < lr.bottom;
    }
    void ScrollToItem(int i) {
        D2D1_RECT_F lr = ListRect();
        float w = kListW - 24, y = 0;
        for (int k = 0; k < (int)items_.size() && k <= i; ++k) {
            const Item& it = *items_[k];
            float th = it.w > 0 && it.h > 0 ? std::clamp((w - 16) * it.h / it.w, 44.f, 150.f) : 96.f;
            float ch = 8 + th + 6 + 36;
            if (k == i) {
                float view = ListBottom() - lr.top - 52;
                if (y < listScroll_) listScroll_ = y;
                else if (y + ch > listScroll_ + view) listScroll_ = y + ch - view;
                break;
            }
            y += ch + 8;
        }
        listScroll_ = std::max(0.f, listScroll_);
    }
    void ListMenu(int i) {
        if (i < 0 || i >= (int)items_.size()) return;
        Item& it = *items_[i];
        bool saved = !it.path.empty();
        std::vector<ui::MenuItem> m;
        auto add = [&](int mid, const wchar_t* e, const wchar_t* t, bool dis = false) {
            ui::MenuItem x;
            x.id = mid; x.emoji = e; x.text = t; x.disabled = dis;
            m.push_back(x);
        };
        int picks = PickCount();
        if (it.picked && picks >= 2) {
            m.push_back(ui::MenuItem::Head(std::to_wstring(picks) + L"장 묶기"));
            add(BPdf, L"1F4D1", L"PDF로 묶기");
            add(BHwp, L"1F4C4", L"한글 문서로 보내기");
            add(BPpt, L"1F4CA", L"PowerPoint로 묶기");
            add(BMergeV, L"2195", L"세로로 이어 붙이기");
            add(BMergeH, L"2194", L"가로로 이어 붙이기");
            add(BClear, L"274C", L"고르기 그만");
            m.push_back(ui::MenuItem::Sep());
        }
        add(LCopy, L"1F4CB", L"복사");
        add(LPin, L"1F4CC", L"화면에 고정");
        add(LHwp, L"1F4C4", L"한글 문서로 보내기");
        add(LRecapture, L"1F501", L"같은 자리 다시 찍기 (도형 그대로)");
        add(LPick, L"2705", it.picked ? L"묶기에서 빼기" : L"묶기로 고르기 (Ctrl+누르기)");
        m.push_back(ui::MenuItem::Sep());
        add(LFolder, L"1F4C2", L"폴더에서 보기", !saved);
        add(LLibrary, L"1F5C2", L"보관함 열기");
        add(LRemove, L"1F9F9", L"목록에서 빼기 (파일은 그대로)", i == cur_);
        POINT p;
        GetCursorPos(&p);
        Item* target = &it;
        int r = ui::PopupMenu(hwnd_, p, m);
        if (!r) return;
        if (r >= BPdf && r <= BMergeH) { Bulk(r); return; }
        if (r == BClear) { ClearPicks(); return; }
        // 메뉴가 떠 있는 동안 새 캡처가 들어와 자리가 바뀌었을 수 있음
        i = -1;
        for (int k = 0; k < (int)items_.size(); ++k) if (items_[k].get() == target) i = k;
        if (i < 0) return;
        // 고른 그림의 지금 모습 (편집 중이면 편집한 그대로)
        auto flat = [&]() -> img::Image {
            if (i == cur_) return doc.Flatten();
            if (it.doc) return it.doc->Flatten();
            img::Image im;
            img::Load(it.path, im);
            return im;
        };
        switch (r) {
        case LCopy: { img::Image im = flat(); if (!im.empty()) { img::ToClipboard(hwnd_, im); toast::Notice(L"1F4CB", L"그림을 복사함"); } break; }
        case LPin: { img::Image im = flat(); if (!im.empty()) pin::Open(im, RECT{}, it.path); break; }
        case LHwp: {
            img::Image im = flat();
            if (im.empty()) break;
            POINT at;
            GetCursorPos(&at);
            if (AskHwpWidth(at) < 0) break;
            std::wstring out, err;
            auto res = hwp::Send({{im, it.meta.title, L""}}, it.meta.title, &out, &err);
            HwpResult(res, out, err, 1);
            break;
        }
        case LRecapture: Recapture(i); break;
        case LPick:
            if (!PickCount() && cur_ >= 0 && cur_ < (int)items_.size() && cur_ != i) items_[cur_]->picked = true;
            it.picked = !it.picked;
            pickAnchor_ = i;
            Invalidate();
            break;
        case LFolder: {
            PIDLIST_ABSOLUTE pid = ILCreateFromPathW(it.path.c_str());
            if (pid) { SHOpenFolderAndSelectItems(pid, 0, nullptr, 0); ILFree(pid); }
            break;
        }
        case LLibrary: if (g_capture) g_capture(CmdLibrary); break;
        case LRemove:
            if (i != cur_) {
                if (it.doc && it.dirty && !it.path.empty()) SaveDocTo(it.path, *it.doc);
                items_.erase(items_.begin() + i);
                if (cur_ > i) --cur_;
                listHover_ = -1;
                Invalidate();
            }
            break;
        }
    }
    // 닫기 전에: 저장하지 못하고 맡겨 둔 그림을 다시 저장해 봄
    void SaveStashed() {
        for (auto& it : items_)
            if (it->doc && it->dirty && !it->path.empty() && SaveDocTo(it->path, *it->doc)) it->dirty = false;
    }

    void DrawList(ID2D1DeviceContext* dc) {
        const auto& c = C();
        D2D1_RECT_F lr = ListRect();
        Fill(lr, c.bg);
        LineV(lr.left + 0.5f, lr.top, lr.bottom, c.line);
        auto ft = Format(15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
        Text(L"캡처 목록", ft.Get(), D2D1::RectF(lr.left + 16, lr.top + 8, lr.right - 80, lr.top + 40), c.text);
        auto fn = Format(12.f);
        float tw = MeasureText(ft.Get(), L"캡처 목록");
        Text(std::to_wstring(items_.size()), fn.Get(), D2D1::RectF(lr.left + 22 + tw, lr.top + 8, lr.right - 80, lr.top + 40), c.text3);
        for (auto& b : btns_) {
            if (b.id != IListLibrary) continue;
            FillRound(b.r, 8, hover_ == b.id ? c.hoverStrong : c.bgSub);
            auto fb = Format(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(L"보관함", fb.Get(), b.r, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        LayoutList();
        D2D1_RECT_F clip = D2D1::RectF(lr.left + 1, lr.top + 52, lr.right, ListBottom());
        dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
        if (items_.empty()) {
            auto fw = WrapFormat(12.5f);
            TextTop(L"아직 캡처가 없음\n위 '영역'을 누르거나 PrtScn으로 찍으면 여기에 쌓임", fw.Get(), D2D1::RectF(lr.left + 18, lr.top + 64, lr.right - 18, lr.top + 140), c.text3);
        }
        auto f1 = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto f2 = Format(11.5f);
        int wantThumbs = 0;
        for (auto& cell : cells_) {
            Item& it = *items_[cell.index];
            bool sel = cell.index == cur_, hov = cell.index == listHover_;
            if (sel || it.picked) FillRound(cell.card, 10, c.accentSoft);
            else if (hov) FillRound(cell.card, 10, c.hover);
            // 작은 그림 (비율 그대로 가운데)
            FillRound(cell.thumb, 6, IsDark() ? 0x1E1E24 : 0xF2F4F6);
            if (it.thumb.empty() && !it.asked && !it.path.empty() && wantThumbs < 6) {
                it.asked = true;
                ++wantThumbs;
                ThumbRequest(id, it.path);
            }
            if (!it.bmp && !it.thumb.empty()) it.bmp = img::ToD2D(dc, it.thumb);
            if (it.bmp) {
                float bw = (float)it.thumb.w, bh = (float)it.thumb.h;
                float k = std::min((cell.thumb.right - cell.thumb.left) / bw, (cell.thumb.bottom - cell.thumb.top) / bh);
                float dw = bw * k, dh = bh * k;
                float cx = (cell.thumb.left + cell.thumb.right) / 2, cy = (cell.thumb.top + cell.thumb.bottom) / 2;
                dc->DrawBitmap(it.bmp.Get(), D2D1::RectF(cx - dw / 2, cy - dh / 2, cx + dw / 2, cy + dh / 2), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            } else if (it.path.empty()) {
                Text(L"새 그림", f2.Get(), cell.thumb, c.text3, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            StrokeRound(cell.thumb, 6, sel || it.picked ? c.accent : c.line, sel || it.picked ? 2.f : 1.f);
            if (it.picked) {
                // 묶기로 고른 표시 (왼쪽 위 체크)
                D2D1_POINT_2F cc{cell.thumb.left + 13, cell.thumb.top + 13};
                dc->FillEllipse(D2D1::Ellipse(cc, 9, 9), Brush(c.accent, 1));
                dc->DrawLine({cc.x - 4.2f, cc.y + 0.2f}, {cc.x - 1.2f, cc.y + 3.2f}, Brush(0xFFFFFF, 1), 1.8f);
                dc->DrawLine({cc.x - 1.2f, cc.y + 3.2f}, {cc.x + 4.4f, cc.y - 3.2f}, Brush(0xFFFFFF, 1), 1.8f);
            }
            // 찍은 때 · 앱 · 창 제목
            float ty = cell.thumb.bottom + 4;
            std::wstring when = it.meta.timeMs ? store::FormatTime(it.meta.timeMs, L"MM-dd HH:mm") : L"";
            std::wstring who = it.meta.app;
            if (!it.meta.title.empty()) who += (who.empty() ? L"" : L" · ") + it.meta.title;
            if (who.empty()) who = it.path.empty() ? L"아직 저장하지 않음" : util::FileName(it.path);
            Text(when.empty() ? who : when, f1.Get(), D2D1::RectF(cell.card.left + 10, ty, cell.card.right - 22, ty + 17), sel ? c.accent : c.text);
            if (!when.empty()) Text(who, f2.Get(), D2D1::RectF(cell.card.left + 10, ty + 17, cell.card.right - 10, ty + 33), c.text2);
            bool unsaved = (sel && dirty_) || it.dirty;
            bool layers = sel ? (!doc.shapes.empty()) : it.doc ? !it.doc->shapes.empty() : it.layered;
            if (unsaved) dc->FillEllipse(D2D1::Ellipse({cell.card.right - 14, ty + 8.5f}, 3.5f, 3.5f), Brush(0xF04452, 1));
            else if (layers) dc->FillEllipse(D2D1::Ellipse({cell.card.right - 14, ty + 8.5f}, 3.5f, 3.5f), Brush(c.accent, 0.9f));
        }
        dc->PopAxisAlignedClip();
        // 스크롤 막대
        float view = ListBottom() - lr.top - 52;
        if (listContentH_ > view + 1) {
            float h = std::max(30.f, view * view / listContentH_);
            float y = lr.top + 52 + (view - h) * (listScroll_ / (listContentH_ - view));
            FillRound(D2D1::RectF(lr.right - 6, y, lr.right - 3, y + h), 1.5f, c.text3, 0.5f);
        }
        // 여러 장 골랐을 때: 묶기 막대
        int picks = PickCount();
        if (picks >= 2) {
            D2D1_RECT_F bar = D2D1::RectF(lr.left + 1, lr.bottom - kBulkH, lr.right, lr.bottom);
            Fill(bar, c.bgSub);
            LineH(bar.left, bar.right, bar.top + 0.5f, c.line);
            auto fb = Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(std::to_wstring(picks) + L"장 고름 (찍은 차례로)", fb.Get(), D2D1::RectF(bar.left + 14, bar.top + 8, bar.right - 44, bar.top + 34), c.text);
            auto f = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            for (auto& b : btns_) {
                bool h = hover_ == b.id;
                if (b.id == IBulkClear) {
                    if (h) FillRound(b.r, 7, c.hover);
                    float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
                    dc->DrawLine({cx - 4.5f, cy - 4.5f}, {cx + 4.5f, cy + 4.5f}, Brush(c.text2, 1), 1.5f);
                    dc->DrawLine({cx - 4.5f, cy + 4.5f}, {cx + 4.5f, cy - 4.5f}, Brush(c.text2, 1), 1.5f);
                    continue;
                }
                const wchar_t* label = b.id == IBulkPdf ? L"PDF" : b.id == IBulkHwp ? L"한글" : b.id == IBulkPpt ? L"PPT" : b.id == IBulkMerge ? L"잇기" : nullptr;
                if (!label) continue;
                FillRound(b.r, 8, h ? c.accentHover : c.accent);
                Text(label, f.Get(), b.r, c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    // ── 동작 ──
    void Copy() {
        img::ToClipboard(hwnd_, doc.Flatten());
        toast::Notice(L"1F4CB", L"그림을 복사함");
    }
    void SaveAs() {
        std::wstring p = util::Join(Cfg().SaveFolder(), path.empty() ? L"깃털찰칵.png" : util::FileName(path));
        if (!ui::PickSaveFile(hwnd_, L"다른 이름으로 저장", L"PNG 그림|*.png|JPG 그림|*.jpg|BMP 그림|*.bmp", p)) return;
        img::Format f = img::FormatFromName(util::Extension(p));
        if (img::Save(doc.Flatten(), p, f, Cfg().jpgQuality / 100.f)) toast::Notice(L"1F4BE", L"저장함 — " + util::FileName(p));
        else ui::Info(hwnd_, L"저장하지 못함", p, true, L"26A0");
    }
    void Pin() {
        pin::Open(doc.Flatten(), RECT{});
    }
    // ── 한글로 보내기 (그림 너비를 표 칸에 맞춤) ──
    static std::wstring WidthName(int mm) { return mm <= 0 ? std::wstring(L"쪽 너비에 맞춤") : std::to_wstring(mm) + L"mm"; }
    void HwpResult(hwp::Outcome r, const std::wstring& out, const std::wstring& err, int n) {
        std::wstring w = Cfg().hwpWidthMm > 0 ? L" (너비 " + WidthName(Cfg().hwpWidthMm) + L")" : L"";
        if (r == hwp::Outcome::Inserted) toast::Notice(L"1F4C4", (n > 1 ? L"한글 문서에 그림 " + std::to_wstring(n) + L"장을 넣음" : L"한글 문서에 그림을 넣음") + w);
        else if (r == hwp::Outcome::SavedHwpx)
            toast::Notice(L"1F4C4", L"한글이 닫혀 있어 HWPX 파일로 만듦" + w, 6, L"열기", [out] { ShellExecuteW(nullptr, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        else ui::Info(hwnd_, L"한글로 보내지 못함", err, true, L"26A0");
    }
    void SendHwp() {
        SaveNow();
        std::wstring out, err;
        auto r = hwp::Send({{doc.Flatten(), meta.title, L""}}, meta.title, &out, &err);
        HwpResult(r, out, err, 1);
    }
    // 너비를 고르면 기억해 두고 바로 보냄 (Ctrl+H는 기억한 너비로)
    int AskHwpWidth(POINT at, bool above = false) {
        std::vector<ui::MenuItem> m;
        m.push_back(ui::MenuItem::Head(L"그림 너비 — 표 칸 너비에 맞추기"));
        for (int i = 0; i < 7; ++i) {
            ui::MenuItem x;
            x.id = HWidth0 + i;
            x.kind = ui::ItemKind::Radio;
            x.checked = Cfg().hwpWidthMm == hwp::kWidthChoices[i];
            x.text = WidthName(hwp::kWidthChoices[i]);
            if (i == 0) x.hint = L"넘치면 160mm";
            if (hwp::kWidthChoices[i] == 150) x.hint = L"A4 본문 가득";
            m.push_back(x);
        }
        int r = ui::PopupMenu(hwnd_, at, m, above);
        if (r < HWidth0 || r >= HWidth0 + 7) return -1;
        Cfg().hwpWidthMm = hwp::kWidthChoices[r - HWidth0];
        Cfg().Save();
        return Cfg().hwpWidthMm;
    }
    void HwpMenu() {
        if (AskHwpWidth(BtnScreenPoint(IHwp)) < 0) return;
        SendHwp();
    }

    // ── 같은 자리 다시 찍기 (주간 보고 화면 등) — 그려 둔 도형도 그대로 옮김 ──
    struct Recap {
        store::Meta meta;
        std::vector<annot::Shape> shapes;
        int nextNumber = 1, w = 0, h = 0;
    } recap_;
    void Recapture(int i) {
        if (i < 0 || i >= (int)items_.size() || capturing_) return;
        Item& it = *items_[i];
        store::Meta m = i == cur_ ? meta : it.meta;
        if (!m.HasRegion() && !it.path.empty()) {
            store::Meta fm;
            if (store::ReadSource(it.path, fm)) m.region = fm.region;
        }
        if (!m.HasRegion()) {
            ui::Info(hwnd_, L"다시 찍을 수 없음", L"찍은 자리 정보가 없는 그림임\n화면을 그대로 찍은 그림(0.1.9 이후)부터 같은 자리를 다시 찍을 수 있음", false, L"2139");
            return;
        }
        if (i == cur_) EndText(true);
        // 옮길 도형
        recap_ = Recap{};
        recap_.meta = m;
        if (i == cur_) {
            recap_.shapes = doc.shapes; recap_.nextNumber = doc.nextNumber; recap_.w = doc.base.w; recap_.h = doc.base.h;
        } else if (it.doc) {
            recap_.shapes = it.doc->shapes; recap_.nextNumber = it.doc->nextNumber; recap_.w = it.doc->base.w; recap_.h = it.doc->base.h;
        } else if (!it.path.empty()) {
            annot::Doc d;
            if (img::Load(it.path, d.base)) {
                annot::LoadLayers(it.path, d);
                recap_.shapes = d.shapes; recap_.nextNumber = d.nextNumber; recap_.w = d.base.w; recap_.h = d.base.h;
            }
        }
        SaveNow();
        capturing_ = true;
        ShowWindow(hwnd_, SW_MINIMIZE);
        SetTimer(hwnd_, 6, 380, nullptr);   // 창이 내려간 뒤 찍음
    }
    void DoRecapture() {
        KillTimer(hwnd_, 6);
        RECT r = recap_.meta.region, w;
        // 같은 창이 옮겨 갔으면 그 자리 (크기가 같을 때만 — 창 일부를 찍은 경우는 그대로)
        if (FindSameWindow(recap_.meta, r, w)) r = w;
        img::Image im = img::GrabScreen(r, Cfg().includeCursor);
        if (im.empty()) { RestoreWindow(); toast::Notice(L"26A0", L"화면을 찍지 못함"); return; }
        annot::Doc d;
        d.base = std::move(im);
        bool carried = false;
        if (!recap_.shapes.empty() && recap_.w == d.base.w && recap_.h == d.base.h) {
            d.shapes = recap_.shapes;
            d.nextNumber = recap_.nextNumber;
            carried = true;
        }
        store::Meta nm = recap_.meta;
        nm.timeMs = idx::NowMs();
        nm.region = r;
        img::Image flat = d.Flatten();
        bool fb = false;
        std::wstring p = store::SaveCapture(flat, nm, &fb);
        if (p.empty()) { RestoreWindow(); ui::Info(hwnd_, L"저장하지 못함", L"저장 폴더와 임시 폴더 모두에 쓸 수 없음", true, L"26A0"); return; }
        if (carried) annot::SaveLayers(p, d, flat);
        if (Cfg().copyToClipboard) img::ToClipboard(hwnd_, flat);
        Args a;
        a.doc = std::move(d);
        a.path = p;
        a.meta = nm;
        Show(std::move(a));
        toast::Notice(L"1F501", carried ? L"같은 자리를 다시 찍음 — 그려 둔 도형도 옮김" : L"같은 자리를 다시 찍음");
    }

    // ── 워터마크 ──
    void InsertWatermark() {
        std::wstring t = WatermarkText(meta.timeMs);
        if (t.empty()) {
            ui::Info(hwnd_, L"워터마크 글이 비어 있음", L"설정 → 일반 → 워터마크에서 넣을 글을 정하기", false, L"2139");
            settingswnd::Show(settingswnd::PageGeneral);
            return;
        }
        EndText(true);
        if (mode_ != Mode::Draw) SetMode(Mode::Draw);
        doc.Push();
        doc.shapes.push_back(annot::MakeWatermark(doc.base, t, Cfg().wmPos));
        ia_.tool = Tool::Select;
        ia_.selected = (int)doc.shapes.size() - 1;
        OnDocChanged();
    }

    // ── 여러 장 묶기 ──
    // 지금 모습 (편집 중이면 편집한 그대로)
    img::Image FlatOf(const Item& it) {
        if (&it == (cur_ >= 0 && cur_ < (int)items_.size() ? items_[cur_].get() : nullptr)) return doc.Flatten();
        if (it.doc) return it.doc->Flatten();
        img::Image im;
        if (!it.path.empty()) img::Load(it.path, im);
        return im;
    }
    // 고른 그림 (찍은 차례 = 목록 아래부터)
    std::vector<Item*> Picked() {
        std::vector<Item*> v;
        for (int i = (int)items_.size() - 1; i >= 0; --i) if (items_[i]->picked) v.push_back(items_[i].get());
        return v;
    }
    void Bulk(int act) {
        if (act == BMerge) {
            std::vector<ui::MenuItem> m;
            ui::MenuItem v; v.id = BMergeV; v.emoji = L"2195"; v.text = L"세로로 이어 붙이기"; m.push_back(v);
            ui::MenuItem h; h.id = BMergeH; h.emoji = L"2194"; h.text = L"가로로 이어 붙이기"; m.push_back(h);
            act = ui::PopupMenu(hwnd_, BtnScreenPoint(IBulkMerge, true), m, true);
            if (!act) return;
        }
        auto picked = Picked();
        if (picked.size() < 2) { toast::Notice(L"2139", L"Ctrl이나 Shift를 누른 채 목록을 눌러 두 장 이상 고르기", 5); return; }
        SaveNow();
        std::vector<img::Image> images;
        std::vector<std::wstring> titles;
        for (Item* it : picked) {
            img::Image im = FlatOf(*it);
            if (im.empty()) continue;
            images.push_back(std::move(im));
            titles.push_back(it->meta.title);
        }
        if (images.size() < 2) { toast::Notice(L"26A0", L"그림을 읽지 못함"); return; }
        std::wstring dir = util::Join(Cfg().SaveFolder(), L"묶음");
        std::wstring stem = L"깃털찰칵_" + store::FormatTime(0, L"yyyy-MM-dd_HHmmss");
        auto openFile = [](const std::wstring& p, const wchar_t* emoji, const std::wstring& msg) {
            toast::Notice(emoji, msg, 6, L"열기", [p] { ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        };
        switch (act) {
        case BPdf: {
            SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            std::wstring p = util::Join(dir, util::UniqueName(dir, stem + L".pdf", false));
            if (docs::WritePdf(p, images)) openFile(p, L"1F4D1", L"PDF로 묶음 — " + std::to_wstring(images.size()) + L"쪽");
            else ui::Info(hwnd_, L"PDF를 만들지 못함", p, true, L"26A0");
            break;
        }
        case BPpt: {
            SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            std::wstring p = util::Join(dir, util::UniqueName(dir, stem + L".pptx", false));
            std::vector<docs::HwpxItem> list;
            for (size_t i = 0; i < images.size(); ++i) {
                docs::HwpxItem x;
                x.image = std::move(images[i]);
                x.caption = titles[i].empty() ? L"그림 " + std::to_wstring(i + 1) : titles[i];
                list.push_back(std::move(x));
            }
            if (docs::WritePptx(p, L"깃털찰칵", list)) openFile(p, L"1F4CA", L"PowerPoint로 묶음 — " + std::to_wstring(list.size()) + L"쪽");
            else ui::Info(hwnd_, L"PowerPoint 파일을 만들지 못함", p, true, L"26A0");
            break;
        }
        case BHwp: {
            if (AskHwpWidth(BtnScreenPoint(IBulkHwp, true), true) < 0) return;
            std::vector<hwp::Item> list;
            for (size_t i = 0; i < images.size(); ++i) {
                hwp::Item x;
                x.image = std::move(images[i]);
                x.caption = titles[i];
                list.push_back(std::move(x));
            }
            std::wstring out, err;
            auto r = hwp::Send(list, L"깃털찰칵", &out, &err);
            HwpResult(r, out, err, (int)list.size());
            break;
        }
        case BMergeV: case BMergeH: {
            img::Image merged = fx::Merge(images, act == BMergeV, 12, 0xFFFFFFFF);
            store::Meta m;
            m.timeMs = idx::NowMs();
            m.app = L"이어 붙이기";
            std::wstring p = store::SaveCapture(merged, m);
            if (p.empty()) { ui::Info(hwnd_, L"저장하지 못함", L"저장 폴더에 쓸 수 없음", true, L"26A0"); break; }
            ClearPicks();
            Args a;
            a.doc.base = std::move(merged);
            a.path = p;
            a.meta = m;
            Show(std::move(a));
            toast::Notice(act == BMergeV ? L"2195" : L"2194", L"이어 붙여 새 그림으로 저장함");
            return;
        }
        default: return;
        }
    }
    void ShowInFolder() {
        if (path.empty()) return;
        PIDLIST_ABSOLUTE p = ILCreateFromPathW(path.c_str());
        if (p) { SHOpenFolderAndSelectItems(p, 0, nullptr, 0); ILFree(p); }
    }
    void FlattenForTransform() {
        doc.Push(true);
        doc.base = doc.Flatten();
        doc.shapes.clear();
    }
    void Rotate(bool cw) { FlattenForTransform(); doc.base = fx::Rotate90(doc.base, cw); BaseChanged(true); }
    void FlipH() { FlattenForTransform(); doc.base = fx::Flip(doc.base, true); BaseChanged(); }
    void Resize(float k) {
        int w = std::max(1, (int)std::lround(doc.base.w * k)), h = std::max(1, (int)std::lround(doc.base.h * k));
        if ((long long)w * h > 60'000'000LL) { ui::Info(hwnd_, L"너무 큼", L"그림이 너무 커서 키울 수 없음", true, L"26A0"); return; }
        FlattenForTransform();
        doc.base = img::Scale(doc.base, w, h);
        BaseChanged(true);
    }
    void Evidence() {
        FlattenForTransform();
        store::Meta m = meta;
        if (!m.timeMs) m.timeMs = idx::NowMs();
        doc.base = fx::EvidenceBand(doc.base, m, fx::PixelSha(doc.base));
        BaseChanged(true);
    }
    void Restore() {
        if (path.empty() || store::OriginalOf(path).empty()) { ui::Info(hwnd_, L"되돌릴 원본 없음", L"이 그림은 아직 고친 적이 없음"); return; }
        if (!ui::Confirm(hwnd_, L"원본으로 되돌릴까?", L"고친 내용을 버리고 처음 캡처한 그림으로 되돌림", L"되돌리기", true, L"23EA")) return;
        KillTimer(hwnd_, 1);
        dirty_ = false;
        if (!store::RestoreOriginal(path)) { ui::Info(hwnd_, L"되돌리지 못함", path, true, L"26A0"); return; }
        img::Image im;
        if (img::Load(path, im)) {
            doc.base = std::move(im);
            doc.shapes.clear();
            doc.nextNumber = 1;
            doc.ClearHistory();
            ++baseRev_;
            tiles_.Reset();
            painter_.Reset();
            seenRev_ = doc.rev;
            Fit();
        }
        status_ = L"원본으로 되돌림";
        Invalidate();
    }

    void Simplify() {
        NeedOcr([this] {
            if (ocr_.lines.empty()) { toast::Notice(L"1F50D", L"가릴 글자를 찾지 못함"); return; }
            doc.Push(true);
            fx::Simplify(doc.base, ocr_);
            BaseChanged();
            toast::Notice(L"2728", L"글자 " + std::to_wstring(ocr_.lines.size()) + L"줄을 막대로 바꿈");
        });
    }
    void HidePii() {
        NeedOcr([this] {
            auto hits = pii::Find(ocr_);
            if (hits.empty()) { toast::Notice(L"1F6E1", L"개인정보로 보이는 글자를 찾지 못함"); return; }
            doc.Push();
            std::vector<std::wstring> kinds;
            for (auto& h : hits) {
                annot::Shape s;
                s.kind = Tool::Redact;
                s.color = 0x191F28;
                RECT r = h.rc;
                InflateRect(&r, 2, 2);
                s.pts = {{(float)r.left, (float)r.top}, {(float)r.right, (float)r.bottom}};
                doc.shapes.push_back(s);
                if (std::find(kinds.begin(), kinds.end(), h.kind) == kinds.end()) kinds.push_back(h.kind);
            }
            std::wstring k;
            for (size_t i = 0; i < kinds.size() && i < 3; ++i) k += (i ? L", " : L"") + kinds[i];
            OnDocChanged();
            toast::Notice(L"1F512", std::to_wstring(hits.size()) + L"곳 가림 — " + k, 5);
        });
    }
    void ReadQr() {
        auto codes = qr::Decode(doc.Flatten());
        if (codes.empty()) { toast::Notice(L"1F533", L"QR 코드를 찾지 못함"); return; }
        std::wstring t = codes[0].text;
        clip::SetText(hwnd_, t);
        if (qr::IsUrl(t)) toast::Notice(L"1F533", L"QR 주소를 복사함 — " + t, 6, L"열기", [t] { ShellExecuteW(nullptr, L"open", t.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        else toast::Notice(L"1F533", L"QR 글을 복사함 — " + t, 5);
    }
    void CopyTable() {
        NeedOcr([this] {
            if (ocr_.words.empty()) { toast::Notice(L"1F50D", L"글자를 찾지 못함"); return; }
            clip::SetTable(hwnd_, ocr::TableTsv(ocr_), ocr::TableHtml(ocr_));
            auto t = ocr::Table(ocr_);
            size_t cols = 0;
            for (auto& r : t) cols = std::max(cols, r.size());
            toast::Notice(L"1F4CA", L"표로 복사함 (" + std::to_wstring(t.size()) + L"줄 × " + std::to_wstring(cols) + L"칸) — 엑셀·한글에 붙여 넣기", 5);
        });
    }
    void CopyText(bool lineBreaks) {
        NeedOcr([this, lineBreaks] {
            std::wstring t = ocr_.Text(lineBreaks);
            if (t.empty()) { toast::Notice(L"1F50D", L"글자를 찾지 못함"); return; }
            clip::SetText(hwnd_, t);
            toast::Notice(L"1F4CB", L"글자를 복사함");
        });
    }
    void Translate() {
        std::wstring why;
        if (!tr::Ready(why)) { ui::Info(hwnd_, L"번역을 쓸 수 없음", why, true, L"1F310"); return; }
        NeedOcr([this] {
            if (ocr_.lines.empty()) { toast::Notice(L"1F50D", L"번역할 글자를 찾지 못함"); return; }
            std::vector<std::wstring> src;
            for (auto& l : ocr_.lines) src.push_back(l.text);
            int myId = id, rev = baseRev_;
            status_ = L"번역하는 중…";
            Invalidate();
            std::thread([src, myId, rev] {
                auto out = std::make_shared<std::vector<std::wstring>>();
                auto err = std::make_shared<std::wstring>();
                bool ok = tr::Translate(src, *out, *err);
                RunOnUi([myId, rev, out, err, ok] {
                    Editor* e = Find(myId);
                    if (!e) return;
                    e->status_.clear();
                    if (!ok) { ui::Info(e->hwnd_, L"번역하지 못함", *err, true, L"1F310"); e->Invalidate(); return; }
                    if (rev != e->baseRev_) return;
                    e->ApplyTranslation(*out);
                });
            }).detach();
        });
    }
    void ApplyTranslation(const std::vector<std::wstring>& out) {
        doc.Push(true);
        for (size_t i = 0; i < out.size() && i < ocr_.lines.size(); ++i) {
            const auto& l = ocr_.lines[i];
            RECT r = l.rc;
            InflateRect(&r, 2, 2);
            uint32_t bg = img::BorderColor(doc.base, r) | 0xFF000000u;
            uint32_t tc = fx::TextColor(doc.base, l.rc, bg);
            img::Fill(doc.base, r, bg);
            float lh = (float)(l.rc.bottom - l.rc.top), maxW = (float)(l.rc.right - l.rc.left) * 1.15f;
            float fs = std::max(9.f, lh * 0.95f);
            while (fs > 9.f) {
                auto f = Format(fs, DWRITE_FONT_WEIGHT_SEMI_BOLD, nullptr, true, false);
                if (!f || MeasureText(f.Get(), out[i]) <= maxW) break;
                fs -= 1.f;
            }
            annot::Shape s;
            s.kind = Tool::Text;
            s.text = out[i];
            s.fontSize = fs;
            s.color = tc & 0xFFFFFF;
            s.pts = {{(float)l.rc.left, (float)l.rc.top - fs * 0.12f}};
            doc.shapes.push_back(s);
        }
        BaseChanged();
        toast::Notice(L"1F310", L"번역문을 덧씌움 (" + std::to_wstring(out.size()) + L"줄)");
    }
    void Rewrite(int line) {
        if (line < 0 || line >= (int)ocr_.lines.size()) return;
        const auto l = ocr_.lines[line];
        std::vector<ui::AskField> f = {{L"", l.text, L"바꿀 글"}};
        if (!ui::Ask(hwnd_, L"270F", L"글자 고쳐 쓰기", L"그림 속 글자를 지우고 새 글로 바꿈", f, L"바꾸기")) return;
        doc.Push(true);
        RECT r = l.rc;
        InflateRect(&r, 2, 2);
        uint32_t bg = img::BorderColor(doc.base, r) | 0xFF000000u;
        uint32_t tc = fx::TextColor(doc.base, l.rc, bg);
        img::Fill(doc.base, r, bg);
        if (!util::Trim(f[0].value).empty()) {
            float fs = std::max(9.f, (l.rc.bottom - l.rc.top) * 0.95f);
            annot::Shape s;
            s.kind = Tool::Text;
            s.text = f[0].value;
            s.fontSize = fs;
            s.color = tc & 0xFFFFFF;
            s.pts = {{(float)l.rc.left, (float)l.rc.top - fs * 0.12f}};
            doc.shapes.push_back(s);
        }
        BaseChanged();
    }
    int LineAt(D2D1_POINT_2F ip) const {
        if (ocrRev_ != baseRev_) return -1;
        for (int i = 0; i < (int)ocr_.lines.size(); ++i) {
            const RECT& r = ocr_.lines[i].rc;
            if (ip.x >= r.left - 3 && ip.x <= r.right + 3 && ip.y >= r.top - 3 && ip.y <= r.bottom + 3) return i;
        }
        return -1;
    }

    void AiBackground() {
        if (!AiCheck()) return;
        FlattenForTransform();
        if (!ai::RemoveBackground(doc.base)) { doc.Undo(); toast::Notice(L"1F916", L"지울 배경을 찾지 못함"); return; }
        BaseChanged();
        if (Cfg().format == 1) toast::Notice(L"1F916", L"배경을 지움 — JPG로 저장하면 투명한 곳이 흰색이 됨", 5);
        else toast::Notice(L"1F916", L"배경을 지움");
    }
    void AiUpscale() {
        if (!AiCheck()) return;
        img::Image src = doc.Flatten(), out;
        if (!ai::Upscale2x(src, out)) { ui::Info(hwnd_, L"키우지 못함", L"그림이 너무 크거나 모듈이 응답하지 않음", true, L"26A0"); return; }
        doc.Push(true);
        doc.base = std::move(out);
        doc.shapes.clear();
        BaseChanged(true);
        toast::Notice(L"1F916", L"2배로 키우고 선명하게 함");
    }
    bool AiCheck() {
        if (ai::Available()) return true;
        ui::Info(hwnd_, L"AI 편집 모듈이 없음", L"배경 지우기·화질 개선·AI 지우개는 선택 설치 모듈임. 깃털찰칵 설치 프로그램을 다시 실행해 'AI 편집 모듈'을 골라 설치하면 쓸 수 있음.", false, L"1F916");
        return false;
    }
    std::vector<std::pair<D2D1_POINT_2F, float>> eraseDots_;
    float eraseR_ = 14.f;
    void ApplyErase() {
        if (eraseDots_.empty()) return;
        std::vector<uint8_t> mask((size_t)doc.base.w * doc.base.h, 0);
        for (auto& d : eraseDots_) {
            int r = (int)std::ceil(d.second);
            for (int y = (int)d.first.y - r; y <= (int)d.first.y + r; ++y)
                for (int x = (int)d.first.x - r; x <= (int)d.first.x + r; ++x) {
                    if (x < 0 || y < 0 || x >= doc.base.w || y >= doc.base.h) continue;
                    float dx = x - d.first.x, dy = y - d.first.y;
                    if (dx * dx + dy * dy <= d.second * d.second) mask[(size_t)y * doc.base.w + x] = 1;
                }
        }
        eraseDots_.clear();
        FlattenForTransform();
        if (!ai::Inpaint(doc.base, mask)) { doc.Undo(); return; }
        BaseChanged();
    }

    void Decorate() {
        auto& c = Cfg();
        for (;;) {
            std::vector<ui::MenuItem> items;
            auto add = [&](int id, const std::wstring& e, const std::wstring& t, ui::ItemKind k, bool chk) {
                ui::MenuItem m;
                m.id = id; m.emoji = e; m.text = t; m.kind = k; m.checked = chk;
                items.push_back(m);
            };
            items.push_back(ui::MenuItem::Head(L"배경"));
            for (int i = 0; i < 7; ++i) add(DBg + i, L"", fx::kBackgroundNames[i], ui::ItemKind::Radio, c.decorBg == i);
            items.push_back(ui::MenuItem::Head(L"여백"));
            add(DPadS, L"", L"작게", ui::ItemKind::Radio, c.decorPad <= 24);
            add(DPadM, L"", L"보통", ui::ItemKind::Radio, c.decorPad > 24 && c.decorPad <= 64);
            add(DPadL, L"", L"크게", ui::ItemKind::Radio, c.decorPad > 64);
            items.push_back(ui::MenuItem::Head(L"모서리"));
            add(DRad0, L"", L"각지게", ui::ItemKind::Radio, c.decorRadius == 0);
            add(DRadS, L"", L"조금 둥글게", ui::ItemKind::Radio, c.decorRadius > 0 && c.decorRadius <= 8);
            add(DRadM, L"", L"둥글게", ui::ItemKind::Radio, c.decorRadius > 8 && c.decorRadius <= 16);
            add(DRadL, L"", L"많이 둥글게", ui::ItemKind::Radio, c.decorRadius > 16);
            items.push_back(ui::MenuItem::Sep());
            add(DShadow, L"", L"그림자", ui::ItemKind::Toggle, c.decorShadow);
            add(DBalance, L"", L"자동 균형 (같은 색 테두리 걷어 내기)", ui::ItemKind::Toggle, c.decorBalance);
            items.push_back(ui::MenuItem::Sep());
            add(DApply, L"2728", L"꾸미기 넣기", ui::ItemKind::Normal, false);
            POINT p = BtnScreenPoint(IDecor);
            int r = ui::PopupMenu(hwnd_, p, items);
            if (r == 0) return;
            if (r >= DBg && r < DBg + 7) c.decorBg = r - DBg;
            else if (r == DPadS) c.decorPad = 24;
            else if (r == DPadM) c.decorPad = 48;
            else if (r == DPadL) c.decorPad = 96;
            else if (r == DRad0) c.decorRadius = 0;
            else if (r == DRadS) c.decorRadius = 6;
            else if (r == DRadM) c.decorRadius = 12;
            else if (r == DRadL) c.decorRadius = 24;
            else if (r == DShadow) c.decorShadow = !c.decorShadow;
            else if (r == DBalance) c.decorBalance = !c.decorBalance;
            else if (r == DApply) {
                c.Save();
                fx::DecorOptions o;
                o.background = c.decorBg; o.padding = c.decorPad; o.radius = c.decorRadius; o.shadow = c.decorShadow; o.balance = c.decorBalance;
                FlattenForTransform();
                doc.base = fx::Decorate(doc.base, o);
                BaseChanged(true);
                return;
            }
        }
    }

    void MoreMenu() {
        bool hasAi = ai::Available();
        bool hasOrig = !path.empty() && !store::OriginalOf(path).empty();
        std::vector<ui::MenuItem> items;
        auto add = [&](int id, const wchar_t* e, const wchar_t* t, const wchar_t* hint = L"", bool disabled = false) {
            ui::MenuItem m;
            m.id = id; m.emoji = e; m.text = t; m.hint = hint; m.disabled = disabled;
            items.push_back(m);
        };
        items.push_back(ui::MenuItem::Head(L"글자"));
        add(MRewrite, L"270F", L"글자 고쳐 쓰기", L"W");
        add(MSimplify, L"1F9F9", L"글자를 막대로 간략화");
        add(MPii, L"1F512", L"개인정보 찾아 가리기", L"Ctrl+Shift+P");
        add(MTranslate, L"1F310", L"번역 덧씌우기");
        add(MTable, L"1F4CA", L"표로 복사 (엑셀·한글)");
        add(MQr, L"1F533", L"QR 코드 읽기");
        items.push_back(ui::MenuItem::Head(L"그림"));
        add(MRotL, L"21A9", L"왼쪽으로 돌리기");
        add(MRotR, L"21AA", L"오른쪽으로 돌리기");
        add(MFlip, L"2194", L"좌우 뒤집기");
        add(MHalf, L"1F50E", L"크기 절반으로");
        add(MDouble, L"1F50D", L"크기 2배로");
        add(MEvidence, L"1F9FE", L"증빙 띠 넣기 (시각·주소·SHA-256)");
        add(MWatermark, L"1F3F7", L"워터마크 넣기");
        add(MWmSettings, L"2699", L"워터마크 글·자리 정하기");
        add(MRecapture, L"1F501", L"같은 자리 다시 찍기 (도형 그대로)");
        items.push_back(ui::MenuItem::Head(hasAi ? L"AI 편집" : L"AI 편집 (선택 설치 모듈 필요)"));
        add(MAiBg, L"1F916", L"배경 지우기", L"", !hasAi);
        add(MAiUp, L"1F916", L"화질 개선 (2배)", L"", !hasAi);
        add(MAiErase, L"1F916", L"AI 지우개", L"", !hasAi);
        if (!hasAi) add(MAiInfo, L"2139", L"AI 편집 모듈 설치 방법");
        items.push_back(ui::MenuItem::Sep());
        add(MRestore, L"23EA", L"원본으로 되돌리기", L"", !hasOrig);
        add(MFolder, L"1F4C2", L"폴더에서 보기", L"", path.empty());
        add(MSaveAs, L"1F4BE", L"다른 이름으로 저장", L"Ctrl+S");
        items.push_back(ui::MenuItem::Sep());
        add(MSettings, L"2699", L"설정 (실행하면·캡처하면·단축키)");
        int r = ui::PopupMenu(hwnd_, BtnScreenPoint(IMore), items);
        switch (r) {
        case MRewrite: SetMode(Mode::Rewrite); break;
        case MSimplify: Simplify(); break;
        case MPii: HidePii(); break;
        case MTranslate: Translate(); break;
        case MTable: CopyTable(); break;
        case MQr: ReadQr(); break;
        case MRotL: Rotate(false); break;
        case MRotR: Rotate(true); break;
        case MFlip: FlipH(); break;
        case MHalf: Resize(0.5f); break;
        case MDouble: Resize(2.f); break;
        case MEvidence: Evidence(); break;
        case MWatermark: InsertWatermark(); break;
        case MWmSettings: settingswnd::Show(settingswnd::PageGeneral); break;
        case MSettings: settingswnd::Show(settingswnd::PageBasic); break;
        case MRecapture: Recapture(cur_); break;
        case MAiBg: AiBackground(); break;
        case MAiUp: AiUpscale(); break;
        case MAiErase: if (AiCheck()) SetMode(Mode::AiErase); break;
        case MAiInfo: AiCheck(); break;
        case MRestore: Restore(); break;
        case MFolder: ShowInFolder(); break;
        case MSaveAs: SaveAs(); break;
        }
    }

    void SetMode(Mode m) {
        EndText(true);
        mode_ = m;
        ia_.Cancel();
        ia_.selected = -1;
        if (m == Mode::Crop) {
            ia_.tool = Tool::Crop;
            cropRc_ = {0, 0, doc.base.w, doc.base.h};
        } else if (ia_.tool == Tool::Crop) {
            ia_.tool = Tool::Select;
        }
        if (m == Mode::Rewrite) NeedOcr([this] { if (ocr_.lines.empty()) toast::Notice(L"1F50D", L"고칠 글자를 찾지 못함"); Invalidate(); });
        if (m != Mode::AiErase) eraseDots_.clear();
        Invalidate();
    }

    void SetTool(Tool t) {
        if (t == Tool::Crop) { SetMode(mode_ == Mode::Crop ? Mode::Draw : Mode::Crop); return; }
        if (mode_ != Mode::Draw) SetMode(Mode::Draw);
        ia_.tool = t;
        ia_.selected = -1;
        Invalidate();
    }

    // ── 자르기 ──
    RECT cropRc_{};
    int cropDrag_ = 0;   // 0 없음 1 새로 2 옮기기 10+손잡이
    D2D1_POINT_2F cropFrom_{};
    RECT cropAnchor_{};
    void ApplyCrop() {
        RECT r = cropRc_;
        RECT full{0, 0, doc.base.w, doc.base.h};
        IntersectRect(&r, &r, &full);
        if (r.right - r.left < 2 || r.bottom - r.top < 2 || EqualRect(&r, &full)) { SetMode(Mode::Draw); return; }
        doc.Push(true);
        doc.base = img::Crop(doc.base, r);
        for (auto& s : doc.shapes) s.Offset(-(float)r.left, -(float)r.top);
        mode_ = Mode::Draw;
        ia_.tool = Tool::Select;
        BaseChanged(true);
    }
    std::vector<D2D1_POINT_2F> CropHandles() const {
        D2D1_POINT_2F a = ToView((float)cropRc_.left, (float)cropRc_.top), b = ToView((float)cropRc_.right, (float)cropRc_.bottom);
        float cx = (a.x + b.x) / 2, cy = (a.y + b.y) / 2;
        return {{a.x, a.y}, {cx, a.y}, {b.x, a.y}, {b.x, cy}, {b.x, b.y}, {cx, b.y}, {a.x, b.y}, {a.x, cy}};
    }

    // ── 글자 입력 (그림 위) ──
    HWND edit_ = nullptr;
    HFONT editFont_ = nullptr;
    std::function<void(const std::wstring&)> editDone_;
    static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
        auto* self = (Editor*)ref;
        if (m == WM_KEYDOWN && w == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) { self->EndText(true); return 0; }
        if (m == WM_KEYDOWN && w == VK_ESCAPE) { self->EndText(false); return 0; }
        if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE) && !(GetKeyState(VK_SHIFT) & 0x8000)) return 0;
        if (m == WM_KILLFOCUS) { LRESULT r = DefSubclassProc(h, m, w, l); PostMessageW(self->hwnd_, WM_APP + 50, 0, 0); return r; }
        return DefSubclassProc(h, m, w, l);
    }
    void AskText(D2D1_POINT_2F ip, float fs, UINT32, std::function<void(const std::wstring&)> cb, const std::wstring& init = L"") {
        EndText(true);
        EnsureGdiFonts();
        float px = fs * zoom_;
        editFont_ = CreateFontW(-(int)std::lround(std::max(10.f, px)), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, BodyFont());
        D2D1_POINT_2F v = ToView(ip.x, ip.y);
        int w = (int)std::max(200.f, px * 14), h = (int)(std::max(10.f, px) * 1.6f) + 8;
        edit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_MULTILINE | ES_WANTRETURN, PxI(v.x) - 3,
                                PxI(v.y) - 3, w, h, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(edit_, WM_SETFONT, (WPARAM)editFont_, TRUE);
        if (!init.empty()) {
            std::wstring crlf;
            for (wchar_t ch : init) { if (ch == L'\n') crlf += L"\r\n"; else crlf += ch; }
            SetWindowTextW(edit_, crlf.c_str());
            SendMessageW(edit_, EM_SETSEL, 0, -1);
        }
        SetWindowSubclass(edit_, EditProc, 1, (DWORD_PTR)this);
        editDone_ = std::move(cb);
        SetFocus(edit_);
    }
    void EndText(bool commit) {
        if (!edit_) return;
        HWND e = edit_;
        edit_ = nullptr;
        int n = GetWindowTextLengthW(e);
        std::wstring t(n, L'\0');
        GetWindowTextW(e, t.data(), n + 1);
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

    // ── 단추 ──
    struct Btn { int id; D2D1_RECT_F r; std::wstring tip; bool disabled = false; std::wstring label; };
    std::vector<Btn> btns_;
    int hover_ = 0, press_ = 0;
    POINT BtnScreenPoint(int bid, bool top = false) {
        for (auto& b : btns_)
            if (b.id == bid) {
                POINT p{PxI(b.r.left), PxI(top ? b.r.top - 4 : b.r.bottom + 4)};
                ClientToScreen(hwnd_, &p);
                return p;
            }
        POINT p;
        GetCursorPos(&p);
        return p;
    }

    // 왼쪽 칸의 소제목·안내 글 (Build가 정하고 DrawLeft가 그림)
    std::vector<std::pair<float, std::wstring>> secs_;
    D2D1_RECT_F hintRc_{};
    std::wstring hint_;
    float leftEnd_ = 0;   // 왼쪽 칸 내용이 끝나는 높이

    void Build() {
        btns_.clear();
        secs_.clear();
        hint_.clear();
        float W = ClientW(), H = ClientH();
        // ── 위 막대: 새 캡처 · 되돌리기 (왼쪽) / 내보내기 (오른쪽) ──
        const float bs = 36;
        float y = (kBarH - bs) / 2, x = 12;
        auto fcap = Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const std::tuple<int, const wchar_t*, const wchar_t*> caps[] = {
            {ICapRegion, L"영역", L"영역 캡처 — 끌어서 고르기"}, {ICapWindow, L"창", L"창 캡처"},
            {ICapFull, L"전체", L"전체 화면 캡처"}, {ICapScroll, L"스크롤", L"스크롤 캡처"}};
        for (auto& [bid, label, tip] : caps) {
            float w = 38 + MeasureText(fcap.Get(), label) + 12;
            btns_.push_back({bid, D2D1::RectF(x, y, x + w, y + bs), tip, false, label});
            x += w + 4;
        }
        btns_.push_back({ICapMore, D2D1::RectF(x, y, x + bs, y + bs), L"다른 캡처 방식"});
        x += bs + 16;
        btns_.push_back({IUndo, D2D1::RectF(x, y, x + bs, y + bs), L"되돌리기 (Ctrl+Z)", !doc.CanUndo()});
        x += bs + 2;
        btns_.push_back({IRedo, D2D1::RectF(x, y, x + bs, y + bs), L"다시 하기 (Ctrl+Y)", !doc.CanRedo()});
        float rx = W - 12;
        const float copyW = 72;
        // 맨 오른쪽: 설정 (기본 동작·단축키·저장 폴더)
        const float setW = W < 960 ? bs : 66;   // 창이 좁으면 아이콘만
        btns_.push_back({ISettings, D2D1::RectF(rx - setW, y, rx, y + bs), L"설정 — 실행하면·캡처하면·단축키·저장 폴더"});
        rx -= setW + 10;
        std::vector<std::pair<int, std::wstring>> right = {{ICopy, L"복사 (Ctrl+C)"}, {ISaveAs, L"다른 이름으로 저장 (Ctrl+S)"},
                                                           {IHwp, L"한글 문서로 보내기 — 그림 너비 고르기 (Ctrl+H는 지난 너비로 바로)"}, {IPin, L"화면에 고정 (Ctrl+P)"},
                                                           {IMore, L"더 보기"}, {IDecor, L"꾸미기"}, {IPanel, L"글자 뽑기 (Ctrl+T)"}};
        for (auto& r : right) {
            float w = r.first == ICopy ? copyW : bs;
            btns_.push_back({r.first, D2D1::RectF(rx - w, y, rx, y + bs), r.second});
            rx -= w + 2;
            if (r.first == ICopy || r.first == IPin) rx -= 10;
        }

        // ── 왼쪽: 편집 도구 ──
        const float lx = 10, lw = kLeftW - 20;
        float avail = H - kStatusH - kBarH;
        float rowH = avail < 600 ? 28.f : 32.f, gap = avail < 600 ? 3.f : 4.f;
        float ly = kBarH + 34;
        using T = Tool;
        const std::tuple<T, const wchar_t*, const wchar_t*> tools[] = {
            {T::Select, L"고르기", L"고르기·옮기기 (V) — 글은 두 번 눌러 고치기"}, {T::Crop, L"자르기", L"자르기 (C)"},
            {T::Rect, L"네모", L"네모 (R)"}, {T::Ellipse, L"동그라미", L"동그라미 (O)"},
            {T::Arrow, L"화살표", L"화살표 (A)"}, {T::Line, L"선", L"선 (L)"},
            {T::Pen, L"펜", L"펜 (P)"}, {T::Marker, L"형광펜", L"형광펜 (H)"},
            {T::Text, L"글자", L"글자 (T)"}, {T::Number, L"번호", L"번호 (N)"},
            {T::Callout, L"말풍선", L"말풍선 (Q) — 가리킬 곳에서 놓을 곳으로 끌기"}, {T::Magnify, L"돋보기", L"돋보기 (G) — 작은 곳을 크게"},
            {T::Spotlight, L"강조", L"스포트라이트 (F) — 고른 곳만 밝게, 나머지는 어둡게"}, {T::Mosaic, L"모자이크", L"모자이크 (M)"},
            {T::Blur, L"흐림", L"흐림 (B)"}, {T::Redact, L"가리기", L"가리기 (K)"},
            {T::Ruler, L"눈금자", L"눈금자 (U)"}, {T::Eraser, L"지우개", L"지우개 (E)"}};
        const int nTools = (int)(sizeof(tools) / sizeof(tools[0]));
        // 세로 자리가 모자라면 이름 없이 세 줄로
        int favRows = mode_ == Mode::Draw ? ((int)favs_.size() + (favs_.size() < 7 ? 1 : 0) + 3) / 4 : 0;
        float need = 34 + ((nTools + 1) / 2) * (rowH + gap) + 12 + (favRows ? 24 + favRows * 36 + 4 : 0) + 94 + 62 + 38 + 44;
        compact_ = need > avail;
        int cols = compact_ ? 3 : 2;
        if (compact_) rowH = 30;
        float colW = (lw - 6 * (cols - 1)) / cols;
        int k = 0;
        for (auto& [t, label, tip] : tools) {
            float bx = lx + (k % cols) * (colW + 6), by = ly + (k / cols) * (rowH + gap);
            btns_.push_back({IToolFirst + (int)t, D2D1::RectF(bx, by, bx + colW, by + rowH), tip, false, label});
            ++k;
        }
        ly += ((k + cols - 1) / cols) * (rowH + gap) + 12;
        auto section = [&](const std::wstring& title) {
            secs_.push_back({ly, title});
            ly += 24;
        };
        auto hint = [&](const std::wstring& t, float h) {
            hint_ = t;
            hintRc_ = D2D1::RectF(lx + 4, ly, lx + lw, ly + h);
            ly += h + 6;
        };
        // 스타일 즐겨찾기 (도구·색·굵기를 한 번에)
        if (mode_ == Mode::Draw) {
            section(L"즐겨찾기");
            float cw = (lw - 18) / 4;
            int n = 0;
            for (size_t i = 0; i < favs_.size(); ++i, ++n) {
                const Fav& f = favs_[i];
                int ci = 0;
                for (int q = 0; q < 8; ++q) if (annot::kColors[q] == f.color) ci = q;
                std::wstring tip = std::wstring(kColorNames[ci]) + L" " + annot::ToolName(f.tool);
                if (TextKind(f.tool)) tip += f.font < 22 ? L" · 작은 글자" : f.font > 30 ? L" · 큰 글자" : L"";
                else tip += f.width < 3.5f ? L" · 가늘게" : f.width > 5.5f ? L" · 굵게" : L"";
                if (f.fill) tip += L" · 채우기";
                tip += L" (Alt+" + std::to_wstring(i + 1) + L") — 오른쪽 단추로 빼기";
                float bx = lx + (n % 4) * (cw + 6), by = ly + (n / 4) * 36;
                btns_.push_back({IFavFirst + (int)i, D2D1::RectF(bx, by, bx + cw, by + 30), tip});
            }
            if (favs_.size() < 7) {
                float bx = lx + (n % 4) * (cw + 6), by = ly + (n / 4) * 36;
                btns_.push_back({IFavAdd, D2D1::RectF(bx, by, bx + cw, by + 30), L"지금 도구·색·굵기를 즐겨찾기에 넣기"});
                ++n;
            }
            ly += ((n + 3) / 4) * 36 + 4;
        }
        if (mode_ == Mode::Crop) {
            section(L"자르기");
            wchar_t buf[96];
            swprintf(buf, 96, L"자를 곳을 끌어서 고르기\n%ld × %ld", cropRc_.right - cropRc_.left, cropRc_.bottom - cropRc_.top);
            hint(buf, 38);
            float hw = (lw - 6) / 2;
            btns_.push_back({ICropApply, D2D1::RectF(lx, ly, lx + hw, ly + 32), L"자르기 (Enter)"});
            btns_.push_back({ICropCancel, D2D1::RectF(lx + hw + 6, ly, lx + lw, ly + 32), L"그만두기 (Esc)"});
        } else if (mode_ == Mode::Rewrite) {
            section(L"글자 고쳐 쓰기");
            hint(ocrBusy_ ? L"글자 읽는 중…" : L"고칠 글자 줄을 누르기\n지우고 새 글로 바꿈", 38);
            btns_.push_back({IModeDone, D2D1::RectF(lx, ly, lx + lw, ly + 32), L"끝내기 (Esc)"});
        } else if (mode_ == Mode::AiErase) {
            section(L"AI 지우개");
            hint(L"지울 곳을 문지르고\n'지우기'", 38);
            float ww = (lw - 12) / 3;
            for (int i = 0; i < 3; ++i) btns_.push_back({IWidthFirst + i, D2D1::RectF(lx + i * (ww + 6), ly, lx + i * (ww + 6) + ww, ly + 30), L"붓 크기"});
            ly += 38;
            float hw = (lw - 6) / 2;
            btns_.push_back({IEraseApply, D2D1::RectF(lx, ly, lx + hw, ly + 32), L"지우기 (Enter)"});
            btns_.push_back({IModeDone, D2D1::RectF(lx + hw + 6, ly, lx + lw, ly + 32), L"그만두기 (Esc)"});
        } else if (ia_.Draws() || ia_.selected >= 0) {
            Tool kind = ia_.tool;
            bool sel = ia_.selected >= 0 && ia_.selected < (int)doc.shapes.size();
            if (sel) kind = doc.shapes[ia_.selected].kind;
            bool textish = TextKind(kind);
            bool noStyle = kind == Tool::Mosaic || kind == Tool::Blur || kind == Tool::Redact || kind == Tool::Spotlight || kind == Tool::Eraser;
            if (!noStyle) {
                section(L"색");
                // 좁으면 한 줄에 8개
                int per = compact_ ? 8 : 4;
                float sw = compact_ ? 17.f : 24.f, sgx = (lw - per * sw) / (per - 1);
                for (int i = 0; i < 8; ++i) {
                    float bx = lx + (i % per) * (sw + sgx), by = ly + (i / per) * (sw + 8);
                    btns_.push_back({IColorFirst + i, D2D1::RectF(bx, by, bx + sw, by + sw), kColorNames[i]});
                }
                ly += (8 / per) * (sw + 8) + 6;
                section(textish ? L"글자 크기" : L"굵기");
                float ww = (lw - 12) / 3;
                for (int i = 0; i < 3; ++i)
                    btns_.push_back({IWidthFirst + i, D2D1::RectF(lx + i * (ww + 6), ly, lx + i * (ww + 6) + ww, ly + 30), textish ? L"글자 크기" : L"굵기"});
                ly += 38;
            }
            if (kind == Tool::Rect || kind == Tool::Ellipse || kind == Tool::Callout) {
                btns_.push_back({IFill, D2D1::RectF(lx, ly, lx + lw, ly + 30), kind == Tool::Callout ? L"색 말풍선" : L"안쪽 채우기"});
                ly += 38;
            }
            if (sel) {
                if (kind == Tool::Callout) hint(L"끝을 끌면 가리키는 곳만 옮김\n두 번 누르면 글 고치기", 38);
                else if (kind == Tool::Magnify) hint(L"렌즈와 원래 구역을\n따로 끌어서 옮기기", 38);
                else if (kind == Tool::Text || kind == Tool::Watermark) hint(L"끌어서 옮기기 · 두 번 눌러 고치기\nDelete로 지우기", 38);
                else hint(L"고른 도형: 끌어서 옮기기\nDelete로 지우기", 38);
            } else if (kind == Tool::Callout) {
                hint(L"가리킬 곳에서 놓을 곳으로 끌기\n그냥 누르면 오른쪽 위에 놓임", 38);
            } else if (kind == Tool::Magnify) {
                hint(L"크게 볼 곳을 끌어서 고르기\n렌즈는 옆 빈 곳에 놓임", 38);
            } else if (kind == Tool::Spotlight) {
                hint(L"강조할 곳을 끌어서 고르기\n나머지는 어둡게 됨 (여러 곳 가능)", 38);
            }
        } else {
            hint(L"도구를 골라 그림 위에 그리기\n그린 것을 누르면 고를 수 있음", 38);
        }

        leftEnd_ = ly;
        for (auto& b : btns_) if (b.r.right <= kLeftW && b.r.top > kBarH) leftEnd_ = std::max(leftEnd_, b.r.bottom);

        // ── 오른쪽 캡처 목록 머리 ──
        D2D1_RECT_F lr = ListRect();
        btns_.push_back({IListLibrary, D2D1::RectF(lr.right - 12 - 64, lr.top + 11, lr.right - 12, lr.top + 39), L"보관함 열기 — 지난 캡처 모두·검색"});
        // 여러 장 골랐을 때 목록 아래 묶기 막대
        if (PickCount() >= 2) {
            float by = lr.bottom - kBulkH;
            btns_.push_back({IBulkClear, D2D1::RectF(lr.right - 12 - 28, by + 8, lr.right - 12, by + 34), L"고르기 그만 (Esc)"});
            float bw = (kListW - 24 - 18) / 4, bx = lr.left + 12, ry = by + 42;
            const std::pair<int, const wchar_t*> acts[4] = {
                {IBulkPdf, L"PDF로 묶기"}, {IBulkHwp, L"한글 문서로 보내기"}, {IBulkPpt, L"PowerPoint로 묶기 (글 상자는 고칠 수 있음)"}, {IBulkMerge, L"이어 붙이기"}};
            for (int i = 0; i < 4; ++i) btns_.push_back({acts[i].first, D2D1::RectF(bx + i * (bw + 6), ry, bx + i * (bw + 6) + bw, ry + 34), acts[i].second});
        }

        // ── 상태 줄 ──
        float sy = H - kStatusH + 3, sh = kStatusH - 6;
        float zx = W - 12;
        btns_.push_back({IZoomIn, D2D1::RectF(zx - 24, sy, zx, sy + sh), L"크게 (Ctrl++)"});
        zx -= 26;
        btns_.push_back({IZoomLabel, D2D1::RectF(zx - 56, sy, zx, sy + sh), L"원래 크기 (Ctrl+1)"});
        zx -= 58;
        btns_.push_back({IZoomOut, D2D1::RectF(zx - 24, sy, zx, sy + sh), L"작게 (Ctrl+-)"});
        zx -= 26;
        btns_.push_back({IZoomFit, D2D1::RectF(zx - 44, sy, zx, sy + sh), L"창에 맞춤 (Ctrl+0)"});
        if (!path.empty()) btns_.push_back({IStatusFile, D2D1::RectF(220, sy, std::max(240.f, zx - 60), sy + sh), L"폴더에서 보기"});
        // ── 글자 칸 ──
        if (panel_) {
            D2D1_RECT_F p = PanelRect();
            btns_.push_back({IPanelClose, D2D1::RectF(p.right - 40, p.top + 12, p.right - 12, p.top + 40), L"닫기"});
            float bw = (kPanelW - 32 - 12) / 3, by = p.top + 52;
            const std::pair<int, const wchar_t*> row1[3] = {{ICopyAll, L"전체 복사"}, {ICopyFlat, L"줄바꿈 없이"}, {ICopyTable, L"표로 복사"}};
            const std::pair<int, const wchar_t*> row2[3] = {{IPii, L"개인정보 가리기"}, {IQr, L"QR 읽기"}, {ITranslate, L"번역 덧씌우기"}};
            for (int i = 0; i < 3; ++i) btns_.push_back({row1[i].first, D2D1::RectF(p.left + 16 + i * (bw + 6), by, p.left + 16 + i * (bw + 6) + bw, by + 34), row1[i].second});
            by += 42;
            for (int i = 0; i < 3; ++i) btns_.push_back({row2[i].first, D2D1::RectF(p.left + 16 + i * (bw + 6), by, p.left + 16 + i * (bw + 6) + bw, by + 34), row2[i].second});
        }
    }
    const Btn* BtnAt(float x, float y) const {
        for (auto& b : btns_) if (x >= b.r.left && x < b.r.right && y >= b.r.top && y < b.r.bottom) return &b;
        return nullptr;
    }

    void Click(int bid) {
        if (bid >= IToolFirst && bid < IUndo) { SetTool((Tool)(bid - IToolFirst)); return; }
        if (bid >= IFavFirst && bid < IFavAdd) { ApplyFav(bid - IFavFirst); return; }
        if (bid == IFavAdd) { AddFav(); return; }
        if (bid >= IColorFirst && bid < IWidthFirst) { ia_.color = annot::kColors[bid - IColorFirst]; ApplyStyleToSelected(); Invalidate(); return; }
        if (bid >= IWidthFirst && bid < IFill) {
            int i = bid - IWidthFirst;
            if (mode_ == Mode::AiErase) eraseR_ = 8.f + i * 10.f;
            else if (Textish()) ia_.fontSize = kFonts[i];
            else ia_.width = kWidths[i];
            ApplyStyleToSelected();
            Invalidate();
            return;
        }
        switch (bid) {
        case ICapRegion: StartCapture(CmdRegion); break;
        case ICapWindow: StartCapture(CmdWindow); break;
        case ICapFull: StartCapture(CmdFull); break;
        case ICapScroll: StartCapture(CmdScroll); break;
        case ICapMore: CaptureMenu(); break;
        case IListLibrary: if (g_capture) g_capture(CmdLibrary); break;
        case IFill: {
            fill_ = !fill_;
            int si = ia_.selected;
            if (si >= 0 && si < (int)doc.shapes.size()) {
                Tool k = doc.shapes[si].kind;
                if (k == Tool::Rect || k == Tool::Ellipse || k == Tool::Callout) { doc.Push(); doc.shapes[si].fill = fill_; OnDocChanged(); }
            }
            Invalidate();
            break;
        }
        case IBulkPdf: Bulk(BPdf); break;
        case IBulkHwp: Bulk(BHwp); break;
        case IBulkPpt: Bulk(BPpt); break;
        case IBulkMerge: Bulk(BMerge); break;
        case IBulkClear: ClearPicks(); break;
        case IUndo: if (doc.Undo()) AfterHistory(); break;
        case IRedo: if (doc.Redo()) AfterHistory(); break;
        case IPanel: TogglePanel(!panel_); break;
        case IDecor: Decorate(); break;
        case IMore: MoreMenu(); break;
        case ISettings: settingswnd::Show(settingswnd::PageBasic); break;
        case IPin: Pin(); break;
        case IHwp: HwpMenu(); break;
        case ICopy: Copy(); break;
        case ISaveAs: SaveAs(); break;
        case ICropApply: ApplyCrop(); break;
        case ICropCancel: SetMode(Mode::Draw); break;
        case IModeDone: SetMode(Mode::Draw); break;
        case IEraseApply: ApplyErase(); break;
        case IZoomIn: ZoomAt(zoom_ * 1.25f, (Canvas().left + Canvas().right) / 2, (Canvas().top + Canvas().bottom) / 2); break;
        case IZoomOut: ZoomAt(zoom_ / 1.25f, (Canvas().left + Canvas().right) / 2, (Canvas().top + Canvas().bottom) / 2); break;
        case IZoomFit: Fit(); break;
        case IZoomLabel: zoom_ = 1.f; panX_ = panY_ = 0; fitMode_ = false; Invalidate(); break;
        case IStatusFile: ShowInFolder(); break;
        case IPanelClose: TogglePanel(false); break;
        case ICopyAll: CopyText(true); break;
        case ICopyFlat: CopyText(false); break;
        case ICopyTable: CopyTable(); break;
        case IPii: HidePii(); break;
        case IQr: ReadQr(); break;
        case ITranslate: Translate(); break;
        }
    }
    bool fill_ = false;
    bool compact_ = false;                 // 세로 자리가 모자라 도구를 이름 없이 세 줄로
    std::vector<Fav> favs_ = LoadFavs();
    // 글자 크기를 고르는 중인지 (고른 도형이 있으면 그 도형 기준)
    bool Textish() const {
        if (ia_.selected >= 0 && ia_.selected < (int)doc.shapes.size()) return TextKind(doc.shapes[ia_.selected].kind);
        return TextKind(ia_.tool);
    }
    void ApplyStyleToSelected() {
        int s = ia_.selected;
        if (s < 0 || s >= (int)doc.shapes.size()) return;
        doc.Push();
        auto& sh = doc.shapes[s];
        if (!sh.IsEffect() && !sh.IsSpot()) sh.color = ia_.color;
        if (TextKind(sh.kind)) sh.fontSize = ia_.fontSize;
        else sh.width = ia_.width;
        OnDocChanged();
    }
    // ── 스타일 즐겨찾기 ──
    void ApplyFav(int i) {
        if (i < 0 || i >= (int)favs_.size()) return;
        const Fav f = favs_[i];
        SetTool(f.tool);
        ia_.color = f.color;
        ia_.width = f.width;
        ia_.fontSize = f.font;
        fill_ = f.fill;
        Invalidate();
    }
    void AddFav() {
        Tool t = ia_.tool;
        if (mode_ != Mode::Draw || !ia_.Draws() || t == Tool::Eraser || t == Tool::Watermark) {
            toast::Notice(L"2139", L"그리기 도구(네모·화살표·말풍선 등)를 먼저 고르고 '+'를 누르기", 5);
            return;
        }
        Fav f;
        f.tool = t;
        f.color = ia_.color;
        f.width = ia_.width;
        f.font = ia_.fontSize;
        f.fill = fill_ && (t == Tool::Rect || t == Tool::Ellipse || t == Tool::Callout);
        for (auto& g : favs_)
            if (g.tool == f.tool && g.color == f.color && std::fabs(g.width - f.width) < 0.1f && std::fabs(g.font - f.font) < 0.1f && g.fill == f.fill) {
                toast::Notice(L"2B50", L"이미 즐겨찾기에 있음");
                return;
            }
        if (favs_.size() >= 7) { toast::Notice(L"2139", L"즐겨찾기는 7개까지 — 오른쪽 단추로 하나를 빼고 넣기", 5); return; }
        favs_.push_back(f);
        SaveFavs(favs_);
        toast::Notice(L"2B50", L"즐겨찾기에 넣음 — Alt+" + std::to_wstring(favs_.size()) + L"로 바로 고를 수 있음");
        Invalidate();
    }
    void FavMenu(int i) {
        if (i < 0 || i >= (int)favs_.size()) return;
        std::vector<ui::MenuItem> m;
        ui::MenuItem x;
        x.id = FRemove; x.emoji = L"1F5D1"; x.text = L"즐겨찾기에서 빼기";
        m.push_back(x);
        POINT p;
        GetCursorPos(&p);
        if (ui::PopupMenu(hwnd_, p, m) == FRemove && i < (int)favs_.size()) {
            favs_.erase(favs_.begin() + i);
            SaveFavs(favs_);
            Invalidate();
        }
    }
    void AfterHistory() {
        ++baseRev_;
        tiles_.Reset();
        painter_.Reset();
        ia_.selected = -1;
        OnDocChanged();
    }

    // ── 그리기 ──
    img::TiledBitmap tiles_;
    Com<ID2D1BitmapBrush> checker_;
    annot::Painter painter_;
    annot::Interaction ia_;
    int hoverLine_ = -1;
    D2D1_POINT_2F mouseImg_{};

    void OnDeviceLost() override {
        tiles_.Reset();
        checker_.Reset();
        painter_.Reset();
        for (auto& it : items_) it->bmp.Reset();
    }

    void EnsureChecker(ID2D1DeviceContext* dc) {
        if (checker_) return;
        img::Image c(16, 16, 0xFFFFFFFF);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                if ((x < 8) != (y < 8)) c.at(x, y) = 0xFFE5E8EB;
        auto b = img::ToD2D(dc, c);
        if (b) dc->CreateBitmapBrush(b.Get(), D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP), checker_.Put());
    }

    void OnPaint(ID2D1DeviceContext* dc) override {
        const auto& c = C();
        Build();
        float W = ClientW(), H = ClientH();
        D2D1_RECT_F cv = Canvas();
        Fill(cv, IsDark() ? 0x141418 : 0xE9ECEF);
        if (!doc.base.empty()) {
            if (tiles_.empty()) tiles_.Build(dc, doc.base);
            D2D1_POINT_2F o = Origin();
            float k = K();
            D2D1_RECT_F ir = D2D1::RectF(o.x, o.y, o.x + doc.base.w * k, o.y + doc.base.h * k);
            dc->PushAxisAlignedClip(cv, D2D1_ANTIALIAS_MODE_ALIASED);
            // 그림자와 투명 바탕
            FillRound(D2D1::RectF(ir.left - 1, ir.top + 1, ir.right + 1, ir.bottom + 3), 2, 0x000000, 0.12f);
            EnsureChecker(dc);
            if (checker_) dc->FillRectangle(ir, checker_.Get());
            tiles_.Draw(dc, ir, nullptr, 1.f, zoom_ >= 2.f ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            D2D1_MATRIX_3X2_F old;
            dc->GetTransform(&old);
            dc->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation(o.x, o.y) * old);
            dc->PushAxisAlignedClip(D2D1::RectF(0, 0, (float)doc.base.w, (float)doc.base.h), D2D1_ANTIALIAS_MODE_ALIASED);
            painter_.Draw(dc, doc, ia_.Preview(), ia_.selected, k);
            dc->PopAxisAlignedClip();
            dc->SetTransform(old);
            // 글자 고쳐 쓰기: 줄 표시
            if (mode_ == Mode::Rewrite && ocrRev_ == baseRev_) {
                for (int i = 0; i < (int)ocr_.lines.size(); ++i) {
                    const RECT& r = ocr_.lines[i].rc;
                    D2D1_POINT_2F a = ToView((float)r.left - 2, (float)r.top - 2), b = ToView((float)r.right + 2, (float)r.bottom + 2);
                    D2D1_RECT_F vr = D2D1::RectF(a.x, a.y, b.x, b.y);
                    if (i == hoverLine_) Fill(vr, 0x3182F6, 0.18f);
                    StrokeRound(vr, 3, 0x3182F6, i == hoverLine_ ? 2.f : 1.f, i == hoverLine_ ? 1.f : 0.55f);
                }
            }
            // AI 지우개 붓 자국
            if (mode_ == Mode::AiErase) {
                for (auto& d : eraseDots_) {
                    D2D1_POINT_2F v = ToView(d.first.x, d.first.y);
                    float rr = d.second * k;
                    dc_->FillEllipse(D2D1::Ellipse(v, rr, rr), Brush(0xF04452, 0.38f));
                }
                if (mouseIn_) {
                    D2D1_POINT_2F v = ToView(mouseImg_.x, mouseImg_.y);
                    dc_->DrawEllipse(D2D1::Ellipse(v, eraseR_ * k, eraseR_ * k), Brush(0xF04452, 0.9f), 1.5f);
                }
            }
            // 자르기
            if (mode_ == Mode::Crop) {
                D2D1_POINT_2F a = ToView((float)cropRc_.left, (float)cropRc_.top), b = ToView((float)cropRc_.right, (float)cropRc_.bottom);
                D2D1_RECT_F cr = D2D1::RectF(a.x, a.y, b.x, b.y);
                Fill(D2D1::RectF(ir.left, ir.top, ir.right, cr.top), 0x000000, 0.5f);
                Fill(D2D1::RectF(ir.left, cr.bottom, ir.right, ir.bottom), 0x000000, 0.5f);
                Fill(D2D1::RectF(ir.left, cr.top, cr.left, cr.bottom), 0x000000, 0.5f);
                Fill(D2D1::RectF(cr.right, cr.top, ir.right, cr.bottom), 0x000000, 0.5f);
                Stroke(cr, 0xFFFFFF, 1.5f);
                for (int i = 1; i < 3; ++i) {
                    LineV(cr.left + (cr.right - cr.left) * i / 3, cr.top, cr.bottom, 0xFFFFFF, 0.6f);
                    LineH(cr.left, cr.right, cr.top + (cr.bottom - cr.top) * i / 3, 0xFFFFFF, 0.6f);
                }
                for (auto& p : CropHandles()) {
                    D2D1_RECT_F hr = D2D1::RectF(p.x - 5, p.y - 5, p.x + 5, p.y + 5);
                    Fill(hr, 0xFFFFFF);
                    Stroke(hr, 0x3182F6, 1.5f);
                }
            }
            dc->PopAxisAlignedClip();
        }
        // 위 막대
        Fill(D2D1::RectF(0, 0, W, kBarH), c.bg);
        LineH(0, W, kBarH - 0.5f, c.line);
        for (auto& b : btns_) {
            if (b.r.top >= kBarH) continue;
            DrawTopButton(b);
        }
        {   // 새 캡처 무리와 되돌리기 사이 구분선
            float sx = 0;
            for (auto& b : btns_) if (b.id == ICapMore) sx = b.r.right + 8;
            if (sx > 0) LineV(sx, 14, kBarH - 14, c.line);
        }
        DrawLeft();
        DrawList(dc);
        // 글자 칸
        if (panel_) DrawPanel();
        // 상태 줄
        D2D1_RECT_F st = D2D1::RectF(0, H - kStatusH, W, H);
        Fill(st, c.bg);
        LineH(0, W, st.top + 0.5f, c.line);
        auto fs = Format(12.f);
        wchar_t info[96];
        swprintf(info, 96, L"%d × %d", doc.base.w, doc.base.h);
        Text(info, fs.Get(), D2D1::RectF(14, st.top, 210, st.bottom), c.text2);
        std::wstring sv = status_.empty() ? (path.empty() ? L"아직 저장하지 않음" : L"저장됨") : status_;
        if (!path.empty()) sv += L"  ·  " + util::FileName(path);
        if (ocrBusy_) sv = L"글자 읽는 중…  ·  " + sv;
        for (auto& b : btns_) {
            if (b.r.top < st.top) continue;
            bool h = hover_ == b.id;
            if (b.id == IStatusFile) {
                Text(sv, fs.Get(), b.r, h ? c.accent : c.text2);
                continue;
            }
            if (h) FillRound(b.r, 6, c.hover);
            if (b.id == IZoomIn || b.id == IZoomOut) {
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
                LineH(cx - 5, cx + 5, cy, c.text2, 1.4f);
                if (b.id == IZoomIn) LineV(cx, cy - 5, cy + 5, c.text2, 1.4f);
            } else if (b.id == IZoomLabel) {
                wchar_t z[16];
                swprintf(z, 16, L"%d%%", (int)std::lround(zoom_ * 100));
                Text(z, fs.Get(), b.r, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (b.id == IZoomFit) {
                Text(L"맞춤", fs.Get(), b.r, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
        if (path.empty()) Text(sv, fs.Get(), D2D1::RectF(220, st.top, W - 220, st.bottom), c.text2);
        // 말풍선
        DrawTip();
    }

    ID2D1SolidColorBrush* Brush(UINT32 col, float a) {
        if (!br_ || brDc_ != dc_) { br_.Reset(); dc_->CreateSolidColorBrush(Col(col, a), br_.Put()); brDc_ = dc_; }
        br_->SetColor(Col(col, a));
        return br_.Get();
    }
    Com<ID2D1SolidColorBrush> br_;
    ID2D1DeviceContext* brDc_ = nullptr;

    void DrawTopButton(const Btn& b) {
        const auto& c = C();
        bool h = hover_ == b.id;
        bool isTool = b.id >= IToolFirst && b.id < IUndo;
        Tool t = (Tool)(b.id - IToolFirst);
        bool on = isTool && ((mode_ == Mode::Crop && t == Tool::Crop) || (mode_ == Mode::Draw && ia_.tool == t));
        if (b.id == IPanel) on = panel_;
        if (b.id == ISettings) {
            FillRound(b.r, 9, h ? c.hoverStrong : c.bgSub);
            StrokeRound(b.r, 9, c.line, 1.f);
            float cy = (b.r.top + b.r.bottom) / 2;
            float cx0 = (b.r.left + b.r.right) / 2;
            if (b.r.right - b.r.left < 50) { Emoji(L"2699", D2D1::RectF(cx0 - 10, cy - 10, cx0 + 10, cy + 10)); return; }
            Emoji(L"2699", D2D1::RectF(b.r.left + 9, cy - 9, b.r.left + 27, cy + 9));
            auto f = Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(L"설정", f.Get(), D2D1::RectF(b.r.left + 31, b.r.top, b.r.right - 4, b.r.bottom), c.text);
            return;
        }
        if (b.id == ICopy) {
            FillRound(b.r, 9, h ? c.accentHover : c.accent);
            auto f = Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(L"복사", f.Get(), b.r, c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
            return;
        }
        if (b.id >= ICapRegion && b.id <= ICapScroll) {
            // 새 캡처: 아이콘 + 이름 (영역은 눈에 띄게)
            bool main = b.id == ICapRegion;
            FillRound(b.r, 9, main ? (h ? c.hoverStrong : c.accentSoft) : (h ? c.hover : c.bgSub));
            float cy = (b.r.top + b.r.bottom) / 2;
            const wchar_t* e = b.id == ICapRegion ? L"1F4F7" : b.id == ICapWindow ? L"1FA9F" : b.id == ICapFull ? L"1F5A5" : L"1F4DC";
            Emoji(e, D2D1::RectF(b.r.left + 10, cy - 9, b.r.left + 28, cy + 9));
            auto f = Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(b.label, f.Get(), D2D1::RectF(b.r.left + 34, b.r.top, b.r.right - 6, b.r.bottom), main ? c.accent : c.text);
            return;
        }
        if (b.id == ICapMore) {
            if (h) FillRound(b.r, 9, c.hover);
            Chevron((b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2, 5, 1, c.text2);
            return;
        }
        if (on) FillRound(b.r, 9, c.accentSoft);
        else if (h && !b.disabled) FillRound(b.r, 9, c.hover);
        UINT32 col = on ? c.accent : c.text;
        float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
        D2D1_RECT_F ir = D2D1::RectF(cx - 10, cy - 10, cx + 10, cy + 10);
        if (isTool) {
            if (!annot::DrawToolIcon(dc_, Brush(col, 1), t, b.r, col, 1.f)) {
                const wchar_t* e = t == Tool::Pen ? L"270F" : t == Tool::Marker ? L"1F58D" : t == Tool::Ruler ? L"1F4CF" : L"1F9F9";
                Emoji(e, ir);
            }
            return;
        }
        float a = b.disabled ? 0.3f : 1.f;
        switch (b.id) {
        case IUndo: Emoji(L"21A9", ir, a); break;
        case IRedo: Emoji(L"21AA", ir, a); break;
        case IPanel: Emoji(L"1F50D", ir); break;
        case IDecor: Emoji(L"2728", ir); break;
        case IMore:
            for (int i = -1; i <= 1; ++i) dc_->FillEllipse(D2D1::Ellipse({cx + i * 6.f, cy}, 1.8f, 1.8f), Brush(c.text, 1));
            break;
        case IPin: Emoji(L"1F4CC", ir); break;
        case IHwp: Emoji(L"1F4C4", ir); break;
        case ISaveAs: Emoji(L"1F4BE", ir); break;
        }
    }

    void DrawLeft() {
        const auto& c = C();
        float H = ClientH();
        D2D1_RECT_F p = D2D1::RectF(0, kBarH, kLeftW, H - kStatusH);
        Fill(p, c.bg);
        LineV(kLeftW - 0.5f, p.top, p.bottom, c.line);
        auto fh = Format(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        Text(L"편집 도구", fh.Get(), D2D1::RectF(14, kBarH + 8, kLeftW - 10, kBarH + 30), c.text3);
        for (auto& sec : secs_) Text(sec.second, fh.Get(), D2D1::RectF(14, sec.first, kLeftW - 10, sec.first + 20), c.text3);
        if (!hint_.empty() && hintRc_.bottom <= H - kStatusH - 2) {   // 자리가 모자라면 안내 글은 뺌
            auto fw = WrapFormat(12.f);
            TextTop(hint_, fw.Get(), hintRc_, c.text2);
        }
        auto fl = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto f = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        bool textish = Textish();
        for (auto& b : btns_) {
            if (b.r.right > kLeftW || b.r.top < kBarH || b.r.top >= H - kStatusH) continue;
            bool h = hover_ == b.id;
            if (b.id >= IToolFirst && b.id < IUndo) {
                Tool t = (Tool)(b.id - IToolFirst);
                bool on = (mode_ == Mode::Crop && t == Tool::Crop) || (mode_ == Mode::Draw && ia_.tool == t);
                if (on) FillRound(b.r, 8, c.accentSoft);
                else if (h) FillRound(b.r, 8, c.hover);
                UINT32 col = on ? c.accent : c.text;
                float sz = b.r.bottom - b.r.top;
                // 자리가 좁으면 아이콘만 (이름은 말풍선 도움말)
                D2D1_RECT_F ir = compact_ ? b.r : D2D1::RectF(b.r.left + 3, b.r.top, b.r.left + 29, b.r.bottom);
                if (!annot::DrawToolIcon(dc_, Brush(col, 1), t, ir, col, std::min(1.f, sz / 34.f))) {
                    const wchar_t* e = t == Tool::Pen ? L"270F" : t == Tool::Marker ? L"1F58D" : t == Tool::Ruler ? L"1F4CF" : L"1F9F9";
                    float cx = (ir.left + ir.right) / 2, cy = (ir.top + ir.bottom) / 2;
                    Emoji(e, D2D1::RectF(cx - 8, cy - 8, cx + 8, cy + 8));
                }
                if (!compact_) Text(b.label, fl.Get(), D2D1::RectF(ir.right + 3, b.r.top, b.r.right - 2, b.r.bottom), col);
                continue;
            }
            if (b.id >= IFavFirst && b.id < IFavAdd) {
                int fi = b.id - IFavFirst;
                if (fi >= (int)favs_.size()) continue;
                const Fav& f = favs_[fi];
                bool on = mode_ == Mode::Draw && ia_.tool == f.tool && ia_.color == f.color &&
                          (TextKind(f.tool) ? std::fabs(ia_.fontSize - f.font) < 0.1f : std::fabs(ia_.width - f.width) < 0.1f);
                FillRound(b.r, 8, on ? c.accentSoft : (h ? c.hover : c.bgSub));
                if (on) StrokeRound(b.r, 8, c.accent, 1.5f);
                UINT32 col = f.color == 0xFFFFFF ? c.text3 : f.color;
                float u = TextKind(f.tool) ? 0.8f + (f.font - 18.f) / 80.f : 0.75f + (f.width - 2.5f) / 18.f;
                if (!annot::DrawToolIcon(dc_, Brush(col, 1), f.tool, b.r, col, std::clamp(u, 0.7f, 1.f))) {
                    const wchar_t* e = f.tool == Tool::Pen ? L"270F" : f.tool == Tool::Marker ? L"1F58D" : L"1F4CF";
                    float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
                    Emoji(e, D2D1::RectF(cx - 8, cy - 8, cx + 8, cy + 8));
                    dc_->FillEllipse(D2D1::Ellipse({b.r.right - 7, b.r.bottom - 7}, 3.5f, 3.5f), Brush(col, 1));
                }
                if (f.fill) dc_->FillEllipse(D2D1::Ellipse({b.r.right - 7, b.r.top + 7}, 3, 3), Brush(col, 0.6f));
                continue;
            }
            if (b.id == IFavAdd) {
                FillRound(b.r, 8, h ? c.hover : c.bgSub);
                StrokeRound(b.r, 8, c.line, 1.f);
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
                LineH(cx - 5, cx + 5, cy, c.text2, 1.5f);
                LineV(cx, cy - 5, cy + 5, c.text2, 1.5f);
                continue;
            }
            if (b.id >= IColorFirst && b.id < IWidthFirst) {
                UINT32 col = annot::kColors[b.id - IColorFirst];
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2, r = (b.r.right - b.r.left) / 2;
                dc_->FillEllipse(D2D1::Ellipse({cx, cy}, r, r), Brush(col, 1));
                if (col == 0xFFFFFF) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r, r), Brush(0xC9CED4, 1), 1.f);
                if (col == ia_.color) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r + 3, r + 3), Brush(c.accent, 1), 2.f);
                else if (h) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r + 3, r + 3), Brush(c.text3, 1), 1.f);
                continue;
            }
            if (b.id >= IWidthFirst && b.id < IFill) {
                int i = b.id - IWidthFirst;
                bool sel = mode_ == Mode::AiErase ? std::fabs(eraseR_ - (8.f + i * 10.f)) < 0.5f
                                                  : textish ? std::fabs(ia_.fontSize - kFonts[i]) < 0.5f : std::fabs(ia_.width - kWidths[i]) < 0.1f;
                FillRound(b.r, 7, sel ? c.accentSoft : (h ? c.hover : c.bgSub));
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2;
                if (textish && mode_ == Mode::Draw) {
                    auto tf = Format(10.f + i * 4, DWRITE_FONT_WEIGHT_BOLD);
                    Text(L"가", tf.Get(), b.r, sel ? c.accent : c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    float d = 2.f + i * 2.5f;
                    dc_->FillEllipse(D2D1::Ellipse({cx, cy}, d, d), Brush(sel ? c.accent : c.text, 1));
                }
                continue;
            }
            if (b.id == IFill) {
                FillRound(b.r, 8, fill_ ? c.accentSoft : (h ? c.hover : c.bgSub));
                Text(fill_ ? b.tip + L" 켬" : b.tip, f.Get(), b.r, fill_ ? c.accent : c.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
                continue;
            }
            bool primary = b.id == ICropApply || b.id == IEraseApply;
            FillRound(b.r, 9, primary ? (h ? c.accentHover : c.accent) : (h ? c.hoverStrong : c.hover));
            const wchar_t* label = b.id == ICropApply ? L"자르기" : b.id == IEraseApply ? L"지우기" : b.id == ICropCancel ? L"그만두기" : L"끝내기";
            if (b.id == IModeDone && mode_ == Mode::AiErase) label = L"그만두기";
            Text(label, f.Get(), b.r, primary ? c.onAccent : c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        // 아래쪽 도움말 (자리가 남을 때만)
        if (leftEnd_ < H - kStatusH - 30) {
            auto fs = Format(11.f);
            Text(L"PgUp·PgDn: 목록의 위·아래 그림", fs.Get(), D2D1::RectF(14, H - kStatusH - 26, kLeftW - 8, H - kStatusH - 6), c.text3);
        }
    }

    void DrawPanel() {
        const auto& c = C();
        D2D1_RECT_F p = PanelRect();
        Fill(p, c.bg);
        LineV(p.left + 0.5f, p.top, p.bottom, c.line);
        auto ft = Format(16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
        Text(L"글자 뽑기", ft.Get(), D2D1::RectF(p.left + 16, p.top + 10, p.right - 48, p.top + 42), c.text);
        auto fb = Format(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        for (auto& b : btns_) {
            if (b.r.left < p.left || b.r.top < p.top || b.r.top >= p.bottom) continue;
            bool h = hover_ == b.id;
            if (b.id == IPanelClose) {
                if (h) FillRound(b.r, 6, c.hover);
                Cross((b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2, 10, c.text2, 1.5f);
                continue;
            }
            FillRound(b.r, 8, h ? c.hoverStrong : c.hover);
            Text(b.tip, fb.Get(), b.r, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        D2D1_RECT_F tr = PanelTextRect();
        FillRound(tr, 10, c.bgSub);
        StrokeRound(tr, 10, c.line, 1);
        auto fs = Format(12.f);
        std::wstring msg;
        if (ocrBusy_) msg = L"글자 읽는 중…";
        else if (ocrRev_ == baseRev_ && ocr_.words.empty()) msg = L"글자를 찾지 못함";
        else if (ocrRev_ == baseRev_) msg = std::to_wstring(ocr_.lines.size()) + L"줄 · 엔진 " + (ocr_.lang.empty() ? L"윈도" : ocr_.lang);
        if (!ocr::KoreanAvailable() && !ocrBusy_) msg += msg.empty() ? L"한국어 인식 엔진 없음" : L" · 한국어 엔진 없음";
        Text(msg, fs.Get(), D2D1::RectF(p.left + 16, tr.top - 26, p.right - 16, tr.top - 4), c.text3);
    }

    void DrawTip() {
        if (!hover_ || hoverTick_ == 0 || GetTickCount() - hoverTick_ < 450) return;
        const Btn* b = nullptr;
        for (auto& x : btns_) if (x.id == hover_) b = &x;
        if (!b || b->tip.empty() || b->id == IStatusFile) return;
        if (panel_) {
            D2D1_RECT_F pr = PanelRect();
            if (b->r.left >= pr.left && b->r.right <= pr.right && b->r.top > kBarH) return;
        }
        if (b->id >= IColorFirst && b->id < IWidthFirst) return;
        auto f = Format(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float w = MeasureText(f.Get(), b->tip) + 20, h = 26;
        float x = std::clamp((b->r.left + b->r.right) / 2 - w / 2, 4.f, ClientW() - w - 4);
        float y = b->r.top >= ClientH() - kStatusH ? b->r.top - h - 6 : b->r.bottom + 6;
        D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
        FillRound(r, 7, 0x191F28, 0.92f);
        Text(b->tip, f.Get(), r, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    DWORD hoverTick_ = 0;
    bool mouseIn_ = false;

    // ── 입력 ──
    bool panning_ = false, spaceDown_ = false, erasing_ = false;
    POINT panFrom_{};
    float panX0_ = 0, panY0_ = 0;

    bool InCanvas(float x, float y) const {
        D2D1_RECT_F c = Canvas();
        return x >= c.left && x < c.right && y >= c.top && y < c.bottom;
    }

    void OnDown(float x, float y, WPARAM keys) {
        if (edit_) { EndText(true); return; }
        if (const Btn* b = BtnAt(x, y)) { if (!b->disabled) press_ = b->id; return; }
        if (InList(x, y)) {
            int i = ListAt(x, y);
            if (i >= 0) {
                listPress_ = i;
                GetCursorPos(&listPressPt_);
                SetCapture(hwnd_);
            }
            return;
        }
        if (!InCanvas(x, y)) return;
        SetFocus(hwnd_);
        if (spaceDown_) { StartPan(); return; }
        D2D1_POINT_2F ip = ToImg(x, y);
        SetCapture(hwnd_);
        if (mode_ == Mode::Crop) {
            D2D1_POINT_2F a = ToView((float)cropRc_.left, (float)cropRc_.top), b = ToView((float)cropRc_.right, (float)cropRc_.bottom);
            auto hs = CropHandles();
            for (int i = 0; i < 8; ++i)
                if (std::fabs(hs[i].x - x) <= 7 && std::fabs(hs[i].y - y) <= 7) { cropDrag_ = 10 + i; cropAnchor_ = cropRc_; return; }
            if (x > a.x && x < b.x && y > a.y && y < b.y) { cropDrag_ = 2; cropFrom_ = ip; cropAnchor_ = cropRc_; return; }
            cropDrag_ = 1;
            cropFrom_ = ip;
            cropRc_ = {(LONG)ip.x, (LONG)ip.y, (LONG)ip.x, (LONG)ip.y};
            return;
        }
        if (mode_ == Mode::Rewrite) {
            int l = LineAt(ip);
            ReleaseCapture();
            if (l >= 0) Rewrite(l);
            return;
        }
        if (mode_ == Mode::AiErase) {
            erasing_ = true;
            eraseDots_.push_back({ip, eraseR_});
            Invalidate();
            return;
        }
        ia_.fill = fill_;
        ia_.Down(ip, (keys & MK_SHIFT) != 0);
        Invalidate();
    }

    void StartPan() {
        panning_ = true;
        GetCursorPos(&panFrom_);
        panX0_ = panX_;
        panY0_ = panY_;
        SetCapture(hwnd_);
    }

    void OnMove(float x, float y, WPARAM keys) {
        if (!mouseIn_) {
            mouseIn_ = true;
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&t);
        }
        if (panning_) {
            POINT p;
            GetCursorPos(&p);
            panX_ = panX0_ + (p.x - panFrom_.x) / scale_;
            panY_ = panY0_ + (p.y - panFrom_.y) / scale_;
            Invalidate();
            return;
        }
        D2D1_POINT_2F ip = ToImg(x, y);
        mouseImg_ = ip;
        const Btn* b = BtnAt(x, y);
        int h = b && !b->disabled ? b->id : 0;
        if (h != hover_) {
            hover_ = h;
            hoverTick_ = GetTickCount();
            if (h) SetTimer(hwnd_, 3, 500, nullptr);
            Invalidate();
        }
        int lh = h ? -1 : ListAt(x, y);
        if (lh != listHover_) { listHover_ = lh; Invalidate(); }
        // 목록의 그림을 끌어 다른 프로그램에 놓기
        if (listPress_ >= 0) {
            POINT p;
            GetCursorPos(&p);
            if (std::abs(p.x - listPressPt_.x) + std::abs(p.y - listPressPt_.y) > PxI(8) && (keys & MK_LBUTTON)) {
                int i = listPress_;
                listPress_ = -1;
                ReleaseCapture();
                if (i < (int)items_.size()) {
                    if (i == cur_ && dirty_) SaveNow();
                    std::wstring fp = items_[i]->path;
                    if (!fp.empty() && GetFileAttributesW(fp.c_str()) != INVALID_FILE_ATTRIBUTES) DragFile(hwnd_, fp);
                }
            }
            return;
        }
        if (mode_ == Mode::Crop && cropDrag_) {
            auto clampx = [&](float v) { return (LONG)std::clamp((int)std::lround(v), 0, doc.base.w); };
            auto clampy = [&](float v) { return (LONG)std::clamp((int)std::lround(v), 0, doc.base.h); };
            if (cropDrag_ == 1) {
                cropRc_ = {clampx(std::min(cropFrom_.x, ip.x)), clampy(std::min(cropFrom_.y, ip.y)), clampx(std::max(cropFrom_.x, ip.x)),
                           clampy(std::max(cropFrom_.y, ip.y))};
            } else if (cropDrag_ == 2) {
                RECT r = cropAnchor_;
                int dx = (int)std::lround(ip.x - cropFrom_.x), dy = (int)std::lround(ip.y - cropFrom_.y);
                dx = std::clamp(dx, -(int)r.left, doc.base.w - (int)r.right);
                dy = std::clamp(dy, -(int)r.top, doc.base.h - (int)r.bottom);
                OffsetRect(&r, dx, dy);
                cropRc_ = r;
            } else {
                RECT r = cropAnchor_;
                int hnd = cropDrag_ - 10;
                if (hnd == 0 || hnd == 6 || hnd == 7) r.left = clampx(ip.x);
                if (hnd == 2 || hnd == 3 || hnd == 4) r.right = clampx(ip.x);
                if (hnd == 0 || hnd == 1 || hnd == 2) r.top = clampy(ip.y);
                if (hnd == 4 || hnd == 5 || hnd == 6) r.bottom = clampy(ip.y);
                cropRc_ = {std::min(r.left, r.right), std::min(r.top, r.bottom), std::max(r.left, r.right), std::max(r.top, r.bottom)};
            }
            Invalidate();
            return;
        }
        if (mode_ == Mode::Rewrite) {
            int l = LineAt(ip);
            if (l != hoverLine_) { hoverLine_ = l; Invalidate(); }
            return;
        }
        if (mode_ == Mode::AiErase) {
            if (erasing_) {
                auto& last = eraseDots_.back().first;
                float dx = ip.x - last.x, dy = ip.y - last.y;
                if (dx * dx + dy * dy >= eraseR_ * eraseR_ * 0.15f) eraseDots_.push_back({ip, eraseR_});
            }
            Invalidate();
            return;
        }
        if (ia_.Busy()) ia_.Move(ip, (keys & MK_SHIFT) != 0);
    }

    void OnUp(float x, float y, WPARAM keys) {
        if (panning_) { panning_ = false; ReleaseCapture(); return; }
        if (listPress_ >= 0) {
            int i = listPress_;
            listPress_ = -1;
            ReleaseCapture();
            if (ListAt(x, y) == i) ListClick(i, (GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return;
        }
        if (press_) {
            int p = press_;
            press_ = 0;
            const Btn* b = BtnAt(x, y);
            if (b && b->id == p) Click(p);
            return;
        }
        ReleaseCapture();
        if (mode_ == Mode::Crop) { cropDrag_ = 0; Invalidate(); return; }
        if (mode_ == Mode::AiErase) { erasing_ = false; return; }
        if (ia_.Busy()) {
            ia_.Up(ToImg(x, y), (keys & MK_SHIFT) != 0);
            ScheduleSave();
        }
    }

    void UpdateCursor() {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(hwnd_, &p);
        float x = p.x / scale_, y = p.y / scale_;
        LPCWSTR c = IDC_ARROW;
        if (BtnAt(x, y) || ListAt(x, y) >= 0) c = IDC_HAND;
        else if (InCanvas(x, y)) {
            if (spaceDown_ || panning_) c = IDC_SIZEALL;
            else if (mode_ == Mode::Crop) c = IDC_CROSS;
            else if (mode_ == Mode::Rewrite) c = LineAt(ToImg(x, y)) >= 0 ? IDC_HAND : IDC_ARROW;
            else if (mode_ == Mode::AiErase) c = IDC_CROSS;
            else if (ia_.tool == Tool::Text) c = IDC_IBEAM;
            else if (ia_.Draws()) c = IDC_CROSS;
            else if (annot::HitTest(doc, ToImg(x, y), 4 / K()) >= 0) c = IDC_SIZEALL;
        }
        SetCursor(LoadCursor(nullptr, c));
    }

    bool OnKey(UINT vk) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0, shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrl) {
            switch (vk) {
            case 'Z': if (shift ? doc.Redo() : doc.Undo()) AfterHistory(); return true;
            case 'Y': if (doc.Redo()) AfterHistory(); return true;
            case 'C': Copy(); return true;
            case 'S': SaveAs(); return true;
            case 'T': TogglePanel(!panel_); return true;
            case 'P': if (shift) HidePii(); else Pin(); return true;
            case 'H': SendHwp(); return true;
            case '0': Fit(); return true;
            case '1': zoom_ = 1; panX_ = panY_ = 0; fitMode_ = false; Invalidate(); return true;
            case VK_OEM_PLUS: case VK_ADD: Click(IZoomIn); return true;
            case VK_OEM_MINUS: case VK_SUBTRACT: Click(IZoomOut); return true;
            }
            return false;
        }
        switch (vk) {
        case VK_PRIOR: if (!ia_.Busy()) Select(cur_ - 1); return true;
        case VK_NEXT: if (!ia_.Busy()) Select(cur_ + 1); return true;
        case VK_ESCAPE:
            if (ia_.Busy()) { ia_.Cancel(); Invalidate(); return true; }
            if (PickCount()) { ClearPicks(); return true; }
            if (mode_ != Mode::Draw) { SetMode(Mode::Draw); return true; }
            if (ia_.selected >= 0) { ia_.selected = -1; Invalidate(); return true; }
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
            return true;
        case VK_RETURN:
            if (mode_ == Mode::Crop) { ApplyCrop(); return true; }
            if (mode_ == Mode::AiErase) { ApplyErase(); return true; }
            return false;
        case VK_DELETE: case VK_BACK: ia_.DeleteSelected(); return true;
        case VK_SPACE: spaceDown_ = true; UpdateCursor(); return true;
        }
        if (mode_ != Mode::Draw && mode_ != Mode::Crop) return false;
        switch (vk) {
        case 'V': SetTool(Tool::Select); return true;
        case 'C': SetTool(Tool::Crop); return true;
        case 'R': SetTool(Tool::Rect); return true;
        case 'O': SetTool(Tool::Ellipse); return true;
        case 'A': SetTool(Tool::Arrow); return true;
        case 'L': SetTool(Tool::Line); return true;
        case 'P': SetTool(Tool::Pen); return true;
        case 'H': SetTool(Tool::Marker); return true;
        case 'T': SetTool(Tool::Text); return true;
        case 'N': SetTool(Tool::Number); return true;
        case 'M': SetTool(Tool::Mosaic); return true;
        case 'B': SetTool(Tool::Blur); return true;
        case 'K': SetTool(Tool::Redact); return true;
        case 'U': SetTool(Tool::Ruler); return true;
        case 'E': SetTool(Tool::Eraser); return true;
        case 'Q': SetTool(Tool::Callout); return true;
        case 'G': SetTool(Tool::Magnify); return true;
        case 'F': SetTool(Tool::Spotlight); return true;
        case 'W': SetMode(Mode::Rewrite); return true;
        }
        return false;
    }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override;
};

Editor* Find(int id) {
    for (auto& e : g_eds) if (e->id == id) return e.get();
    return nullptr;
}

void Remove(int eid) {
    RunOnUi([eid] {
        for (size_t i = 0; i < g_eds.size(); ++i)
            if (g_eds[i]->id == eid) { g_eds.erase(g_eds.begin() + i); break; }
    });
}

LRESULT Editor::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && (HWND)wp == hwnd_) { UpdateCursor(); return TRUE; }
        break;
    case WM_LBUTTONDOWN: OnDown(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp); return 0;
    case WM_LBUTTONDBLCLK: {
        float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
        // 글(글자·말풍선·워터마크)을 두 번 누르면 고쳐 쓰기
        if (!edit_ && mode_ == Mode::Draw && InCanvas(x, y) && !BtnAt(x, y) && (ia_.tool == Tool::Select || ia_.tool == Tool::None)) {
            int hit = annot::HitTest(doc, ToImg(x, y), 4 / K());
            if (hit >= 0 && doc.shapes[hit].HasText()) {
                ia_.Cancel();
                ia_.selected = hit;
                ia_.EditText(hit);
                Invalidate();
                return 0;
            }
        }
        OnDown(x, y, wp);
        return 0;
    }
    case WM_MOUSEMOVE: OnMove(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp); return 0;
    case WM_LBUTTONUP: OnUp(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp); return 0;
    case WM_MBUTTONDOWN: StartPan(); return 0;
    case WM_RBUTTONUP: {
        float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
        if (const Btn* b = BtnAt(x, y)) {
            if (b->id >= IFavFirst && b->id < IFavAdd) { FavMenu(b->id - IFavFirst); return 0; }
            if (b->id == IHwp) { HwpMenu(); return 0; }
        }
        int i = ListAt(x, y);
        if (i >= 0) { ListMenu(i); return 0; }
        break;
    }
    case WM_MBUTTONUP: panning_ = false; ReleaseCapture(); return 0;
    case WM_MOUSELEAVE: mouseIn_ = false; if (hover_) { hover_ = 0; } Invalidate(); return 0;
    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(wp);
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &p);
        if (InList(p.x / scale_, p.y / scale_)) {
            listScroll_ = std::max(0.f, listScroll_ - d / 120.f * 90);
            listHover_ = -1;
            Invalidate();
            return 0;
        }
        if (!InCanvas(p.x / scale_, p.y / scale_)) return 0;
        if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) ZoomAt(zoom_ * (d > 0 ? 1.15f : 1 / 1.15f), p.x / scale_, p.y / scale_);
        else if (GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) { panX_ += d / 120.f * 60; Invalidate(); }
        else { panY_ += d / 120.f * 60; Invalidate(); }
        return 0;
    }
    case WM_MOUSEHWHEEL: panX_ -= GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 60; Invalidate(); return 0;
    case WM_KEYDOWN: if (OnKey((UINT)wp)) return 0; break;
    case WM_SYSKEYDOWN:
        // Alt+1~7: 스타일 즐겨찾기
        if (wp >= '1' && wp <= '7' && !edit_) { ApplyFav((int)(wp - '1')); return 0; }
        break;
    case WM_SYSCHAR:
        if (wp >= '1' && wp <= '7') return 0;   // 알림음 없이
        break;
    case WM_KEYUP: if (wp == VK_SPACE) { spaceDown_ = false; UpdateCursor(); return 0; } break;
    case WM_TIMER:
        if (wp == 1) SaveNow();
        if (wp == 3) { KillTimer(hwnd_, 3); Invalidate(); }
        if (wp == 5) {
            KillTimer(hwnd_, 5);
            if (capturing_ && g_capture) g_capture(pendingCap_);
        }
        if (wp == 6) DoRecapture();
        return 0;
    case WM_SIZE: D2DWindow::OnMessage(msg, wp, lp); LayoutChildren(); if (fitMode_ && wp != SIZE_MINIMIZED) Fit(); return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize = {PxI(1000), PxI(620)};
        return 0;
    }
    case WM_APP + 50: if (edit_ && GetFocus() != edit_) EndText(true); return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        const auto& c = C();
        if ((HWND)lp == text_) {
            SetTextColor(dc, RGB((c.text >> 16) & 255, (c.text >> 8) & 255, c.text & 255));
            SetBkColor(dc, RGB((c.bgSub >> 16) & 255, (c.bgSub >> 8) & 255, c.bgSub & 255));
            static HBRUSH b = nullptr;
            static UINT32 bc = 0xFFFFFFFF;
            if (!b || bc != c.bgSub) { if (b) DeleteObject(b); b = CreateSolidBrush(RGB((c.bgSub >> 16) & 255, (c.bgSub >> 8) & 255, c.bgSub & 255)); bc = c.bgSub; }
            return (LRESULT)b;
        }
        SetTextColor(dc, RGB((ia_.color >> 16) & 255, (ia_.color >> 8) & 255, ia_.color & 255));
        break;
    }
    case WM_CLOSE:
        EndText(true);
        SaveNow();
        SaveStashed();
        ShowWindow(hwnd_, SW_HIDE);
        Remove(id);
        if (g_closed) RunOnUi([] { if (g_closed) g_closed(); });
        return 0;
    case WM_NCDESTROY:
        if (textFont_) { DeleteObject(textFont_); textFont_ = nullptr; }
        break;
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

void ThumbWorker() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        std::pair<int, std::wstring> job;
        {
            std::unique_lock<std::mutex> lk(g_tmu);
            g_tcv.wait(lk, [] { return !g_tq.empty(); });
            job = g_tq.front();
            g_tq.pop_front();
        }
        auto im = std::make_shared<img::Image>();
        img::Load(job.second, *im, 440);
        int eid = job.first;
        std::wstring p = job.second;
        RunOnUi([eid, p, im] {
            if (Editor* e = Find(eid)) e->ThumbReady(p, std::move(*im));
        });
    }
    if (SUCCEEDED(hr)) CoUninitialize();
}

void ThumbRequest(int editorId, const std::wstring& path) {
    {
        std::lock_guard<std::mutex> lk(g_tmu);
        // 화면에서 지나간 것은 버림 (최근 부탁 우선)
        if (g_tq.size() > 24) g_tq.pop_front();
        g_tq.push_back({editorId, path});
        if (!g_trun) {
            g_trun = true;
            std::thread(ThumbWorker).detach();
        }
    }
    g_tcv.notify_one();
}

// 편집 창은 하나 — 새 캡처·다른 데서 연 그림은 목록 맨 위에 올리고 바로 편집
Editor* Workspace() {
    for (auto& e : g_eds) if (e->hwnd()) return e.get();
    return nullptr;
}

} // namespace

void Open(Args a) {
    if (a.doc.base.empty()) return;
    if (!a.meta.timeMs) a.meta.timeMs = idx::NowMs();
    if (Editor* w = Workspace()) { w->Show(std::move(a)); return; }
    auto e = std::make_unique<Editor>();
    e->id = g_next++;
    e->doc = std::move(a.doc);
    e->path = a.path;
    e->meta = a.meta;
    e->seenRev_ = e->doc.rev;
    Editor* raw = e.get();
    g_eds.push_back(std::move(e));
    raw->ia_.doc = &raw->doc;
    if (!raw->Create()) { g_eds.pop_back(); return; }
    raw->ia_.tool = Tool::Select;
}

bool OpenFile(const std::wstring& path) {
    if (Editor* w = Workspace()) {
        // 이미 편집 중인 그림이면 창만 앞으로
        if (util::PathEquals(w->path, path)) { w->RestoreWindow(); return true; }
        int i = w->FindItem(path);
        if (i >= 0) { w->Select(i); w->RestoreWindow(); return w->cur_ == i || util::PathEquals(w->path, path); }
    }
    Args a;
    if (!img::Load(path, a.doc.base)) return false;
    annot::LoadLayers(path, a.doc);   // 예전에 그린 도형을 다시 고칠 수 있게
    a.path = path;
    store::ReadSource(path, a.meta);
    Open(std::move(a));
    return true;
}

std::wstring WatermarkText(int64_t timeMs) {
    std::wstring t = util::Trim(Cfg().wmText);
    if (Cfg().wmDate) {
        std::wstring d = store::FormatTime(timeMs, L"yyyy.MM.dd");
        t = t.empty() ? d : t + L" · " + d;
    }
    return t;
}

void NoteCapture(const std::wstring& path, const store::Meta& meta, int w, int h) {
    Editor* e = Workspace();
    if (!e || path.empty()) return;
    e->AddItem(path, meta, w, h);
    e->Invalidate();
}

void RestoreAfterCapture() {
    Editor* e = Workspace();
    if (e && e->capturing_) e->RestoreWindow();
}

bool IsOpen() { return Workspace() != nullptr; }

void SetCaptureHandler(std::function<void(int)> fn) { g_capture = std::move(fn); }
void SetClosedHandler(std::function<void()> fn) { g_closed = std::move(fn); }

bool ShowWorkspace() {
    if (Editor* e = Workspace()) {
        e->RestoreWindow();
        return true;
    }
    // 가장 최근 캡처를 열면 오른쪽 목록에 지난 캡처가 모두 나옴
    for (auto& r : idx::Recent(20))
        if (GetFileAttributesW(r.path.c_str()) != INVALID_FILE_ATTRIBUTES && OpenFile(r.path)) return true;
    return false;
}

int Count() { return (int)g_eds.size(); }

void CloseAll() {
    for (auto& e : g_eds) {
        if (!e->hwnd()) continue;
        e->EndText(true);
        e->SaveNow();
        e->SaveStashed();
    }
    g_eds.clear();
}

// 자체 시험: 캡처 목록에서 고르기·도형째 맡겨 두기·다시 고르기
bool SelfCheck(const std::wstring& pa, const std::wstring& pb, std::wstring& why) {
    CloseAll();
    auto fail = [&](const wchar_t* w) { why = w; CloseAll(); return false; };
    if (!OpenFile(pa)) return fail(L"첫 그림 열기");
    Editor* e = Workspace();
    if (!e || !util::PathEquals(e->path, pa)) return fail(L"편집 창");
    Args x;
    if (!img::Load(pb, x.doc.base)) return fail(L"둘째 그림 읽기");
    annot::Shape r;
    r.kind = Tool::Rect; r.color = annot::kColors[0]; r.width = 4;
    r.pts = {{5, 5}, {50, 50}};
    x.doc.shapes.push_back(r);
    x.path = pb;
    store::ReadSource(pb, x.meta);
    Open(std::move(x));
    if (Workspace() != e) return fail(L"편집 창이 하나로 유지");
    if (e->cur_ != 0 || !util::PathEquals(e->path, pb)) return fail(L"새 캡처가 목록 맨 위에서 선택됨");
    int ia = e->FindItem(pa), ib = e->FindItem(pb);
    if (ia < 0 || ib < 0 || ia == ib) return fail(L"목록에 두 그림");
    e->Select(ia);
    if (!util::PathEquals(e->path, pa) || e->doc.base.empty()) return fail(L"목록에서 골라 편집");
    ib = e->FindItem(pb);
    if (ib < 0 || !e->items_[ib]->doc || e->items_[ib]->doc->shapes.size() != 1) return fail(L"앞 그림의 도형을 맡겨 둠");
    e->Select(ib);
    if (!util::PathEquals(e->path, pb) || e->doc.shapes.size() != 1) return fail(L"다시 고르면 도형 그대로");
    // 편집 기록 보관: 저장하고 닫았다가 다시 열어도 도형을 고칠 수 있음
    e->dirty_ = true;
    e->SaveNow();
    if (e->dirty_) return fail(L"도형째 저장");
    img::Image baseB = e->doc.base;
    e->Select(e->cur_ + 1 < (int)e->items_.size() ? e->cur_ + 1 : 0);   // PgDn과 같은 길
    KillTimer(e->hwnd(), 1);
    e->dirty_ = false;
    for (auto& it : e->items_) it->dirty = false;
    g_eds.clear();
    if (!OpenFile(pb)) return fail(L"다시 열기");
    Editor* e2 = Workspace();
    bool kept = e2 && e2->doc.shapes.size() == 1 && e2->doc.shapes[0].kind == Tool::Rect && e2->doc.base.px == baseB.px;
    if (e2) { KillTimer(e2->hwnd(), 1); e2->dirty_ = false; }
    g_eds.clear();
    if (!kept) { why = L"다시 열어도 도형을 고칠 수 있음"; return false; }
    return true;
}

bool Shot(const img::Image& im, const std::wstring& png, int variant) {
    bool withPanel = variant == 1;
    Args a;
    a.doc.base = im;
    annot::Shape r;
    r.kind = Tool::Rect; r.color = annot::kColors[0]; r.width = 4;
    r.pts = {{30, 30}, {(float)im.w / 2, (float)im.h / 3}};
    if (variant != 2) a.doc.shapes.push_back(r);
    annot::Shape n;
    n.kind = Tool::Number; n.color = annot::kColors[4]; n.fontSize = 26; n.number = 1;
    n.pts = {{30, 30}};
    a.doc.shapes.push_back(n);
    a.doc.nextNumber = 2;
    if (variant == 2) {
        // 새 도구 보기: 스포트라이트 · 말풍선 · 돋보기 · 워터마크
        float W = (float)im.w, H = (float)im.h;
        annot::Shape sp;
        sp.kind = Tool::Spotlight;
        sp.pts = {{W * 0.05f, H * 0.08f}, {W * 0.55f, H * 0.42f}};
        a.doc.shapes.push_back(sp);
        annot::Shape cl;
        cl.kind = Tool::Callout; cl.color = annot::kColors[4]; cl.width = 4; cl.fontSize = 22;
        cl.text = L"여기를 눌러 저장";
        cl.pts = {{W * 0.3f, H * 0.3f}, {W * 0.36f, H * 0.5f}};
        a.doc.shapes.push_back(cl);
        annot::Shape mg;
        mg.kind = Tool::Magnify; mg.color = annot::kColors[0]; mg.width = 4;
        mg.pts = {{W * 0.4f, H * 0.64f}, {W * 0.4f + 44, H * 0.64f + 44}};
        annot::PlaceLens(mg, im.w, im.h);
        a.doc.shapes.push_back(mg);
        a.doc.shapes.push_back(annot::MakeWatermark(im, L"㈜영남대학교기술지주 · 2026.12.10", 0));
    }
    a.path = L"";
    Open(std::move(a));
    if (g_eds.empty()) return false;
    Editor* e = g_eds.back().get();
    KillTimer(e->hwnd(), 1);
    e->dirty_ = false;
    if (withPanel) {
        e->panel_ = true;
        e->TogglePanel(true);
        e->ocrBusy_ = false;
        e->afterOcr_.clear();
        e->ocr_ = ocr::Result{};
        e->ocrRev_ = e->baseRev_;
        if (e->text_) SetWindowTextW(e->text_, L"깃털찰칵 설정\r\n저장 폴더  사진\\깃털 캡처\r\n파일 이름  {날짜}_{시각}_{앱}");
    }
    e->status_ = L"자동 저장함 14:03:22";
    e->ia_.tool = variant == 2 ? Tool::Callout : Tool::Rect;
    if (variant == 2) {
        // 여러 장 묶기 막대도 보이게
        int n2 = 0;
        for (auto& it : e->items_) if (n2 < 3) { it->picked = true; ++n2; }
    }
    e->Invalidate();
    MSG m;
    // 목록 작은 그림이 다 올 때까지 (최대 2초)
    for (int i = 0; i < 130; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
        if (i < 20) continue;
        bool waiting = false;
        for (auto& it : e->items_) waiting |= it->asked && it->thumb.empty() && !it->path.empty();
        if (!waiting) break;
    }
    bool ok = CaptureWindowPng(e->hwnd(), png);
    KillTimer(e->hwnd(), 1);
    e->dirty_ = false;
    g_eds.pop_back();
    return ok;
}

} // namespace editor
