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
#include <thread>
#include <cmath>
#include <shellscalingapi.h>

namespace editor {

namespace {

using annot::Tool;
using namespace gfx;

const float kBarH = 52, kPropH = 44, kStatusH = 30, kPanelW = 320;
const float kWidths[3] = {2.5f, 4.f, 7.f};
const float kFonts[3] = {18.f, 26.f, 38.f};

enum class Mode { Draw, Crop, Rewrite, AiErase };

enum Id : int {
    IToolFirst = 100,       // + (int)Tool
    IUndo = 200, IRedo, IPanel, IDecor, IMore, IPin, IHwp, ICopy, ISaveAs,
    IColorFirst = 300, IWidthFirst = 320, IFill = 330,
    ICropApply = 340, ICropCancel, IModeDone, IEraseApply,
    IZoomOut = 360, IZoomFit, IZoomIn, IZoomLabel, IStatusFile,
    IPanelClose = 380, ICopyAll, ICopyFlat, ICopyTable, IPii, IQr, ITranslate,
    // 더 보기 메뉴
    MRewrite = 500, MSimplify, MPii, MTranslate, MQr, MTable, MRotL, MRotR, MFlip, MHalf, MDouble,
    MAiBg, MAiUp, MAiErase, MEvidence, MRestore, MFolder, MSaveAs, MAiInfo,
    // 꾸미기 메뉴
    DBg = 600, DPadS = 620, DPadM, DPadL, DRad0 = 630, DRadS, DRadM, DRadL, DShadow = 640, DBalance, DApply,
};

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
        ia_.askText = [this](D2D1_POINT_2F p, float fs, UINT32 c, std::function<void(const std::wstring&)> cb) { AskText(p, fs, c, std::move(cb)); };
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
        int w = std::clamp((int)(doc.base.w + 80 * s), (int)(960 * s), maxW);
        int h = std::clamp((int)(doc.base.h + (kBarH + kPropH + kStatusH + 60) * s), (int)(640 * s), maxH);
        int x = wa.left + (wa.right - wa.left - w) / 2, y = wa.top + (wa.bottom - wa.top - h) / 2;
        if (!CreateTop(L"깃털 캡처 편집", WS_OVERLAPPEDWINDOW, 0, nullptr, x, y, w, h)) return false;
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
        SetWindowTextW(hwnd_, (t + L" — 깃털 캡처").c_str());
    }

