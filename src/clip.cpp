#include "clip.h"

namespace clip {

static bool Open(HWND owner) {
    for (int i = 0; i < 10; ++i) {
        if (OpenClipboard(owner)) return true;
        Sleep(25);
    }
    return false;
}

static HGLOBAL Alloc(const void* data, size_t bytes) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!g) return nullptr;
    memcpy(GlobalLock(g), data, bytes);
    GlobalUnlock(g);
    return g;
}

static void PutText(const std::wstring& t) {
    if (HGLOBAL g = Alloc(t.c_str(), (t.size() + 1) * sizeof(wchar_t)))
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
}

bool SetText(HWND owner, const std::wstring& text) {
    if (!Open(owner)) return false;
    EmptyClipboard();
    PutText(text);
    CloseClipboard();
    return true;
}

std::string HtmlClipboard(const std::string& frag) {
    const char* head = "Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010d\r\nStartFragment:%010d\r\nEndFragment:%010d\r\n";
    std::string pre = "<html><head><meta charset=\"utf-8\"></head><body><!--StartFragment-->";
    std::string post = "<!--EndFragment--></body></html>";
    char buf[256];
    int headLen = snprintf(buf, sizeof(buf), head, 0, 0, 0, 0);
    int startHtml = headLen, startFrag = startHtml + (int)pre.size(), endFrag = startFrag + (int)frag.size(),
        endHtml = endFrag + (int)post.size();
    snprintf(buf, sizeof(buf), head, startHtml, endHtml, startFrag, endFrag);
    return std::string(buf) + pre + frag + post;
}

bool SetTable(HWND owner, const std::wstring& tsv, const std::string& html) {
    static UINT fmt = RegisterClipboardFormatW(L"HTML Format");
    if (!Open(owner)) return false;
    EmptyClipboard();
    PutText(tsv);
    std::string h = HtmlClipboard(html);
    if (HGLOBAL g = Alloc(h.c_str(), h.size() + 1))
        if (!SetClipboardData(fmt, g)) GlobalFree(g);
    CloseClipboard();
    return true;
}

} // namespace clip
