// 깃털찰칵 설치 프로그램 — 우리 스타일(깃털이·페이퍼로지·프리텐다드·토스페이스)로 꾸민 설치·업데이트·지우기 화면
//  - 안에 넣은 MSI를 화면 없이 실행하고 진행 상황만 받아 우리 화면에 보여 줌 (사용자별 설치, 관리자 권한 불필요)
//  - 설치를 마치면 이 설치 파일을 사용자 폴더에 보관해 '앱 및 기능'의 제거 단추가 같은 화면을 쓰도록 등록
//  명령: /uninstall (지우기 화면), /quiet (화면 없이), /shot <폴더> (화면 확인용 그림)
#include "../src/gfx.h"
#include "../src/ui.h"
#include "../src/util.h"
#include <msi.h>
#include <msiquery.h>
#include <dwmapi.h>
#include <thread>

using namespace gfx;

namespace {

const wchar_t* kUpgradeCode = L"{3C7A9E52-8B14-4D6F-A2E0-FCA9C0B1E7D3}";
const wchar_t* kArpKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\FeatherCapture";
const wchar_t* kVersion = L"" FE_VERSION;
bool g_removeCacheAtExit = false;   // 보관해 둔 설치 파일 폴더를 이 프로그램이 끝난 뒤 지움

enum : UINT { WM_SETUP_PROGRESS = WM_APP + 100, WM_SETUP_STATUS, WM_SETUP_DONE };

// ── 설치 상태 ──
struct Installed {
    bool present = false;
    std::wstring productCode, version, dir;
};

int CompareVersion(const std::wstring& a, const std::wstring& b) {
    int va[3] = {}, vb[3] = {};
    swscanf_s(a.c_str(), L"%d.%d.%d", &va[0], &va[1], &va[2]);
    swscanf_s(b.c_str(), L"%d.%d.%d", &vb[0], &vb[1], &vb[2]);
    for (int i = 0; i < 3; ++i) if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return 0;
}

std::wstring RegStr(HKEY root, const wchar_t* key, const wchar_t* name) {
    wchar_t buf[2048] = {};
    DWORD cb = sizeof(buf);
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, buf, &cb) != ERROR_SUCCESS) return L"";
    return buf;
}

Installed FindInstalled() {
    Installed r;
    wchar_t code[39] = {};
    if (MsiEnumRelatedProductsW(kUpgradeCode, 0, 0, code) != ERROR_SUCCESS) return r;
    r.present = true;
    r.productCode = code;
    wchar_t ver[64] = {};
    DWORD n = 64;
    if (MsiGetProductInfoW(code, INSTALLPROPERTY_VERSIONSTRING, ver, &n) == ERROR_SUCCESS) r.version = ver;
    r.dir = RegStr(HKEY_CURRENT_USER, L"Software\\FeatherCapture", L"InstallDir");
    return r;
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) { s = p; CoTaskMemFree(p); }
    return s;
}

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return std::wstring(buf, n);
}

std::wstring CacheDir() { return util::Join(KnownFolder(FOLDERID_LocalAppData), L"FeatherCapture\\Setup"); }
std::wstring CachedSetup() { return util::Join(CacheDir(), L"FeatherCaptureSetup.exe"); }
std::wstring DesktopLink() { return util::Join(KnownFolder(FOLDERID_Desktop), L"깃털찰칵.lnk"); }
// 옛 이름(깃털 캡처) 바로 가기 — 새 이름으로 바꿔 둠
std::wstring OldDesktopLink() { return util::Join(KnownFolder(FOLDERID_Desktop), L"깃털 캡처.lnk"); }
bool HasDesktopLink() {
    return GetFileAttributesW(DesktopLink().c_str()) != INVALID_FILE_ATTRIBUTES || GetFileAttributesW(OldDesktopLink().c_str()) != INVALID_FILE_ATTRIBUTES;
}
std::wstring InstalledExe(const Installed& in) {
    std::wstring dir = in.dir.empty() ? util::Join(KnownFolder(FOLDERID_LocalAppData), L"Programs\\FeatherCapture") : in.dir;
    return util::Join(dir, L"FeatherCapture.exe");
}

// 깃털찰칵 설정 파일에서 PrtScn 사용 여부 읽기 (없으면 켬)
bool PrtScnOn() {
    std::wstring ini = util::Join(KnownFolder(FOLDERID_RoamingAppData), L"FeatherCapture\\settings.ini");
    HANDLE h = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    char buf[16384];
    DWORD n = 0;
    ReadFile(h, buf, sizeof(buf) - 1, &n, nullptr);
    CloseHandle(h);
    buf[n] = 0;
    return strstr(buf, "usePrintScreen=0") == nullptr;
}
bool RegAutoStartOn() {
    return util::Lower(RegStr(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"FeatherCapture"))
               .find(L"feathercapture") != std::wstring::npos;
}
// AI 편집 모듈(선택 설치)이 깔려 있는지
bool AiInstalled(const Installed& in) {
    if (!in.present) return false;
    return MsiQueryFeatureStateW(in.productCode.c_str(), L"AiModule") == INSTALLSTATE_LOCAL;
}

// 떠 있는 깃털찰칵을 닫고 끝날 때까지 기다림
void QuitRunningApp() {
    HWND ipc = FindWindowW(L"FeatherCaptureMain", nullptr);
    if (!ipc) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(ipc, &pid);
    HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    std::wstring cmd = L"/quit";
    COPYDATASTRUCT cds{1, (DWORD)((cmd.size() + 1) * sizeof(wchar_t)), (PVOID)cmd.c_str()};
    DWORD_PTR res = 0;
    SendMessageTimeoutW(ipc, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 15000, &res);
    if (proc) { WaitForSingleObject(proc, 10000); CloseHandle(proc); }
}

