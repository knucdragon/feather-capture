#include "gfx.h"
#include <cmath>
#include "util.h"
#include <dwmapi.h>
#include <uxtheme.h>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "dwmapi.lib")

namespace gfx {

namespace {
Com<ID2D1Factory1> g_d2d;
Com<IDWriteFactory> g_dw;
Com<IWICImagingFactory> g_wic;
Com<IDWriteFontCollection> g_fonts; // 동봉 글꼴만 (작게 만들어 빨리 열림 · 없는 글자는 윈도 글꼴로 자동 대체)
bool g_bodyBundled = false, g_titleBundled = false;
std::vector<std::wstring> g_fontFiles;   // 이름 바꾸기 칸(윈도 입력 상자)용으로 필요할 때 등록
bool g_gdiFontsAdded = false;
Com<IDWriteInMemoryFontFileLoader> g_memLoader;
std::wstring g_body = L"Malgun Gothic", g_title;
bool g_dark = false;

// 토스 디자인 색 체계 (밝은 테마)
const Palette kLight = {
    0xFFFFFF, 0xF9FAFB, 0xF2F4F6, 0xE5E8EB,   // bg bgSub bgBar line
    0x191F28, 0x4E5968, 0x8B95A1, 0xC9CED4,   // text text2 text3 disabled
    0x3182F6, 0x1B64DA, 0xE8F3FF, 0xFFFFFF,   // accent accentHover accentSoft onAccent
    0xCFE3FF, 0xE9EDF2, 0xF2F4F6, 0xE5E8EB,   // select selectIdle hover hoverStrong
    0xF04452, 0xFFEEF0, 0xFFE3E5,             // danger dangerSoft dangerSoftHover
    0x9AA3AE, 0x191F28, 0xFFFFFF, 0x000000,   // hiddenText overlay overlayText shadow
};
// 어두운 테마
const Palette kDark = {
    0x17171C, 0x1E1E24, 0x202027, 0x2E2F37,
    0xECEEF1, 0xB0B8C1, 0x7E8794, 0x4B505A,
    0x4593FC, 0x5BA0FF, 0x1B2A44, 0xFFFFFF,
    0x1F3A63, 0x2A2D35, 0x222228, 0x30323A,
    0xFF5B6B, 0x3A1F25, 0x4A262E,
    0x6E7783, 0xF2F4F6, 0x191F28, 0x000000,
};

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return util::Parent(std::wstring(buf, n));
}

bool HasFamily(IDWriteFontCollection* col, const wchar_t* name) {
    if (!col) return false;
    UINT32 idx = 0; BOOL exists = FALSE;
    return SUCCEEDED(col->FindFamilyName(name, &idx, &exists)) && exists;
}

void PickFamilies() {
    Com<IDWriteFontCollection> sys;
    g_dw->GetSystemFontCollection(sys.Put(), FALSE);
    g_bodyBundled = HasFamily(g_fonts.Get(), L"Pretendard");
    g_titleBundled = HasFamily(g_fonts.Get(), L"Paperlogy");
    if (g_bodyBundled || HasFamily(sys.Get(), L"Pretendard")) g_body = L"Pretendard";
    else if (HasFamily(sys.Get(), L"Pretendard Variable")) g_body = L"Pretendard Variable";
    else g_body = L"Malgun Gothic";
    if (g_titleBundled || HasFamily(sys.Get(), L"Paperlogy")) g_title = L"Paperlogy";
    else g_title = g_body;
}

// 동봉 글꼴 파일만으로 글꼴 모음을 만듦 (시스템 글꼴 전체를 다시 묶지 않아 시작이 빠름)
template <class AddFiles>
void BuildCollection(AddFiles add) {
    Com<IDWriteFactory5> f5;
    if (FAILED(g_dw.As(f5))) return;
    Com<IDWriteFontSetBuilder1> builder;
    if (FAILED(f5->CreateFontSetBuilder(builder.Put()))) return;
    if (!add(f5.Get(), builder.Get())) return;
    Com<IDWriteFontSet> set;
    Com<IDWriteFontCollection1> col1;
    if (SUCCEEDED(builder->CreateFontSet(set.Put())) && SUCCEEDED(f5->CreateFontCollectionFromFontSet(set.Get(), col1.Put())))
        g_fonts = Com<IDWriteFontCollection>(col1.Detach());
}

void LoadFontsFromFolder() {
    std::wstring dir = util::Join(ExeDir(), L"fonts");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(util::Join(dir, L"*.*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring ext = util::Lower(util::Extension(fd.cFileName));
            if (ext == L"ttf" || ext == L"otf") g_fontFiles.push_back(util::Join(dir, fd.cFileName));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    BuildCollection([&](IDWriteFactory5* f5, IDWriteFontSetBuilder1* b) {
        int n = 0;
        for (auto& p : g_fontFiles) {
            Com<IDWriteFontFile> file;
            if (SUCCEEDED(f5->CreateFontFileReference(p.c_str(), nullptr, file.Put())) && SUCCEEDED(b->AddFontFile(file.Get()))) ++n;
        }
        return n > 0;
    });
}

BOOL CALLBACK EnumFontRes(HMODULE mod, LPCWSTR, LPWSTR name, LONG_PTR param) {
    if (IS_INTRESOURCE(name) || wcsncmp(name, L"FONT_", 5) != 0) return TRUE;
    reinterpret_cast<std::vector<std::wstring>*>(param)->push_back(name);
    (void)mod;
    return TRUE;
}

void LoadFontsFromResources() {
    std::vector<std::wstring> names;
    EnumResourceNamesW(nullptr, RT_RCDATA, EnumFontRes, (LONG_PTR)&names);
    BuildCollection([&](IDWriteFactory5* f5, IDWriteFontSetBuilder1* b) {
        if (!g_memLoader) {
            if (FAILED(f5->CreateInMemoryFontFileLoader(g_memLoader.Put()))) return false;
            f5->RegisterFontFileLoader(g_memLoader.Get());
        }
        int added = 0;
        for (auto& n : names) {
            HRSRC r = FindResourceW(nullptr, n.c_str(), RT_RCDATA);
            HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
            const void* data = g ? LockResource(g) : nullptr;
            if (!data) continue;
            Com<IDWriteFontFile> file;
            if (SUCCEEDED(g_memLoader->CreateInMemoryFontFileReference(f5, data, SizeofResource(nullptr, r), nullptr, file.Put())) &&
                SUCCEEDED(b->AddFontFile(file.Get())))
                ++added;
        }
        return added > 0;
    });
}

bool InitFactories() {
    if (g_d2d) return true;
    D2D1_FACTORY_OPTIONS opt{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opt, g_d2d.PutVoid()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(g_dw.Put())))) return false;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), g_wic.PutVoid());
    return true;
}

