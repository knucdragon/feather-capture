#include "watch.h"
#include "panel.h"
#include "toast.h"
#include "settings.h"
#include "docs.h"
#include "ui.h"
#include "util.h"
#include "index.h"

namespace watch {

static const double kThreshold[3] = {0.06, 0.02, 0.008};

bool ShouldSave(double fromLast, double fromPrev, int sens) {
    sens = std::clamp(sens, 0, 2);
    // 바뀐 만큼이 기준을 넘고, 바뀌는 중(넘어가는 효과)이 아니라 멈췄을 때
    return fromLast >= kThreshold[sens] && fromPrev < 0.004;
}

namespace {

enum { BtnPause = 1, BtnSens, BtnFinish };
const UINT_PTR kTimer = 1;
const int kHotEsc = 0x5C03;

struct State {
    bool active = false, paused = false;
    RECT region{};
    store::Meta meta;
    HWND msg = nullptr;
    panel::Panel panel;
    img::Image prev, last;
    std::vector<img::Image> smalls;   // 같은 장 빼기용 작은 그림
    std::vector<std::wstring> paths;
    std::vector<img::Image> pages;
    DWORD lastSave = 0;
    int skipped = 0;
};
State* g = nullptr;

img::Image Small(const img::Image& im) {
    int w = 160, h = std::max(1, im.h * 160 / std::max(1, im.w));
    return img::Scale(im, w, h);
}

void UpdatePanel() {
    static const wchar_t* sens[3] = {L"둔하게", L"보통", L"예민하게"};
    wchar_t buf[160];
    swprintf(buf, 160, L"%s · %d장 저장%s · Esc 끝내기", g->paused ? L"멈춤" : L"바뀔 때마다 저장하는 중", (int)g->paths.size(),
             g->skipped ? (L" · 같은 장 " + std::to_wstring(g->skipped) + L"번 뺌").c_str() : L"");
    g->panel.SetStatus(buf);
    g->panel.SetButtons({{BtnSens, std::wstring(L"감도: ") + sens[std::clamp(Cfg().watchSensitivity, 0, 2)]},
                         {BtnPause, g->paused ? L"다시" : L"멈추기"},
                         {BtnFinish, L"끝내기", true}});
}

void Tick() {
    if (!g || !g->active || g->paused) return;
    img::Image f = img::GrabScreen(g->region, false);
    if (f.empty()) return;
    double fromPrev = g->prev.empty() ? 0.0 : img::DiffRatio(g->prev, f);
    double fromLast = g->last.empty() ? 1.0 : img::DiffRatio(g->last, f);
    g->prev = f;
    if (!ShouldSave(fromLast, fromPrev, Cfg().watchSensitivity)) return;
    if (GetTickCount() - g->lastSave < 1200) return;
    // 이미 저장한 장과 같으면 뺌 (앞으로 돌아간 슬라이드)
    img::Image sm = Small(f);
    for (auto& s : g->smalls)
        if (img::DiffRatio(s, sm) < 0.004) {
            ++g->skipped;
            g->last = f;
            UpdatePanel();
            return;
        }
    store::Meta m = g->meta;
    m.timeMs = idx::NowMs();
    m.source = L"feather-capture/watch";
    std::wstring p = store::SaveCapture(f, m);
    if (!p.empty()) g->paths.push_back(p);
    g->pages.push_back(f);
    g->smalls.push_back(std::move(sm));
    g->last = f;
    g->lastSave = GetTickCount();
    g->panel.SetThumb(f);
    UpdatePanel();
}

LRESULT CALLBACK MsgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimer) { Tick(); return 0; }
    if (m == WM_HOTKEY && w == kHotEsc) { Finish(); return 0; }
    return DefWindowProcW(h, m, w, l);
}

} // namespace

bool Active() { return g && g->active; }

bool Start(RECT region, store::Meta meta) {
    if (Active()) return false;
    if (!g) g = new State();
    g->paused = false;
    g->prev = {};
    g->last = {};
    g->smalls.clear();
    g->paths.clear();
    g->pages.clear();
    g->lastSave = 0;
    g->skipped = 0;
    g->region = region;
    g->meta = meta;
    WNDCLASSW wc{};
    wc.lpfnWndProc = MsgProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FeatherWatchCtl";
    RegisterClassW(&wc);
    g->msg = CreateWindowExW(0, L"FeatherWatchCtl", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    RegisterHotKey(g->msg, kHotEsc, MOD_NOREPEAT, VK_ESCAPE);
    g->active = true;
    g->panel.onClick = [](int id) {
        if (id == BtnPause) { g->paused = !g->paused; UpdatePanel(); }
        else if (id == BtnSens) { Cfg().watchSensitivity = (Cfg().watchSensitivity + 1) % 3; Cfg().Save(); UpdatePanel(); }
        else if (id == BtnFinish) Finish();
    };
    g->panel.Open(L"1F440", L"변화 감지 자동 캡처", region);
    UpdatePanel();
    Tick();   // 첫 장
    SetTimer(g->msg, kTimer, 600, nullptr);
    return true;
}

void Finish() {
    if (!Active()) return;
    g->active = false;
    KillTimer(g->msg, kTimer);
    UnregisterHotKey(g->msg, kHotEsc);
    DestroyWindow(g->msg);
    g->msg = nullptr;
    g->panel.Close();
    if (g->pages.empty()) return;
    ui::DialogSpec spec;
    spec.emoji = L"1F440";
    spec.title = std::to_wstring(g->pages.size()) + L"장을 저장함";
    spec.body = L"바뀔 때마다 찍은 화면은 저장 폴더에 있음. 한 PDF 파일로 묶을 수 있음";
    spec.buttons = {{2, L"닫기"}, {1, L"PDF로 묶기", ui::BtnStyle::Primary}};
    spec.defaultId = 1;
    spec.cancelId = 2;
    if (ui::ShowDialog(nullptr, spec) == 1) {
        std::wstring dir = util::Join(Cfg().SaveFolder(), L"변화 감지");
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        std::wstring p = util::Join(dir, L"변화 감지_" + store::FormatTime(0, L"yyyy-MM-dd_HHmmss") + L".pdf");
        docs::PdfOptions o;
        o.landscape = g->region.right - g->region.left > g->region.bottom - g->region.top;
        if (docs::WritePdf(p, g->pages, o))
            toast::Notice(L"1F4D1", L"PDF로 묶음 — " + util::FileName(p), 6, L"열기", [p] { ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
        else ui::Info(nullptr, L"PDF를 만들지 못함", p, true, L"26A0");
    }
    g->pages.clear();
    g->smalls.clear();
}

} // namespace watch
