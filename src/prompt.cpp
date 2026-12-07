#include "prompt.h"
#include "util.h"
#include <shobjidl.h>
#include <dwmapi.h>

namespace ui {

using namespace gfx;

namespace {

class AskWindow : public D2DWindow {
public:
    AskWindow(const std::wstring& e, const std::wstring& t, const std::wstring& b, std::vector<AskField>& f, const std::wstring& ok)
        : emoji_(e), title_(t), body_(b), fields_(f), ok_(ok) {}

    bool Build(HWND owner) {
        owner_ = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
        POINT c = Center(owner_);
        if (!CreateTop(APP_NAME, WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, owner_, c.x - 50, c.y - 50, 100, 100)) return false;
        Layout();
        int w = PxI(W_), h = PxI(H_);
        MARGINS m{1, 1, 1, 1};
        DwmExtendFrameIntoClientArea(hwnd_, &m);
        SetWindowPos(hwnd_, nullptr, c.x - w / 2, c.y - h / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        EnsureGdiFonts();
        font_ = CreateFontW(-PxI(14.f), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, BodyFont());
        for (size_t i = 0; i < fields_.size(); ++i) {
            D2D1_RECT_F r = editR_[i];
            DWORD st = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (fields_[i].password ? ES_PASSWORD : 0);
            HWND e = CreateWindowExW(0, L"EDIT", fields_[i].value.c_str(), st, PxI(r.left + 10), PxI(r.top + 8), PxI(r.right - r.left - 20),
                                     PxI(r.bottom - r.top - 16), hwnd_, (HMENU)(INT_PTR)(100 + i), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(e, WM_SETFONT, (WPARAM)font_, TRUE);
            SendMessageW(e, EM_SETCUEBANNER, TRUE, (LPARAM)fields_[i].placeholder.c_str());
            SetWindowSubclass(e, EditProc, 1, (DWORD_PTR)this);
            edits_.push_back(e);
        }
        return true;
    }

    bool Run() {
        bool reenable = owner_ && IsWindowEnabled(owner_);
        if (reenable) EnableWindow(owner_, FALSE);
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        if (!edits_.empty()) { SetFocus(edits_[0]); SendMessageW(edits_[0], EM_SETSEL, 0, -1); }
        MSG m;
        while (!done_ && hwnd_) {
            BOOL r = GetMessageW(&m, nullptr, 0, 0);
            if (r == 0) { PostQuitMessage((int)m.wParam); break; }
            if (r < 0) break;
            if (m.message == WM_KEYDOWN && m.wParam == VK_TAB && IsChild(hwnd_, m.hwnd)) {
                size_t i = 0;
                while (i < edits_.size() && edits_[i] != m.hwnd) ++i;
                bool back = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                size_t n = edits_.size();
                if (n) { size_t j = back ? (i + n - 1) % n : (i + 1) % n; SetFocus(edits_[j]); SendMessageW(edits_[j], EM_SETSEL, 0, -1); }
                continue;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (ok) for (size_t i = 0; i < edits_.size() && i < fields_.size(); ++i) {
            int n = GetWindowTextLengthW(edits_[i]);
            std::wstring s(n, L'\0');
            GetWindowTextW(edits_[i], s.data(), n + 1);
            fields_[i].value = s;
        }
        if (reenable) EnableWindow(owner_, TRUE);
        if (owner_ && IsWindowVisible(owner_)) SetActiveWindow(owner_);
        if (hwnd_) DestroyWindow(hwnd_);
        if (font_) DeleteObject(font_);
        return ok;
    }

    bool ok = false;

protected:
    static POINT Center(HWND owner) {
        RECT r;
        if (owner && IsWindowVisible(owner)) GetWindowRect(owner, &r);
        else {
            POINT p;
            GetCursorPos(&p);
            MONITORINFO mi{sizeof(mi)};
            GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
            r = mi.rcWork;
        }
        return {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    }

    static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
        auto* self = (AskWindow*)ref;
        if (m == WM_KEYDOWN && w == VK_RETURN) { self->ok = true; self->done_ = true; return 0; }
        if (m == WM_KEYDOWN && w == VK_ESCAPE) { self->done_ = true; return 0; }
        if (m == WM_CHAR && (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB)) return 0;
        if (m == WM_SETFOCUS || m == WM_KILLFOCUS) InvalidateRect(GetParent(h), nullptr, FALSE);
        return DefSubclassProc(h, m, w, l);
    }

    void Layout() {
        const float pad = 24;
        W_ = 440;
        float inner = W_ - pad * 2, y = pad;
        auto fT = WrapFormat(18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
        auto fB = WrapFormat(13.5f);
        if (!emoji_.empty()) { emojiR_ = D2D1::RectF(pad, y, pad + 36, y + 36); y += 36 + 12; }
        float th = MeasureHeight(fT.Get(), title_, inner);
        titleR_ = D2D1::RectF(pad, y, pad + inner, y + th);
        y += th;
        if (!body_.empty()) {
            y += 8;
            float bh = MeasureHeight(fB.Get(), body_, inner);
            bodyR_ = D2D1::RectF(pad, y, pad + inner, y + bh);
            y += bh;
        }
        y += 16;
        labelR_.clear();
        editR_.clear();
        for (auto& f : fields_) {
            if (!f.label.empty()) { labelR_.push_back(D2D1::RectF(pad, y, pad + inner, y + 20)); y += 24; }
            else labelR_.push_back({});
            editR_.push_back(D2D1::RectF(pad, y, pad + inner, y + 40));
            y += 40 + 12;
        }
        y += 8;
        float bw = 92, bh = 40;
        okR_ = D2D1::RectF(W_ - pad - bw, y, W_ - pad, y + bh);
        cancelR_ = D2D1::RectF(okR_.left - 8 - bw, y, okR_.left - 8, y + bh);
        H_ = y + bh + pad;
    }

    void OnPaint(ID2D1DeviceContext*) override {
        const auto& c = C();
        Fill(D2D1::RectF(0, 0, ClientW(), ClientH()), c.bg);
        if (!emoji_.empty()) Emoji(emoji_.c_str(), emojiR_);
        auto fT = WrapFormat(18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
        auto fB = WrapFormat(13.5f);
        TextTop(title_, fT.Get(), titleR_, c.text);
        if (!body_.empty()) TextTop(body_, fB.Get(), bodyR_, c.text2);
        auto fL = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        HWND focus = GetFocus();
        for (size_t i = 0; i < fields_.size(); ++i) {
            if (!fields_[i].label.empty()) Text(fields_[i].label, fL.Get(), labelR_[i], c.text2);
            bool f = i < edits_.size() && edits_[i] == focus;
            FillRound(editR_[i], 10, c.bgSub);
            StrokeRound(editR_[i], 10, f ? c.accent : c.line, f ? 2.f : 1.f);
        }
        auto fBtn = Format(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        FillRound(cancelR_, 10, hover_ == 1 ? c.hoverStrong : c.hover);
        Text(L"취소", fBtn.Get(), cancelR_, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        FillRound(okR_, 10, hover_ == 2 ? c.accentHover : c.accent);
        Text(ok_, fBtn.Get(), okR_, c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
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
        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            auto in = [&](const D2D1_RECT_F& r) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
            int h = in(cancelR_) ? 1 : in(okR_) ? 2 : 0;
            if (h != hover_) { hover_ = h; Invalidate(); }
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE: hover_ = 0; Invalidate(); return 0;
        case WM_LBUTTONUP:
            if (hover_ == 1) done_ = true;
            if (hover_ == 2) { ok = true; done_ = true; }
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { done_ = true; return 0; }
            if (wp == VK_RETURN) { ok = true; done_ = true; return 0; }
            break;
        case WM_CLOSE: done_ = true; return 0;
        case WM_NCDESTROY:
            if (brush_) { DeleteObject(brush_); brush_ = nullptr; }
            break;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }

    std::wstring emoji_, title_, body_;
    std::vector<AskField>& fields_;
    std::wstring ok_;
    HWND owner_ = nullptr;
    HFONT font_ = nullptr;
    HBRUSH brush_ = nullptr;
    UINT32 brushCol_ = 0;
    std::vector<HWND> edits_;
    float W_ = 440, H_ = 240;
    D2D1_RECT_F emojiR_{}, titleR_{}, bodyR_{}, okR_{}, cancelR_{};
    std::vector<D2D1_RECT_F> labelR_, editR_;
    int hover_ = 0;
    bool done_ = false;

    friend void ui::ShotAsk(HWND, const std::wstring&);
};

std::vector<COMDLG_FILTERSPEC> ParseFilter(const std::wstring& f, std::vector<std::wstring>& store) {
    store.clear();
    size_t p = 0;
    while (p <= f.size()) {
        size_t q = f.find(L'|', p);
        store.push_back(f.substr(p, q == std::wstring::npos ? std::wstring::npos : q - p));
        if (q == std::wstring::npos) break;
        p = q + 1;
    }
    std::vector<COMDLG_FILTERSPEC> v;
    for (size_t i = 0; i + 1 < store.size(); i += 2) v.push_back({store[i].c_str(), store[i + 1].c_str()});
    return v;
}

} // namespace

bool Ask(HWND owner, const std::wstring& emoji, const std::wstring& title, const std::wstring& body, std::vector<AskField>& fields,
         const std::wstring& okText) {
    AskWindow w(emoji, title, body, fields, okText);
    if (!w.Build(owner)) return false;
    return w.Run();
}

bool PickFolder(HWND owner, const std::wstring& title, std::wstring& inout) {
    Com<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.Put())))) return false;
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    d->SetTitle(title.c_str());
    if (!inout.empty()) {
        Com<IShellItem> start;
        if (SUCCEEDED(SHCreateItemFromParsingName(inout.c_str(), nullptr, IID_PPV_ARGS(start.Put())))) d->SetFolder(start.Get());
    }
    if (d->Show(owner) != S_OK) return false;
    Com<IShellItem> it;
    if (FAILED(d->GetResult(it.Put()))) return false;
    PWSTR p = nullptr;
    if (FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return false;
    inout = p;
    CoTaskMemFree(p);
    return true;
}

bool PickSaveFile(HWND owner, const std::wstring& title, const std::wstring& filter, std::wstring& inout) {
    Com<IFileSaveDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.Put())))) return false;
    std::vector<std::wstring> store;
    auto specs = ParseFilter(filter, store);
    if (!specs.empty()) d->SetFileTypes((UINT)specs.size(), specs.data());
    d->SetTitle(title.c_str());
    std::wstring ext = util::Extension(inout);
    if (!ext.empty()) {
        d->SetDefaultExtension(ext.c_str());
        for (size_t i = 0; i < specs.size(); ++i)
            if (util::ContainsNoCase(specs[i].pszSpec, L"." + ext)) d->SetFileTypeIndex((UINT)i + 1);
    }
    std::wstring dir = util::Parent(inout), name = util::FileName(inout);
    if (!dir.empty()) {
        Com<IShellItem> start;
        if (SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_PPV_ARGS(start.Put())))) d->SetFolder(start.Get());
    }
    d->SetFileName(name.c_str());
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM);
    if (d->Show(owner) != S_OK) return false;
    Com<IShellItem> it;
    if (FAILED(d->GetResult(it.Put()))) return false;
    PWSTR p = nullptr;
    if (FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return false;
    inout = p;
    CoTaskMemFree(p);
    return true;
}

bool PickOpenFiles(HWND owner, const std::wstring& title, const std::wstring& filter, std::vector<std::wstring>& out) {
    out.clear();
    Com<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(d.Put())))) return false;
    std::vector<std::wstring> store;
    auto specs = ParseFilter(filter, store);
    if (!specs.empty()) d->SetFileTypes((UINT)specs.size(), specs.data());
    d->SetTitle(title.c_str());
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    if (d->Show(owner) != S_OK) return false;
    Com<IShellItemArray> arr;
    if (FAILED(d->GetResults(arr.Put()))) return false;
    DWORD n = 0;
    arr->GetCount(&n);
    for (DWORD i = 0; i < n; ++i) {
        Com<IShellItem> it;
        if (FAILED(arr->GetItemAt(i, it.Put()))) continue;
        PWSTR p = nullptr;
        if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) { out.push_back(p); CoTaskMemFree(p); }
    }
    return !out.empty();
}

void ShotAsk(HWND owner, const std::wstring& png) {
    std::vector<AskField> f = {{L"과제명", L"2026 창업도약패키지", L"예: 2026 창업도약패키지"}, {L"항목", L"", L"예: 회의비 증빙"}};
    AskWindow w(L"1F9FE", L"증빙 묶음 PDF 만들기", L"파일 이름은 과제명_항목_날짜로 정함", f, L"만들기");
    if (!w.Build(owner)) return;
    ShowWindow(w.hwnd(), SW_SHOW);
    MSG m;
    for (int i = 0; i < 15; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    CaptureWindowPng(w.hwnd(), png);
    DestroyWindow(w.hwnd());
}

} // namespace ui
