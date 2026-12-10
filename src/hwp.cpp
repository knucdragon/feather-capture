#include "hwp.h"
#include "settings.h"
#include "store.h"
#include "util.h"
#include <oleauto.h>
#include <cmath>

namespace hwp {

int NextFigureNumber(const std::wstring& t) {
    int best = 0;
    const std::wstring key = L"그림";
    size_t p = 0;
    while ((p = t.find(key, p)) != std::wstring::npos) {
        size_t i = p + key.size();
        while (i < t.size() && (t[i] == L' ' || t[i] == 0xA0)) ++i;
        int n = 0, digits = 0;
        while (i < t.size() && t[i] >= L'0' && t[i] <= L'9' && digits < 5) { n = n * 10 + (t[i] - L'0'); ++i; ++digits; }
        if (digits && i < t.size() && (t[i] == L'.' || t[i] == L')' || t[i] == L' ')) best = std::max(best, n);
        p += key.size();
    }
    return best + 1;
}

int DpmForWidth(int w, double maxMm) {
    const int dpm96 = 3780;   // 96 DPI
    double mm96 = w / (double)dpm96 * 1000.0;
    if (mm96 <= maxMm) return dpm96;
    return (int)std::ceil(w / (maxMm / 1000.0));
}

int DpmForExact(int w, double widthMm) {
    if (widthMm <= 0 || w <= 0) return DpmForWidth(w);
    return std::max(1, (int)std::lround(w / (widthMm / 1000.0)));
}

const int kWidthChoices[7] = {0, 160, 150, 120, 100, 80, 60};

namespace {

// ── IDispatch 도우미 ──
struct Var {
    VARIANT v;
    Var() { VariantInit(&v); }
    ~Var() { VariantClear(&v); }
    Var(const Var&) = delete;
    Var& operator=(const Var&) = delete;
};

HRESULT Invoke(IDispatch* d, const wchar_t* name, WORD flags, VARIANT* args, int argc, VARIANT* result) {
    if (!d) return E_POINTER;
    DISPID id;
    LPOLESTR n = const_cast<LPOLESTR>(name);
    HRESULT hr = d->GetIDsOfNames(IID_NULL, &n, 1, LOCALE_USER_DEFAULT, &id);
    if (FAILED(hr)) return hr;
    DISPPARAMS dp{args, nullptr, (UINT)argc, 0};
    DISPID put = DISPID_PROPERTYPUT;
    if (flags & DISPATCH_PROPERTYPUT) { dp.rgdispidNamedArgs = &put; dp.cNamedArgs = 1; }
    return d->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &dp, result, nullptr, nullptr);
}

Com<IDispatch> GetObj(IDispatch* d, const wchar_t* name) {
    Var r;
    Com<IDispatch> out;
    if (SUCCEEDED(Invoke(d, name, DISPATCH_PROPERTYGET, nullptr, 0, &r.v)) && r.v.vt == VT_DISPATCH && r.v.pdispVal) {
        r.v.pdispVal->AddRef();
        out = Com<IDispatch>(r.v.pdispVal);
    }
    return out;
}

bool PutStr(IDispatch* d, const wchar_t* name, const std::wstring& s) {
    VARIANT a;
    a.vt = VT_BSTR;
    a.bstrVal = SysAllocString(s.c_str());
    HRESULT hr = Invoke(d, name, DISPATCH_PROPERTYPUT, &a, 1, nullptr);
    VariantClear(&a);
    return SUCCEEDED(hr);
}

bool Run(IDispatch* hwp, const wchar_t* action) {
    VARIANT a;
    a.vt = VT_BSTR;
    a.bstrVal = SysAllocString(action);
    Var r;
    HRESULT hr = Invoke(hwp, L"Run", DISPATCH_METHOD, &a, 1, &r.v);
    VariantClear(&a);
    return SUCCEEDED(hr);
}

// 인자는 거꾸로 넣어야 함 (IDispatch 규칙)
bool CallBstr2(IDispatch* d, const wchar_t* name, const std::wstring& a1, const std::wstring& a2, VARIANT* result) {
    VARIANT a[2];
    a[1].vt = VT_BSTR; a[1].bstrVal = SysAllocString(a1.c_str());
    a[0].vt = VT_BSTR; a[0].bstrVal = SysAllocString(a2.c_str());
    HRESULT hr = Invoke(d, name, DISPATCH_METHOD, a, 2, result);
    VariantClear(&a[0]);
    VariantClear(&a[1]);
    return SUCCEEDED(hr);
}

bool CallBstrDisp(IDispatch* d, const wchar_t* name, const std::wstring& a1, IDispatch* a2) {
    VARIANT a[2];
    a[1].vt = VT_BSTR; a[1].bstrVal = SysAllocString(a1.c_str());
    a[0].vt = VT_DISPATCH; a[0].pdispVal = a2;
    Var r;
    HRESULT hr = Invoke(d, name, DISPATCH_METHOD, a, 2, &r.v);
    SysFreeString(a[1].bstrVal);
    return SUCCEEDED(hr);
}

bool InsertText(IDispatch* hwp, const std::wstring& text) {
    Com<IDispatch> act = GetObj(hwp, L"HAction");
    Com<IDispatch> ps = GetObj(hwp, L"HParameterSet");
    Com<IDispatch> it = ps ? GetObj(ps.Get(), L"HInsertText") : Com<IDispatch>();
    Com<IDispatch> set = it ? GetObj(it.Get(), L"HSet") : Com<IDispatch>();
    if (!act || !it || !set) return false;
    if (!CallBstrDisp(act.Get(), L"GetDefault", L"InsertText", set.Get())) return false;
    if (!PutStr(it.Get(), L"Text", text)) return false;
    return CallBstrDisp(act.Get(), L"Execute", L"InsertText", set.Get());
}

// 실행 중인 한글 찾기 (실행 개체 표에서 '!HwpObject.'로 시작하는 이름)
Com<IDispatch> FindHwp() {
    Com<IRunningObjectTable> rot;
    Com<IDispatch> out;
    if (FAILED(GetRunningObjectTable(0, rot.Put()))) return out;
    Com<IEnumMoniker> en;
    if (FAILED(rot->EnumRunning(en.Put()))) return out;
    Com<IBindCtx> bc;
    CreateBindCtx(0, bc.Put());
    Com<IMoniker> mk;
    while (en->Next(1, mk.Put(), nullptr) == S_OK) {
        LPOLESTR name = nullptr;
        if (SUCCEEDED(mk->GetDisplayName(bc.Get(), nullptr, &name)) && name) {
            bool hit = wcsncmp(name, L"!HwpObject.", 11) == 0;
            CoTaskMemFree(name);
            if (hit) {
                Com<IUnknown> unk;
                if (SUCCEEDED(rot->GetObject(mk.Get(), unk.Put())) && unk) {
                    unk->QueryInterface(IID_IDispatch, out.PutVoid());
                    if (out) return out;
                }
            }
        }
    }
    return out;
}

// 쪽 너비에 맞는 해상도를 담아 클립보드에 (24비트 DIB)
bool ClipForHwp(const img::Image& im, double widthMm) {
    if (im.empty()) return false;
    int w = im.w, h = im.h, stride = ((w * 3 + 3) & ~3);
    size_t bytes = sizeof(BITMAPINFOHEADER) + (size_t)stride * h;
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!g) return false;
    auto* p = (uint8_t*)GlobalLock(g);
    auto* bi = (BITMAPINFOHEADER*)p;
    memset(bi, 0, sizeof(*bi));
    bi->biSize = sizeof(*bi);
    bi->biWidth = w;
    bi->biHeight = h;
    bi->biPlanes = 1;
    bi->biBitCount = 24;
    bi->biSizeImage = (DWORD)(stride * h);
    bi->biXPelsPerMeter = bi->biYPelsPerMeter = DpmForExact(w, widthMm);
    uint8_t* bits = p + sizeof(*bi);
    for (int y = 0; y < h; ++y) {
        const uint32_t* s = im.row(h - 1 - y);
        uint8_t* d = bits + (size_t)y * stride;
        for (int x = 0; x < w; ++x) {
            uint32_t c = s[x];
            unsigned a = img::A(c);
            // 투명한 곳은 흰 바탕에 섞음
            d[x * 3 + 0] = (uint8_t)((img::B(c) * a + 255 * (255 - a)) / 255);
            d[x * 3 + 1] = (uint8_t)((img::G(c) * a + 255 * (255 - a)) / 255);
            d[x * 3 + 2] = (uint8_t)((img::R(c) * a + 255 * (255 - a)) / 255);
        }
    }
    GlobalUnlock(g);
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(nullptr)) {
            EmptyClipboard();
            bool ok = SetClipboardData(CF_DIB, g) != nullptr;
            CloseClipboard();
            if (!ok) GlobalFree(g);
            return ok;
        }
        Sleep(30);
    }
    GlobalFree(g);
    return false;
}