DWORD WinBuild() {
    using Fn = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    static DWORD build = [] {
        RTL_OSVERSIONINFOW v{sizeof(v)};
        if (auto fn = (Fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) fn(&v);
        return v.dwBuildNumber;
    }();
    return build;
}
} // namespace

bool Init() {
    if (!InitFactories()) return false;
    LoadFontsFromFolder();
    PickFamilies();
    return true;
}

bool InitFromResources() {
    if (!InitFactories()) return false;
    LoadFontsFromResources();
    PickFamilies();
    return true;
}

void Shutdown() {
    g_fonts.Reset();
    if (g_memLoader && g_dw) g_dw->UnregisterFontFileLoader(g_memLoader.Get());
    g_memLoader.Reset();
    g_wic.Reset(); g_dw.Reset(); g_d2d.Reset();
}
ID2D1Factory1* D2D() { return g_d2d.Get(); }
IDWriteFactory* DW() { return g_dw.Get(); }
IWICImagingFactory* WIC() { return g_wic.Get(); }
const wchar_t* BodyFont() { return g_body.c_str(); }
const wchar_t* TitleFont() { return g_title.c_str(); }
const Palette& C() { return g_dark ? kDark : kLight; }
bool IsDark() { return g_dark; }
void SetDark(bool d) { g_dark = d; AllowDarkMenus(d); }

bool SystemPrefersDark() {
    DWORD v = 1, cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &v, &cb) != ERROR_SUCCESS)
        return false;
    return v == 0;
}