DWORD RunAndWait(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs = 20000) {
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return GetLastError();
    WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

bool ExtractMsi(std::wstring& outPath) {
    HRSRC r = FindResourceW(nullptr, L"SETUP_MSI", RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    if (!data) return false;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = util::Join(tmp, L"FeatherCaptureSetup");
    CreateDirectoryW(dir.c_str(), nullptr);
    outPath = util::Join(dir, std::wstring(L"FeatherCapture-") + kVersion + L".msi");
    HANDLE h = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    BOOL ok = WriteFile(h, data, SizeofResource(nullptr, r), &w, nullptr);
    CloseHandle(h);
    return ok && w == SizeofResource(nullptr, r);
}

void MakeDesktopLink(const std::wstring& exe, bool on) {
    std::wstring lnk = DesktopLink();
    DeleteFileW(OldDesktopLink().c_str());
    if (!on) { DeleteFileW(lnk.c_str()); return; }
    Com<IShellLinkW> sl;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, sl.PutVoid()))) return;
    sl->SetPath(exe.c_str());
    sl->SetWorkingDirectory(util::Parent(exe).c_str());
    sl->SetDescription(L"화면 캡처 · 그림 속 글자까지 찾기");
    Com<IPersistFile> pf;
    if (SUCCEEDED(sl.As(pf))) pf->Save(lnk.c_str(), TRUE);
}

uint64_t DirSize(const std::wstring& dir) {
    uint64_t total = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(util::Join(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) total += DirSize(util::Join(dir, fd.cFileName));
        else total += util::ToU64(fd.nFileSizeHigh, fd.nFileSizeLow);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

void SetStr(HKEY k, const wchar_t* name, const std::wstring& v) {
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}
void SetDw(HKEY k, const wchar_t* name, DWORD v) { RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE*)&v, sizeof(v)); }

