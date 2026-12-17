#include "settings.h"
#include <wincrypt.h>
#include "util.h"
#include <map>

static Settings g_cfg;
Settings& Cfg() { return g_cfg; }

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p))) { s = p; CoTaskMemFree(p); }
    return s;
}

std::wstring Settings::Dir() {
    static std::wstring cached;
    if (!cached.empty()) return cached;
    std::wstring d = util::Join(KnownFolder(FOLDERID_RoamingAppData), APP_ID);
    CreateDirectoryW(d.c_str(), nullptr);
    cached = d;
    return d;
}

std::wstring Settings::DataDir() {
    static std::wstring cached;
    if (!cached.empty()) return cached;
    std::wstring d = util::Join(KnownFolder(FOLDERID_LocalAppData), APP_ID);
    CreateDirectoryW(d.c_str(), nullptr);
    cached = d;
    return d;
}

std::wstring Settings::SaveFolder() const {
    if (!saveDir.empty()) return saveDir;
    return util::Join(KnownFolder(FOLDERID_Pictures), L"깃털 캡처");
}

const wchar_t* CmdName(int c) {
    switch (c) {
    case CmdRegion: return L"영역 캡처";
    case CmdFreeform: return L"자유형 캡처";
    case CmdElement: return L"단위 영역 캡처";
    case CmdWindow: return L"창 캡처";
    case CmdFull: return L"전체 화면 캡처";
    case CmdMonitor: return L"모니터 캡처";
    case CmdScroll: return L"스크롤 캡처";
    case CmdFixed: return L"지정 크기 캡처";
    case CmdLast: return L"직전 영역 캡처";
    case CmdOcr: return L"바로 글자 추출";
    case CmdColor: return L"색상 추출";
    case CmdPin: return L"화면에 고정";
    case CmdLibrary: return L"보관함";
    case CmdDraw: return L"화면 판서";
    case CmdRewind: return L"되감기 캡처";
    case CmdDelay: return L"지연 캡처";
    case CmdSteps: return L"단계 캡처";
    case CmdWatch: return L"변화 감지 자동 캡처";
    case CmdCompare: return L"전후 비교 캡처";
    case CmdEvidence: return L"증빙 캡처";
    case CmdMulti: return L"다중 영역 캡처";
    case CmdSettings: return L"설정";
    default: return L"";
    }
}

std::wstring HotkeyText(const Hotkey& k) {
    if (k.empty()) return L"없음";
    std::wstring s;
    if (k.mods & MOD_CONTROL) s += L"Ctrl+";
    if (k.mods & MOD_SHIFT) s += L"Shift+";
    if (k.mods & MOD_ALT) s += L"Alt+";
    if (k.mods & MOD_WIN) s += L"Win+";
    if (k.vk == VK_SNAPSHOT) return s + L"PrtScn";
    if ((k.vk >= 'A' && k.vk <= 'Z') || (k.vk >= '0' && k.vk <= '9')) return s + (wchar_t)k.vk;
    if (k.vk >= VK_F1 && k.vk <= VK_F24) return s + L"F" + std::to_wstring(k.vk - VK_F1 + 1);
    UINT sc = MapVirtualKeyW(k.vk, MAPVK_VK_TO_VSC);
    wchar_t name[64] = {};
    if (GetKeyNameTextW((LONG)(sc << 16), name, 64) > 0) return s + name;
    return s + L"#" + std::to_wstring(k.vk);
}

void Settings::ResetKeys() {
    for (auto& k : keys) k = Hotkey{};
    const UINT cs = MOD_CONTROL | MOD_SHIFT;
    // 알캡처 방식 (Ctrl+Shift+글자) — PrtScn은 따로 (usePrintScreen)
    keys[CmdRegion] = {cs, 'C'};
    keys[CmdFreeform] = {cs, 'F'};
    keys[CmdElement] = {cs, 'D'};
    keys[CmdWindow] = {cs, 'W'};
    keys[CmdFull] = {cs, 'A'};
    keys[CmdScroll] = {cs, 'S'};
    keys[CmdFixed] = {cs, 'Z'};
    keys[CmdLast] = {cs, 'R'};
    keys[CmdOcr] = {cs, 'O'};
    keys[CmdColor] = {cs, 'X'};
    keys[CmdPin] = {cs, 'P'};
    keys[CmdLibrary] = {cs, 'L'};
    keys[CmdDraw] = {cs, 'G'};
    keys[CmdRewind] = {cs, 'B'};
}

