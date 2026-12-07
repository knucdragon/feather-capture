#include "capture.h"
#include "index.h"
#include "util.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <uiautomation.h>
#include <thread>
#include <future>

namespace cap {

static const GUID kClsidUia = {0xff48dba4, 0x60ef, 0x4201, {0xaa, 0x87, 0x54, 0x10, 0x3e, 0xef, 0x59, 0x4e}};
static const GUID kIidUia = {0x30cbe57d, 0xd9d0, 0x452a, {0xab, 0x13, 0x7a, 0xc5, 0xac, 0x48, 0x25, 0xee}};

float ScaleAt(POINT pt) {
    HMONITOR m = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    return dx / 96.f;
}

static bool IsCloaked(HWND h) {
    int c = 0;
    return SUCCEEDED(DwmGetWindowAttribute(h, 14 /*DWMWA_CLOAKED*/, &c, sizeof(c))) && c;
}

static RECT VisibleRect(HWND h) {
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, 9 /*DWMWA_EXTENDED_FRAME_BOUNDS*/, &r, sizeof(r)))) GetWindowRect(h, &r);
    return r;
}

std::wstring ExeNameOf(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return L"";
    wchar_t buf[MAX_PATH * 2];
    DWORD n = MAX_PATH * 2;
    std::wstring name;
    if (QueryFullProcessImageNameW(p, 0, buf, &n)) name = util::StripExtension(util::FileName(std::wstring(buf, n)));
    CloseHandle(p);
    return name;
}

store::Meta MetaOf(HWND hwnd) {
    store::Meta m;
    HWND top = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    if (!top) return m;
    m.app = ExeNameOf(top);
    wchar_t t[512] = {};
    GetWindowTextW(top, t, 512);
    m.title = t;
    // 깃털 캡처 자신이나 바탕 화면이면 이름을 비움
    if (util::Lower(m.app) == L"explorer") {
        wchar_t cls[64] = {};
        GetClassNameW(top, cls, 64);
        if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")) { m.app = L"바탕화면"; m.title.clear(); }
    }
    return m;
}

static bool IsBrowser(const std::wstring& exe) {
    std::wstring e = util::Lower(exe);
    for (auto b : {L"chrome", L"msedge", L"whale", L"firefox", L"brave", L"opera", L"vivaldi", L"naver whale", L"featherbrowser"})
        if (e == b) return true;
    return false;
}

std::wstring BrowserUrl(HWND hwnd) {
    HWND top = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    if (!top || !IsBrowser(ExeNameOf(top))) return L"";
    std::wstring url;
    Com<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(kClsidUia, nullptr, CLSCTX_INPROC_SERVER, kIidUia, uia.PutVoid()))) return url;
    Com<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(top, root.Put())) || !root) return url;
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = UIA_EditControlTypeId;
    Com<IUIAutomationCondition> cond;
    uia->CreatePropertyCondition(UIA_ControlTypePropertyId, v, cond.Put());
    Com<IUIAutomationElement> edit;
    if (cond && SUCCEEDED(root->FindFirst(TreeScope_Descendants, cond.Get(), edit.Put())) && edit) {
        VARIANT val;
        VariantInit(&val);
        if (SUCCEEDED(edit->GetCurrentPropertyValue(UIA_ValueValuePropertyId, &val)) && val.vt == VT_BSTR && val.bstrVal) {
            url = val.bstrVal;
            VariantClear(&val);
        }
    }
    url = util::Trim(url);
    if (url.empty() || url.find(L' ') != std::wstring::npos || url.find(L'.') == std::wstring::npos) return L"";
    if (url.find(L"://") == std::wstring::npos) url = L"https://" + url;
    return url;
}

store::Meta Snapshot::FinalMeta(int waitMs) const {
    store::Meta m = meta;
    m.timeMs = timeMs;
    if (url.valid() && url.wait_for(std::chrono::milliseconds(waitMs)) == std::future_status::ready) m.url = url.get();
    return m;
}

static HWND DesktopListView() {
    HWND lv = nullptr;
    HWND prog = FindWindowW(L"Progman", nullptr);
    HWND def = prog ? FindWindowExW(prog, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
    if (!def) {
        // 바탕 화면 그림이 WorkerW 안에 있는 경우
        HWND w = nullptr;
        while ((w = FindWindowExW(nullptr, w, L"WorkerW", nullptr)) != nullptr) {
            def = FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr);
            if (def) break;
        }
    }
    if (def) lv = FindWindowExW(def, nullptr, L"SysListView32", nullptr);
    return lv;
}