// '앱 및 기능'에 우리 설치 프로그램으로 등록 (MSI 자체 항목은 숨겨 둠)
void RegisterArp(const Installed& in) {
    // 지우기용으로 이 설치 파일을 보관
    std::wstring cache = CachedSetup();
    SHCreateDirectoryExW(nullptr, CacheDir().c_str(), nullptr);
    if (!util::PathEquals(ExePath(), cache)) CopyFileW(ExePath().c_str(), cache.c_str(), FALSE);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kArpKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    std::wstring exe = InstalledExe(in);
    SetStr(k, L"DisplayName", L"깃털찰칵");
    SetStr(k, L"DisplayVersion", kVersion);
    SetStr(k, L"Publisher", L"깃털x");
    SetStr(k, L"DisplayIcon", exe + L",0");
    SetStr(k, L"InstallLocation", util::Parent(exe));
    SetStr(k, L"UninstallString", L"\"" + cache + L"\" /uninstall");
    SetStr(k, L"QuietUninstallString", L"\"" + cache + L"\" /uninstall /quiet");
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t date[16]; swprintf(date, 16, L"%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
    SetStr(k, L"InstallDate", date);
    SetDw(k, L"NoModify", 1);
    SetDw(k, L"NoRepair", 1);
    SetDw(k, L"EstimatedSize", (DWORD)(DirSize(util::Parent(exe)) / 1024));
    RegCloseKey(k);
}

// 보관해 둔 설치 파일 폴더는 이 프로그램이 끝난 뒤 지움
void ScheduleCacheRemoval() {
    std::wstring dir = CacheDir();
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + util::Join(sys, L"cmd.exe") + L"\" /c ping 127.0.0.1 -n 3 >nul & rd /s /q \"" + dir + L"\"";
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, tmp, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// ── MSI 진행 상황 받기 ──
struct MsiProgress {
    HWND notify = nullptr;
    long long total = 0, done = 0;
    bool forward = true, enableActionData = false;
    long long step = 0;
    int lastPct = -1;
    std::wstring lastError;
};

int ParseField(const wchar_t* msg, int field) {
    // "1: 2 2: 1234 3: 0 ..."
    wchar_t key[8];
    swprintf(key, 8, L"%d: ", field);
    const wchar_t* p = wcsstr(msg, key);
    if (!p) return 0;
    return _wtoi(p + wcslen(key));
}

std::wstring FriendlyAction(const std::wstring& msg) {
    struct { const wchar_t* key; const wchar_t* text; } map[] = {
        {L"RemoveExistingProducts", L"이전 버전 정리 중"}, {L"InstallFiles", L"파일 복사 중"}, {L"RemoveFiles", L"파일 지우는 중"},
        {L"WriteRegistryValues", L"설정 쓰는 중"}, {L"CreateShortcuts", L"바로 가기 만드는 중"},
        {L"RemoveShortcuts", L"바로 가기 지우는 중"}, {L"InstallValidate", L"확인하는 중"}, {L"CostFinalize", L"준비하는 중"},
        {L"PublishProduct", L"등록하는 중"}, {L"QuitRunning", L"실행 중인 프로그램 닫는 중"},
    };
    for (auto& m : map) if (msg.find(m.key) != std::wstring::npos) return m.text;
    return L"";
}

INT CALLBACK MsiHandler(LPVOID ctx, UINT type, LPCWSTR msg) {
    auto* p = static_cast<MsiProgress*>(ctx);
    if (!msg) return 0;
    switch (type & 0xFF000000) {
    case INSTALLMESSAGE_PROGRESS: {
        int f1 = ParseField(msg, 1);
        int f2 = ParseField(msg, 2), f3 = ParseField(msg, 3);
        switch (f1) {
        case 0: p->total = f2; p->forward = f3 == 0; p->done = p->forward ? 0 : p->total; p->enableActionData = false; break;
        case 1: p->enableActionData = f3 == 1; p->step = f2; break;
        case 2: if (p->total) p->done += p->forward ? f2 : -f2; break;
        case 3: p->total += f2; break;
        }
        if (p->total > 0) {
            int pct = (int)std::clamp<long long>(p->done * 100 / p->total, 0, 100);
            if (pct > p->lastPct) { p->lastPct = pct; PostMessageW(p->notify, WM_SETUP_PROGRESS, pct, 0); }
        }
        return IDOK;
    }
    case INSTALLMESSAGE_ACTIONSTART: {
        std::wstring t = FriendlyAction(msg);
        if (!t.empty()) PostMessageW(p->notify, WM_SETUP_STATUS, 0, (LPARAM) new std::wstring(t));
        return 0;
    }
    case INSTALLMESSAGE_ERROR:
    case INSTALLMESSAGE_FATALEXIT:
        p->lastError = msg;
        return 0;
    }
    return 0;
}

// ════════════════ 설치 화면 ════════════════
enum class Screen { Welcome, Maintenance, Newer, Progress, Done, UninstallConfirm, Error, Removed };

class SetupWindow : public D2DWindow {
public:
    bool Create(bool uninstallMode);
    void ShowScreen(Screen s) { screen_ = s; focus_ = -1; Invalidate(); }
    void Shot(const std::wstring& dir);
    // 화면 없이 설치·지우기 (명령줄 /quiet)
    static int Quiet(bool uninstall);

protected:
    void OnPaint(ID2D1DeviceContext*) override;
    LRESULT OnMessage(UINT, WPARAM, LPARAM) override;
    void OnDeviceLost() override { appIcon_.Reset(); }

private:
    struct Hot { D2D1_RECT_F r; int id; };
    enum Id { None = 0, Close = 1, Install, Cancel, Launch, Finish, OptAuto, OptPrtScn, OptDesk, OptAi, Reinstall, Remove, ConfirmRemove,
              KeepSettings, Retry, OpenLog, ToggleAi };
    void AddHot(const D2D1_RECT_F& r, int id) { hots_.push_back({r, id}); }
    int HitAt(float x, float y) const;
    void Act(int id);
    void Button(const D2D1_RECT_F& r, const std::wstring& text, int id, ui::BtnStyle style);
    void Card(const D2D1_RECT_F& r, const wchar_t* emoji, const std::wstring& title, const std::wstring& desc, int id, int toggle);
    void Header(const std::wstring& title, const std::wstring& sub);
    void StartInstall(bool reinstall);
    void StartAiChange(bool add);
    void StartUninstall();
    void Finished(DWORD code, bool uninstall);

    Screen screen_ = Screen::Welcome;
    Installed inst_;
    bool optAuto_ = true, optPrtScn_ = true, optDesk_ = true, optAi_ = false, removeSettings_ = false;
    bool busy_ = false, lastWasUninstall_ = false;
    int pct_ = 0;
    std::wstring status_, error_, logPath_;
    std::vector<Hot> hots_;
    int hover_ = None, press_ = None, focus_ = -1;
    bool keyboard_ = false;
    std::thread worker_;
    MsiProgress prog_;
    Com<ID2D1Bitmap> appIcon_;
    Com<IDWriteTextFormat> fTitle_, fSub_, fBody_, fCardT_, fCardD_, fBtn_, fSmall_, fBig_;
};

bool SetupWindow::Create(bool uninstallMode) {
    inst_ = FindInstalled();
    float s = 1.f;
    {
        POINT cp; GetCursorPos(&cp);
        HMONITOR mon = MonitorFromPoint(cp, MONITOR_DEFAULTTOPRIMARY);
        UINT dx = 96, dy = 96;
        using Fn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (auto fn = (Fn)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor")) fn(mon, 0, &dx, &dy);
        s = dx / 96.f;
    }
    int w = (int)(620 * s), h = (int)(540 * s);
    MONITORINFO mi{sizeof(mi)};
    POINT cp; GetCursorPos(&cp);
    GetMonitorInfoW(MonitorFromPoint(cp, MONITOR_DEFAULTTOPRIMARY), &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2, y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
    if (!CreateTop(L"깃털찰칵 설치", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME, 0, nullptr, x, y, w, h))
        return false;
    MARGINS m{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd_, &m);
    SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_FRAMECHANGED);
    fTitle_ = Format(26.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
    fSub_ = Format(13.5f);
    fBody_ = WrapFormat(13.5f);
    fCardT_ = Format(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    fCardD_ = Format(12.f);
    fBtn_ = Format(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    fSmall_ = Format(12.f);
    fBig_ = Format(20.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
    // 지금 상태에 맞춘 선택 (업데이트면 지금 쓰는 설정 그대로)
    if (inst_.present) {
        optAuto_ = RegAutoStartOn();
        optPrtScn_ = PrtScnOn();
        optDesk_ = HasDesktopLink();
        optAi_ = AiInstalled(inst_);
    }
    if (uninstallMode) screen_ = inst_.present ? Screen::UninstallConfirm : Screen::Removed;
    else if (inst_.present && CompareVersion(inst_.version, kVersion) == 0) screen_ = Screen::Maintenance;
    else if (inst_.present && CompareVersion(inst_.version, kVersion) > 0) screen_ = Screen::Newer;
    else screen_ = Screen::Welcome;
    return true;
}

int SetupWindow::HitAt(float x, float y) const {
    for (auto& h : hots_) if (x >= h.r.left && x < h.r.right && y >= h.r.top && y < h.r.bottom) return h.id;
    return None;
}

void SetupWindow::Button(const D2D1_RECT_F& r, const std::wstring& text, int id, ui::BtnStyle style) {
    const auto& c = C();
    bool hov = hover_ == id;
    UINT32 bgc, tc;
    switch (style) {
    case ui::BtnStyle::Primary: bgc = hov ? c.accentHover : c.accent; tc = c.onAccent; break;
    case ui::BtnStyle::Danger: bgc = c.danger; tc = 0xFFFFFF; break;
    default: bgc = hov ? c.hoverStrong : c.bgBar; tc = c.text; break;
    }
    FillRound(r, 12, bgc, (style == ui::BtnStyle::Danger && hov) ? 0.88f : 1.f);
    Text(text, fBtn_.Get(), r, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
    AddHot(r, id);
}

void SetupWindow::Card(const D2D1_RECT_F& r, const wchar_t* emoji, const std::wstring& title, const std::wstring& desc, int id, int toggle) {
    const auto& c = C();
    bool hov = hover_ == id;
    FillRound(r, 14, hov ? c.hover : c.bgSub);
    StrokeRound(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 14, c.line, 1);
    float cy = (r.top + r.bottom) / 2;
    Emoji(emoji, D2D1::RectF(r.left + 18, cy - 15, r.left + 48, cy + 15));
    float tx = r.left + 64, tr = r.right - (toggle >= 0 ? 70 : 34);
    Text(title, fCardT_.Get(), D2D1::RectF(tx, cy - 20, tr, cy + 1), c.text);
    Text(desc, fCardD_.Get(), D2D1::RectF(tx, cy + 2, tr, cy + 21), c.text3);
    if (toggle >= 0) Toggle(D2D1::RectF(r.right - 60, cy - 11, r.right - 18, cy + 11), toggle == 1, hov);
    else Chevron(r.right - 22, cy, 10, 0, c.text3, 1.6f);
    AddHot(r, id);
}

void SetupWindow::Header(const std::wstring& title, const std::wstring& sub) {
    const auto& c = C();
    if (appIcon_) dc_->DrawBitmap(appIcon_.Get(), D2D1::RectF(32, 30, 96, 94), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    Text(title, fTitle_.Get(), D2D1::RectF(110, 34, ClientW() - 60, 68), c.text);
    Text(sub, fSub_.Get(), D2D1::RectF(110, 68, ClientW() - 60, 90), c.text2);
}

void SetupWindow::OnPaint(ID2D1DeviceContext*) {
    const auto& c = C();
    hots_.clear();
    float W = ClientW(), H = ClientH();
    if (!appIcon_) {
        // 실행 파일의 깃털이 아이콘 (256 크기를 곱게 줄여 그림)
        HICON hi = nullptr;
        if (SUCCEEDED(LoadIconWithScaleDown(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), PxI(64), PxI(64), &hi)) && hi && WIC()) {
            Com<IWICBitmap> wb;
            Com<IWICFormatConverter> conv;
            if (SUCCEEDED(WIC()->CreateBitmapFromHICON(hi, wb.Put())) && SUCCEEDED(WIC()->CreateFormatConverter(conv.Put())) &&
                SUCCEEDED(conv->Initialize(wb.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
                dc_->CreateBitmapFromWicBitmap(conv.Get(), nullptr, appIcon_.Put());
            DestroyIcon(hi);
        }
    }
    // 닫기
    D2D1_RECT_F cr = D2D1::RectF(W - 48, 14, W - 14, 48);
    if (!busy_) {
        if (hover_ == Close) FillRound(cr, 9, c.hover);
        Cross((cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2, 11, c.text3, 1.6f);
        AddHot(cr, Close);
    }
    std::wstring ver = std::wstring(L"v") + kVersion;
    const float pad = 32;
    D2D1_RECT_F primary = D2D1::RectF(W - pad - 168, H - pad - 48, W - pad, H - pad);
    D2D1_RECT_F secondary = D2D1::RectF(primary.left - 10 - 112, primary.top, primary.left - 10, primary.bottom);
    switch (screen_) {
    case Screen::Welcome: {
        bool upgrade = inst_.present;
        Header(L"깃털찰칵", upgrade ? L"v" + inst_.version + L" → " + ver + L" 새 버전으로 바꿈" : L"화면 캡처 · 그림 속 글자까지 찾기 · " + ver);
        float y = 122;
        Card(D2D1::RectF(pad, y, W - pad, y + 66), L"1F4CC", L"윈도 시작할 때 알림 영역에 띄우기", L"단축키가 바로 통함 · 설정에서 언제든 끌 수 있음", OptAuto, optAuto_ ? 1 : 0);
        y += 76;
        Card(D2D1::RectF(pad, y, W - pad, y + 66), L"2328", L"PrtScn 키로 깃털찰칵", L"윈도 기본 캡처 대신 영역 캡처 · Alt+PrtScn 창 · Shift+PrtScn 전체", OptPrtScn, optPrtScn_ ? 1 : 0);
        y += 76;
        Card(D2D1::RectF(pad, y, W - pad, y + 66), L"1F916", L"AI 편집 모듈 (선택)", L"배경 지우기·화질 개선·AI 지우개 · 약 0.5MB 더 씀", OptAi, optAi_ ? 1 : 0);
        y += 76;
        Card(D2D1::RectF(pad, y, W - pad, y + 66), L"1F5A5", L"바탕 화면에 바로 가기", L"바탕 화면 아이콘으로 보관함 열기", OptDesk, optDesk_ ? 1 : 0);
        Text(L"설치 위치: 내 사용자 폴더 · 관리자 권한 필요 없음", fSmall_.Get(), D2D1::RectF(pad, primary.top, secondary.left - 12, primary.bottom), c.text3);
        Button(secondary, L"취소", Cancel, ui::BtnStyle::Normal);
        Button(primary, upgrade ? L"업데이트하기" : L"설치하기", Install, ui::BtnStyle::Primary);
        break;
    }
    case Screen::Maintenance:
    case Screen::Newer: {
        bool newer = screen_ == Screen::Newer;
        Header(L"깃털찰칵", newer ? L"더 새로운 v" + inst_.version + L"이(가) 이미 설치되어 있음" : L"v" + inst_.version + L" 설치되어 있음");
        float y = 132;
        if (!newer) {
            Card(D2D1::RectF(pad, y, W - pad, y + 70), L"1F527", L"다시 설치", L"프로그램 파일을 새로 깔아 고침 · 설정은 그대로", Reinstall, -1);
            y += 82;
            Card(D2D1::RectF(pad, y, W - pad, y + 70), L"1F916", optAi_ ? L"AI 편집 모듈 지우기" : L"AI 편집 모듈 설치",
                 L"배경 지우기·화질 개선·AI 지우개 (선택 설치)", ToggleAi, -1);
            y += 82;
        }
        Card(D2D1::RectF(pad, y, W - pad, y + 70), L"1F9F9", L"지우기", L"깃털찰칵을 이 PC에서 지움 (캡처한 그림은 그대로)", Remove, -1);
        Button(primary, L"닫기", Finish, ui::BtnStyle::Normal);
        break;
    }
    case Screen::Progress: {
        Header(lastWasUninstall_ ? L"지우는 중" : L"설치하는 중", status_.empty() ? L"잠시만 기다리면 됨" : status_);
        float y = 190;
        D2D1_RECT_F bar = D2D1::RectF(pad, y, W - pad, y + 10);
        FillRound(bar, 5, c.bgBar);
        if (pct_ > 0) FillRound(D2D1::RectF(bar.left, bar.top, bar.left + (bar.right - bar.left) * pct_ / 100.f, bar.bottom), 5, c.accent);
        Text(std::to_wstring(pct_) + L"%", fBig_.Get(), D2D1::RectF(pad, y + 24, W - pad, y + 60), c.text2);
        Emoji(L"1FAB6", D2D1::RectF(W - pad - 40, y + 24, W - pad, y + 64), 0.9f);
        break;
    }
    case Screen::Done: {
        Header(L"설치를 마쳤음", L"깃털찰칵 " + ver);
        float y = 128;
        auto tip = [&](const wchar_t* e, const std::wstring& t, const std::wstring& d) {
            Emoji(e, D2D1::RectF(pad + 4, y + 4, pad + 32, y + 32));
            Text(t, fCardT_.Get(), D2D1::RectF(pad + 46, y, W - pad, y + 20), c.text);
            Text(d, fCardD_.Get(), D2D1::RectF(pad + 46, y + 20, W - pad, y + 38), c.text3);
            y += 54;
        };
        tip(L"1F4F7", optPrtScn_ ? L"PrtScn · Ctrl+Shift+C" : L"Ctrl+Shift+C", L"영역 캡처 — 창·칸에 마우스를 올리고 누르기만 해도 됨");
        tip(L"1F4DC", L"Ctrl+Shift+S · Ctrl+Shift+O", L"스크롤 캡처 · 바로 글자 추출");
        tip(L"1F5C2", L"Ctrl+Shift+L", L"보관함 — 그림 속 글자로 찾기, 깃털파인더에서도 찾음");
        tip(L"1FAB6", L"알림 영역 아이콘", L"모든 캡처·도구·설정");
        Button(secondary, L"닫기", Finish, ui::BtnStyle::Normal);
        Button(primary, L"깃털찰칵 시작", Launch, ui::BtnStyle::Primary);
        break;
    }
    case Screen::UninstallConfirm: {
        Header(L"깃털찰칵을 지울까요?", L"v" + inst_.version + L" · 프로그램 파일과 바로 가기를 지움");
        float y = 128;
        TextTop(L"PrtScn 연결과 윈도 시작 프로그램 등록도 원래대로 돌아감.\n캡처한 그림·편집 전 원본·검색 색인은 지우지 않음.", fBody_.Get(),
                D2D1::RectF(pad, y, W - pad, y + 60), c.text2);
        y += 76;
        D2D1_RECT_F cb = D2D1::RectF(pad, y, pad + 20, y + 20);
        if (removeSettings_) { FillRound(cb, 6, c.accent); Check((cb.left + cb.right) / 2, (cb.top + cb.bottom) / 2 + 0.5f, 11, c.onAccent, 1.9f); }
        else StrokeRound(D2D1::RectF(cb.left + 0.75f, cb.top + 0.75f, cb.right - 0.75f, cb.bottom - 0.75f), 6, hover_ == KeepSettings ? c.text3 : c.disabled, 1.5f);
        Text(L"설정(저장 폴더·단축키)도 함께 지우기", fSub_.Get(), D2D1::RectF(pad + 32, y - 2, W - pad, y + 22), c.text2);
        AddHot(D2D1::RectF(pad, y - 4, pad + 280, y + 24), KeepSettings);
        Button(secondary, L"취소", Cancel, ui::BtnStyle::Normal);
        Button(primary, L"지우기", ConfirmRemove, ui::BtnStyle::Danger);
        break;
    }
    case Screen::Removed: {
        Header(inst_.present ? L"깃털찰칵을 지웠음" : L"설치되어 있지 않음", L"다시 쓰려면 설치 파일을 실행하면 됨");
        Emoji(L"1F44B", D2D1::RectF(W / 2 - 36, 170, W / 2 + 36, 242));
        Button(primary, L"닫기", Finish, ui::BtnStyle::Primary);
        break;
    }
    case Screen::Error: {
        Header(lastWasUninstall_ ? L"지우지 못했음" : L"설치하지 못했음", L"아래 내용을 확인한 뒤 다시 하면 됨");
        float y = 124;
        D2D1_RECT_F box = D2D1::RectF(pad, y, W - pad, y + 150);
        FillRound(box, 12, c.bgSub);
        Emoji(L"26A0", D2D1::RectF(box.left + 16, box.top + 16, box.left + 44, box.top + 44));
        TextTop(error_, fBody_.Get(), D2D1::RectF(box.left + 56, box.top + 16, box.right - 16, box.bottom - 10), c.text2);
        Button(D2D1::RectF(pad, primary.top, pad + 120, primary.bottom), L"기록 열기", OpenLog, ui::BtnStyle::Normal);
        Button(secondary, L"닫기", Finish, ui::BtnStyle::Normal);
        Button(primary, L"다시 하기", Retry, ui::BtnStyle::Primary);
        break;
    }
    }
    // 키보드로 고른 곳 표시
    if (keyboard_ && focus_ >= 0 && focus_ < (int)hots_.size()) {
        D2D1_RECT_F r = hots_[focus_].r;
        StrokeRound(D2D1::RectF(r.left - 3, r.top - 3, r.right + 3, r.bottom + 3), 15, c.accent, 1.5f);
    }
}

void SetupWindow::Act(int id) {
    switch (id) {
    case Close: case Cancel: case Finish: if (!busy_) PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
    case OptAuto: optAuto_ = !optAuto_; break;
    case OptPrtScn: optPrtScn_ = !optPrtScn_; break;
    case OptAi: optAi_ = !optAi_; break;
    case ToggleAi: StartAiChange(!optAi_); break;
    case OptDesk: optDesk_ = !optDesk_; break;
    case KeepSettings: removeSettings_ = !removeSettings_; break;
    case Install: StartInstall(false); break;
    case Reinstall: StartInstall(true); break;
    case Remove: ShowScreen(Screen::UninstallConfirm); break;
    case ConfirmRemove: StartUninstall(); break;
    case Retry: if (lastWasUninstall_) StartUninstall(); else StartInstall(inst_.present && CompareVersion(inst_.version, kVersion) == 0); break;
    case OpenLog: if (!logPath_.empty()) ShellExecuteW(hwnd_, L"open", L"notepad.exe", (L"\"" + logPath_ + L"\"").c_str(), nullptr, SW_SHOWNORMAL); break;
    case Launch: {
        std::wstring exe = InstalledExe(FindInstalled());
        ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, util::Parent(exe).c_str(), SW_SHOWNORMAL);
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        break;
    }
    }
    Invalidate();
}

void SetupWindow::StartInstall(bool reinstall) {
    if (busy_) return;
    busy_ = true;
    lastWasUninstall_ = false;
    pct_ = 0;
    status_ = L"준비하는 중";
    ShowScreen(Screen::Progress);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    logPath_ = util::Join(tmp, L"FeatherCaptureSetup.log");
    prog_ = {};
    prog_.notify = hwnd_;
    if (worker_.joinable()) worker_.join();
    bool autoS = optAuto_, prt = optPrtScn_, desk = optDesk_, ai = optAi_;
    std::wstring log = logPath_;
    worker_ = std::thread([this, reinstall, autoS, prt, desk, ai, log]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        PostMessageW(hwnd_, WM_SETUP_STATUS, 0, (LPARAM) new std::wstring(L"실행 중인 깃털찰칵 닫는 중"));
        QuitRunningApp();
        std::wstring msi;
        DWORD r;
        if (!ExtractMsi(msi)) r = ERROR_INSTALL_PACKAGE_OPEN_FAILED;
        else {
            MsiSetInternalUI(INSTALLUILEVEL_NONE, nullptr);
            MsiSetExternalUIW(MsiHandler, INSTALLLOGMODE_PROGRESS | INSTALLLOGMODE_ACTIONSTART | INSTALLLOGMODE_ERROR | INSTALLLOGMODE_FATALEXIT, &prog_);
            MsiEnableLogW(INSTALLLOGMODE_VERBOSE, log.c_str(), INSTALLLOGATTRIBUTES_FLUSHEACHLINE);
            std::wstring props = L"REBOOT=ReallySuppress MSIRESTARTMANAGERCONTROL=Disable";
            if (reinstall) props += L" REINSTALL=ALL REINSTALLMODE=vamus";
            else props += ai ? L" ADDLOCAL=Main,AiModule" : L" ADDLOCAL=Main";
            r = MsiInstallProductW(msi.c_str(), props.c_str());
            DeleteFileW(msi.c_str());
        }
        if (r == ERROR_SUCCESS || r == ERROR_SUCCESS_REBOOT_REQUIRED) {
            PostMessageW(hwnd_, WM_SETUP_STATUS, 0, (LPARAM) new std::wstring(L"선택한 설정 반영하는 중"));
            Installed in = FindInstalled();
            std::wstring exe = InstalledExe(in);
            RunAndWait(exe, std::wstring(L"/setprtscn ") + (prt ? L"on" : L"off") + L" /setautostart " + (autoS ? L"on" : L"off"));
            MakeDesktopLink(exe, desk);
            RegisterArp(in);
            if (autoS) {
                // 바로 트레이에 띄워 두어 단축키가 곧장 통하게 함
                ShellExecuteW(nullptr, L"open", exe.c_str(), L"/tray", util::Parent(exe).c_str(), SW_HIDE);
            }
            r = ERROR_SUCCESS;
        }
        CoUninitialize();
        PostMessageW(hwnd_, WM_SETUP_DONE, r, 0);
    });
}

// 설치된 상태에서 AI 편집 모듈만 더하거나 뺌
void SetupWindow::StartAiChange(bool add) {
    if (busy_ || !inst_.present) return;
    busy_ = true;
    lastWasUninstall_ = false;
    pct_ = 0;
    status_ = add ? L"AI 편집 모듈 설치하는 중" : L"AI 편집 모듈 지우는 중";
    optAi_ = add;
    ShowScreen(Screen::Progress);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    logPath_ = util::Join(tmp, L"FeatherCaptureSetup.log");
    prog_ = {};
    prog_.notify = hwnd_;
    if (worker_.joinable()) worker_.join();
    std::wstring log = logPath_;
    worker_ = std::thread([this, add, log]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        QuitRunningApp();
        std::wstring msi;
        DWORD r;
        if (!ExtractMsi(msi)) r = ERROR_INSTALL_PACKAGE_OPEN_FAILED;
        else {
            MsiSetInternalUI(INSTALLUILEVEL_NONE, nullptr);
            MsiSetExternalUIW(MsiHandler, INSTALLLOGMODE_PROGRESS | INSTALLLOGMODE_ACTIONSTART | INSTALLLOGMODE_ERROR | INSTALLLOGMODE_FATALEXIT, &prog_);
            MsiEnableLogW(INSTALLLOGMODE_VERBOSE, log.c_str(), INSTALLLOGATTRIBUTES_FLUSHEACHLINE);
            std::wstring props = std::wstring(L"REBOOT=ReallySuppress MSIRESTARTMANAGERCONTROL=Disable ") + (add ? L"ADDLOCAL=AiModule" : L"REMOVE=AiModule");
            r = MsiInstallProductW(msi.c_str(), props.c_str());
            DeleteFileW(msi.c_str());
        }
        if (r == ERROR_SUCCESS_REBOOT_REQUIRED) r = ERROR_SUCCESS;
        CoUninitialize();
        PostMessageW(hwnd_, WM_SETUP_DONE, r, 0);
    });
}

void SetupWindow::StartUninstall() {
    if (busy_) return;
    busy_ = true;
    lastWasUninstall_ = true;
    pct_ = 0;
    status_ = L"준비하는 중";
    ShowScreen(Screen::Progress);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    logPath_ = util::Join(tmp, L"FeatherCaptureUninstall.log");
    prog_ = {};
    prog_.notify = hwnd_;
    if (worker_.joinable()) worker_.join();
    std::wstring code = inst_.productCode, log = logPath_;
    bool wipe = removeSettings_;
    worker_ = std::thread([this, code, log, wipe]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        PostMessageW(hwnd_, WM_SETUP_STATUS, 0, (LPARAM) new std::wstring(L"실행 중인 깃털찰칵 닫는 중"));
        QuitRunningApp();
        MsiSetInternalUI(INSTALLUILEVEL_NONE, nullptr);
        MsiSetExternalUIW(MsiHandler, INSTALLLOGMODE_PROGRESS | INSTALLLOGMODE_ACTIONSTART | INSTALLLOGMODE_ERROR | INSTALLLOGMODE_FATALEXIT, &prog_);
        MsiEnableLogW(INSTALLLOGMODE_VERBOSE, log.c_str(), INSTALLLOGATTRIBUTES_FLUSHEACHLINE);
        DWORD r = code.empty() ? ERROR_UNKNOWN_PRODUCT
                               : MsiConfigureProductExW(code.c_str(), INSTALLLEVEL_DEFAULT, INSTALLSTATE_ABSENT, L"REBOOT=ReallySuppress");
        if (r == ERROR_SUCCESS || r == ERROR_SUCCESS_REBOOT_REQUIRED || r == ERROR_UNKNOWN_PRODUCT) {
            MakeDesktopLink(L"", false);
            RegDeleteTreeW(HKEY_CURRENT_USER, kArpKey);
            RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"FeatherCapture");
            if (wipe) {
                std::wstring dir = util::Join(KnownFolder(FOLDERID_RoamingAppData), L"FeatherCapture");
                DeleteFileW(util::Join(dir, L"settings.ini").c_str());
                DeleteFileW(util::Join(dir, L"settings.ini.tmp").c_str());
                RemoveDirectoryW(dir.c_str());
            }
            r = ERROR_SUCCESS;
        }
        CoUninitialize();
        PostMessageW(hwnd_, WM_SETUP_DONE, r, 1);
    });
}

void SetupWindow::Finished(DWORD code, bool uninstall) {
    if (worker_.joinable()) worker_.join();
    busy_ = false;
    if (code == ERROR_SUCCESS) {
        if (uninstall) {
            ShowScreen(Screen::Removed);
            // 보관해 둔 설치 파일에서 실행 중이면 끝난 뒤 그 폴더를 지움
            if (util::IsSameOrInside(ExePath(), CacheDir())) g_removeCacheAtExit = true;
            else { DeleteFileW(CachedSetup().c_str()); RemoveDirectoryW(CacheDir().c_str()); }
        } else {
            ShowScreen(Screen::Done);
        }
        return;
    }
    std::wstring txt = prog_.lastError;
    if (txt.empty()) txt = util::ErrorText(code);
    if (code == ERROR_INSTALL_USEREXIT) txt = L"설치를 멈췄음.";
    error_ = txt + L"\n\n기록 파일: " + logPath_;
    ShowScreen(Screen::Error);
}

LRESULT SetupWindow::OnMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_NCACTIVATE: return DefWindowProcW(hwnd_, msg, wp, -1);
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd_, &p);
        return HitAt(Dip(p.x), Dip(p.y)) == None ? HTCAPTION : HTCLIENT;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSEMOVE: {
        int h = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        if (h != hover_) { hover_ = h; Invalidate(); }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE: hover_ = None; Invalidate(); return 0;
    case WM_LBUTTONDOWN: press_ = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp))); SetCapture(hwnd_); return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        int h = HitAt(Dip(GET_X_LPARAM(lp)), Dip(GET_Y_LPARAM(lp)));
        if (h == press_ && h != None) Act(h);
        press_ = None;
        return 0;
    }
    case WM_KEYDOWN: {
        int n = (int)hots_.size();
        bool shift = GetKeyState(VK_SHIFT) < 0;
        if (wp == VK_ESCAPE) { if (!busy_) PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0; }
        if (wp == VK_TAB || wp == VK_DOWN || wp == VK_UP || wp == VK_LEFT || wp == VK_RIGHT) {
            if (!n) return 0;
            keyboard_ = true;
            int dir = (wp == VK_UP || wp == VK_LEFT || (wp == VK_TAB && shift)) ? -1 : 1;
            focus_ = (focus_ < 0) ? (dir > 0 ? 0 : n - 1) : (focus_ + dir + n) % n;
            Invalidate();
            return 0;
        }
        if (wp == VK_SPACE || wp == VK_RETURN) {
            if (keyboard_ && focus_ >= 0 && focus_ < n) Act(hots_[focus_].id);
            else if (wp == VK_RETURN) {
                // Enter = 화면의 주 단추
                switch (screen_) {
                case Screen::Welcome: Act(Install); break;
                case Screen::Done: Act(Launch); break;
                case Screen::Removed: case Screen::Maintenance: case Screen::Newer: Act(Finish); break;
                case Screen::Error: Act(Retry); break;
                default: break;
                }
            }
            return 0;
        }
        break;
    }
    case WM_SETUP_PROGRESS: pct_ = std::max(pct_, (int)wp); Invalidate(); return 0;
    case WM_SETUP_STATUS: {
        auto* s = reinterpret_cast<std::wstring*>(lp);
        status_ = *s;
        delete s;
        Invalidate();
        return 0;
    }
    case WM_SETUP_DONE: Finished((DWORD)wp, lp != 0); return 0;
    case WM_DPICHANGED: {
        RECT* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        break;
    }
    case WM_SETTINGCHANGE:
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
            SetDark(SystemPrefersDark());
            ApplyFrame(hwnd_);
            Invalidate();
        }
        break;
    case WM_CLOSE:
        if (busy_) return 0; // 설치 중에는 닫지 않음 (반쯤 설치된 채로 남지 않도록)
        DestroyWindow(hwnd_);
        return 0;
    case WM_DESTROY:
        if (worker_.joinable()) worker_.join();
        PostQuitMessage(0);
        return 0;
    }
    return D2DWindow::OnMessage(msg, wp, lp);
}

