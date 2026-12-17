#include "app.h"
#include "settings.h"
#include "util.h"
#include "gfx.h"
#include "ui.h"
#include "prompt.h"
#include "capture.h"
#include "overlay.h"
#include "annot.h"
#include "editor.h"
#include "pin.h"
#include "toast.h"
#include "library.h"
#include "settingswnd.h"
#include "scroll.h"
#include "steps.h"
#include "watch.h"
#include "compare.h"
#include "drawboard.h"
#include "rewind.h"
#include "hwp.h"
#include "qr.h"
#include "pii.h"
#include "ocr.h"
#include "ocrq.h"
#include "index.h"
#include "store.h"
#include "clip.h"
#include "imgtools.h"
#include "aitools.h"
#include "translate.h"
#include "docs.h"
#include "pptx.h"
#include <set>
#include <thread>
#include <cmath>
#include <shellscalingapi.h>

static HWND g_main = nullptr;

void RunOnUi(std::function<void()> fn) {
    if (!g_main) { fn(); return; }
    auto* p = new std::function<void()>(std::move(fn));
    if (!PostMessageW(g_main, WM_APP_CALL, 0, (LPARAM)p)) delete p;
}

namespace app {

namespace {

const wchar_t* kMainClass = L"FeatherCaptureMain";
const UINT kTrayId = 1;
UINT g_taskbarCreated = 0;
HHOOK g_kbHook = nullptr;
std::set<std::wstring> g_piiWatch;     // 판독이 끝나면 개인정보를 살필 파일
int g_delayLeft = 0;
bool g_pinNext = false;                 // 다음 캡처를 바로 핀으로
bool g_shotMode = false;
ULONGLONG g_lastCmd = 0;                // 마지막으로 캡처 명령을 받은 때 ('끝내기' 판단용)
void MaybeExit();

void ShowWelcome() {
    toast::Notice(L"1FAB6", L"깃털찰칵 준비 완료 — 단축키로 캡처, 알림 영역 아이콘에 모든 기능", 8, L"설정",
                  [] { settingswnd::Show(settingswnd::PageBasic); });
}

// ── 단축키 ──
void RegisterKeys(bool report) {
    for (int c = 1; c < CmdCount; ++c) UnregisterHotKey(g_main, c);
    std::wstring failed;
    for (int c = 1; c < CmdCount; ++c) {
        const Hotkey& k = Cfg().keys[c];
        if (k.empty()) continue;
        if (!RegisterHotKey(g_main, c, k.mods | MOD_NOREPEAT, k.vk)) failed += (failed.empty() ? L"" : L", ") + HotkeyText(k);
    }
    if (report && !failed.empty()) toast::Notice(L"26A0", L"다른 프로그램이 쓰고 있는 단축키: " + failed + L" — 설정에서 바꿀 수 있음", 7);
}

LRESULT CALLBACK KeyboardHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if (k->vkCode == VK_SNAPSHOT && Cfg().usePrintScreen && !(k->flags & LLKHF_INJECTED)) {
            if (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) {
                int cmd = CmdRegion;
                if (GetAsyncKeyState(VK_MENU) & 0x8000) cmd = CmdWindow;
                else if (GetAsyncKeyState(VK_SHIFT) & 0x8000) cmd = CmdFull;
                else if (GetAsyncKeyState(VK_CONTROL) & 0x8000) cmd = CmdMonitor;
                PostMessageW(g_main, WM_APP_HOOKKEY, cmd, 0);
            }
            return 1;   // 윈도 기본 캡처로 넘기지 않음
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void ApplyHook() {
    bool want = Cfg().usePrintScreen && !g_shotMode;
    if (want && !g_kbHook) g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHook, GetModuleHandleW(nullptr), 0);
    if (!want && g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = nullptr; }
}

void ApplyTheme() {
    int t = Cfg().theme;
    gfx::SetDark(t == 2 || (t == 0 && gfx::SystemPrefersDark()));
    gfx::AllowDarkMenus(gfx::IsDark());
}

void ApplySettings() {
    RegisterKeys(false);
    ApplyHook();
    replay::Apply();
    ApplyTheme();
}

// ── 알림 영역 ──
void TrayAdd() {
    NOTIFYICONDATAW nd{sizeof(nd)};
    nd.hWnd = g_main;
    nd.uID = kTrayId;
    nd.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nd.uCallbackMessage = WM_APP_TRAY;
    nd.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wcscpy_s(nd.szTip, L"깃털찰칵 — PrtScn 또는 Ctrl+Shift+C");
    Shell_NotifyIconW(NIM_ADD, &nd);
    nd.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nd);
}
void TrayRemove() {
    NOTIFYICONDATAW nd{sizeof(nd)};
    nd.hWnd = g_main;
    nd.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nd);
}

enum TrayId { TQuit = 900, TOpenFolder, TClipEdit, TClipPin, TUnlockPins, TClosePins, TAbout };

std::vector<ui::MenuItem> TrayItems() {
    std::vector<ui::MenuItem> m;
    auto add = [&](int id, const wchar_t* e, const std::wstring& t, bool disabled = false) {
        ui::MenuItem x;
        x.id = id; x.emoji = e; x.text = t; x.disabled = disabled;
        if (id > 0 && id < CmdCount) {
            x.hint = HotkeyText(Cfg().keys[id]);
            if (Cfg().keys[id].empty()) x.hint.clear();
            if (id == CmdRegion && Cfg().usePrintScreen) x.hint = L"PrtScn";
        }
        m.push_back(x);
    };
    m.push_back(ui::MenuItem::Head(L"캡처"));
    add(CmdRegion, L"1F4F7", L"영역 캡처");
    add(CmdWindow, L"1FA9F", L"창 캡처");
    add(CmdElement, L"1F3AF", L"단위 영역 캡처");
    add(CmdFull, L"1F5A5", L"전체 화면 캡처");
    add(CmdScroll, L"1F4DC", L"스크롤 캡처");
    add(CmdFreeform, L"2702", L"자유형 캡처");
    add(CmdMulti, L"1F5C2", L"다중 영역 캡처");
    add(CmdFixed, L"1F4D0", L"지정 크기 캡처");
    add(CmdLast, L"1F501", L"직전 영역 캡처");
    add(CmdDelay, L"23F1", L"지연 캡처 (" + std::to_wstring(Cfg().delaySeconds) + L"초)");
    m.push_back(ui::MenuItem::Head(L"뽑기·도구"));
    add(CmdOcr, L"1F50D", L"바로 글자 추출");
    add(CmdColor, L"1F3A8", L"색상 추출");
    add(CmdPin, L"1F4CC", L"찍어서 화면에 고정");
    add(CmdDraw, L"1F58A", L"화면 판서");
    m.push_back(ui::MenuItem::Head(L"업무"));
    add(CmdSteps, L"1F463", steps::Active() ? L"단계 캡처 끝내기" : L"단계 캡처");
    add(CmdWatch, L"1F440", watch::Active() ? L"변화 감지 끝내기" : L"변화 감지 자동 캡처");
    add(CmdCompare, L"2696", compare::HasBefore() ? L"전후 비교 — 지금 비교" : L"전후 비교 캡처");
    add(CmdEvidence, L"1F9FE", L"증빙 캡처");
    add(CmdRewind, L"23EA", replay::Running() ? L"되감기 캡처" : L"되감기 캡처 (꺼져 있음)");
    m.push_back(ui::MenuItem::Sep());
    add(CmdLibrary, L"1F5C2", L"보관함");
    add(TOpenFolder, L"1F4C2", L"저장 폴더 열기");
    add(TClipEdit, L"270F", L"클립보드 그림 편집");
    add(TClipPin, L"1F4CC", L"클립보드 그림 고정");
    if (pin::LockedCount()) add(TUnlockPins, L"1F513", L"고정 창 잠금 풀기");
    if (pin::Count()) add(TClosePins, L"1F9F9", L"고정 창 모두 닫기");
    m.push_back(ui::MenuItem::Sep());
    add(CmdSettings, L"2699", L"설정");
    add(TQuit, L"274C", L"깃털찰칵 끝내기");
    return m;
}