    // ── 보기 ──
    D2D1_RECT_F Canvas() const {
        return D2D1::RectF(0, kBarH + kPropH, ClientW() - (panel_ ? kPanelW : 0), ClientH() - kStatusH);
    }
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
            UpdateTitle();
        } else {
            ok = store::SaveEdited(path, im);
        }
        dirty_ = !ok;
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
    D2D1_RECT_F PanelRect() const { return D2D1::RectF(ClientW() - kPanelW, kBarH + kPropH, ClientW(), ClientH() - kStatusH); }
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

    // ── 동작 ──
    void Copy() {
        img::ToClipboard(hwnd_, doc.Flatten());
        toast::Notice(L"1F4CB", L"그림을 복사함");
    }
    void SaveAs() {
        std::wstring p = util::Join(Cfg().SaveFolder(), path.empty() ? L"깃털 캡처.png" : util::FileName(path));
        if (!ui::PickSaveFile(hwnd_, L"다른 이름으로 저장", L"PNG 그림|*.png|JPG 그림|*.jpg|BMP 그림|*.bmp", p)) return;
        img::Format f = img::FormatFromName(util::Extension(p));
        if (img::Save(doc.Flatten(), p, f, Cfg().jpgQuality / 100.f)) toast::Notice(L"1F4BE", L"저장함 — " + util::FileName(p));
        else ui::Info(hwnd_, L"저장하지 못함", p, true, L"26A0");
    }
    void Pin() {
        pin::Open(doc.Flatten(), RECT{});
    }
    void SendHwp() {
        SaveNow();
        std::wstring out, err;
        auto r = hwp::Send({{doc.Flatten(), meta.title, L""}}, meta.title, &out, &err);
        if (r == hwp::Outcome::Inserted) toast::Notice(L"1F4C4", L"한글 문서에 그림을 넣음");
        else if (r == hwp::Outcome::SavedHwpx)
            toast::Notice(L"1F4C4", L"한글이 닫혀 있어 HWPX 파일로 만듦", 6, L"열기", [out] { ShellExecuteW(nullptr, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        else ui::Info(hwnd_, L"한글로 보내지 못함", err, true, L"26A0");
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
        ui::Info(hwnd_, L"AI 편집 모듈이 없음", L"배경 지우기·화질 개선·AI 지우개는 선택 설치 모듈임. 깃털 캡처 설치 프로그램을 다시 실행해 'AI 편집 모듈'을 골라 설치하면 쓸 수 있음.", false, L"1F916");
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
        items.push_back(ui::MenuItem::Head(hasAi ? L"AI 편집" : L"AI 편집 (선택 설치 모듈 필요)"));
        add(MAiBg, L"1F916", L"배경 지우기", L"", !hasAi);
        add(MAiUp, L"1F916", L"화질 개선 (2배)", L"", !hasAi);
        add(MAiErase, L"1F916", L"AI 지우개", L"", !hasAi);
        if (!hasAi) add(MAiInfo, L"2139", L"AI 편집 모듈 설치 방법");
        items.push_back(ui::MenuItem::Sep());
        add(MRestore, L"23EA", L"원본으로 되돌리기", L"", !hasOrig);
        add(MFolder, L"1F4C2", L"폴더에서 보기", L"", path.empty());
        add(MSaveAs, L"1F4BE", L"다른 이름으로 저장", L"Ctrl+S");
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
    void AskText(D2D1_POINT_2F ip, float fs, UINT32, std::function<void(const std::wstring&)> cb) {
        EndText(true);
        EnsureGdiFonts();
        float px = fs * zoom_;
        editFont_ = CreateFontW(-(int)std::lround(std::max(10.f, px)), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, BodyFont());
        D2D1_POINT_2F v = ToView(ip.x, ip.y);
        int w = (int)std::max(200.f, px * 14), h = (int)(std::max(10.f, px) * 1.6f) + 8;
        edit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_MULTILINE | ES_WANTRETURN, PxI(v.x) - 3,
                                PxI(v.y) - 3, w, h, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(edit_, WM_SETFONT, (WPARAM)editFont_, TRUE);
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
    struct Btn { int id; D2D1_RECT_F r; std::wstring tip; bool disabled = false; };
    std::vector<Btn> btns_;
    int hover_ = 0, press_ = 0;
    POINT BtnScreenPoint(int bid) {
        for (auto& b : btns_)
            if (b.id == bid) {
                POINT p{PxI(b.r.left), PxI(b.r.bottom + 4)};
                ClientToScreen(hwnd_, &p);
                return p;
            }
        POINT p;
        GetCursorPos(&p);
        return p;
    }

    void Build() {
        btns_.clear();
        float W = ClientW();
        // 창이 좁으면 단추를 조금 작게 (왼쪽 도구 17개 + 오른쪽 7개가 겹치지 않게)
        float copyW = W < 900 ? 60.f : 72.f;
        float bs = std::clamp((W - 12 - 30 - 12 - 16 - copyW - 12) / 23.f - 2.f, 28.f, 36.f);
        float x = 12, y = (kBarH - bs) / 2;
        auto add = [&](int bid, const std::wstring& tip, bool dis = false) {
            btns_.push_back({bid, D2D1::RectF(x, y, x + bs, y + bs), tip, dis});
            x += bs + 2;
        };
        auto sep = [&] { x += 10; };
        using T = Tool;
        add(IToolFirst + (int)T::Select, L"고르기·옮기기 (V)");
        add(IToolFirst + (int)T::Crop, L"자르기 (C)");
        sep();
        add(IToolFirst + (int)T::Rect, L"네모 (R)");
        add(IToolFirst + (int)T::Ellipse, L"동그라미 (O)");
        add(IToolFirst + (int)T::Arrow, L"화살표 (A)");
        add(IToolFirst + (int)T::Line, L"선 (L)");
        add(IToolFirst + (int)T::Pen, L"펜 (P)");
        add(IToolFirst + (int)T::Marker, L"형광펜 (H)");
        add(IToolFirst + (int)T::Text, L"글자 (T)");
        add(IToolFirst + (int)T::Number, L"번호 (N)");
        sep();
        add(IToolFirst + (int)T::Mosaic, L"모자이크 (M)");
        add(IToolFirst + (int)T::Blur, L"흐림 (B)");
        add(IToolFirst + (int)T::Redact, L"가리기 (K)");
        add(IToolFirst + (int)T::Ruler, L"눈금자 (U)");
        add(IToolFirst + (int)T::Eraser, L"지우개 (E)");
        sep();
        add(IUndo, L"되돌리기 (Ctrl+Z)", !doc.CanUndo());
        add(IRedo, L"다시 하기 (Ctrl+Y)", !doc.CanRedo());
        // 오른쪽 무리
        float rx = W - 12;
        std::vector<std::pair<int, std::wstring>> right = {{ISaveAs, L"다른 이름으로 저장 (Ctrl+S)"}, {ICopy, L"복사 (Ctrl+C)"},
                                                           {IHwp, L"한글 문서로 보내기 (Ctrl+H)"}, {IPin, L"화면에 고정 (Ctrl+P)"},
                                                           {IMore, L"더 보기"}, {IDecor, L"꾸미기"}, {IPanel, L"글자 뽑기 (Ctrl+T)"}};
        for (auto& r : right) {
            float w = r.first == ICopy ? copyW : bs;
            btns_.push_back({r.first, D2D1::RectF(rx - w, y, rx, y + bs), r.second});
            rx -= w + 2;
            if (r.first == IHwp || r.first == IMore) rx -= 8;
        }
        // 둘째 줄
        float py = kBarH + (kPropH - 28) / 2;
        float px = 16;
        if (mode_ == Mode::Crop) {
            btns_.push_back({ICropApply, D2D1::RectF(W - 12 - 84, py - 2, W - 12, py + 30), L"자르기 (Enter)"});
            btns_.push_back({ICropCancel, D2D1::RectF(W - 12 - 84 - 8 - 72, py - 2, W - 12 - 84 - 8, py + 30), L"그만두기 (Esc)"});
        } else if (mode_ == Mode::Rewrite) {
            btns_.push_back({IModeDone, D2D1::RectF(W - 12 - 72, py - 2, W - 12, py + 30), L"끝내기 (Esc)"});
        } else if (mode_ == Mode::AiErase) {
            for (int i = 0; i < 3; ++i) {
                btns_.push_back({IWidthFirst + i, D2D1::RectF(px, py, px + 28, py + 28), L"붓 크기"});
                px += 32;
            }
            btns_.push_back({IEraseApply, D2D1::RectF(W - 12 - 84, py - 2, W - 12, py + 30), L"지우기 (Enter)"});
            btns_.push_back({IModeDone, D2D1::RectF(W - 12 - 84 - 8 - 72, py - 2, W - 12 - 84 - 8, py + 30), L"그만두기 (Esc)"});
        } else if (ia_.Draws()) {
            for (int i = 0; i < 8; ++i) {
                btns_.push_back({IColorFirst + i, D2D1::RectF(px, py + 3, px + 22, py + 25), L"색"});
                px += 30;
            }
            px += 12;
            bool textish = ia_.tool == Tool::Text || ia_.tool == Tool::Number;
            bool effect = ia_.tool == Tool::Mosaic || ia_.tool == Tool::Blur || ia_.tool == Tool::Redact;
            if (!effect) {
                for (int i = 0; i < 3; ++i) {
                    btns_.push_back({IWidthFirst + i, D2D1::RectF(px, py, px + 28, py + 28), textish ? L"글자 크기" : L"굵기"});
                    px += 32;
                }
            }
            if (ia_.tool == Tool::Rect || ia_.tool == Tool::Ellipse) {
                px += 12;
                btns_.push_back({IFill, D2D1::RectF(px, py, px + 76, py + 28), L"안쪽 채우기"});
            }
        }
        // 상태 줄
        float sy = ClientH() - kStatusH + 3, sh = kStatusH - 6;
        float zx = ClientW() - 12;
        btns_.push_back({IZoomIn, D2D1::RectF(zx - 24, sy, zx, sy + sh), L"크게 (Ctrl++)"});
        zx -= 26;
        btns_.push_back({IZoomLabel, D2D1::RectF(zx - 56, sy, zx, sy + sh), L"원래 크기 (Ctrl+1)"});
        zx -= 58;
        btns_.push_back({IZoomOut, D2D1::RectF(zx - 24, sy, zx, sy + sh), L"작게 (Ctrl+-)"});
        zx -= 26;
        btns_.push_back({IZoomFit, D2D1::RectF(zx - 44, sy, zx, sy + sh), L"창에 맞춤 (Ctrl+0)"});
        if (!path.empty()) btns_.push_back({IStatusFile, D2D1::RectF(220, sy, std::max(240.f, zx - 60), sy + sh), L"폴더에서 보기"});
        // 글자 칸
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
        if (bid >= IColorFirst && bid < IWidthFirst) { ia_.color = annot::kColors[bid - IColorFirst]; ApplyStyleToSelected(); Invalidate(); return; }
        if (bid >= IWidthFirst && bid < IFill) {
            int i = bid - IWidthFirst;
            if (mode_ == Mode::AiErase) eraseR_ = 8.f + i * 10.f;
            else if (ia_.tool == Tool::Text || ia_.tool == Tool::Number) ia_.fontSize = kFonts[i];
            else ia_.width = kWidths[i];
            ApplyStyleToSelected();
            Invalidate();
            return;
        }
        switch (bid) {
        case IFill: fill_ = !fill_; Invalidate(); break;
        case IUndo: if (doc.Undo()) AfterHistory(); break;
        case IRedo: if (doc.Redo()) AfterHistory(); break;
        case IPanel: TogglePanel(!panel_); break;
        case IDecor: Decorate(); break;
        case IMore: MoreMenu(); break;
        case IPin: Pin(); break;
        case IHwp: SendHwp(); break;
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
    void ApplyStyleToSelected() {
        int s = ia_.selected;
        if (s < 0 || s >= (int)doc.shapes.size()) return;
        doc.Push();
        auto& sh = doc.shapes[s];
        if (!sh.IsEffect()) sh.color = ia_.color;
        if (sh.kind == Tool::Text || sh.kind == Tool::Number) sh.fontSize = ia_.fontSize;
        else sh.width = ia_.width;
        OnDocChanged();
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

    void OnDeviceLost() override { tiles_.Reset(); checker_.Reset(); painter_.Reset(); }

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
        Fill(D2D1::RectF(0, 0, W, kBarH + kPropH), c.bg);
        LineH(0, W, kBarH + kPropH - 0.5f, c.line);
        for (auto& b : btns_) {
            if (b.r.top >= kBarH) continue;
            DrawTopButton(b);
        }
        DrawPropBar();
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
        if (b.id == ICopy) {
            FillRound(b.r, 9, h ? c.accentHover : c.accent);
            auto f = Format(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(L"복사", f.Get(), b.r, c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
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

    void DrawPropBar() {
        const auto& c = C();
        auto f = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        float py = kBarH, W = ClientW();
        D2D1_RECT_F row = D2D1::RectF(16, py, W - 16, py + kPropH);
        if (mode_ == Mode::Crop) {
            wchar_t buf[96];
            swprintf(buf, 96, L"자를 곳을 끌어서 고르기 · %ld × %ld", cropRc_.right - cropRc_.left, cropRc_.bottom - cropRc_.top);
            Text(buf, f.Get(), row, c.text2);
        } else if (mode_ == Mode::Rewrite) {
            Text(ocrBusy_ ? L"글자 읽는 중…" : L"고칠 글자 줄을 누르기 — 지우고 새 글로 바꿈", f.Get(), row, c.text2);
        } else if (mode_ == Mode::AiErase) {
            Text(L"지울 곳을 문지르고 '지우기'", f.Get(), D2D1::RectF(130, py, W - 280, py + kPropH), c.text2);
        } else if (!ia_.Draws()) {
            Text(ia_.selected >= 0 ? L"고른 도형: 끌어서 옮기기 · Delete 지우기 · 색·굵기를 누르면 바뀜" : L"도구를 골라 그리기 · 그린 것을 누르면 고를 수 있음", f.Get(), row, c.text2);
        }
        for (auto& b : btns_) {
            if (b.r.top < kBarH || b.r.top >= kBarH + kPropH) continue;
            bool h = hover_ == b.id;
            if (b.id >= IColorFirst && b.id < IWidthFirst) {
                UINT32 col = annot::kColors[b.id - IColorFirst];
                float cx = (b.r.left + b.r.right) / 2, cy = (b.r.top + b.r.bottom) / 2, r = (b.r.right - b.r.left) / 2;
                dc_->FillEllipse(D2D1::Ellipse({cx, cy}, r, r), Brush(col, 1));
                if (col == 0xFFFFFF) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r, r), Brush(0xC9CED4, 1), 1.f);
                if (col == ia_.color) dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, r + 3, r + 3), Brush(c.accent, 1), 2.f);
                continue;
            }
            if (b.id >= IWidthFirst && b.id < IFill) {
                int i = b.id - IWidthFirst;
                bool textish = ia_.tool == Tool::Text || ia_.tool == Tool::Number;
                bool sel = mode_ == Mode::AiErase ? std::fabs(eraseR_ - (8.f + i * 10.f)) < 0.5f
                                                  : textish ? std::fabs(ia_.fontSize - kFonts[i]) < 0.5f : std::fabs(ia_.width - kWidths[i]) < 0.1f;
                if (sel || h) FillRound(b.r, 6, sel ? c.accentSoft : c.hover);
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
                Text(L"채우기", f.Get(), b.r, fill_ ? c.accent : c.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
                continue;
            }
            bool primary = b.id == ICropApply || b.id == IEraseApply;
            FillRound(b.r, 9, primary ? (h ? c.accentHover : c.accent) : (h ? c.hoverStrong : c.hover));
            const wchar_t* label = b.id == ICropApply ? L"자르기" : b.id == IEraseApply ? L"지우기" : b.id == ICropCancel ? L"그만두기" : L"끝내기";
            if (b.id == IModeDone && mode_ == Mode::AiErase) label = L"그만두기";
            Text(label, f.Get(), b.r, primary ? c.onAccent : c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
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
        if (!b || b->tip.empty() || b->id == IStatusFile || (b->r.left >= ClientW() - kPanelW && panel_ && b->r.top > kBarH + kPropH)) return;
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
        if (BtnAt(x, y)) c = IDC_HAND;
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
        case VK_ESCAPE:
            if (ia_.Busy()) { ia_.Cancel(); Invalidate(); return true; }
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
    case WM_LBUTTONDBLCLK: OnDown(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp); return 0;
    case WM_MOUSEMOVE: OnMove(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp); return 0;
    case WM_LBUTTONUP: OnUp(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, wp); return 0;
    case WM_MBUTTONDOWN: StartPan(); return 0;
    case WM_MBUTTONUP: panning_ = false; ReleaseCapture(); return 0;
    case WM_MOUSELEAVE: mouseIn_ = false; if (hover_) { hover_ = 0; } Invalidate(); return 0;
    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(wp);
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &p);
        if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) ZoomAt(zoom_ * (d > 0 ? 1.15f : 1 / 1.15f), p.x / scale_, p.y / scale_);
        else if (GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) { panX_ += d / 120.f * 60; Invalidate(); }
        else { panY_ += d / 120.f * 60; Invalidate(); }
        return 0;
    }
    case WM_MOUSEHWHEEL: panX_ -= GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 60; Invalidate(); return 0;
    case WM_KEYDOWN: if (OnKey((UINT)wp)) return 0; break;
    case WM_KEYUP: if (wp == VK_SPACE) { spaceDown_ = false; UpdateCursor(); return 0; } break;
    case WM_TIMER:
        if (wp == 1) SaveNow();
        if (wp == 3) { KillTimer(hwnd_, 3); Invalidate(); }
        return 0;
    case WM_SIZE: D2DWindow::OnMessage(msg, wp, lp); LayoutChildren(); if (fitMode_ && wp != SIZE_MINIMIZED) Fit(); return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize = {PxI(760), PxI(520)};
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
        ShowWindow(hwnd_, SW_HIDE);
        Remove(id);
        return 0;
    case WM_NCDESTROY:
        if (textFont_) { DeleteObject(textFont_); textFont_ = nullptr; }
        break;
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

} // namespace

void Open(Args a) {
    if (a.doc.base.empty()) return;
    auto e = std::make_unique<Editor>();
    e->id = g_next++;
    e->doc = std::move(a.doc);
    e->path = a.path;
    e->meta = a.meta;
    if (!e->meta.timeMs) e->meta.timeMs = idx::NowMs();
    e->seenRev_ = e->doc.rev;
    Editor* raw = e.get();
    g_eds.push_back(std::move(e));
    raw->ia_.doc = &raw->doc;
    if (!raw->Create()) { g_eds.pop_back(); return; }
    raw->ia_.tool = Tool::Select;
}

bool OpenFile(const std::wstring& path) {
    // 이미 열려 있으면 앞으로
    for (auto& e : g_eds)
        if (util::PathEquals(e->path, path) && e->hwnd()) {
            ShowWindow(e->hwnd(), SW_RESTORE);
            SetForegroundWindow(e->hwnd());
            return true;
        }
    Args a;
    if (!img::Load(path, a.doc.base)) return false;
    a.path = path;
    store::ReadSource(path, a.meta);
    Open(std::move(a));
    return true;
}

int Count() { return (int)g_eds.size(); }

void CloseAll() {
    for (auto& e : g_eds) {
        if (!e->hwnd()) continue;
        e->EndText(true);
        e->SaveNow();
    }
    g_eds.clear();
}

bool Shot(const img::Image& im, const std::wstring& png, bool withPanel) {
    Args a;
    a.doc.base = im;
    annot::Shape r;
    r.kind = Tool::Rect; r.color = annot::kColors[0]; r.width = 4;
    r.pts = {{30, 30}, {(float)im.w / 2, (float)im.h / 3}};
    a.doc.shapes.push_back(r);
    annot::Shape n;
    n.kind = Tool::Number; n.color = annot::kColors[4]; n.fontSize = 26; n.number = 1;
    n.pts = {{30, 30}};
    a.doc.shapes.push_back(n);
    a.doc.nextNumber = 2;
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
        if (e->text_) SetWindowTextW(e->text_, L"깃털 캡처 설정\r\n저장 폴더  사진\\깃털 캡처\r\n파일 이름  {날짜}_{시각}_{앱}");
    }
    e->status_ = L"자동 저장함 14:03:22";
    e->Invalidate();
    MSG m;
    for (int i = 0; i < 20; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    bool ok = CaptureWindowPng(e->hwnd(), png);
    KillTimer(e->hwnd(), 1);
    e->dirty_ = false;
    g_eds.pop_back();
    return ok;
}

} // namespace editor