static std::wstring IniPath() { return util::Join(Settings::Dir(), L"settings.ini"); }

using Kv = std::map<std::wstring, std::wstring>;

static bool ReadKv(Kv& out) {
    HANDLE h = CreateFileW(IniPath().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart > 1024 * 1024) { CloseHandle(h); return false; }
    std::string raw((size_t)sz.QuadPart, '\0');
    DWORD got = 0;
    BOOL ok = raw.empty() || ReadFile(h, raw.data(), (DWORD)raw.size(), &got, nullptr);
    CloseHandle(h);
    if (!ok) return false;
    raw.resize(got);
    if (raw.size() >= 3 && (uint8_t)raw[0] == 0xEF && (uint8_t)raw[1] == 0xBB && (uint8_t)raw[2] == 0xBF) raw.erase(0, 3);
    std::wstring text = util::FromUtf8(raw);
    size_t i = 0;
    while (i < text.size()) {
        size_t e = text.find(L'\n', i);
        if (e == std::wstring::npos) e = text.size();
        std::wstring line = util::Trim(text.substr(i, e - i));
        i = e + 1;
        if (line.empty() || line[0] == L';' || line[0] == L'[') continue;
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        out[util::Lower(util::Trim(line.substr(0, eq)))] = util::Trim(line.substr(eq + 1));
    }
    return true;
}