void Quit() {
    PostQuitMessage(0);
}

void TrayMenu() {
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_main);
    int r = ui::PopupMenu(g_main, p, TrayItems(), true);
    if (r <= 0) return;
    if (r < CmdCount) { Command(r); return; }
    switch (r) {
    case TQuit: Quit(); break;
    case TOpenFolder: {
        std::wstring d = Cfg().SaveFolder();
        SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
        ShellExecuteW(nullptr, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case TClipEdit: case TClipPin: {
        img::Image im;
        if (!img::FromClipboard(im)) { toast::Notice(L"1F4CB", L"클립보드에 그림이 없음"); break; }
        if (r == TClipPin) pin::Open(im, RECT{});
        else {
            editor::Args a;
            a.doc.base = im;
            a.meta.timeMs = idx::NowMs();
            a.meta.app = L"클립보드";
            editor::Open(std::move(a));
        }
        break;
    }
    case TUnlockPins: pin::UnlockAll(); break;
    case TClosePins: pin::CloseAll(); break;
    }
}

// ── 캡처 뒤 ──
std::wstring ColorText(UINT32 c, int kind) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    wchar_t buf[64];
    if (kind == 0) swprintf(buf, 64, L"#%02X%02X%02X", r, g, b);
    else if (kind == 1) swprintf(buf, 64, L"rgb(%d, %d, %d)", r, g, b);
    else {
        double R = r / 255.0, G = g / 255.0, B = b / 255.0, mx = std::max({R, G, B}), mn = std::min({R, G, B}), l = (mx + mn) / 2, h = 0, s = 0;
        if (mx != mn) {
            double d = mx - mn;
            s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
            if (mx == R) h = (G - B) / d + (G < B ? 6 : 0);
            else if (mx == G) h = (B - R) / d + 2;
            else h = (R - G) / d + 4;
            h *= 60;
        }
        swprintf(buf, 64, L"hsl(%d, %d%%, %d%%)", (int)std::lround(h), (int)std::lround(s * 100), (int)std::lround(l * 100));
    }
    return buf;
}

void CopyColor(UINT32 c, int kind) {
    std::wstring t = ColorText(c, kind);
    clip::SetText(g_main, t);
    static const wchar_t* next[3] = {L"RGB로", L"HSL로", L"HEX로"};
    toast::Notice(L"1F3A8", L"색을 복사함 — " + t, 5, next[kind], [c, kind] { CopyColor(c, (kind + 1) % 3); });
}