static COLORREF Ref(UINT32 rgb) { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

void ApplyFrame(HWND hwnd, bool roundSmall) {
    if (!hwnd) return;
    BOOL dark = g_dark;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark))))
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark)); // 윈도 10 초기 판
    if (WinBuild() >= 22000) {
        COLORREF cap = Ref(C().bgBar), txt = Ref(C().text), border = Ref(C().line);
        DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof(cap));
        DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof(txt));
        DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
        int corner = roundSmall ? 3 /*DWMWCP_ROUNDSMALL*/ : 2 /*DWMWCP_ROUND*/;
        DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    }
}

void AllowDarkMenus(bool dark) {
    if (WinBuild() < 18362) return; // 윈도 10 1903 이전은 지원하지 않음
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetMode = int(WINAPI*)(int);
    using Flush = void(WINAPI*)();
    auto setMode = (SetMode)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (Flush)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (setMode) setMode(dark ? 2 /*ForceDark*/ : 3 /*ForceLight*/);
    if (flush) flush();
}

void EnsureGdiFonts() {
    if (g_gdiFontsAdded) return;
    g_gdiFontsAdded = true;
    for (auto& p : g_fontFiles) AddFontResourceExW(p.c_str(), FR_PRIVATE, nullptr);
}

Com<IDWriteTextFormat> Format(float size, DWRITE_FONT_WEIGHT weight, const wchar_t* family, bool noWrap, bool ellipsis) {
    Com<IDWriteTextFormat> f;
    const wchar_t* fam = family ? family : g_body.c_str();
    // 동봉한 글꼴이면 동봉 모음에서, 아니면 윈도 글꼴에서 찾음
    bool bundled = (g_bodyBundled && g_body == fam) || (g_titleBundled && g_title == fam);
    g_dw->CreateTextFormat(fam, bundled ? g_fonts.Get() : nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, size, L"ko-KR", f.Put());
    if (!f) return f;
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (noWrap) f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (ellipsis) {
        Com<IDWriteInlineObject> sign;
        g_dw->CreateEllipsisTrimmingSign(f.Get(), sign.Put());
        DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        f->SetTrimming(&t, sign.Get());
    }
    return f;
}

Com<IDWriteTextFormat> WrapFormat(float size, DWRITE_FONT_WEIGHT weight, const wchar_t* family) {
    Com<IDWriteTextFormat> f = Format(size, weight, family, false, false);
    if (!f) return f;
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    // 긴 경로처럼 띄어쓰기 없는 글도 칸 안에서 줄바꿈
    if (FAILED(f->SetWordWrapping((DWRITE_WORD_WRAPPING)2 /*EMERGENCY_BREAK*/))) f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    f->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, 1.12f, 0.9f);
    return f;
}

float MeasureText(IDWriteTextFormat* fmt, const std::wstring& s, float maxW) {
    if (!fmt || s.empty()) return 0;
    Com<IDWriteTextLayout> lay;
    if (FAILED(g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, maxW, 100.f, lay.Put()))) return 0;
    DWRITE_TEXT_METRICS m{};
    lay->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

float MeasureHeight(IDWriteTextFormat* fmt, const std::wstring& s, float width) {
    if (!fmt || s.empty()) return 0;
    Com<IDWriteTextLayout> lay;
    if (FAILED(g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, width, 100000.f, lay.Put()))) return 0;
    DWRITE_TEXT_METRICS m{};
    lay->GetMetrics(&m);
    return m.height;
}

// ── D2DWindow ──
static const wchar_t* kClass = L"FeatherD2DWindow";

static void RegisterOnce() {
    static bool done = false;
    if (done) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    wc.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                 GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);
    // 그림자 있는 팝업(메뉴)용
    wc.style = CS_DBLCLKS | CS_DROPSHADOW;
    wc.lpszClassName = L"FeatherD2DPopup";
    RegisterClassExW(&wc);
    done = true;
}

D2DWindow::~D2DWindow() {
    if (hwnd_ && IsWindow(hwnd_)) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
}

bool D2DWindow::CreateChild(HWND parent, int id, DWORD style, DWORD exStyle) {
    RegisterOnce();
    HWND h = CreateWindowExW(exStyle, kClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | style, 0, 0, 10, 10,
                             parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    if (!h) return false;
    hwnd_ = h;
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)this);
    SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)&D2DWindow::Proc);
    scale_ = pixelExact_ ? 1.f : DpiScale(h);
    return true;
}

