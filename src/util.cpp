#include "util.h"
#include <cwctype>

namespace util {

static bool IsSep(wchar_t c) { return c == L'\\' || c == L'/'; }

std::wstring Join(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (IsSep(dir.back())) return dir + name;
    return dir + L"\\" + name;
}

bool IsDriveRoot(const std::wstring& path) {
    // "C:\" 또는 "C:" 또는 "\\server\share"
    if (path.size() == 2 && path[1] == L':') return true;
    if (path.size() == 3 && path[1] == L':' && IsSep(path[2])) return true;
    if (path.size() > 2 && IsSep(path[0]) && IsSep(path[1])) {
        size_t s1 = path.find_first_of(L"\\/", 2);
        if (s1 == std::wstring::npos) return true;
        size_t s2 = path.find_first_of(L"\\/", s1 + 1);
        return s2 == std::wstring::npos || s2 == path.size() - 1;
    }
    return false;
}

std::wstring Parent(const std::wstring& path) {
    if (path.empty() || IsDriveRoot(path)) return L"";
    std::wstring p = path;
    while (p.size() > 3 && IsSep(p.back())) p.pop_back();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    std::wstring par = p.substr(0, pos);
    if (par.size() == 2 && par[1] == L':') par += L"\\";
    if (par.empty()) return L"";
    return par;
}

std::wstring FileName(const std::wstring& path) {
    std::wstring p = path;
    while (p.size() > 3 && IsSep(p.back())) p.pop_back();
    if (IsDriveRoot(p)) return p;
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(pos + 1);
}

std::wstring Extension(const std::wstring& name) {
    size_t pos = name.find_last_of(L'.');
    if (pos == std::wstring::npos || pos == 0) return L"";
    return name.substr(pos + 1);
}

std::wstring StripExtension(const std::wstring& name) {
    size_t pos = name.find_last_of(L'.');
    if (pos == std::wstring::npos || pos == 0) return name;
    return name.substr(0, pos);
}

std::wstring Normalize(const std::wstring& path) {
    if (path.empty()) return path;
    std::wstring in = path;
    for (auto& c : in) if (c == L'/') c = L'\\';
    if (in.size() == 2 && in[1] == L':') in += L"\\";
    DWORD n = GetFullPathNameW(in.c_str(), 0, nullptr, nullptr);
    std::wstring out;
    if (n) {
        out.resize(n);
        DWORD m = GetFullPathNameW(in.c_str(), n, out.data(), nullptr);
        out.resize(m);
    } else {
        out = in;
    }
    // \\?\ 접두어 제거해 표시용 경로로 통일
    if (out.rfind(L"\\\\?\\UNC\\", 0) == 0) out = L"\\\\" + out.substr(8);
    else if (out.rfind(L"\\\\?\\", 0) == 0) out = out.substr(4);
    while (out.size() > 3 && IsSep(out.back()) && !IsDriveRoot(out)) out.pop_back();
    if (out.size() == 2 && out[1] == L':') out += L"\\";
    if (out.size() >= 2 && out[1] == L':') out[0] = (wchar_t)towupper(out[0]);
    return out;
}

std::wstring LongPath(const std::wstring& path) {
    if (path.rfind(L"\\\\?\\", 0) == 0) return path;
    std::wstring p = Normalize(path);
    if (p.size() >= 2 && IsSep(p[0]) && IsSep(p[1])) return L"\\\\?\\UNC\\" + p.substr(2);
    if (p.size() >= 2 && p[1] == L':') return L"\\\\?\\" + p;
    return p;
}

bool PathEquals(const std::wstring& a, const std::wstring& b) {
    std::wstring na = Normalize(a), nb = Normalize(b);
    return CompareStringOrdinal(na.c_str(), (int)na.size(), nb.c_str(), (int)nb.size(), TRUE) == CSTR_EQUAL;
}

bool IsSameOrInside(const std::wstring& child, const std::wstring& parent) {
    std::wstring c = Normalize(child), p = Normalize(parent);
    if (CompareStringOrdinal(c.c_str(), (int)c.size(), p.c_str(), (int)p.size(), TRUE) == CSTR_EQUAL) return true;
    if (!p.empty() && !IsSep(p.back())) p += L"\\";
    if (c.size() < p.size()) return false;
    return CompareStringOrdinal(c.c_str(), (int)p.size(), p.c_str(), (int)p.size(), TRUE) == CSTR_EQUAL;
}

std::vector<std::wstring> SplitPath(const std::wstring& path) {
    // "C:\a\b" → ["C:\", "C:\a", "C:\a\b"]
    std::vector<std::wstring> parts;
    std::wstring p = Normalize(path);
    while (!p.empty()) {
        parts.push_back(p);
        std::wstring par = Parent(p);
        if (par.empty() || PathEquals(par, p)) break;
        p = par;
    }
    std::reverse(parts.begin(), parts.end());
    return parts;
}

std::wstring VolumeRoot(const std::wstring& path) {
    wchar_t buf[MAX_PATH * 2] = {};
    std::wstring p = Normalize(path);
    if (GetVolumePathNameW(p.c_str(), buf, MAX_PATH * 2)) return buf;
    return p.size() >= 3 ? p.substr(0, 3) : p;
}

bool SameVolume(const std::wstring& a, const std::wstring& b) {
    return PathEquals(VolumeRoot(a), VolumeRoot(b));
}

std::wstring ExpandEnv(const std::wstring& s) {
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (!n) return s;
    std::wstring out(n, L'\0');
    ExpandEnvironmentStringsW(s.c_str(), out.data(), n);
    if (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

std::wstring ValidateName(const std::wstring& name) {
    if (Trim(name).empty()) return L"이름을 입력해 주세요.";
    for (wchar_t c : name) {
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) return L"이름에 \\ / : * ? \" < > | 문자는 쓸 수 없습니다.";
    }
    if (name.back() == L' ' || name.back() == L'.') return L"이름이 공백이나 마침표로 끝날 수 없습니다.";
    std::wstring base = Lower(name);
    size_t dot = base.find(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);
    while (!base.empty() && base.back() == L' ') base.pop_back();
    static const wchar_t* reserved[] = {L"con", L"prn", L"aux", L"nul",
        L"com1", L"com2", L"com3", L"com4", L"com5", L"com6", L"com7", L"com8", L"com9",
        L"lpt1", L"lpt2", L"lpt3", L"lpt4", L"lpt5", L"lpt6", L"lpt7", L"lpt8", L"lpt9"};
    for (auto r : reserved) if (base == r) return L"'" + name + L"'은(는) 윈도에서 예약된 이름이라 쓸 수 없습니다.";
    if (name.size() > 255) return L"이름이 너무 깁니다(최대 255자).";
    return L"";
}

std::wstring UniqueName(const std::wstring& dir, const std::wstring& name, bool isDir) {
    // 같은 이름이 없으면 그대로 (예전에는 늘 " (2)"가 붙었음)
    if (GetFileAttributesW(LongPath(Join(dir, name)).c_str()) == INVALID_FILE_ATTRIBUTES) return name;
    std::wstring stem = isDir ? name : StripExtension(name);
    std::wstring ext = isDir ? L"" : Extension(name);
    // 이미 "이름 (3)" 꼴이면 숫자 떼고 다시 매김
    if (stem.size() > 4 && stem.back() == L')') {
        size_t open = stem.rfind(L" (");
        if (open != std::wstring::npos) {
            bool digits = open + 2 < stem.size() - 1;
            for (size_t i = open + 2; i < stem.size() - 1; ++i) if (!iswdigit(stem[i])) digits = false;
            if (digits) stem = stem.substr(0, open);
        }
    }
    for (int i = 2; i < 100000; ++i) {
        std::wstring cand = stem + L" (" + std::to_wstring(i) + L")" + (ext.empty() ? L"" : L"." + ext);
        if (GetFileAttributesW(LongPath(Join(dir, cand)).c_str()) == INVALID_FILE_ATTRIBUTES) return cand;
    }
    return name;
}

// ── 빠른 거르기 ──
static const wchar_t kChoseong[19] = {0x3131, 0x3132, 0x3134, 0x3137, 0x3138, 0x3139, 0x3141, 0x3142, 0x3143, 0x3145,
                                      0x3146, 0x3147, 0x3148, 0x3149, 0x314A, 0x314B, 0x314C, 0x314D, 0x314E};

static bool CharMatch(wchar_t q, wchar_t n) {
    if (q == n || towlower(q) == towlower(n)) return true;
    // 초성만 친 글자(ㄱ~ㅎ)는 그 초성으로 시작하는 한글 글자와 맞음
    if (q >= 0x3131 && q <= 0x314E && n >= 0xAC00 && n <= 0xD7A3) return kChoseong[(n - 0xAC00) / 588] == q;
    return false;
}

static bool WildMatch(const wchar_t* p, const wchar_t* s) {
    const wchar_t* star = nullptr;
    const wchar_t* back = nullptr;
    while (*s) {
        if (*p == L'*') { star = p++; back = s; continue; }
        if (*p && (*p == L'?' || CharMatch(*p, *s))) { ++p; ++s; continue; }
        if (star) { p = star + 1; s = ++back; continue; }
        return false;
    }
    while (*p == L'*') ++p;
    return *p == 0;
}

static bool ContainsTerm(const std::wstring& name, const std::wstring& term) {
    if (term.size() > name.size()) return false;
    for (size_t i = 0; i + term.size() <= name.size(); ++i) {
        size_t k = 0;
        while (k < term.size() && CharMatch(term[k], name[i + k])) ++k;
        if (k == term.size()) return true;
    }
    return false;
}

bool MatchFilter(const std::wstring& name, const std::wstring& query) {
    size_t i = 0;
    bool any = false;
    while (i < query.size()) {
        while (i < query.size() && iswspace(query[i])) ++i;
        size_t j = i;
        while (j < query.size() && !iswspace(query[j])) ++j;
        if (j > i) {
            std::wstring term = query.substr(i, j - i);
            any = true;
            bool ok = term.find_first_of(L"*?") != std::wstring::npos ? WildMatch(term.c_str(), name.c_str()) : ContainsTerm(name, term);
            if (!ok) return false;
        }
        i = j;
    }
    return any || query.empty();
}

std::wstring FormatSize(uint64_t b) {
    wchar_t buf[64];
    if (b < 1024) swprintf(buf, 64, L"%llu B", (unsigned long long)b);
    else if (b < 1024ull * 1024) swprintf(buf, 64, L"%.1f KB", b / 1024.0);
    else if (b < 1024ull * 1024 * 1024) swprintf(buf, 64, L"%.1f MB", b / (1024.0 * 1024));
    else swprintf(buf, 64, L"%.2f GB", b / (1024.0 * 1024 * 1024));
    return buf;
}

std::wstring FormatSizeShort(uint64_t b) {
    wchar_t buf[64];
    if (b < 1024) swprintf(buf, 64, L"%llu", (unsigned long long)b);
    else if (b < 1024ull * 1024) swprintf(buf, 64, L"%lluK", (unsigned long long)((b + 1023) / 1024));
    else if (b < 1024ull * 1024 * 1024) swprintf(buf, 64, L"%.1fM", b / (1024.0 * 1024));
    else swprintf(buf, 64, L"%.1fG", b / (1024.0 * 1024 * 1024));
    return buf;
}

std::wstring FormatBytesExact(uint64_t b) {
    std::wstring s = std::to_wstring(b);
    std::wstring out;
    int cnt = 0;
    for (int i = (int)s.size() - 1; i >= 0; --i) {
        out.insert(out.begin(), s[i]);
        if (++cnt % 3 == 0 && i > 0) out.insert(out.begin(), L',');
    }
    return out + L" 바이트";
}

std::wstring FormatTime(const FILETIME& ft) {
    FILETIME lft; SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &st)) return L"";
    wchar_t buf[64];
    swprintf(buf, 64, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    return buf;
}

std::wstring FormatAttrs(DWORD a) {
    std::wstring s;
    s += (a & FILE_ATTRIBUTE_READONLY) ? L'R' : L'-';
    s += (a & FILE_ATTRIBUTE_HIDDEN) ? L'H' : L'-';
    s += (a & FILE_ATTRIBUTE_SYSTEM) ? L'S' : L'-';
    s += (a & FILE_ATTRIBUTE_ARCHIVE) ? L'A' : L'-';
    return s;
}

std::wstring ErrorText(DWORD err) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, err, 0, (LPWSTR)&msg, 0, nullptr);
    std::wstring s = msg ? msg : L"";
    if (msg) LocalFree(msg);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
    if (s.empty()) s = L"알 수 없는 오류";
    return s + L" (" + std::to_wstring(err) + L")";
}

std::wstring Upper(const std::wstring& s) {
    std::wstring r = s;
    if (!r.empty()) CharUpperBuffW(r.data(), (DWORD)r.size());
    return r;
}

std::wstring Lower(const std::wstring& s) {
    std::wstring r = s;
    if (!r.empty()) CharLowerBuffW(r.data(), (DWORD)r.size());
    return r;
}

bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix) {
    if (prefix.size() > s.size()) return false;
    return CompareStringOrdinal(s.c_str(), (int)prefix.size(), prefix.c_str(), (int)prefix.size(), TRUE) == CSTR_EQUAL;
}

bool ContainsNoCase(const std::wstring& s, const std::wstring& sub) {
    return Lower(s).find(Lower(sub)) != std::wstring::npos;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

} // namespace util
