#include "store.h"
#include "index.h"
#include "ocrq.h"
#include "settings.h"
#include "util.h"

namespace store {

static const char* kSourceKey = "FeatherX:Source";
static const char* kOcrKey = "FeatherX:OCR";
static const char* kLayersKey = "FeatherX:Layers";

static SYSTEMTIME LocalFromMs(int64_t ms) {
    int64_t t = ms * 10000 + 116444736000000000LL;
    FILETIME ft{(DWORD)t, (DWORD)(t >> 32)}, lft;
    FileTimeToLocalFileTime(&ft, &lft);
    SYSTEMTIME st{};
    FileTimeToSystemTime(&lft, &st);
    return st;
}

std::wstring FormatTime(int64_t ms, const wchar_t* fmt) {
    SYSTEMTIME st = LocalFromMs(ms ? ms : idx::NowMs());
    std::wstring f = fmt, out;
    wchar_t buf[8];
    for (size_t i = 0; i < f.size();) {
        auto take = [&](const wchar_t* tok, int val, int width) {
            size_t n = wcslen(tok);
            if (f.compare(i, n, tok) == 0) {
                swprintf(buf, 8, L"%0*d", width, val);
                out += buf;
                i += n;
                return true;
            }
            return false;
        };
        if (take(L"yyyy", st.wYear, 4) || take(L"MM", st.wMonth, 2) || take(L"dd", st.wDay, 2) || take(L"HH", st.wHour, 2) ||
            take(L"mm", st.wMinute, 2) || take(L"ss", st.wSecond, 2))
            continue;
        out += f[i++];
    }
    return out;
}

std::wstring CleanName(const std::wstring& s, size_t maxLen) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) c = L' ';
        if (c == L' ' && !o.empty() && o.back() == L' ') continue;
        o += c;
    }
    o = util::Trim(o);
    if (o.size() > maxLen) o = util::Trim(o.substr(0, maxLen));
    while (!o.empty() && (o.back() == L'.' || o.back() == L' ')) o.pop_back();
    return o;
}

std::wstring FileName(const std::wstring& pattern, const Meta& m, int counter, const wchar_t* ext) {
    std::wstring p = pattern.empty() ? L"{날짜}_{시각}_{앱}" : pattern, out;
    auto rep = [&](const std::wstring& tok, const std::wstring& val) {
        size_t at;
        while ((at = p.find(tok)) != std::wstring::npos) p.replace(at, tok.size(), val);
    };
    wchar_t num[16];
    swprintf(num, 16, L"%04d", counter);
    rep(L"{날짜}", FormatTime(m.timeMs, L"yyyy-MM-dd"));
    rep(L"{시각}", FormatTime(m.timeMs, L"HHmmss"));
    rep(L"{앱}", CleanName(m.app.empty() ? L"화면" : m.app, 40));
    rep(L"{제목}", CleanName(m.title, 40));
    rep(L"{번호}", num);
    out = CleanName(p, 150);
    // 빈 이름이나 윈도 예약 이름 막기
    std::wstring low = util::Lower(out);
    static const wchar_t* reserved[] = {L"con", L"prn", L"aux", L"nul", L"com1", L"com2", L"com3", L"lpt1", L"lpt2"};
    for (auto r : reserved) if (low == r) out += L"_";
    if (out.empty()) out = L"캡처_" + FormatTime(m.timeMs, L"yyyy-MM-dd_HHmmss");
    return out + L"." + ext;
}

std::wstring TargetFolder(const Meta& m) {
    std::wstring dir = Cfg().SaveFolder();
    switch (Cfg().subfolder) {
    case 1: dir = util::Join(dir, FormatTime(m.timeMs, L"yyyy-MM")); break;
    case 2: dir = util::Join(dir, FormatTime(m.timeMs, L"yyyy-MM-dd")); break;
    case 3: dir = util::Join(dir, CleanName(m.app.empty() ? L"기타" : m.app, 40)); break;
    default: break;
    }
    return dir;
}