bool D2DWindow::CreateTop(const wchar_t* title, DWORD style, DWORD exStyle, HWND owner, int x, int y, int w, int h) {
    RegisterOnce();
    bool popup = (style & WS_POPUP) && !(style & WS_CAPTION);
    HWND hw = CreateWindowExW(exStyle, popup ? L"FeatherD2DPopup" : kClass, title, style, x, y, w, h, owner, nullptr,
                              GetModuleHandleW(nullptr), nullptr);
    if (!hw) return false;
    hwnd_ = hw;
    SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)this);
    SetWindowLongPtrW(hw, GWLP_WNDPROC, (LONG_PTR)&D2DWindow::Proc);
    scale_ = pixelExact_ ? 1.f : DpiScale(hw);
    // 창 틀 계산을 새 창 프로시저로 다시 하도록
    SetWindowPos(hw, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ApplyFrame(hw, popup);
    return true;
}

float D2DWindow::ClientW() const { RECT r{}; GetClientRect(hwnd_, &r); return (r.right - r.left) / scale_; }
float D2DWindow::ClientH() const { RECT r{}; GetClientRect(hwnd_, &r); return (r.bottom - r.top) / scale_; }

void D2DWindow::ResetTarget() {
#if FE_HAS_SVG
    svgs_.clear();
    dc5_.Reset();
#endif
    brush_.Reset(); dctx_.Reset(); rt_.Reset();
}

bool D2DWindow::EnsureTarget() {
    if (rt_) return true;
    RECT rc; GetClientRect(hwnd_, &rc);
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f * scale_, 96.f * scale_);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(
        hwnd_, D2D1::SizeU(std::max<LONG>(1, rc.right), std::max<LONG>(1, rc.bottom)), D2D1_PRESENT_OPTIONS_NONE);
    if (FAILED(D2D()->CreateHwndRenderTarget(props, hp, rt_.Put()))) return false;
    rt_.As(dctx_);
#if FE_HAS_SVG
    rt_.As(dc5_); // 윈도 10 1703 이상: SVG 그리기
#endif
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), brush_.Put());
    return true;
}

LRESULT CALLBACK D2DWindow::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<D2DWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, m, w, l);
    if (m == WM_NCDESTROY) {
        LRESULT r = self->OnMessage(m, w, l);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        self->ResetTarget();
        self->hwnd_ = nullptr;
        return r;
    }
    return self->OnMessage(m, w, l);
}

LRESULT D2DWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        if (EnsureTarget()) {
            rt_->BeginDraw();
            rt_->SetTransform(D2D1::Matrix3x2F::Identity());
            rt_->Clear(Col(C().bg));
            dc_ = dctx_.Get();
            if (dc_) OnPaint(dc_);
            dc_ = nullptr;
            if (rt_->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) { ResetTarget(); OnDeviceLost(); InvalidateRect(hwnd_, nullptr, FALSE); }
        }
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_SIZE:
        if (rt_) rt_->Resize(D2D1::SizeU(std::max(1, (int)LOWORD(lp)), std::max(1, (int)HIWORD(lp))));
        Invalidate();
        return 0;
    case WM_DPICHANGED_AFTERPARENT:
    case WM_DPICHANGED:
        if (pixelExact_) return 0;   // 점 단위 창은 크기·배율을 그대로 둠
        scale_ = DpiScale(hwnd_);
        ResetTarget();
        OnDeviceLost();
        Invalidate();
        break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void D2DWindow::Fill(const D2D1_RECT_F& r, UINT32 rgb, float a) { brush_->SetColor(Col(rgb, a)); dc_->FillRectangle(r, brush_.Get()); }