std::wstring DocText(IDispatch* hwp) {
    Var r;
    if (!CallBstr2(hwp, L"GetTextFile", L"UNICODE", L"", &r.v) || r.v.vt != VT_BSTR || !r.v.bstrVal) return L"";
    return std::wstring(r.v.bstrVal, SysStringLen(r.v.bstrVal));
}

} // namespace

bool Running() { return (bool)FindHwp(); }

Outcome Send(const std::vector<Item>& items, const std::wstring& title, std::wstring* outPath, std::wstring* err) {
    if (items.empty()) return Outcome::Failed;
    Com<IDispatch> h = FindHwp();
    if (h) {
        // 클립보드 원래 내용은 그림 넣는 동안만 바뀜 (그림 캡처 프로그램 특성상 되살리지 않음)
        int n = Cfg().hwpCaption ? NextFigureNumber(DocText(h.Get())) : 0;
        bool ok = true;
        for (auto& it : items) {
            if (!ClipForHwp(it.image, it.widthMm < 0 ? Cfg().hwpWidthMm : it.widthMm)) { ok = false; break; }
            Run(h.Get(), L"ParagraphShapeAlignCenter");
            if (!Run(h.Get(), L"Paste")) { ok = false; break; }
            Run(h.Get(), L"BreakPara");
            if (Cfg().hwpCaption) {
                std::wstring cap = L"그림 " + std::to_wstring(n++) + L".";
                if (!it.caption.empty()) cap += L" " + it.caption;
                InsertText(h.Get(), cap);
                Run(h.Get(), L"BreakPara");
            }
            Run(h.Get(), L"ParagraphShapeAlignJustify");
            if (!it.note.empty()) {
                InsertText(h.Get(), it.note);
                Run(h.Get(), L"BreakPara");
            }
        }
        if (ok) return Outcome::Inserted;
        if (err) *err = L"한글 문서에 넣지 못해 HWPX 파일로 만듦";
    }
    // 한글이 닫혀 있으면 HWPX 파일
    std::vector<docs::HwpxItem> list;
    int n = 1;
    for (auto& it : items) {
        docs::HwpxItem x;
        x.image = it.image;
        if (Cfg().hwpCaption) x.caption = L"그림 " + std::to_wstring(n++) + L"." + (it.caption.empty() ? L"" : L" " + it.caption);
        x.note = it.note;
        x.widthMm = it.widthMm < 0 ? Cfg().hwpWidthMm : it.widthMm;
        list.push_back(std::move(x));
    }
    std::wstring dir = util::Join(Cfg().SaveFolder(), L"한글 문서");
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    std::wstring name = store::CleanName(title.empty() ? L"깃털 캡처" : title) + L"_" + store::FormatTime(0, L"yyyy-MM-dd_HHmmss") + L".hwpx";
    std::wstring path = util::UniqueName(dir, name, false);
    path = util::Join(dir, path);
    if (!docs::WriteHwpx(path, title.empty() ? L"깃털 캡처" : title, list)) {
        if (err) *err = L"HWPX 파일을 만들지 못함";
        return Outcome::Failed;
    }
    if (outPath) *outPath = path;
    return Outcome::SavedHwpx;
}

} // namespace hwp