static bool EnsureDir(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD a = GetFileAttributesW(dir.c_str());
    if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr) == ERROR_SUCCESS || GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static std::string JsonEsc(const std::wstring& s) {
    std::string u = util::ToUtf8(s), o = "\"";
    for (unsigned char c : u) {
        if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\"; else if (c < 0x20) { char b[8]; snprintf(b, 8, "\\u%04x", c); o += b; } else o += (char)c;
    }
    return o + "\"";
}

std::string SourceJson(const Meta& m) {
    std::string region;
    if (m.HasRegion())
        region = ",\"region\":\"" + std::to_string(m.region.left) + "," + std::to_string(m.region.top) + "," + std::to_string(m.region.right) + "," +
                 std::to_string(m.region.bottom) + "\"";
    return "{\"v\":1,\"source\":" + JsonEsc(m.source) + ",\"app\":" + JsonEsc(m.app) + ",\"title\":" + JsonEsc(m.title) +
           ",\"url\":" + JsonEsc(m.url) + ",\"time\":" + std::to_string(m.timeMs) + region + "}";
}

static std::wstring JsonField(const std::string& j, const char* key) {
    std::string k = std::string("\"") + key + "\":";
    size_t at = j.find(k);
    if (at == std::string::npos) return L"";
    at += k.size();
    if (at < j.size() && j[at] == '"') {
        std::string v;
        for (size_t i = at + 1; i < j.size() && j[i] != '"'; ++i) {
            if (j[i] == '\\' && i + 1 < j.size()) { ++i; v += j[i] == 'n' ? '\n' : j[i]; } else v += j[i];
        }
        return util::FromUtf8(v);
    }
    size_t e = j.find_first_of(",}", at);
    return util::FromUtf8(j.substr(at, e - at));
}

bool ReadSource(const std::wstring& path, Meta& m) {
    std::vector<uint8_t> png;
    std::string j;
    if (!img::ReadFileBytes(path, png, 256u * 1024 * 1024) || !img::GetText(png, kSourceKey, j)) return false;
    m.source = JsonField(j, "source");
    m.app = JsonField(j, "app");
    m.title = JsonField(j, "title");
    m.url = JsonField(j, "url");
    m.timeMs = _wtoi64(JsonField(j, "time").c_str());
    std::wstring rg = JsonField(j, "region");
    long l = 0, t = 0, r = 0, b = 0;
    if (!rg.empty() && swscanf_s(rg.c_str(), L"%ld,%ld,%ld,%ld", &l, &t, &r, &b) == 4) m.region = {l, t, r, b};
    return true;
}