void D2DWindow::FillRound(const D2D1_RECT_F& r, float rad, UINT32 rgb, float a) {
    brush_->SetColor(Col(rgb, a)); dc_->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush_.Get());
}
void D2DWindow::Stroke(const D2D1_RECT_F& r, UINT32 rgb, float w) { brush_->SetColor(Col(rgb)); dc_->DrawRectangle(r, brush_.Get(), w); }
void D2DWindow::StrokeRound(const D2D1_RECT_F& r, float rad, UINT32 rgb, float w, float a) {
    brush_->SetColor(Col(rgb, a)); dc_->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush_.Get(), w);
}
void D2DWindow::LineH(float x1, float x2, float y, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb)); dc_->DrawLine({x1, y}, {x2, y}, brush_.Get(), w);
}
void D2DWindow::LineV(float x, float y1, float y2, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb)); dc_->DrawLine({x, y1}, {x, y2}, brush_.Get(), w);
}
void D2DWindow::Line(D2D1_POINT_2F a, D2D1_POINT_2F b, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb)); dc_->DrawLine(a, b, brush_.Get(), w);
}
void D2DWindow::Text(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, UINT32 rgb, DWRITE_TEXT_ALIGNMENT align, float a) {
    if (!fmt || s.empty()) return;
    fmt->SetTextAlignment(align);
    brush_->SetColor(Col(rgb, a));
    dc_->DrawText(s.c_str(), (UINT32)s.size(), fmt, r, brush_.Get(),
                  (D2D1_DRAW_TEXT_OPTIONS)(D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT));
}
void D2DWindow::TextTop(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, UINT32 rgb, DWRITE_TEXT_ALIGNMENT align) {
    if (!fmt || s.empty()) return;
    fmt->SetTextAlignment(align);
    Com<IDWriteTextLayout> lay;
    if (FAILED(DW()->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, r.right - r.left, r.bottom - r.top, lay.Put()))) return;
    lay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    brush_->SetColor(Col(rgb));
    dc_->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED);
    dc_->DrawTextLayout({r.left, r.top}, lay.Get(), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    dc_->PopAxisAlignedClip();
}
void D2DWindow::Arc(float cx, float cy, float r, float startDeg, float sweepDeg, UINT32 rgb, float w) {
    if (sweepDeg <= 0) return;
    brush_->SetColor(Col(rgb));
    const float k = 3.14159265f / 180.f;
    float a0 = startDeg * k, a1 = (startDeg + sweepDeg) * k;
    Com<ID2D1PathGeometry> g;
    Com<ID2D1GeometrySink> sk;
    if (SUCCEEDED(D2D()->CreatePathGeometry(g.Put())) && SUCCEEDED(g->Open(sk.Put()))) {
        sk->BeginFigure(D2D1::Point2F(cx + r * std::cos(a0), cy + r * std::sin(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT seg{D2D1::Point2F(cx + r * std::cos(a1), cy + r * std::sin(a1)), D2D1::SizeF(r, r), 0.f,
                             D2D1_SWEEP_DIRECTION_CLOCKWISE, sweepDeg > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL};
        sk->AddArc(seg);
        sk->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sk->Close())) {
            Com<ID2D1StrokeStyle> st;
            D2D()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                 D2D1_LINE_JOIN_ROUND), nullptr, 0, st.Put());
            dc_->DrawGeometry(g.Get(), brush_.Get(), w, st.Get());
        }
    }
}

void D2DWindow::LineIcon(int kind, float cx, float cy, UINT32 rgb) {
    const float w = 1.5f;
    if (kind == kIconCopy) {
        // 뒤 장(왼쪽 위)은 꺾인 선, 앞 장(오른쪽 아래)은 둥근 사각형
        Line({cx - 6.5f, cy + 3.5f}, {cx - 6.5f, cy - 5.f}, rgb, w);
        Arc(cx - 4.5f, cy - 5.f, 2.f, 180, 90, rgb, w);
        Line({cx - 4.5f, cy - 7.f}, {cx + 3.5f, cy - 7.f}, rgb, w);
        StrokeRound(D2D1::RectF(cx - 3.5f, cy - 3.5f, cx + 6.5f, cy + 7.5f), 2.f, rgb, w);
    } else if (kind == kIconPaste) {
        StrokeRound(D2D1::RectF(cx - 6.f, cy - 5.5f, cx + 6.f, cy + 7.5f), 2.f, rgb, w);
        FillRound(D2D1::RectF(cx - 3.f, cy - 8.f, cx + 3.f, cy - 4.f), 1.5f, rgb);
        Line({cx - 2.5f, cy + 0.5f}, {cx + 2.5f, cy + 0.5f}, rgb, w);
        Line({cx - 2.5f, cy + 3.5f}, {cx + 1.f, cy + 3.5f}, rgb, w);
    } else if (kind == kIconUndo) {
        // 왼쪽을 가리키는 화살 + 오른쪽으로 감아 내려오는 꼬리
        Arc(cx + 1.f, cy, 4.5f, 270, 180, rgb, w);
        Line({cx + 1.f, cy - 4.5f}, {cx - 6.f, cy - 4.5f}, rgb, w);
        Line({cx + 1.f, cy + 4.5f}, {cx - 3.5f, cy + 4.5f}, rgb, w);
        Line({cx - 6.f, cy - 4.5f}, {cx - 3.f, cy - 7.5f}, rgb, w);
        Line({cx - 6.f, cy - 4.5f}, {cx - 3.f, cy - 1.5f}, rgb, w);
    }
}