void HideDesktopIcons(bool hide) {
    HWND lv = DesktopListView();
    if (lv) ShowWindow(lv, hide ? SW_HIDE : SW_SHOW);
}

namespace {
struct EnumCtx {
    std::vector<WinRect>* out;
    DWORD myPid;
    HWND top;
    int depth;
};

BOOL CALLBACK EnumChild(HWND h, LPARAM lp) {
    auto* c = (EnumCtx*)lp;
    if (!IsWindowVisible(h)) return TRUE;
    RECT r;
    GetWindowRect(h, &r);
    if (r.right - r.left < 8 || r.bottom - r.top < 8) return TRUE;
    // 깊이: 부모를 따라 올라가 셈
    int d = 0;
    for (HWND p = h; p && p != c->top; p = GetParent(p)) ++d;
    c->out->push_back({h, r, d, c->top});
    return TRUE;
}

BOOL CALLBACK EnumTop(HWND h, LPARAM lp) {
    auto* c = (EnumCtx*)lp;
    if (!IsWindowVisible(h) || IsIconic(h) || IsCloaked(h)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == c->myPid) return TRUE;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TRANSPARENT) && (ex & WS_EX_LAYERED)) return TRUE;   // 마우스가 통과하는 덧씌움 창
    RECT r = VisibleRect(h);
    if (r.right - r.left < 4 || r.bottom - r.top < 4) return TRUE;
    wchar_t cls[64] = {};
    GetClassNameW(h, cls, 64);
    c->out->push_back({h, r, 0, h});
    // 바탕 화면은 안쪽 창(아이콘 목록 등)을 찾지 않음
    if (wcscmp(cls, L"Progman") && wcscmp(cls, L"WorkerW") && c->out->size() < 4000) {
        EnumCtx cc{c->out, c->myPid, h, 1};
        EnumChildWindows(h, EnumChild, (LPARAM)&cc);
    }
    return TRUE;
}

BOOL CALLBACK EnumMon(HMONITOR m, HDC, LPRECT, LPARAM lp) {
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(m, &mi)) ((std::vector<RECT>*)lp)->push_back(mi.rcMonitor);
    return TRUE;
}
} // namespace

std::shared_ptr<Snapshot> Take(bool hideIcons, bool withCursor) {
    auto s = std::make_shared<Snapshot>();
    s->timeMs = idx::NowMs();
    s->foreground = GetForegroundWindow();
    s->meta = MetaOf(s->foreground);
    if (hideIcons) { HideDesktopIcons(true); Sleep(90); }
    s->virt = img::VirtualScreen();
    s->img = img::GrabScreen(s->virt, withCursor);
    if (hideIcons) HideDesktopIcons(false);
    EnumDisplayMonitors(nullptr, nullptr, EnumMon, (LPARAM)&s->monitors);
    EnumCtx c{&s->windows, GetCurrentProcessId(), nullptr, 0};
    EnumWindows(EnumTop, (LPARAM)&c);
    // 주소는 뒤에서 (UI 자동화는 몇백 밀리초 걸릴 수 있음)
    // std::async의 future는 마지막 참조가 사라질 때 작업이 끝나길 기다리므로, 약속(promise)과 떼어 낸 스레드를 씀
    HWND fg = s->foreground;
    auto prom = std::make_shared<std::promise<std::wstring>>();
    s->url = prom->get_future().share();
    std::thread([fg, prom]() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring u = BrowserUrl(fg);
        if (SUCCEEDED(hr)) CoUninitialize();
        prom->set_value(u);
    }).detach();
    return s;
}

std::shared_ptr<Snapshot> FromImage(const img::Image& im, const RECT& virt) {
    auto s = std::make_shared<Snapshot>();
    s->timeMs = idx::NowMs();
    s->virt = virt;
    s->img = im;
    EnumDisplayMonitors(nullptr, nullptr, EnumMon, (LPARAM)&s->monitors);
    if (s->monitors.empty()) s->monitors.push_back(virt);
    return s;
}