bool FileStamp(const std::wstring& path, int64_t& size, int64_t& mtimeMs) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    size = (int64_t)(((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow);
    mtimeMs = idx::FileTimeMs(fa.ftLastWriteTime);
    return true;
}

static void Register(const std::wstring& path, const img::Image& im, const Meta& m, const std::vector<uint8_t>& data) {
    idx::Rec r;
    r.path = path;
    FileStamp(path, r.size, r.mtime);
    r.w = im.w;
    r.h = im.h;
    r.capturedAt = m.timeMs;
    r.app = m.app;
    r.title = m.title;
    r.url = m.url;
    r.source = m.source;
    r.sha256 = img::Sha256Hex(data.data(), data.size());
    idx::Upsert(r);
}

std::wstring SaveCapture(const img::Image& im, const Meta& mIn, bool* fallback) {
    if (fallback) *fallback = false;
    if (im.empty()) return L"";
    Meta m = mIn;
    if (!m.timeMs) m.timeMs = idx::NowMs();
    img::Format f = Cfg().format == 1 ? img::Format::Jpg : Cfg().format == 2 ? img::Format::Bmp : img::Format::Png;
    std::vector<uint8_t> data;
    if (!img::Encode(im, f, data, Cfg().jpgQuality / 100.f)) return L"";
    img::SetText(data, kSourceKey, SourceJson(m));   // PNG는 iTXt, JPG는 XMP (BMP는 기록할 곳 없음)
    Cfg().captureCounter++;
    std::wstring name = FileName(Cfg().namePattern, m, Cfg().captureCounter, img::Ext(f));
    std::wstring dir = TargetFolder(m), path;
    if (EnsureDir(dir)) {
        path = util::Join(dir, util::UniqueName(dir, name, false));
        if (!img::WriteFileAtomic(path, data)) path.clear();
    }
    if (path.empty()) {
        // 저장 폴더에 쓸 수 없음 (권한·공간·없는 드라이브) → 임시 보관 폴더
        dir = util::Join(Settings::DataDir(), L"Unsaved");
        EnsureDir(dir);
        path = util::Join(dir, util::UniqueName(dir, name, false));
        if (!img::WriteFileAtomic(path, data)) return L"";
        if (fallback) *fallback = true;
    }
    Register(path, im, m, data);
    // 같은 이름의 예전 기록(밖에서 지운 파일)이 남아 있어도 새 캡처로 시작
    idx::SetOriginal(path, L"");
    idx::SetOcr(path, idx::OcrPending, L"", L"", "");
    ocrq::Enqueue(path, true);
    return path;
}

static std::wstring OriginalsDir() {
    std::wstring d = util::Join(Settings::DataDir(), L"originals");
    EnsureDir(d);
    return d;
}

std::wstring OriginalOf(const std::wstring& path) {
    idx::Rec r;
    if (idx::Get(path, r) && !r.original.empty() && GetFileAttributesW(r.original.c_str()) != INVALID_FILE_ATTRIBUTES) return r.original;
    return L"";
}

bool SaveEdited(const std::wstring& path, const img::Image& im) {
    if (im.empty() || path.empty()) return false;
    // 처음 고칠 때 원본 보관
    if (OriginalOf(path).empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring key = util::FromUtf8(img::Sha256Hex(path.data(), path.size() * sizeof(wchar_t)).substr(0, 16));
        std::wstring orig = util::Join(OriginalsDir(), key + L"." + util::Lower(util::Extension(path)));
        if (CopyFileW(path.c_str(), orig.c_str(), FALSE)) idx::SetOriginal(path, orig);
    }
    img::Format f = img::FormatFromName(util::Extension(path));
    std::vector<uint8_t> data;
    if (!img::Encode(im, f, data, Cfg().jpgQuality / 100.f)) return false;
    {
        std::vector<uint8_t> old;
        std::string j;
        if (img::ReadFileBytes(path, old, 256u * 1024 * 1024) && img::GetText(old, kSourceKey, j)) img::SetText(data, kSourceKey, j);
    }
    if (!img::WriteFileAtomic(path, data)) return false;
    idx::Rec r;
    bool known = idx::Get(path, r);
    int64_t size = 0, mt = 0;
    FileStamp(path, size, mt);
    if (known) {
        idx::SetFileInfo(path, size, mt, img::Sha256Hex(data.data(), data.size()));
        idx::SetOcr(path, idx::OcrPending, L"", r.text, r.words);   // 다시 판독 (그동안은 예전 글자로 검색)
    } else {
        Meta m;
        m.timeMs = idx::NowMs();
        Register(path, im, m, data);
    }
    ocrq::Enqueue(path, true);
    return true;
}

// ── 고칠 수 있는 편집 기록 ──
static std::wstring LayersPath(const std::wstring& path) {
    std::wstring d = util::Join(Settings::DataDir(), L"layers");
    std::wstring low = util::Lower(path);
    std::wstring key = util::FromUtf8(img::Sha256Hex(low.data(), low.size() * sizeof(wchar_t)).substr(0, 20));
    return util::Join(d, key + L".png");
}

bool SaveLayerFile(const std::wstring& path, const img::Image& base, const std::string& data) {
    if (path.empty() || base.empty()) return false;
    std::wstring lp = LayersPath(path);
    if (!EnsureDir(util::Parent(lp))) return false;
    std::vector<uint8_t> png;
    if (!img::Encode(base, img::Format::Png, png) || !img::PngSetText(png, kLayersKey, data)) return false;
    return img::WriteFileAtomic(lp, png);
}

bool LoadLayerFile(const std::wstring& path, img::Image& base, std::string& data) {
    std::wstring lp = LayersPath(path);
    if (GetFileAttributesW(lp.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    std::vector<uint8_t> png;
    if (!img::ReadFileBytes(lp, png, 512u * 1024 * 1024) || !img::PngGetText(png, kLayersKey, data)) return false;
    return img::Load(lp, base);
}

void DropLayers(const std::wstring& path) {
    if (!path.empty()) DeleteFileW(LayersPath(path).c_str());
}

bool HasLayers(const std::wstring& path) {
    return !path.empty() && GetFileAttributesW(LayersPath(path).c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool RestoreOriginal(const std::wstring& path) {
    std::wstring orig = OriginalOf(path);
    if (orig.empty()) return false;
    std::vector<uint8_t> data;
    if (!img::ReadFileBytes(orig, data) || !img::WriteFileAtomic(path, data)) return false;
    DropLayers(path);
    int64_t size = 0, mt = 0;
    FileStamp(path, size, mt);
    idx::SetFileInfo(path, size, mt, img::Sha256Hex(data.data(), data.size()));
    idx::SetOcr(path, idx::OcrPending, L"", L"", "");
    ocrq::Enqueue(path, true);
    return true;
}

bool EmbedOcr(const std::wstring& path, const std::string& json) {
    img::Format ff = img::FormatFromName(util::Extension(path));
    if (ff != img::Format::Png && ff != img::Format::Jpg) return false;
    std::vector<uint8_t> data;
    int64_t s0 = 0, m0 = 0, s1 = 0, m1 = 0;
    if (!FileStamp(path, s0, m0) || !img::ReadFileBytes(path, data, 256u * 1024 * 1024)) return false;
    if (!img::SetText(data, kOcrKey, json)) return false;
    // 읽은 뒤 누가 고쳤으면 건드리지 않음
    if (!FileStamp(path, s1, m1) || s1 != s0 || m1 != m0) return false;
    if (!img::WriteFileAtomic(path, data)) return false;
    int64_t size = 0, mt = 0;
    FileStamp(path, size, mt);
    idx::SetFileInfo(path, size, mt, img::Sha256Hex(data.data(), data.size()));
    return true;
}

bool ReadEmbeddedOcr(const std::wstring& path, std::string& json) {
    std::vector<uint8_t> data;
    return img::ReadFileBytes(path, data, 256u * 1024 * 1024) && img::GetText(data, kOcrKey, json);
}

int MoveCaptures(const std::wstring& fromDir, const std::wstring& toDir) {
    if (fromDir.empty() || toDir.empty() || util::PathEquals(fromDir, toDir)) return 0;
    if (!EnsureDir(toDir)) return 0;
    int moved = 0;
    auto recs = idx::Recent(1000000, 0);
    for (auto& r : recs) {
        if (!util::IsSameOrInside(r.path, fromDir)) continue;
        std::wstring rel = r.path.substr(fromDir.size());
        while (!rel.empty() && (rel[0] == L'\\' || rel[0] == L'/')) rel.erase(0, 1);
        std::wstring dst = util::Join(toDir, rel);
        std::wstring dstDir = util::Parent(dst);
        if (!EnsureDir(dstDir)) continue;
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) dst = util::Join(dstDir, util::UniqueName(dstDir, util::FileName(dst), false));
        if (MoveFileExW(r.path.c_str(), dst.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) {
            idx::Rename(r.path, dst);
            if (HasLayers(r.path)) MoveFileExW(LayersPath(r.path).c_str(), LayersPath(dst).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
            ++moved;
        }
    }
    return moved;
}

} // namespace store
