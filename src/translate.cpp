#include "translate.h"
#include "settings.h"
#include "util.h"
#include <winhttp.h>

namespace tr {

std::string JsonString(const std::wstring& ws) {
    std::string s = util::ToUtf8(ws), o = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
            else o += (char)c;
        }
    }
    return o + "\"";
}

// 따옴표로 시작하는 문자열을 읽음 (i는 여는 따옴표). 끝나면 i는 닫는 따옴표 다음
static bool ReadStr(const std::string& j, size_t& i, std::wstring& out) {
    if (i >= j.size() || j[i] != '"') return false;
    std::string u8;
    ++i;
    while (i < j.size() && j[i] != '"') {
        char c = j[i++];
        if (c != '\\') { u8 += c; continue; }
        if (i >= j.size()) return false;
        char e = j[i++];
        switch (e) {
        case 'n': u8 += '\n'; break;
        case 'r': u8 += '\r'; break;
        case 't': u8 += '\t'; break;
        case 'b': u8 += '\b'; break;
        case 'f': u8 += '\f'; break;
        case 'u': {
            if (i + 4 > j.size()) return false;
            unsigned cp = (unsigned)strtoul(j.substr(i, 4).c_str(), nullptr, 16);
            i += 4;
            // 대리 쌍
            if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= j.size() && j[i] == '\\' && j[i + 1] == 'u') {
                unsigned lo = (unsigned)strtoul(j.substr(i + 2, 4).c_str(), nullptr, 16);
                if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
            }
            if (cp < 0x80) u8 += (char)cp;
            else if (cp < 0x800) { u8 += (char)(0xC0 | (cp >> 6)); u8 += (char)(0x80 | (cp & 63)); }
            else if (cp < 0x10000) { u8 += (char)(0xE0 | (cp >> 12)); u8 += (char)(0x80 | ((cp >> 6) & 63)); u8 += (char)(0x80 | (cp & 63)); }
            else { u8 += (char)(0xF0 | (cp >> 18)); u8 += (char)(0x80 | ((cp >> 12) & 63)); u8 += (char)(0x80 | ((cp >> 6) & 63)); u8 += (char)(0x80 | (cp & 63)); }
            break;
        }
        default: u8 += e;
        }
    }
    if (i >= j.size()) return false;
    ++i;
    out = util::FromUtf8(u8);
    return true;
}

std::vector<std::wstring> JsonStrings(const std::string& j, const std::string& key) {
    std::vector<std::wstring> out;
    std::string pat = "\"" + key + "\"";
    size_t p = 0;
    while ((p = j.find(pat, p)) != std::string::npos) {
        size_t i = p + pat.size();
        while (i < j.size() && (j[i] == ' ' || j[i] == '\n' || j[i] == '\r' || j[i] == '\t')) ++i;
        if (i >= j.size() || j[i] != ':') { p = i; continue; }
        ++i;
        while (i < j.size() && isspace((unsigned char)j[i])) ++i;
        if (i < j.size() && j[i] == '"') {
            std::wstring s;
            if (ReadStr(j, i, s)) out.push_back(s);
        } else if (i < j.size() && j[i] == '[') {
            ++i;
            while (i < j.size()) {
                while (i < j.size() && (isspace((unsigned char)j[i]) || j[i] == ',')) ++i;
                if (i >= j.size() || j[i] == ']') break;
                std::wstring s;
                if (j[i] != '"' || !ReadStr(j, i, s)) break;
                out.push_back(s);
            }
        }
        p = i;
    }
    return out;
}

static bool IsLocalUrl(const std::wstring& url) {
    std::wstring u = util::Lower(url);
    return u.find(L"://localhost") != std::wstring::npos || u.find(L"://127.0.0.1") != std::wstring::npos || u.find(L"://[::1]") != std::wstring::npos;
}

bool SendsOutside() {
    const auto& c = Cfg();
    if (c.translateProvider == 2 || c.translateProvider == 3) return true;
    return c.translateProvider == 1 && !IsLocalUrl(c.translateUrl);
}