void Pump(int ms) {
    ULONGLONG until = GetTickCount64() + ms;
    while (GetTickCount64() < until) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
}

void SetupWindow::Shot(const std::wstring& dir) {
    CreateDirectoryW(dir.c_str(), nullptr);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    inst_ = {};
    optAuto_ = optPrtScn_ = optDesk_ = true;
    optAi_ = false;
    struct S { Screen s; const wchar_t* name; bool dark; } list[] = {
        {Screen::Welcome, L"setup-1-welcome.png", false}, {Screen::Progress, L"setup-2-progress.png", false},
        {Screen::Done, L"setup-3-done.png", false}, {Screen::Welcome, L"setup-4-welcome-dark.png", true},
        {Screen::Maintenance, L"setup-5-maintenance-dark.png", true}, {Screen::UninstallConfirm, L"setup-6-uninstall.png", false},
    };
    for (auto& x : list) {
        SetDark(x.dark);
        ApplyFrame(hwnd_);
        if (x.s == Screen::Maintenance || x.s == Screen::UninstallConfirm) { inst_.present = true; inst_.version = kVersion; }
        else inst_ = {};
        if (x.s == Screen::Progress) { pct_ = 62; status_ = L"파일 복사 중"; }
        ShowScreen(x.s);
        Pump(500);
        CaptureWindowPng(hwnd_, util::Join(dir, x.name));
    }
}