void OcrCopy(const img::Image& im) {
    toast::Notice(L"1F50D", L"글자 읽는 중…", 10);
    auto src = std::make_shared<img::Image>(im);
    std::thread([src] {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto res = std::make_shared<ocr::Result>(ocr::Recognize(*src));
        auto codes = std::make_shared<std::vector<qr::Code>>(qr::Decode(*src));
        if (SUCCEEDED(hr)) CoUninitialize();
        RunOnUi([res, codes] {
            std::wstring t = res->Text(!Cfg().ocrRemoveLineBreaks);
            if (t.empty() && !codes->empty()) {
                std::wstring q = (*codes)[0].text;
                clip::SetText(g_main, q);
                if (qr::IsUrl(q)) toast::Notice(L"1F533", L"QR 주소를 복사함 — " + q, 6, L"열기", [q] { ShellExecuteW(nullptr, L"open", q.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
                else toast::Notice(L"1F533", L"QR 글을 복사함 — " + q, 5);
                return;
            }
            if (t.empty()) {
                if (!ocr::Available()) toast::Notice(L"26A0", L"이 PC에는 윈도 글자 인식 엔진이 없음", 5);
                else if (!ocr::KoreanAvailable()) toast::Notice(L"1F50D", L"글자를 찾지 못함 — 한국어 인식이 설치되어 있지 않음", 6, L"설치 방법",
                                                                [] { settingswnd::Show(settingswnd::PageOcr); });
                else toast::Notice(L"1F50D", L"글자를 찾지 못함");
                return;
            }
            clip::SetText(g_main, t);
            auto keep = res;
            std::wstring msg = L"글자 " + std::to_wstring(res->lines.size()) + L"줄을 복사함";
            if (!codes->empty()) msg += L" (QR도 찾음)";
            toast::Notice(L"1F4CB", msg, 5, L"표로 복사", [keep] {
                clip::SetTable(g_main, ocr::TableTsv(*keep), ocr::TableHtml(*keep));
                toast::Notice(L"1F4CA", L"표로 복사함 — 엑셀·한글에 붙여 넣기");
            });
        });
    }).detach();
}

void Redact(const std::wstring& path) {
    idx::Rec rec;
    ocr::Result r;
    img::Image im;
    if (!idx::Get(path, rec) || !ocr::FromJson(rec.words, r) || !img::Load(path, im)) { toast::Notice(L"26A0", L"가리지 못함"); return; }
    auto hits = pii::Find(r);
    if (hits.empty()) return;
    for (auto& h : hits) {
        RECT rc = h.rc;
        InflateRect(&rc, 3, 3);
        img::Fill(im, rc, 0xFF191F28);
    }
    store::SaveEdited(path, im);
    if (Cfg().copyToClipboard) img::ToClipboard(g_main, im);
    toast::Notice(L"1F512", L"개인정보 " + std::to_wstring(hits.size()) + L"곳을 가리고 다시 저장" + (Cfg().copyToClipboard ? L"·복사함" : L"함"), 5);
    library::OnIndexChanged();
}

void SendToHwp(const img::Image& im, const std::wstring& caption) {
    std::wstring out, err;
    auto r = hwp::Send({{im, caption, L""}}, caption, &out, &err);
    if (r == hwp::Outcome::Inserted) toast::Notice(L"1F4C4", L"한글 문서에 그림을 넣음");
    else if (r == hwp::Outcome::SavedHwpx)
        toast::Notice(L"1F4C4", L"한글이 닫혀 있어 HWPX 파일로 만듦", 6, L"열기", [out] { ShellExecuteW(nullptr, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
    else ui::Info(nullptr, L"한글로 보내지 못함", err, true, L"26A0");
}

void ToastAct(const std::wstring& path, const img::Image& im, const store::Meta& meta, int act) {
    switch (act) {
    case toast::ActEdit: editor::OpenFile(path); break;
    case toast::ActPin: pin::Open(im, RECT{}, path); break;
    case toast::ActOcr: OcrCopy(im); break;
    case toast::ActHwp: SendToHwp(im, meta.title); break;
    case toast::ActFolder: {
        PIDLIST_ABSOLUTE p = ILCreateFromPathW(path.c_str());
        if (p) { SHOpenFolderAndSelectItems(p, 0, nullptr, 0); ILFree(p); }
        break;
    }
    case toast::ActCopy: img::ToClipboard(g_main, im); break;
    case toast::ActRedact: Redact(path); break;
    }
}

// 캡처 한 장 마무리: 자동 저장 → 복사 → 행동
void Finish(img::Image image, annot::Doc doc, RECT screen, store::Meta meta, ov::Action action, bool evidence) {
    if (image.empty()) return;
    if (evidence) {
        meta.source = L"feather-capture/evidence";
        image = fx::EvidenceBand(image, meta, fx::PixelSha(image));
        doc = annot::Doc{};
        doc.base = image;
    }
    if (g_pinNext && action == ov::Action::Done) action = ov::Action::Pin;
    g_pinNext = false;
    // 찍은 화면 구역 (같은 자리 다시 찍기용) — 화면을 그대로 찍은 그림만
    if (!meta.HasRegion() && image.w == screen.right - screen.left && image.h == screen.bottom - screen.top) meta.region = screen;
    // 워터마크 자동 넣기 (편집 창에서 고르거나 지울 수 있게 도형으로)
    if (Cfg().wmAuto && !evidence) {
        std::wstring wm = editor::WatermarkText(meta.timeMs);
        if (!wm.empty()) {
            if (doc.base.empty() || doc.base.w != image.w || doc.base.h != image.h) { doc = annot::Doc{}; doc.base = image; }
            doc.shapes.push_back(annot::MakeWatermark(doc.base, wm, Cfg().wmPos));
            img::Image flat = doc.Flatten();
            // 자유형: 모양 밖은 그대로 투명
            for (size_t i = 0; i < flat.px.size() && i < doc.base.px.size(); ++i) if (img::A(doc.base.px[i]) == 0) flat.px[i] = 0x00FFFFFF;
            image = std::move(flat);
        }
    }
    bool fallback = false;
    std::wstring path = store::SaveCapture(image, meta, &fallback);
    if (path.empty()) { ui::Info(nullptr, L"저장하지 못함", L"저장 폴더와 임시 폴더 모두에 쓸 수 없음", true, L"26A0"); return; }
    // 그린 것은 다시 열어도 고칠 수 있게 따로 보관
    if (!doc.shapes.empty() && doc.base.w == image.w && doc.base.h == image.h) annot::SaveLayers(path, doc, image);
    if (fallback) toast::Notice(L"26A0", L"저장 폴더에 쓸 수 없어 임시 폴더에 저장함 — 설정에서 폴더를 확인", 6, L"설정", [] { settingswnd::Show(settingswnd::PageSave); });
    if (Cfg().copyToClipboard) img::ToClipboard(g_main, image);
    if (Cfg().piiDetect && Cfg().piiWarn && Cfg().ocrEnabled) g_piiWatch.insert(util::Lower(path));
    library::OnIndexChanged();
    POINT center{(screen.left + screen.right) / 2, (screen.top + screen.bottom) / 2};
    // '캡처하면' 설정: 0 편집 창 1 구석 미리보기 2 화면에 고정 3 저장만
    int after = Cfg().afterCapture;
    if (action == ov::Action::Done && after == 2) action = ov::Action::Pin;
    bool quiet = action == ov::Action::Done && after == 3;
    // 편집 창으로 가지 않는 캡처도 열린 편집 창의 목록에는 올려 둠
    bool toEditor = action == ov::Action::Edit || (action == ov::Action::Done && after == 0);
    if (!toEditor) {
        editor::NoteCapture(path, meta, image.w, image.h);
        editor::RestoreAfterCapture();
    }
    if (action == ov::Action::Done && toEditor) action = ov::Action::Edit;
    switch (action) {
    case ov::Action::Pin: pin::Open(image, screen, path); break;
    case ov::Action::Edit: {
        editor::Args a;
        a.doc = std::move(doc);
        if (a.doc.base.empty()) a.doc.base = image;
        a.path = path;
        a.meta = meta;
        editor::Open(std::move(a));
        break;
    }
    case ov::Action::Hwp: SendToHwp(image, meta.title); break;
    case ov::Action::SaveAs: {
        std::wstring p = util::Join(Cfg().SaveFolder(), util::FileName(path));
        if (ui::PickSaveFile(nullptr, L"다른 이름으로 저장", L"PNG 그림|*.png|JPG 그림|*.jpg|BMP 그림|*.bmp", p)) {
            if (img::Save(image, p, img::FormatFromName(util::Extension(p)), Cfg().jpgQuality / 100.f)) toast::Notice(L"1F4BE", L"저장함 — " + util::FileName(p));
        }
        break;
    }
    default:
        if (quiet) break;   // 저장만: 아무것도 안 띄움
        if (Cfg().showToast) {
            auto im = std::make_shared<img::Image>(image);
            toast::Show(path, image, center, [path, im, meta](int act) { ToastAct(path, *im, meta, act); });
        }
        break;
    }
    MaybeExit();
}

store::Meta MetaFor(const std::shared_ptr<cap::Snapshot>& snap, RECT screen) {
    store::Meta m = snap->FinalMeta(400);
    POINT c{(screen.left + screen.right) / 2, (screen.top + screen.bottom) / 2};
    if (const cap::WinRect* w = cap::WindowAt(*snap, c, true)) {
        if (w->hwnd != snap->foreground) {
            store::Meta wm = cap::MetaOf(w->hwnd);
            wm.timeMs = m.timeMs;
            wm.source = m.source;
            return wm;
        }
    }
    return m;
}

void OnOverlay(ov::Result& r) {
    using ov::Action;
    using ov::Purpose;
    if (r.action == Action::Cancel) { g_pinNext = false; editor::RestoreAfterCapture(); MaybeExit(); return; }
    if (r.action == Action::Color) { CopyColor(r.color, r.colorRgb ? 1 : 0); editor::RestoreAfterCapture(); return; }
    if (r.action == Action::Ocr) { OcrCopy(r.image); editor::RestoreAfterCapture(); return; }
    store::Meta meta = MetaFor(r.snap, r.screen);
    if (r.action == Action::Region) {
        switch (r.purpose) {
        case Purpose::Scroll:
            scroll::Start(r.screen, meta, [](img::Image im, store::Meta m, RECT region) {
                m.timeMs = idx::NowMs();
                annot::Doc d;
                d.base = im;
                Finish(im, d, region, m, ov::Action::Done, false);
            });
            break;
        case Purpose::Watch: watch::Start(r.screen, meta); editor::RestoreAfterCapture(); break;
        case Purpose::Compare: compare::SetBefore(r.screen, img::Crop(r.snap->img, r.snap->ToImg(r.screen)), meta); editor::RestoreAfterCapture(); break;
        default: Finish(r.image, std::move(r.doc), r.screen, meta, Action::Done, false); break;
        }
        return;
    }
    Finish(r.image, std::move(r.doc), r.screen, meta, r.action, r.purpose == Purpose::Evidence);
}

void StartOverlay(ov::Purpose p) {
    if (ov::Active() || scroll::Active()) return;
    toast::Hide();
    auto snap = cap::Take(Cfg().hideDesktopIcons, Cfg().includeCursor);
    if (!snap || snap->img.empty()) { toast::Notice(L"26A0", L"화면을 찍지 못함"); return; }
    ov::Start(p, snap, [](ov::Result& r) { OnOverlay(r); });
}

// 고르는 화면 없이 바로 찍기 (전체·모니터·직전 영역)
void CaptureRect(RECT screen) {
    auto snap = cap::Take(Cfg().hideDesktopIcons, Cfg().includeCursor);
    if (!snap) return;
    RECT clip;
    if (!IntersectRect(&clip, &screen, &snap->virt)) return;
    img::Image im = img::Crop(snap->img, snap->ToImg(clip));
    annot::Doc d;
    d.base = im;
    store::Meta m = MetaFor(snap, clip);
    Finish(im, d, clip, m, ov::Action::Done, false);
}

RECT MonitorUnderMouse() {
    POINT p;
    GetCursorPos(&p);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

// ── 시작 인자 ──
int CmdFromName(const std::wstring& n) {
    static const std::pair<const wchar_t*, int> map[] = {
        {L"region", CmdRegion}, {L"freeform", CmdFreeform}, {L"element", CmdElement}, {L"window", CmdWindow}, {L"full", CmdFull},
        {L"monitor", CmdMonitor}, {L"scroll", CmdScroll}, {L"fixed", CmdFixed}, {L"last", CmdLast}, {L"ocr", CmdOcr}, {L"color", CmdColor},
        {L"pin", CmdPin}, {L"library", CmdLibrary}, {L"draw", CmdDraw}, {L"rewind", CmdRewind}, {L"delay", CmdDelay}, {L"steps", CmdSteps},
        {L"watch", CmdWatch}, {L"compare", CmdCompare}, {L"evidence", CmdEvidence}, {L"multi", CmdMulti}, {L"settings", CmdSettings}};
    for (auto& m : map) if (util::Lower(n) == m.first) return m.second;
    return 0;
}

std::vector<std::wstring> SplitArgs(const std::wstring& cmd) {
    std::vector<std::wstring> out;
    int n = 0;
    LPWSTR* argv = CommandLineToArgvW(cmd.empty() ? L"" : cmd.c_str(), &n);
    if (argv) {
        for (int i = 0; i < n; ++i) out.push_back(argv[i]);
        LocalFree(argv);
    }
    return out;
}

// 단축키 안내 글 (PrtScn 또는 영역 단축키)
std::wstring KeyHint() {
    std::wstring k;
    if (Cfg().usePrintScreen) k = L"PrtScn";
    if (!Cfg().keys[CmdRegion].empty()) k += (k.empty() ? L"" : L" 또는 ") + HotkeyText(Cfg().keys[CmdRegion]);
    return k.empty() ? L"알림 영역 아이콘" : k;
}

// 프로그램 아이콘으로 실행했을 때 ('기본 동작 → 실행하면')
void LaunchAction() {
    switch (Cfg().launchAction) {
    case 1:
        if (!editor::ShowWorkspace()) {
            toast::Notice(L"1F4F7", L"아직 캡처가 없음 — 영역을 골라 첫 캡처를 찍기", 5);
            Command(CmdRegion);
        }
        break;
    case 2: Command(CmdWindow); break;
    case 3: Command(CmdFull); break;
    case 4:
        toast::Notice(L"1FAB6", L"알림 영역에서 기다리는 중 — " + KeyHint() + L"로 캡처", 6, L"설정",
                      [] { settingswnd::Show(settingswnd::PageBasic); });
        break;
    default: Command(CmdRegion); break;
    }
}

// '창을 모두 닫으면 → 끝내기'일 때: 열린 창이 하나도 없으면 끝냄
void MaybeExit() {
    if (Cfg().closeAction != 1 || g_shotMode) return;
    // 창이 닫히는 중일 수 있어 조금 뒤에 확인 (창이 남아 있으면 닫힐 때까지 다시 봄)
    SetTimer(g_main, 102, 600, nullptr);
}
// 깃털찰칵의 보이는 창(편집·보관함·설정·고정·미리보기·스크롤 등)이 하나라도 있는지
bool AnyWindowOpen() {
    if (g_delayLeft > 0 || ov::Active()) return true;
    struct C { DWORD pid; bool any; } c{GetCurrentProcessId(), false};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (C*)lp;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p == c->pid && h != g_main && IsWindowVisible(h)) { c->any = true; return FALSE; }
        return TRUE;
    }, (LPARAM)&c);
    return c.any;
}

// 다른 실행에서 넘어온 명령 (또는 처음 시작 인자)
void HandleArgs(const std::vector<std::wstring>& args, bool startup) {
    for (size_t i = 0; i < args.size(); ++i) {
        std::wstring a = util::Lower(args[i]);
        if (a == L"/quit" || a == L"/unhook") { Quit(); return; }
        if (a == L"/settings") settingswnd::Show(0);
        else if (a == L"/library") library::Show();
        else if (a == L"/capture" && i + 1 < args.size()) { int c = CmdFromName(args[++i]); if (c) Command(c); }
        else if (a == L"/edit" && i + 1 < args.size()) editor::OpenFile(args[++i]);
        else if (a == L"/search" && i + 1 < args.size()) library::Show(args[++i]);
        else if (a == L"/tray") {}
        else if (a == L"/reload") { Cfg().Load(); ApplySettings(); }
        else if (!startup && a.size() && a[0] != L'/') editor::OpenFile(args[i]);
    }
    // 이미 떠 있는데 다시 실행: '실행하면' 설정대로 (처음 설정 중이면 그 창을 앞으로)
    if (!startup && args.empty()) {
        if (Cfg().setupVer < 1 && settingswnd::IsOpen()) settingswnd::ShowWelcome(nullptr);
        else LaunchAction();
    }
}

LRESULT CALLBACK MainProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == g_taskbarCreated && g_taskbarCreated) { TrayAdd(); return 0; }
    switch (m) {
    case WM_APP_CALL: {
        auto* fn = (std::function<void()>*)l;
        (*fn)();
        delete fn;
        return 0;
    }
    case WM_HOTKEY: if (w > 0 && w < CmdCount) Command((int)w); return 0;
    case WM_APP_HOOKKEY: Command((int)w); return 0;
    case WM_APP_TRAY:
        // NOTIFYICON_VERSION_4: 왼쪽 누름은 NIN_SELECT, 오른쪽 누름은 WM_CONTEXTMENU로 한 번씩만 처리
        switch (LOWORD(l)) {
        case NIN_SELECT: case NIN_KEYSELECT: Command(CmdRegion); break;
        case WM_CONTEXTMENU: TrayMenu(); break;
        }
        return 0;
    case WM_APP_OCR_DONE: {
        std::unique_ptr<std::wstring> path((std::wstring*)l);
        library::OnIndexChanged();
        std::wstring key = util::Lower(*path);
        if (g_piiWatch.erase(key)) {
            idx::Rec rec;
            ocr::Result r;
            if (idx::Get(*path, rec) && ocr::FromJson(rec.words, r)) {
                auto hits = pii::Find(r);
                if (!hits.empty() && !toast::SetPii(*path, (int)hits.size())) {
                    std::wstring p = *path;
                    toast::Notice(L"26A0", L"방금 캡처에 개인정보로 보이는 글자 " + std::to_wstring(hits.size()) + L"곳 — " + hits[0].kind, 8, L"가리기",
                                  [p] { Redact(p); });
                }
            }
        }
        return 0;
    }
    case WM_TIMER:
        if (w == 102) {
            KillTimer(h, 102);
            if (Cfg().closeAction != 1) return 0;
            if (AnyWindowOpen() || GetTickCount64() - g_lastCmd < 3000) SetTimer(h, 102, 1500, nullptr);
            else Quit();
        }
        if (w == 101) {
            KillTimer(h, 101);
            toast::Notice(L"1F50D", L"한국어 글자 인식이 설치되어 있지 않아 지금은 영어만 읽음", 8, L"설치 방법", [] { settingswnd::Show(settingswnd::PageOcr); });
        }
        if (w == 100) {
            if (--g_delayLeft <= 0) { KillTimer(h, 100); toast::Hide(); StartOverlay(ov::Purpose::Capture); }
            else toast::Notice(L"23F1", std::to_wstring(g_delayLeft) + L"초 뒤 캡처 — 메뉴나 말풍선을 띄워 두기", 2);
        }
        return 0;
    case WM_COPYDATA: {
        auto* cd = (COPYDATASTRUCT*)l;
        if (cd->dwData == 1 && cd->lpData) {
            std::wstring s((const wchar_t*)cd->lpData, cd->cbData / sizeof(wchar_t));
            while (!s.empty() && s.back() == 0) s.pop_back();
            auto args = SplitArgs(L"x " + s);
            if (!args.empty()) args.erase(args.begin());
            RunOnUi([args] { HandleArgs(args, false); });
        }
        return TRUE;
    }
    case WM_SETTINGCHANGE:
        if (l && !wcscmp((const wchar_t*)l, L"ImmersiveColorSet") && Cfg().theme == 0) ApplyTheme();
        break;
    case WM_ENDSESSION:
        if (w) { editor::CloseAll(); Cfg().Save(); }
        return 0;
    case WM_DESTROY: return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ── 화면 확인·자체 시험 (/shot) ──
img::Image SampleImage() {
    annot::Doc d;
    d.base = img::Image(960, 600, 0xFFFFFFFF);
    img::Fill(d.base, RECT{0, 0, 960, 44}, 0xFFF2F4F6);
    img::Fill(d.base, RECT{0, 44, 220, 600}, 0xFFF9FAFB);
    img::Fill(d.base, RECT{0, 44, 960, 45}, 0xFFE5E8EB);
    img::Fill(d.base, RECT{260, 380, 920, 381}, 0xFFD1D6DB);
    for (int i = 0; i < 4; ++i) img::Fill(d.base, RECT{260, 420 + i * 40, 920, 421 + i * 40}, 0xFFE5E8EB);
    img::Fill(d.base, RECT{760, 520 + 30, 920, 560 + 30}, 0xFF3182F6);
    auto text = [&](float x, float y, const std::wstring& t, float size, UINT32 col) {
        annot::Shape s;
        s.kind = annot::Tool::Text;
        s.pts = {{x, y}};
        s.text = t;
        s.fontSize = size;
        s.color = col;
        d.shapes.push_back(s);
    };
    text(16, 10, L"FEATHER CAPTURE 2026 — 깃털찰칵 설정", 17, 0x191F28);
    const wchar_t* nav[] = {L"저장", L"캡처", L"단축키", L"글자 인식", L"개인정보"};
    for (int i = 0; i < 5; ++i) text(24, 70 + i * 40.f, nav[i], 16, i == 0 ? 0x3182F6 : 0x4E5968);
    text(260, 70, L"저장 폴더", 22, 0x191F28);
    text(260, 116, L"사진\\깃털 캡처", 16, 0x4E5968);
    text(260, 170, L"담당자 홍길동  010-1234-5678", 16, 0x333D4B);
    text(260, 210, L"입금 계좌 국민 123456-01-234567", 16, 0x333D4B);
    text(260, 250, L"https://featherx.example/capture", 16, 0x3182F6);
    text(260, 340, L"항목        수량        금액", 16, 0x191F28);
    const wchar_t* rows[] = {L"회의비        2        120,000", L"인쇄비        5        45,000", L"교통비        3        90,000", L"합계                    255,000"};
    for (int i = 0; i < 4; ++i) text(260, 390 + i * 40.f, rows[i], 16, 0x333D4B);
    text(790, 559, L"저장", 16, 0xFFFFFF);
    return d.Flatten();
}

struct Report {
    std::wstring out;
    int fails = 0;
    void Check(bool ok, const std::wstring& name) {
        out += (ok ? L"OK   " : L"FAIL ") + name + L"\r\n";
        if (!ok) ++fails;
    }
};

int Shots(const std::wstring& dir) {
    g_shotMode = true;
    toast::SetExcludeFromCapture(false);
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring work = util::Join(tmp, L"FeatherCaptureShot");
    SHCreateDirectoryExW(nullptr, work.c_str(), nullptr);
    DeleteFileW(util::Join(work, L"index.db").c_str());
    idx::OpenAt(util::Join(work, L"index.db"));
    Cfg().saveDir = util::Join(work, L"captures");
    Cfg().subfolder = 0;
    Report rep;
    auto shot = [&](const wchar_t* name, bool ok) { rep.Check(ok, std::wstring(L"화면 ") + name); };
    img::Image sample = SampleImage();
    rep.Check(!sample.empty() && sample.w == 960, L"보기 그림 만들기");
    // 글자가 실제로 그려졌는지 (흰색이 아닌 점)
    size_t ink = 0;
    for (auto p : sample.px) if ((p & 0xFFFFFF) != 0xFFFFFF) ++ink;
    rep.Check(ink > 5000, L"글자 합치기(Direct2D → 그림)");
    // 저장·색인
    store::Meta meta;
    meta.app = L"selftest";
    meta.title = L"깃털찰칵 설정";
    meta.url = L"https://featherx.example/capture";
    meta.timeMs = idx::NowMs();
    std::wstring saved = store::SaveCapture(sample, meta);
    idx::Rec rec;
    rep.Check(!saved.empty() && idx::Get(saved, rec) && rec.app == L"selftest", L"자동 저장·공용 색인 등록");
    store::Meta back;
    rep.Check(store::ReadSource(saved, back) && back.url == meta.url, L"PNG 안 출처 기록");
    // 편집 저장·원본 보관
    img::Image edited = sample;
    img::Fill(edited, RECT{0, 0, 40, 40}, 0xFFF04452);
    rep.Check(store::SaveEdited(saved, edited) && !store::OriginalOf(saved).empty(), L"편집 바로 반영·원본 보관");
    rep.Check(store::RestoreOriginal(saved), L"원본으로 되돌리기");
    {   // 편집 창 캡처 목록: 새 캡처가 맨 위, 골라서 편집, 도형째 맡겨 두기
        store::Meta m2 = meta;
        m2.app = L"selftest2";
        m2.timeMs = meta.timeMs + 1000;
        std::wstring saved2 = store::SaveCapture(img::Scale(sample, sample.w / 2, sample.h / 2), m2);
        std::wstring why;
        bool ok = !saved2.empty() && editor::SelfCheck(saved, saved2, why);
        rep.Check(ok, L"캡처 목록에서 골라 편집" + (why.empty() ? L"" : L" — " + why));
    }
    // 증빙 띠
    img::Image ev = fx::EvidenceBand(sample, meta, fx::PixelSha(sample));
    rep.Check(ev.w == sample.w && ev.h > sample.h + 40, L"증빙 띠");
    fx::DecorOptions dop;
    dop.balance = false;
    img::Image dec = fx::Decorate(sample, dop);
    rep.Check(dec.w == sample.w + 96 && dec.h == sample.h + 96, L"꾸미기 크기");
    img::Image merged = fx::Merge({sample, sample}, true, 10);
    rep.Check(merged.h == sample.h * 2 + 10, L"이어 붙이기");
    img::Image changed = sample;
    img::Fill(changed, RECT{300, 300, 360, 340}, 0xFF000000);
    double ratio = 0;
    std::vector<RECT> boxes;
    fx::DiffHighlight(sample, changed, &ratio, &boxes);
    rep.Check(ratio > 0.001 && boxes.size() == 1, L"전후 비교 바뀐 곳 찾기");
    rep.Check(watch::ShouldSave(0.05, 0.0, 1) && !watch::ShouldSave(0.05, 0.05, 1) && !watch::ShouldSave(0.001, 0, 1), L"변화 감지 판단");
    rep.Check(replay::TrimCount({{0, 100}, {5000, 100}, {9000, 100}}, 10000, 6, 1000) == 1 &&
                  replay::TrimCount({{9000, 600}, {9500, 600}}, 10000, 10, 1000) == 1, L"되감기 보관 한도");
    // 문서
    std::vector<docs::HwpxItem> items = {{sample, L"그림 1. 설정 화면", L"설명"}, {ev, L"그림 2. 증빙", L""}};
    auto names = docs::ZipNames(docs::BuildHwpx(L"자체 시험", items));
    rep.Check(std::find(names.begin(), names.end(), "Contents/section0.xml") != names.end(), L"HWPX 만들기");
    auto pn = docs::ZipNames(docs::BuildPptx(L"자체 시험", items));
    rep.Check(std::find(pn.begin(), pn.end(), "ppt/slides/slide2.xml") != pn.end(), L"PowerPoint 만들기");
    rep.Check(docs::BuildPdf({sample, ev}).size() > 1000, L"PDF 만들기");
    rep.Check(hwp::NextFigureNumber(L"그림 1. 가\n그림 12) 나\n그림표") == 13, L"한글 캡션 번호 잇기");
    // 개인정보
    rep.Check(!pii::FindInText(L"담당자 홍길동 010-1234-5678").empty() && !pii::FindInText(L"입금 계좌 국민 123456-01-234567").empty(),
              L"개인정보 찾기(휴대폰·계좌)");
    // 글자 인식 (윈도 엔진)
    if (ocr::Available()) {
        ocr::Result r = ocr::Recognize(sample);
        rep.Check(util::ContainsNoCase(r.Text(true), L"FEATHER"), L"윈도 글자 인식 (" + ocr::EngineLanguage() + L")");
    } else {
        rep.Check(true, L"윈도 글자 인식 엔진 없음 (건너뜀)");
    }
    // 깃털파인더 연동 표본: 실제 저장·판독 흐름으로 PNG·JPG·BMP를 만들고 공용 색인과 함께 내보냄
    // (깃털파인더 시험이 이 파일로 그림 안 기록·공용 색인을 읽음 — shots/interop)
    std::vector<std::wstring> interop;
    if (ocr::Available()) {
        int fmt0 = Cfg().format;
        bool embed0 = Cfg().embedOcr, ocr0 = Cfg().ocrEnabled;
        Cfg().embedOcr = true;
        Cfg().ocrEnabled = true;
        const wchar_t* fmtName[] = {L"PNG", L"JPG", L"BMP"};
        for (int f = 0; f < 3; ++f) {
            Cfg().format = f;
            store::Meta m = meta;
            m.app = L"interop";
            m.title = std::wstring(L"연동 표본 ") + fmtName[f] + L" \"따옴표\" & <꺾쇠>";
            m.timeMs = idx::NowMs();
            std::wstring p = store::SaveCapture(sample, m);
            if (!p.empty()) ocrq::ProcessNow(p);
            idx::Rec ir;
            std::string json;
            bool embedded = f == 2 || store::ReadEmbeddedOcr(p, json);   // BMP는 기록할 곳이 없음 → 색인만
            rep.Check(!p.empty() && idx::Get(p, ir) && ir.ocrState == idx::OcrDone && !ir.words.empty() && embedded,
                      std::wstring(L"깃털파인더 연동 표본 ") + fmtName[f]);
            if (!p.empty()) interop.push_back(p);
        }
        Cfg().format = fmt0;
        Cfg().embedOcr = embed0;
        Cfg().ocrEnabled = ocr0;
    }
    // AI 모듈
    if (ai::Available()) {
        img::Image bg = sample;
        bool removed = ai::RemoveBackground(bg);
        img::Image up;
        rep.Check(removed && ai::Upscale2x(sample, up) && up.w == sample.w * 2, L"AI 편집 모듈");
    } else {
        rep.Check(true, L"AI 편집 모듈 없음 (건너뜀)");
    }
    // 화면
    RECT virt{0, 0, sample.w, sample.h};
    auto snap = cap::FromImage(sample, virt);
    shot(L"선택", ov::Shot(snap, util::Join(dir, L"01-선택 화면.png")));
    shot(L"편집", editor::Shot(sample, util::Join(dir, L"02-편집 창.png"), 0));
    shot(L"편집 새 도구", editor::Shot(sample, util::Join(dir, L"02b-편집 창 새 도구.png"), 2));
    shot(L"편집 글자 칸", editor::Shot(sample, util::Join(dir, L"03-편집 창 글자 뽑기.png"), 1));
    shot(L"미리보기", toast::ShotPreview(sample, util::Join(dir, L"04-미리보기.png")));
    shot(L"알림", toast::ShotNotice(util::Join(dir, L"05-알림.png")));
    shot(L"핀", pin::Shot(img::Crop(sample, RECT{240, 150, 700, 300}), util::Join(dir, L"06-화면 고정.png")));
    shot(L"보관함", library::Shot(util::Join(dir, L"07-보관함.png")));
    shot(L"처음 설정", settingswnd::Shot(-1, util::Join(dir, L"07a-처음 설정.png")));
    shot(L"설정 기본 동작", settingswnd::Shot(settingswnd::PageBasic, util::Join(dir, L"07b-설정 기본 동작.png")));
    shot(L"설정 저장", settingswnd::Shot(settingswnd::PageSave, util::Join(dir, L"08-설정 저장.png")));
    shot(L"설정 단축키", settingswnd::Shot(settingswnd::PageKeys, util::Join(dir, L"09-설정 단축키.png")));
    shot(L"설정 글자 인식", settingswnd::Shot(settingswnd::PageOcr, util::Join(dir, L"10-설정 글자 인식.png")));
    shot(L"전후 비교", compare::Shot(sample, changed, util::Join(dir, L"11-전후 비교.png")));
    shot(L"판서 막대", drawboard::ShotToolbar(util::Join(dir, L"12-화면 판서 막대.png")));
    shot(L"되감기", replay::Shot(util::Join(dir, L"13-되감기.png")));
    ui::ShotAsk(nullptr, util::Join(dir, L"14-증빙 PDF 묻기.png"));
    {
        POINT p{400, 700};
        ui::ShotMenu(nullptr, p, TrayItems(), true, util::Join(dir, L"15-알림 영역 메뉴.png"));
    }
    {
        ui::DialogSpec spec;
        spec.emoji = L"1F463";
        spec.title = L"5단계 매뉴얼 만들기";
        spec.body = L"누른 곳에 번호를 넣은 그림과 설명으로 문서를 만듦";
        spec.options = {{1, L"1F4C4", L"한글 문서로", L"열린 한글 문서에 넣고, 닫혀 있으면 HWPX 파일로 만듦"},
                        {2, L"1F4CA", L"PowerPoint로", L"쪽마다 제목·그림·설명"},
                        {3, L"1F4D1", L"PDF로", L"한 파일로 묶음"}};
        spec.buttons = {{9, L"닫기"}};
        ui::ShotDialog(nullptr, spec, util::Join(dir, L"16-단계 캡처 내보내기.png"));
    }
    // 결과
    std::string u8 = "\xEF\xBB\xBF" + util::ToUtf8(rep.out + L"\r\n통과 " + std::to_wstring(std::count(rep.out.begin(), rep.out.end(), L'\n') - rep.fails) +
                                                    L" · 실패 " + std::to_wstring(rep.fails) + L"\r\n");
    img::WriteFileAtomic(util::Join(dir, L"selftest.txt"), std::vector<uint8_t>(u8.begin(), u8.end()));
    editor::CloseAll();
    idx::Close();
    // 연동 표본 내보내기: 색인을 닫아(WAL 정리) 그림과 함께 복사 — 그림은 고친 시각 그대로
    if (!interop.empty()) {
        std::wstring out = util::Join(dir, L"interop");
        SHCreateDirectoryExW(nullptr, out.c_str(), nullptr);
        CopyFileW(util::Join(work, L"index.db").c_str(), util::Join(out, L"image-text.db").c_str(), FALSE);
        std::wstring list;
        for (auto& p : interop) {
            std::wstring name = p.substr(p.find_last_of(L"\\/") + 1);
            CopyFileW(p.c_str(), util::Join(out, name).c_str(), FALSE);
            list += p + L"\t" + name + L"\r\n";
        }
        std::string u = util::ToUtf8(list);
        img::WriteFileAtomic(util::Join(out, L"paths.txt"), std::vector<uint8_t>(u.begin(), u.end()));
    }
    return rep.fails;
}

} // namespace

HWND Hwnd() { return g_main; }

void Command(int cmd) {
    using P = ov::Purpose;
    g_lastCmd = GetTickCount64();
    if (ov::Active()) return;
    switch (cmd) {
    case CmdRegion: StartOverlay(P::Capture); break;
    case CmdFreeform: StartOverlay(P::Freeform); break;
    case CmdElement: StartOverlay(P::Element); break;
    case CmdWindow: StartOverlay(P::Window); break;
    case CmdFull: CaptureRect(img::VirtualScreen()); break;
    case CmdMonitor: CaptureRect(MonitorUnderMouse()); break;
    case CmdScroll: if (scroll::Active()) scroll::Finish(); else StartOverlay(P::Scroll); break;
    case CmdFixed: StartOverlay(P::Fixed); break;
    case CmdLast: {
        RECT r = Cfg().lastRegion;
        if (r.right - r.left > 2 && r.bottom - r.top > 2) CaptureRect(r);
        else StartOverlay(P::Capture);
        break;
    }
    case CmdOcr: StartOverlay(P::Ocr); break;
    case CmdColor: StartOverlay(P::Color); break;
    case CmdPin: g_pinNext = true; StartOverlay(P::Capture); break;
    case CmdLibrary: library::Show(); break;
    case CmdDraw: drawboard::Start(); break;
    case CmdRewind:
        replay::Show([](const img::Image& im, RECT v) {
            auto snap = cap::FromImage(im, v);
            snap->meta.timeMs = idx::NowMs();
            ov::Start(ov::Purpose::Capture, snap, [](ov::Result& r) { OnOverlay(r); });
        });
        break;
    case CmdDelay:
        g_delayLeft = std::max(1, Cfg().delaySeconds);
        toast::Notice(L"23F1", std::to_wstring(g_delayLeft) + L"초 뒤 캡처 — 메뉴나 말풍선을 띄워 두기", 2);
        SetTimer(g_main, 100, 1000, nullptr);
        break;
    case CmdSteps: if (steps::Active()) steps::Finish(); else steps::Start(); break;
    case CmdWatch: if (watch::Active()) watch::Finish(); else StartOverlay(P::Watch); break;
    case CmdCompare: if (compare::HasBefore()) compare::TakeAfter(); else StartOverlay(P::Compare); break;
    case CmdEvidence: StartOverlay(P::Evidence); break;
    case CmdMulti: StartOverlay(P::Multi); break;
    case CmdSettings: settingswnd::Show(0); break;
    }
}

int Main(HINSTANCE inst, const std::wstring& cmdline) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto args = SplitArgs(L"x " + cmdline);
    if (!args.empty()) args.erase(args.begin());
    std::wstring shotDir;
    for (size_t i = 0; i < args.size(); ++i)
        if (util::Lower(args[i]) == L"/shot") shotDir = i + 1 < args.size() ? args[i + 1] : L"shots";
    bool quit = false;
    for (auto& a : args) quit |= util::Lower(a) == L"/quit" || util::Lower(a) == L"/unhook";
    // 설치 프로그램이 부르는 설정 명령 (바로 끝남)
    {
        bool handled = false;
        for (size_t i = 0; i < args.size(); ++i) {
            std::wstring a = util::Lower(args[i]);
            std::wstring v = i + 1 < args.size() ? util::Lower(args[i + 1]) : L"";
            if (a == L"/setautostart" && !v.empty()) { settingswnd::SetAutoStart(v == L"on"); handled = true; ++i; }
            else if (a == L"/setprtscn" && !v.empty()) {
                Cfg().Load();
                Cfg().usePrintScreen = v == L"on";
                Cfg().Save();
                handled = true;
                ++i;
            } else if (a == L"/unhook") settingswnd::SetAutoStart(false);
        }
        if (handled) {
            // 떠 있는 깃털찰칵이 있으면 바뀐 설정을 다시 읽도록 알림
            if (HWND other = FindWindowW(kMainClass, nullptr)) {
                std::wstring s = L"/reload";
                COPYDATASTRUCT cd{1, (DWORD)((s.size() + 1) * sizeof(wchar_t)), (void*)s.c_str()};
                DWORD_PTR res = 0;
                SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 3000, &res);
            }
            return 0;
        }
    }

    HANDLE mutex = nullptr;
    if (shotDir.empty()) {
        mutex = CreateMutexW(nullptr, TRUE, L"FeatherCapture.SingleInstance");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND other = FindWindowW(kMainClass, nullptr);
            if (other) {
                // 떠 있는 쪽이 영역 지정 화면·편집 창을 앞으로 띄울 수 있게 먼저 허락
                DWORD pid = 0;
                GetWindowThreadProcessId(other, &pid);
                AllowSetForegroundWindow(pid ? pid : ASFW_ANY);
                std::wstring s = cmdline;
                COPYDATASTRUCT cd{1, (DWORD)((s.size() + 1) * sizeof(wchar_t)), (void*)s.c_str()};
                DWORD_PTR res = 0;
                SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 3000, &res);
            }
            if (mutex) CloseHandle(mutex);
            return 0;
        }
        if (quit) { if (mutex) CloseHandle(mutex); return 0; }
    }

    OleInitialize(nullptr);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    gfx::Init();
    Cfg().Load();
    ApplyTheme();

    WNDCLASSW wc{};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = inst;
    wc.lpszClassName = kMainClass;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, kMainClass, APP_NAME, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    ChangeWindowMessageFilterEx(g_main, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    pin::SetEditHandler([](const img::Image& im, const std::wstring& path) {
        if (!path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) { editor::OpenFile(path); return; }
        editor::Args a;
        a.doc.base = im;
        a.meta.timeMs = idx::NowMs();
        editor::Open(std::move(a));
    });
    settingswnd::SetApplyHandler([] { ApplySettings(); });
    editor::SetCaptureHandler([](int c) { Command(c); });
    editor::SetClosedHandler([] { MaybeExit(); });
    // 설정 창에서 새 단축키를 받는 동안은 등록한 단축키를 잠시 풀어 둠 (안 그러면 키가 설정 창까지 오지 않음)
    settingswnd::SetSuspendHandler([](bool on) {
        if (on) { for (int c = 1; c < CmdCount; ++c) UnregisterHotKey(g_main, c); }
        else RegisterKeys(false);
    });

    if (!shotDir.empty()) {
        int fails = Shots(shotDir);
        DestroyWindow(g_main);
        g_main = nullptr;
        gfx::Shutdown();
        OleUninitialize();
        return fails;
    }

    idx::Open();
    if (Cfg().ocrEnabled) {
        ocrq::Start(g_main);
        if (Cfg().ocrBacklog) ocrq::ScanFolder(Cfg().SaveFolder());
    }
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    TrayAdd();
    RegisterKeys(true);
    ApplyHook();
    replay::Apply();
    SHCreateDirectoryExW(nullptr, Cfg().SaveFolder().c_str(), nullptr);

    bool tray = false;
    for (auto& a : args) tray |= util::Lower(a) == L"/tray";
    // 직접 실행하면(시작 메뉴·바탕 화면) '실행하면' 설정대로 — 윈도 시작 때 자동 실행(/tray)은 알림 영역에만
    bool direct = !tray && args.empty();
    // 처음 설정을 아직 안 했으면(새로 설치·이번 판으로 업데이트) 먼저 단축키·실행 방식을 정함
    bool setup = direct && Cfg().setupVer < 1;
    if (Cfg().fresh) {
        Cfg().Save();
        if (!direct) ShowWelcome();
        if (!ocr::KoreanAvailable()) SetTimer(g_main, 101, 9000, nullptr);
    }
    HandleArgs(args, true);
    if (setup) RunOnUi([] { settingswnd::ShowWelcome([] { LaunchAction(); }); });
    else if (direct) RunOnUi([] { LaunchAction(); });

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    if (scroll::Active()) scroll::Cancel();
    if (steps::Active()) steps::Cancel();
    if (watch::Active()) watch::Finish();
    drawboard::Stop();
    editor::CloseAll();
    pin::CloseAll();
    {   // 되감기 줄은 멈추되 설정은 그대로
        bool keep = Cfg().rewindEnabled;
        Cfg().rewindEnabled = false;
        replay::Apply();
        Cfg().rewindEnabled = keep;
    }
    if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
    for (int c = 1; c < CmdCount; ++c) UnregisterHotKey(g_main, c);
    TrayRemove();
    ocrq::Stop();
    idx::Close();
    Cfg().Save();
    DestroyWindow(g_main);
    g_main = nullptr;
    gfx::Shutdown();
    OleUninitialize();
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    return 0;
}

} // namespace app
