#include "steps.h"
#include "capture.h"
#include "panel.h"
#include "toast.h"
#include "annot.h"
#include "settings.h"
#include "store.h"
#include "hwp.h"
#include "pptx.h"
#include "ui.h"
#include "util.h"
#include "index.h"
#include <thread>
#include <dwmapi.h>

namespace steps {

namespace {

enum { BtnFinish = 1, BtnCancel, BtnUndo };
enum { ExHwp = 1, ExPptx, ExPdf, ExImages, ExCancel };
const int kHotEsc = 0x5C02;

struct Step {
    img::Image image;     // 표시를 넣은 그림
    POINT click{};        // 화면 좌표
    std::wstring app, title, element, role;
    std::wstring path;    // 자동 저장한 파일
};

struct State {
    bool active = false;
    HHOOK hook = nullptr;
    HWND msg = nullptr;
    std::vector<Step> steps;
    panel::Panel panel;
    DWORD lastClick = 0;
};
State* g = nullptr;

void UpdatePanel() {
    wchar_t buf[128];
    swprintf(buf, 128, L"%d단계 찍음 · 누를 때마다 찍힘 · Esc 끝내기", (int)g->steps.size());
    g->panel.SetStatus(buf);
    if (!g->steps.empty()) g->panel.SetThumb(g->steps.back().image);
    std::vector<panel::Button> b;
    if (!g->steps.empty()) b.push_back({BtnUndo, L"마지막 빼기"});
    b.push_back({BtnCancel, L"그만두기"});
    b.push_back({BtnFinish, L"끝내기", true});
    g->panel.SetButtons(b);
}

// 누른 곳에 빨간 고리와 번호
img::Image Mark(const img::Image& src, POINT at, int number) {
    annot::Doc d;
    d.base = src;
    float r = std::max(18.f, std::min(src.w, src.h) / 40.f);
    annot::Shape ring;
    ring.kind = annot::Tool::Ellipse;
    ring.color = 0xF04452;
    ring.width = std::max(3.f, r / 6);
    ring.pts = {{at.x - r, at.y - r}, {at.x + r, at.y + r}};
    d.shapes.push_back(ring);
    annot::Shape n;
    n.kind = annot::Tool::Number;
    n.color = 0xF04452;
    n.fontSize = std::max(18.f, r * 0.9f);
    n.number = number;
    float nx = at.x + r * 1.1f, ny = at.y - r * 1.1f;
    if (nx + r > src.w) nx = at.x - r * 1.1f;
    if (ny - r < 0) ny = at.y + r * 1.1f;
    n.pts = {{nx, ny}};
    d.shapes.push_back(n);
    return d.Flatten();
}

std::wstring Describe(const Step& s) {
    if (!s.element.empty()) {
        std::wstring r = s.role.empty() ? L"" : L" " + s.role;
        return L"'" + s.element + L"'" + r + L" 누르기";
    }
    return (s.title.empty() ? s.app : s.title) + L" 화면에서 누르기";
}

void OnClick(POINT pt, img::Image shot, RECT rc, HWND top) {
    if (!g || !g->active) return;
    Step s;
    store::Meta m = cap::MetaOf(top);
    s.app = m.app;
    s.title = m.title;
    s.click = pt;
    int number = (int)g->steps.size() + 1;
    s.image = Mark(shot, POINT{pt.x - rc.left, pt.y - rc.top}, number);
    m.timeMs = idx::NowMs();
    m.source = L"feather-capture/steps";
    s.path = store::SaveCapture(s.image, m);
    g->steps.push_back(std::move(s));
    size_t idx = g->steps.size() - 1;
    UpdatePanel();
    // 누른 요소 이름은 뒤에서 (UI 자동화가 느릴 수 있음)
    std::thread([idx, pt] {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring role;
        std::wstring name = cap::ElementNameAt(pt, &role);
        if (SUCCEEDED(hr)) CoUninitialize();
        RunOnUi([idx, name, role] {
            if (g && idx < g->steps.size()) { g->steps[idx].element = name; g->steps[idx].role = role; }
        });
    }).detach();
}

LRESULT CALLBACK MouseHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g && g->active && (wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN)) {
        auto* m = (MSLLHOOKSTRUCT*)lp;
        if (!(m->flags & LLMHF_INJECTED) && GetTickCount() - g->lastClick > 250) {
            HWND w = WindowFromPoint(m->pt);
            HWND top = w ? GetAncestor(w, GA_ROOT) : nullptr;
            DWORD pid = 0;
            if (top) GetWindowThreadProcessId(top, &pid);
            if (top && pid != GetCurrentProcessId()) {
                g->lastClick = GetTickCount();
                // 누르기 전 모습을 바로 찍음 (작업 표시줄·바탕 화면이면 모니터 전체)
                RECT rc{};
                if (FAILED(DwmGetWindowAttribute(top, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) GetWindowRect(top, &rc);
                MONITORINFO mi{sizeof(mi)};
                GetMonitorInfoW(MonitorFromPoint(m->pt, MONITOR_DEFAULTTONEAREST), &mi);
                wchar_t cls[64] = {};
                GetClassNameW(top, cls, 64);
                if (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || IsZoomed(top)) rc = mi.rcMonitor;
                RECT clip;
                IntersectRect(&clip, &rc, &mi.rcMonitor);
                if (clip.right - clip.left > 8 && clip.bottom - clip.top > 8) {
                    auto* job = new std::tuple<POINT, img::Image, RECT, HWND>(m->pt, img::GrabScreen(clip, false), clip, top);
                    PostMessageW(g->msg, WM_APP_STEP_CLICK, 0, (LPARAM)job);
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK MsgProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_APP_STEP_CLICK) {
        auto* job = (std::tuple<POINT, img::Image, RECT, HWND>*)l;
        OnClick(std::get<0>(*job), std::move(std::get<1>(*job)), std::get<2>(*job), std::get<3>(*job));
        delete job;
        return 0;
    }
    if (m == WM_HOTKEY && w == kHotEsc) { Finish(); return 0; }
    return DefWindowProcW(h, m, w, l);
}

void Stop() {
    g->active = false;
    if (g->hook) { UnhookWindowsHookEx(g->hook); g->hook = nullptr; }
    UnregisterHotKey(g->msg, kHotEsc);
    g->panel.Close();
}

void Export(int how) {
    std::vector<hwp::Item> hitems;
    std::vector<docs::HwpxItem> ditems;
    std::vector<img::Image> pages;
    for (size_t i = 0; i < g->steps.size(); ++i) {
        const auto& s = g->steps[i];
        std::wstring cap = std::to_wstring(i + 1) + L". " + Describe(s);
        hitems.push_back({s.image, Describe(s), L""});
        ditems.push_back({s.image, cap, s.title});
        pages.push_back(s.image);
    }
    std::wstring title = L"단계 캡처 " + store::FormatTime(0, L"yyyy-MM-dd HH:mm");
    std::wstring dir = util::Join(Cfg().SaveFolder(), L"단계 캡처");
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    std::wstring stem = L"단계 캡처_" + store::FormatTime(0, L"yyyy-MM-dd_HHmmss");
    auto openFile = [](const std::wstring& p, const wchar_t* emoji, const std::wstring& msg) {
        toast::Notice(emoji, msg, 6, L"열기", [p] { ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
    };
    switch (how) {
    case ExHwp: {
        std::wstring out, err;
        auto r = hwp::Send(hitems, title, &out, &err);
        if (r == hwp::Outcome::Inserted) toast::Notice(L"1F4C4", L"한글 문서에 " + std::to_wstring(hitems.size()) + L"단계를 넣음");
        else if (r == hwp::Outcome::SavedHwpx) openFile(out, L"1F4C4", L"한글이 닫혀 있어 HWPX 파일로 만듦");
        else ui::Info(nullptr, L"한글로 보내지 못함", err, true, L"26A0");
        break;
    }
    case ExPptx: {
        std::wstring p = util::Join(dir, stem + L".pptx");
        if (docs::WritePptx(p, title, ditems)) openFile(p, L"1F4CA", L"PowerPoint 파일로 만듦");
        else ui::Info(nullptr, L"만들지 못함", p, true, L"26A0");
        break;
    }
    case ExPdf: {
        std::wstring p = util::Join(dir, stem + L".pdf");
        // 쪽마다 그림 아래 설명을 넣음
        std::vector<img::Image> withText;
        for (size_t i = 0; i < ditems.size(); ++i) {
            annot::Doc d;
            int band = 56;
            d.base = img::Image(ditems[i].image.w, ditems[i].image.h + band, 0xFFFFFFFF);
            img::Blit(d.base, ditems[i].image, 0, 0);
            annot::Shape t;
            t.kind = annot::Tool::Text;
            t.text = ditems[i].caption;
            t.fontSize = 22;
            t.color = 0x191F28;
            t.pts = {{8.f, (float)ditems[i].image.h + 12}};
            d.shapes.push_back(t);
            withText.push_back(d.Flatten());
        }
        if (docs::WritePdf(p, withText)) openFile(p, L"1F4D1", L"PDF 파일로 만듦");
        else ui::Info(nullptr, L"만들지 못함", p, true, L"26A0");
        break;
    }
    case ExImages:
        toast::Notice(L"1F5BC", L"그림 " + std::to_wstring(g->steps.size()) + L"장은 이미 저장 폴더에 저장되어 있음", 5);
        break;
    }
}

} // namespace

bool Active() { return g && g->active; }

void Start() {
    if (Active()) { Finish(); return; }
    if (!g) g = new State();
    g->steps.clear();
    if (!g->msg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = MsgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FeatherStepsCtl";
        RegisterClassW(&wc);
        g->msg = CreateWindowExW(0, L"FeatherStepsCtl", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    }
    g->hook = SetWindowsHookExW(WH_MOUSE_LL, MouseHook, GetModuleHandleW(nullptr), 0);
    if (!g->hook) { ui::Info(nullptr, L"단계 캡처를 시작하지 못함", L"마우스 누름을 지켜볼 수 없음", true, L"26A0"); return; }
    RegisterHotKey(g->msg, kHotEsc, MOD_NOREPEAT, VK_ESCAPE);
    g->active = true;
    POINT p;
    GetCursorPos(&p);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    RECT avoid = mi.rcWork;
    avoid.right -= 1;   // 오른쪽 아래 구석에 놓이게
    g->panel.onClick = [](int id) {
        if (id == BtnFinish) Finish();
        else if (id == BtnCancel) Cancel();
        else if (id == BtnUndo && g && !g->steps.empty()) { g->steps.pop_back(); UpdatePanel(); }
    };
    g->panel.Open(L"1F463", L"단계 캡처", avoid);
    UpdatePanel();
}

void Cancel() {
    if (!Active()) return;
    Stop();
    g->steps.clear();
}

void Finish() {
    if (!Active()) return;
    Stop();
    if (g->steps.empty()) return;
    ui::DialogSpec spec;
    spec.emoji = L"1F463";
    spec.title = std::to_wstring(g->steps.size()) + L"단계 매뉴얼 만들기";
    spec.body = L"누른 곳에 번호를 넣은 그림과 설명으로 문서를 만듦";
    spec.options = {{ExHwp, L"1F4C4", L"한글 문서로", L"열린 한글 문서에 넣고, 닫혀 있으면 HWPX 파일로 만듦"},
                    {ExPptx, L"1F4CA", L"PowerPoint로", L"쪽마다 제목·그림·설명 (글은 바로 고칠 수 있음)"},
                    {ExPdf, L"1F4D1", L"PDF로", L"한 파일로 묶음"},
                    {ExImages, L"1F5BC", L"그림 파일만", L"이미 저장 폴더에 저장되어 있음"}};
    spec.buttons = {{ExCancel, L"닫기"}};
    spec.cancelId = ExCancel;
    spec.defaultId = ExHwp;
    int r = ui::ShowDialog(nullptr, spec);
    if (r != ExCancel && r != 0) Export(r);
}

} // namespace steps