int SetupWindow::Quiet(bool uninstall) {
    Installed in = FindInstalled();
    QuitRunningApp();
    MsiSetInternalUI(INSTALLUILEVEL_NONE, nullptr);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    MsiEnableLogW(INSTALLLOGMODE_VERBOSE, util::Join(tmp, uninstall ? L"FeatherCaptureUninstall.log" : L"FeatherCaptureSetup.log").c_str(),
                  INSTALLLOGATTRIBUTES_FLUSHEACHLINE);
    if (uninstall) {
        if (!in.present) return 0;
        UINT r = MsiConfigureProductExW(in.productCode.c_str(), INSTALLLEVEL_DEFAULT, INSTALLSTATE_ABSENT, L"REBOOT=ReallySuppress");
        if (r != ERROR_SUCCESS && r != ERROR_SUCCESS_REBOOT_REQUIRED) return (int)r;
        MakeDesktopLink(L"", false);
        RegDeleteTreeW(HKEY_CURRENT_USER, kArpKey);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"FeatherCapture");
        if (util::IsSameOrInside(ExePath(), CacheDir())) g_removeCacheAtExit = true;
        else { DeleteFileW(CachedSetup().c_str()); RemoveDirectoryW(CacheDir().c_str()); }
        return 0;
    }
    std::wstring msi;
    if (!ExtractMsi(msi)) return ERROR_INSTALL_PACKAGE_OPEN_FAILED;
    std::wstring props = L"REBOOT=ReallySuppress MSIRESTARTMANAGERCONTROL=Disable";
    if (in.present && CompareVersion(in.version, kVersion) == 0) props += L" REINSTALL=ALL REINSTALLMODE=vamus";
    else props += AiInstalled(in) ? L" ADDLOCAL=Main,AiModule" : L" ADDLOCAL=Main";
    UINT r = MsiInstallProductW(msi.c_str(), props.c_str());
    DeleteFileW(msi.c_str());
    if (r != ERROR_SUCCESS && r != ERROR_SUCCESS_REBOOT_REQUIRED) return (int)r;
    Installed now = FindInstalled();
    // 화면 없이 설치할 때는 PrtScn 설정을 건드리지 않음
    RunAndWait(InstalledExe(now), L"/setautostart on");
    RegisterArp(now);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    for (int i = 1; argv && i < argc; ++i) args.push_back(util::Lower(argv[i]));
    std::vector<std::wstring> raw;
    for (int i = 1; argv && i < argc; ++i) raw.push_back(argv[i]);
    if (argv) LocalFree(argv);
    auto has = [&](const wchar_t* a) { return std::find(args.begin(), args.end(), a) != args.end(); };
    bool uninstall = has(L"/uninstall") || has(L"/x");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (has(L"/quiet") || has(L"/q")) {
        int r = SetupWindow::Quiet(uninstall);
        CoUninitialize();
        if (g_removeCacheAtExit) ScheduleCacheRemoval();
        return r;
    }
    if (!InitFromResources()) return 1;
    SetDark(SystemPrefersDark());
    SetupWindow w;
    if (!w.Create(uninstall)) return 1;
    for (size_t i = 0; i + 1 < raw.size(); ++i)
        if (args[i] == L"/shot") {
            w.Shot(util::Normalize(raw[i + 1]));
            DestroyWindow(w.hwnd());
            Shutdown();
            CoUninitialize();
            return 0;
        }
    ShowWindow(w.hwnd(), SW_SHOW);
    SetForegroundWindow(w.hwnd());
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    Shutdown();
    CoUninitialize();
    if (g_removeCacheAtExit) ScheduleCacheRemoval();
    return 0;
}