bool Ready(std::wstring& why) {
    const auto& c = Cfg();
    if (c.translateProvider == 0) { why = L"설정에서 번역을 켜야 함"; return false; }
    if ((c.translateProvider == 2 || c.translateProvider == 3) && c.translateKey.empty()) { why = L"설정에 번역 서비스 열쇠(API 키)를 넣어야 함"; return false; }
    if (SendsOutside() && !c.translateConsent) { why = L"글자를 바깥 번역 서비스로 보내는 데 동의해야 함 (설정 → 번역)"; return false; }
    return true;
}

static bool Post(const std::wstring& url, const std::wstring& headers, const std::string& body, std::string& resp, DWORD& status, std::wstring& err) {
    URL_COMPONENTS uc{sizeof(uc)};
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    wchar_t extra[2048] = {};
    uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = L"주소가 올바르지 않음"; return false; }
    std::wstring full = std::wstring(path) + extra;
    if (full.empty()) full = L"/";
    HINTERNET s = WinHttpOpen(L"FeatherCapture/" APP_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = L"인터넷 연결을 열지 못함"; return false; }
    WinHttpSetTimeouts(s, 5000, 5000, 15000, 30000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", full.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (r && WinHttpSendRequest(r, headers.c_str(), (DWORD)-1L, (void*)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(r, &avail) && avail) {
            std::string buf(avail, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(r, buf.data(), avail, &read)) break;
            resp.append(buf.data(), read);
            if (resp.size() > 8 * 1024 * 1024) break;
        }
        ok = true;
    } else {
        err = L"번역 서버에 닿지 못함 (" + util::ErrorText(GetLastError()) + L")";
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

bool Translate(const std::vector<std::wstring>& lines, std::vector<std::wstring>& out, std::wstring& err) {
    out.clear();
    if (!Ready(err)) return false;
    if (lines.empty()) return true;
    const auto& c = Cfg();
    std::string arr = "[";
    for (size_t i = 0; i < lines.size(); ++i) arr += (i ? "," : "") + JsonString(lines[i]);
    arr += "]";
    std::wstring url, headers = L"Content-Type: application/json; charset=utf-8\r\n";
    std::string body, key;
    std::wstring target = c.translateTarget.empty() ? L"ko" : c.translateTarget;
    switch (c.translateProvider) {
    case 1: {
        url = c.translateUrl;
        while (!url.empty() && url.back() == L'/') url.pop_back();
        url += L"/translate";
        body = "{\"q\":" + arr + ",\"source\":\"auto\",\"target\":" + JsonString(target) + ",\"format\":\"text\"";
        if (!c.translateKey.empty()) body += ",\"api_key\":" + JsonString(c.translateKey);
        body += "}";
        key = "translatedText";
        break;
    }
    case 2: {
        bool free = c.translateKey.size() > 3 && c.translateKey.compare(c.translateKey.size() - 3, 3, L":fx") == 0;
        url = free ? L"https://api-free.deepl.com/v2/translate" : L"https://api.deepl.com/v2/translate";
        headers += L"Authorization: DeepL-Auth-Key " + c.translateKey + L"\r\n";
        body = "{\"text\":" + arr + ",\"target_lang\":" + JsonString(util::Upper(target)) + "}";
        key = "text";
        break;
    }
    case 3: {
        url = L"https://translation.googleapis.com/language/translate/v2";
        headers += L"X-goog-api-key: " + c.translateKey + L"\r\n";
        body = "{\"q\":" + arr + ",\"target\":" + JsonString(target) + ",\"format\":\"text\"}";
        key = "translatedText";
        break;
    }
    default: err = L"번역이 꺼져 있음"; return false;
    }
    std::string resp;
    DWORD status = 0;
    if (!Post(url, headers, body, resp, status, err)) return false;
    if (status != 200) {
        auto msg = JsonStrings(resp, "error");
        if (msg.empty()) msg = JsonStrings(resp, "message");
        err = L"번역 서버 응답 " + std::to_wstring(status) + (msg.empty() ? L"" : L" — " + msg[0]);
        return false;
    }
    out = JsonStrings(resp, key);
    if (out.size() != lines.size()) {
        err = L"번역 결과 줄 수가 맞지 않음";
        out.clear();
        return false;
    }
    return true;
}

} // namespace tr