void D2DWindow::Circle(float cx, float cy, float r, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb));
    dc_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush_.Get(), w);
}

void D2DWindow::Chevron(float cx, float cy, float s, int dir, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb));
    D2D1_POINT_2F a, b, c;
    float h = s / 2;
    switch (dir) {
    case 0: a = {cx - h / 2, cy - h}; b = {cx + h / 2, cy}; c = {cx - h / 2, cy + h}; break;
    case 1: a = {cx - h, cy - h / 2}; b = {cx, cy + h / 2}; c = {cx + h, cy - h / 2}; break;
    case 2: a = {cx + h / 2, cy - h}; b = {cx - h / 2, cy}; c = {cx + h / 2, cy + h}; break;
    default: a = {cx - h, cy + h / 2}; b = {cx, cy - h / 2}; c = {cx + h, cy + h / 2}; break;
    }
    Com<ID2D1PathGeometry> g;
    Com<ID2D1GeometrySink> sk;
    if (SUCCEEDED(D2D()->CreatePathGeometry(g.Put())) && SUCCEEDED(g->Open(sk.Put()))) {
        sk->BeginFigure(a, D2D1_FIGURE_BEGIN_HOLLOW);
        sk->AddLine(b);
        sk->AddLine(c);
        sk->EndFigure(D2D1_FIGURE_END_OPEN);
        sk->Close();
        Com<ID2D1StrokeStyle> st;
        D2D()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                             D2D1_LINE_JOIN_ROUND), nullptr, 0, st.Put());
        dc_->DrawGeometry(g.Get(), brush_.Get(), w, st.Get());
    }
}
void D2DWindow::Cross(float cx, float cy, float s, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb));
    float h = s / 2;
    dc_->DrawLine({cx - h, cy - h}, {cx + h, cy + h}, brush_.Get(), w);
    dc_->DrawLine({cx - h, cy + h}, {cx + h, cy - h}, brush_.Get(), w);
}
void D2DWindow::Check(float cx, float cy, float s, UINT32 rgb, float w) {
    brush_->SetColor(Col(rgb));
    float h = s / 2;
    dc_->DrawLine({cx - h, cy}, {cx - h * 0.3f, cy + h * 0.65f}, brush_.Get(), w);
    dc_->DrawLine({cx - h * 0.3f, cy + h * 0.65f}, {cx + h, cy - h * 0.6f}, brush_.Get(), w);
}

void D2DWindow::Toggle(const D2D1_RECT_F& r, bool on, bool hover) {
    const auto& c = C();
    float h = r.bottom - r.top;
    UINT32 track = on ? (hover ? c.accentHover : c.accent) : (hover ? c.text3 : c.disabled);
    FillRound(r, h / 2, track);
    float k = h - 4;
    float x = on ? r.right - 2 - k : r.left + 2;
    brush_->SetColor(Col(0xFFFFFF));
    dc_->FillEllipse(D2D1::Ellipse({x + k / 2, r.top + 2 + k / 2}, k / 2, k / 2), brush_.Get());
}

void D2DWindow::Emoji(const wchar_t* code, const D2D1_RECT_F& r, float alpha) {
    if (!code || !*code) return;
    [[maybe_unused]] float w = r.right - r.left;
    float h = r.bottom - r.top;
    if (alpha < 0.999f) dc_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                             D2D1::IdentityMatrix(), alpha), nullptr);
    bool drawn = false;
