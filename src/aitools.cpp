#include "aitools.h"
#include "util.h"

namespace ai {

namespace {
using FnVer = int(__cdecl*)();
using FnBg = int(__cdecl*)(uint32_t*, int, int, int);
using FnUp = int(__cdecl*)(const uint32_t*, int, int, uint32_t*);
using FnIn = int(__cdecl*)(uint32_t*, int, int, const uint8_t*);
struct Mod {
    HMODULE h = nullptr;
    FnBg bg = nullptr;
    FnUp up = nullptr;
    FnIn in = nullptr;
    bool tried = false;
};
Mod& M() {
    static Mod m;
    if (m.tried) return m;
    m.tried = true;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    // 프로그램 폴더 안의 모듈만 읽음 (다른 곳의 같은 이름 파일을 읽지 않도록)
    std::wstring path = util::Join(util::Parent(exe), L"FeatherCaptureAI.dll");
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return m;
    m.h = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m.h) return m;
    auto ver = (FnVer)(void*)GetProcAddress(m.h, "FcAi_Version");
    if (!ver || ver() < 1) { FreeLibrary(m.h); m.h = nullptr; return m; }
    m.bg = (FnBg)(void*)GetProcAddress(m.h, "FcAi_RemoveBackground");
    m.up = (FnUp)(void*)GetProcAddress(m.h, "FcAi_Upscale2x");
    m.in = (FnIn)(void*)GetProcAddress(m.h, "FcAi_Inpaint");
    return m;
}
} // namespace

bool Available() { return M().h && M().bg && M().up && M().in; }

bool RemoveBackground(img::Image& im, int tol) {
    if (!Available() || im.empty()) return false;
    return M().bg(im.px.data(), im.w, im.h, tol) > 0;
}

bool Upscale2x(const img::Image& src, img::Image& out) {
    if (!Available() || src.empty() || (long long)src.w * src.h > 40'000'000LL) return false;
    out = img::Image(src.w * 2, src.h * 2, 0);
    return M().up(src.px.data(), src.w, src.h, out.px.data()) > 0;
}

bool Inpaint(img::Image& im, const std::vector<uint8_t>& mask) {
    if (!Available() || im.empty() || mask.size() != im.px.size()) return false;
    return M().in(im.px.data(), im.w, im.h, mask.data()) > 0;
}

} // namespace ai