const WinRect* WindowAt(const Snapshot& s, POINT pt, bool topOnly) {
    // 가장 위 최상위 창을 먼저 찾고, 그 안에서 가장 작은(안쪽) 창
    const WinRect* top = nullptr;
    for (auto& w : s.windows) {
        if (w.depth == 0 && PtInRect(&w.rc, pt)) { top = &w; break; }
    }
    if (!top || topOnly) return top;
    const WinRect* best = top;
    long long bestArea = (long long)(top->rc.right - top->rc.left) * (top->rc.bottom - top->rc.top);
    for (auto& w : s.windows) {
        if (w.top != top->hwnd || w.depth == 0 || !PtInRect(&w.rc, pt)) continue;
        RECT clip;
        if (!IntersectRect(&clip, &w.rc, &top->rc)) continue;
        long long a = (long long)(w.rc.right - w.rc.left) * (w.rc.bottom - w.rc.top);
        if (a < bestArea) { best = &w; bestArea = a; }
    }
    return best;
}

void FetchElements(HWND top, std::function<void(HWND, std::vector<RECT>)> done) {
    std::thread([top, done]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::vector<RECT> rects;
        Com<IUIAutomation> uia;
        if (SUCCEEDED(CoCreateInstance(kClsidUia, nullptr, CLSCTX_INPROC_SERVER, kIidUia, uia.PutVoid()))) {
            Com<IUIAutomationElement> root;
            Com<IUIAutomationCacheRequest> cache;
            Com<IUIAutomationCondition> cond;
            if (SUCCEEDED(uia->ElementFromHandle(top, root.Put())) && root && SUCCEEDED(uia->CreateCacheRequest(cache.Put())) &&
                SUCCEEDED(uia->get_ControlViewCondition(cond.Put()))) {
                cache->AddProperty(UIA_BoundingRectanglePropertyId);
                cache->put_TreeScope(TreeScope_Element);
                Com<IUIAutomationElementArray> arr;
                if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, cond.Get(), cache.Get(), arr.Put())) && arr) {
                    int n = 0;
                    arr->get_Length(&n);
                    n = std::min(n, 6000);
                    for (int i = 0; i < n; ++i) {
                        Com<IUIAutomationElement> e;
                        if (FAILED(arr->GetElement(i, e.Put())) || !e) continue;
                        RECT r{};
                        if (SUCCEEDED(e->get_CachedBoundingRectangle(&r)) && r.right - r.left >= 6 && r.bottom - r.top >= 6) rects.push_back(r);
                    }
                }
            }
        }
        CoUninitialize();
        RunOnUi([top, done, rects]() { done(top, rects); });
    }).detach();
}

std::wstring ElementNameAt(POINT pt, std::wstring* role) {
    std::wstring name;
    Com<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(kClsidUia, nullptr, CLSCTX_INPROC_SERVER, kIidUia, uia.PutVoid()))) return name;
    Com<IUIAutomationElement> e;
    if (FAILED(uia->ElementFromPoint(pt, e.Put())) || !e) return name;
    BSTR b = nullptr;
    if (SUCCEEDED(e->get_CurrentName(&b)) && b) { name = b; SysFreeString(b); }
    if (role) {
        CONTROLTYPEID t = 0;
        e->get_CurrentControlType(&t);
        switch (t) {
        case UIA_ButtonControlTypeId: *role = L"단추"; break;
        case UIA_HyperlinkControlTypeId: *role = L"링크"; break;
        case UIA_MenuItemControlTypeId: *role = L"메뉴"; break;
        case UIA_TabItemControlTypeId: *role = L"탭"; break;
        case UIA_EditControlTypeId: *role = L"입력 칸"; break;
        case UIA_CheckBoxControlTypeId: *role = L"확인란"; break;
        case UIA_ListItemControlTypeId: *role = L"목록 항목"; break;
        case UIA_TreeItemControlTypeId: *role = L"트리 항목"; break;
        case UIA_ComboBoxControlTypeId: *role = L"선택 상자"; break;
        case UIA_RadioButtonControlTypeId: *role = L"선택 단추"; break;
        default: role->clear();
        }
    }
    name = util::Trim(name);
    if (name.size() > 60) name = name.substr(0, 60) + L"…";
    return name;
}

void ForceForeground(HWND hwnd) {
    if (GetForegroundWindow() == hwnd) return;
    HWND fg = GetForegroundWindow();
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0, me = GetCurrentThreadId();
    if (fgThread && fgThread != me) AttachThreadInput(me, fgThread, TRUE);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);
    if (fgThread && fgThread != me) AttachThreadInput(me, fgThread, FALSE);
}

} // namespace cap