#if FE_HAS_SVG
    ID2D1SvgDocument* doc = nullptr;
    if (dc5_) {
        auto it = svgs_.find(code);
        if (it == svgs_.end()) {
            Com<ID2D1SvgDocument> d;
            std::wstring res = std::wstring(L"TF_") + code;
            HRSRC hr = FindResourceW(nullptr, res.c_str(), RT_RCDATA);
            HGLOBAL g = hr ? LoadResource(nullptr, hr) : nullptr;
            const BYTE* data = g ? (const BYTE*)LockResource(g) : nullptr;
            if (data) {
                Com<IStream> st(SHCreateMemStream(data, SizeofResource(nullptr, hr)));
                if (st) dc5_->CreateSvgDocument(st.Get(), D2D1::SizeF(40, 40), d.Put());
            }
            it = svgs_.emplace(code, d).first;
        }
        doc = it->second.Get();
    }
    if (doc) {
        D2D1_MATRIX_3X2_F old;
        dc_->GetTransform(&old);
        dc_->SetTransform(D2D1::Matrix3x2F::Scale(w / 40.f, h / 40.f) * D2D1::Matrix3x2F::Translation(r.left, r.top) * old);
        dc5_->DrawSvgDocument(doc);
        dc_->SetTransform(old);
        drawn = true;
    }
#endif
    if (!drawn) {
        // 오래된 윈도: 이모지 글꼴로 대신 그림
        unsigned cp = wcstoul(code, nullptr, 16);
        std::wstring s;
        if (cp >= 0x10000) { cp -= 0x10000; s += (wchar_t)(0xD800 + (cp >> 10)); s += (wchar_t)(0xDC00 + (cp & 0x3FF)); }
        else s += (wchar_t)cp;
        Com<IDWriteTextFormat> f = Format(h * 0.8f, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe UI Emoji", true, false);
        Text(s, f.Get(), r, C().text, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (alpha < 0.999f) dc_->PopLayer();
}

// ── 창 그림 저장 ──
bool CaptureWindowPng(HWND hwnd, const std::wstring& path, bool fromScreen) {
    if (!hwnd || !WIC()) return false;
    RECT wr{}, fr{};
    GetWindowRect(hwnd, &wr);
    if (FAILED(DwmGetWindowAttribute(hwnd, 9 /*DWMWA_EXTENDED_FRAME_BOUNDS*/, &fr, sizeof(fr)))) fr = wr;
    int W = wr.right - wr.left, H = wr.bottom - wr.top;
    if (W <= 0 || H <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, W, H);
    HGDIOBJ old = SelectObject(mem, bmp);
    if (fromScreen || !PrintWindow(hwnd, mem, 2 /*PW_RENDERFULLCONTENT*/)) BitBlt(mem, 0, 0, W, H, screen, wr.left, wr.top, SRCCOPY);
    SelectObject(mem, old);
    // 보이지 않는 창 틀(크기 조절 테두리)은 잘라냄
    int cx = fr.left - wr.left, cy = fr.top - wr.top, cw = fr.right - fr.left, ch = fr.bottom - fr.top;
    bool ok = false;
    Com<IWICBitmap> wb;
    if (SUCCEEDED(WIC()->CreateBitmapFromHBITMAP(bmp, nullptr, WICBitmapIgnoreAlpha, wb.Put()))) {
        Com<IWICBitmapClipper> clip;
        WICRect rc{std::max(0, cx), std::max(0, cy), std::min(cw, W), std::min(ch, H)};
        Com<IWICStream> st;
        Com<IWICBitmapEncoder> enc;
        Com<IWICBitmapFrameEncode> frame;
        if (SUCCEEDED(WIC()->CreateBitmapClipper(clip.Put())) && SUCCEEDED(clip->Initialize(wb.Get(), &rc)) &&
            SUCCEEDED(WIC()->CreateStream(st.Put())) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(WIC()->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.Put())) &&
            SUCCEEDED(enc->Initialize(st.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(frame.Put(), nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(rc.Width, rc.Height))) {
            WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
            frame->SetPixelFormat(&fmt);
            Com<IWICFormatConverter> conv;
            if (SUCCEEDED(WIC()->CreateFormatConverter(conv.Put())) &&
                SUCCEEDED(conv->Initialize(clip.Get(), fmt, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
                SUCCEEDED(frame->WriteSource(conv.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit()))
                ok = true;
        }
    }
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

} // namespace gfx