// 번역 열쇠 같은 비밀 값은 윈도 사용자 계정으로 암호화해서 저장 (DPAPI → 16진 글자)
static std::wstring Protect(const std::wstring& plain) {
    if (plain.empty()) return L"";
    std::string u8 = util::ToUtf8(plain);
    DATA_BLOB in{(DWORD)u8.size(), (BYTE*)u8.data()}, out{};
    if (!CryptProtectData(&in, L"FeatherCapture", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    static const wchar_t* hex = L"0123456789abcdef";
    std::wstring s = L"dp:";
    for (DWORD i = 0; i < out.cbData; ++i) { s += hex[out.pbData[i] >> 4]; s += hex[out.pbData[i] & 15]; }
    LocalFree(out.pbData);
    return s;
}
static std::wstring Unprotect(const std::wstring& s) {
    if (s.size() < 4 || s.compare(0, 3, L"dp:") != 0) return L"";
    std::vector<BYTE> b;
    auto v = [](wchar_t c) { return c >= L'a' ? c - L'a' + 10 : c >= L'A' ? c - L'A' + 10 : c - L'0'; };
    for (size_t i = 3; i + 1 < s.size(); i += 2) b.push_back((BYTE)(v(s[i]) * 16 + v(s[i + 1])));
    DATA_BLOB in{(DWORD)b.size(), b.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    std::string u8((const char*)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return util::FromUtf8(u8);
}

void Settings::Load() {
    ResetKeys();
    Kv kv;
    if (!ReadKv(kv)) { fresh = true; return; }
    auto S = [&](const wchar_t* k, const std::wstring& def) {
        auto it = kv.find(util::Lower(k));
        return it == kv.end() ? def : it->second;
    };
    auto I = [&](const wchar_t* k, int def) {
        auto it = kv.find(util::Lower(k));
        if (it == kv.end() || it->second.empty()) return def;
        wchar_t* end = nullptr;
        long v = wcstol(it->second.c_str(), &end, 10);
        return end != it->second.c_str() ? (int)v : def;
    };
    auto Bo = [&](const wchar_t* k, bool def) { return I(k, def ? 1 : 0) != 0; };
    saveDir = S(L"saveDir", L"");
    subfolder = std::clamp(I(L"subfolder", subfolder), 0, 3);
    namePattern = S(L"namePattern", namePattern);
    if (namePattern.empty()) namePattern = L"{날짜}_{시각}_{앱}";
    format = std::clamp(I(L"format", format), 0, 2);
    jpgQuality = std::clamp(I(L"jpgQuality", jpgQuality), 50, 100);
    copyToClipboard = Bo(L"copyToClipboard", copyToClipboard);
    hideDesktopIcons = Bo(L"hideDesktopIcons", hideDesktopIcons);
    includeCursor = Bo(L"includeCursor", includeCursor);
    showToast = Bo(L"showToast", showToast);
    afterCapture = std::clamp(I(L"afterCapture", afterCapture), 0, 3);
    launchAction = std::clamp(I(L"launchAction", launchAction), 0, 4);
    afterSelect = std::clamp(I(L"afterSelect", afterSelect), 0, 2);
    closeAction = std::clamp(I(L"closeAction", closeAction), 0, 1);
    setupVer = std::max(0, I(L"setupVer", setupVer));
    toastSeconds = std::clamp(I(L"toastSeconds", toastSeconds), 2, 60);
    autoDetect = Bo(L"autoDetect", autoDetect);
    magnifier = Bo(L"magnifier", magnifier);
    fixedW = std::clamp(I(L"fixedW", fixedW), 16, 16384);
    fixedH = std::clamp(I(L"fixedH", fixedH), 16, 16384);
    delaySeconds = std::clamp(I(L"delaySeconds", delaySeconds), 1, 60);
    lastRegion = {I(L"lastL", 0), I(L"lastT", 0), I(L"lastR", 0), I(L"lastB", 0)};
    beforeMarkup = Bo(L"beforeMarkup", beforeMarkup);
    usePrintScreen = Bo(L"usePrintScreen", usePrintScreen);
    for (int c = 1; c < CmdCount; ++c) {
        std::wstring k = L"key" + std::to_wstring(c);
        auto it = kv.find(util::Lower(k));
        if (it == kv.end()) continue;
        unsigned mods = 0, vk = 0;
        if (swscanf_s(it->second.c_str(), L"%u,%u", &mods, &vk) == 2) keys[c] = {mods, vk};
    }
    ocrEnabled = Bo(L"ocrEnabled", ocrEnabled);
    embedOcr = Bo(L"embedOcr", embedOcr);
    ocrBacklog = Bo(L"ocrBacklog", ocrBacklog);
    ocrRemoveLineBreaks = Bo(L"ocrRemoveLineBreaks", ocrRemoveLineBreaks);
    piiDetect = Bo(L"piiDetect", piiDetect);
    piiWarn = Bo(L"piiWarn", piiWarn);
    keepCount = std::clamp(I(L"keepCount", keepCount), 50, 100000);
    keepDays = std::clamp(I(L"keepDays", keepDays), 0, 3650);
    scrollMax = std::clamp(I(L"scrollMax", scrollMax), 2000, 200000);
    rewindEnabled = Bo(L"rewindEnabled", rewindEnabled);
    rewindSeconds = std::clamp(I(L"rewindSeconds", rewindSeconds), 3, 30);
    rewindMemMB = std::clamp(I(L"rewindMemMB", rewindMemMB), 64, 2048);
    translateConsent = Bo(L"translateConsent", translateConsent);
    translateProvider = std::clamp(I(L"translateProvider", translateProvider), 0, 3);
    translateUrl = S(L"translateUrl", translateUrl);
    translateKey = Unprotect(S(L"translateKey", L""));
    translateTarget = S(L"translateTarget", translateTarget);
    if (translateTarget.empty()) translateTarget = L"ko";
    decorBg = std::clamp(I(L"decorBg", decorBg), 0, 6);
    decorPad = std::clamp(I(L"decorPad", decorPad), 0, 300);
    decorRadius = std::clamp(I(L"decorRadius", decorRadius), 0, 80);
    decorShadow = Bo(L"decorShadow", decorShadow);
    decorBalance = Bo(L"decorBalance", decorBalance);
    hwpCaption = Bo(L"hwpCaption", hwpCaption);
    hwpWidthMm = std::clamp(I(L"hwpWidthMm", hwpWidthMm), 0, 400);
    wmText = S(L"wmText", wmText);
    wmDate = Bo(L"wmDate", wmDate);
    wmPos = std::clamp(I(L"wmPos", wmPos), 0, 2);
    wmAuto = Bo(L"wmAuto", wmAuto);
    styleFavs = S(L"styleFavs", styleFavs);
    watchSensitivity = std::clamp(I(L"watchSensitivity", watchSensitivity), 0, 2);
    evidenceProject = S(L"evidenceProject", L"");
    evidenceItem = S(L"evidenceItem", L"");
    theme = std::clamp(I(L"theme", theme), 0, 2);
    tipVersion = I(L"tipVersion", 0);
    captureCounter = I(L"captureCounter", 0);
}

void Settings::Save() const {
    std::wstring t = L"; 깃털찰칵 설정\r\n";
    auto put = [&](const wchar_t* k, const std::wstring& v) { t += k; t += L"="; t += v; t += L"\r\n"; };
    auto num = [&](const wchar_t* k, int v) { put(k, std::to_wstring(v)); };
    put(L"saveDir", saveDir);
    num(L"subfolder", subfolder);
    put(L"namePattern", namePattern);
    num(L"format", format);
    num(L"jpgQuality", jpgQuality);
    num(L"copyToClipboard", copyToClipboard);
    num(L"hideDesktopIcons", hideDesktopIcons);
    num(L"includeCursor", includeCursor);
    num(L"showToast", showToast);
    num(L"afterCapture", afterCapture);
    num(L"launchAction", launchAction);
    num(L"afterSelect", afterSelect);
    num(L"closeAction", closeAction);
    num(L"setupVer", setupVer);
    num(L"toastSeconds", toastSeconds);
    num(L"autoDetect", autoDetect);
    num(L"magnifier", magnifier);
    num(L"fixedW", fixedW);
    num(L"fixedH", fixedH);
    num(L"delaySeconds", delaySeconds);
    num(L"lastL", lastRegion.left); num(L"lastT", lastRegion.top); num(L"lastR", lastRegion.right); num(L"lastB", lastRegion.bottom);
    num(L"beforeMarkup", beforeMarkup);
    num(L"usePrintScreen", usePrintScreen);
    for (int c = 1; c < CmdCount; ++c) {
        std::wstring k = L"key" + std::to_wstring(c);
        put(k.c_str(), std::to_wstring(keys[c].mods) + L"," + std::to_wstring(keys[c].vk));
    }
    num(L"ocrEnabled", ocrEnabled);
    num(L"embedOcr", embedOcr);
    num(L"ocrBacklog", ocrBacklog);
    num(L"ocrRemoveLineBreaks", ocrRemoveLineBreaks);
    num(L"piiDetect", piiDetect);
    num(L"piiWarn", piiWarn);
    num(L"keepCount", keepCount);
    num(L"keepDays", keepDays);
    num(L"scrollMax", scrollMax);
    num(L"rewindEnabled", rewindEnabled);
    num(L"rewindSeconds", rewindSeconds);
    num(L"rewindMemMB", rewindMemMB);
    num(L"translateConsent", translateConsent);
    num(L"translateProvider", translateProvider);
    put(L"translateUrl", translateUrl);
    put(L"translateKey", Protect(translateKey));
    put(L"translateTarget", translateTarget);
    num(L"decorBg", decorBg);
    num(L"decorPad", decorPad);
    num(L"decorRadius", decorRadius);
    num(L"decorShadow", decorShadow);
    num(L"decorBalance", decorBalance);
    num(L"hwpCaption", hwpCaption);
    num(L"hwpWidthMm", hwpWidthMm);
    put(L"wmText", wmText);
    num(L"wmDate", wmDate);
    num(L"wmPos", wmPos);
    num(L"wmAuto", wmAuto);
    put(L"styleFavs", styleFavs);
    num(L"watchSensitivity", watchSensitivity);
    put(L"evidenceProject", evidenceProject);
    put(L"evidenceItem", evidenceItem);
    num(L"theme", theme);
    num(L"tipVersion", tipVersion);
    num(L"captureCounter", captureCounter);
    std::string u8 = util::ToUtf8(t);
    std::wstring path = IniPath(), tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, nullptr) && wrote == u8.size();
    CloseHandle(h);
    if (ok) MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    else DeleteFileW(tmp.c_str());
}
