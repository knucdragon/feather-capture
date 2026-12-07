#include "ocr.h"
#include "util.h"
#include <cmath>
#include <cstring>

#if defined(_MSC_VER)
#define FC_HAS_WINRT 1
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma comment(lib, "windowsapp")
#else
#define FC_HAS_WINRT 0
#endif

namespace ocr {

std::wstring Result::Text(bool lineBreaks) const {
    std::wstring s;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) s += lineBreaks ? L"\r\n" : L" ";
        s += lines[i].text;
    }
    return s;
}

void BuildLines(Result& r) {
    r.lines.clear();
    for (int i = 0; i < (int)r.words.size(); ++i) {
        const Word& w = r.words[i];
        if (r.lines.empty() || r.words[r.lines.back().first].line != w.line) {
            Line ln;
            ln.first = i;
            ln.rc = w.rc;
            r.lines.push_back(ln);
        }
        Line& ln = r.lines.back();
        if (ln.count) {
            // 한글·영문은 낱말 사이를 띄움 (한자·가나만 이어 쓰는 언어는 붙임)
            wchar_t a = ln.text.empty() ? 0 : ln.text.back(), b = w.text.empty() ? 0 : w.text[0];
            bool cjkJoin = (a >= 0x3040 && a <= 0x30FF) || (a >= 0x4E00 && a <= 0x9FFF);
            cjkJoin = cjkJoin && ((b >= 0x3040 && b <= 0x30FF) || (b >= 0x4E00 && b <= 0x9FFF));
            if (!cjkJoin) ln.text += L' ';
        }
        ln.text += w.text;
        ln.count++;
        UnionRect(&ln.rc, &ln.rc, &w.rc);
    }
}

#if FC_HAS_WINRT
using namespace winrt;
namespace wmo = winrt::Windows::Media::Ocr;
namespace wgi = winrt::Windows::Graphics::Imaging;
namespace wss = winrt::Windows::Storage::Streams;
namespace wgl = winrt::Windows::Globalization;

static thread_local bool t_apartment = false;
static void EnsureApartment() {
    if (t_apartment) return;
    try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}
    t_apartment = true;
}

static wmo::OcrEngine MakeEngine() {
    EnsureApartment();
    try {
        for (const wchar_t* tag : {L"ko", L"ko-KR"}) {
            wgl::Language lang(tag);
            if (wmo::OcrEngine::IsLanguageSupported(lang)) {
                auto e = wmo::OcrEngine::TryCreateFromLanguage(lang);
                if (e) return e;
            }
        }
        return wmo::OcrEngine::TryCreateFromUserProfileLanguages();
    } catch (...) {
        return wmo::OcrEngine{nullptr};
    }
}

bool Available() {
    static int cached = -1;
    if (cached < 0) cached = MakeEngine() ? 1 : 0;
    return cached == 1;
}

std::wstring EngineLanguage() {
    auto e = MakeEngine();
    if (!e) return L"";
    try { return std::wstring(e.RecognizerLanguage().LanguageTag()); } catch (...) { return L""; }
}

bool KoreanAvailable() {
    EnsureApartment();
    try { return wmo::OcrEngine::IsLanguageSupported(wgl::Language(L"ko")); } catch (...) { return false; }
}

// 그림 한 조각 인식 (scale배 키운 그림 기준 좌표 → 원래 좌표로 되돌림)
static void RecognizeTile(wmo::OcrEngine& eng, const img::Image& im, int offY, double scale, Result& out, int& lineNo) {
    uint32_t n = (uint32_t)(im.px.size() * 4);
    wss::Buffer buf(n);
    buf.Length(n);
    memcpy(buf.data(), im.px.data(), n);
    auto sb = wgi::SoftwareBitmap::CreateCopyFromBuffer(buf, wgi::BitmapPixelFormat::Bgra8, im.w, im.h, wgi::BitmapAlphaMode::Premultiplied);
    auto res = eng.RecognizeAsync(sb).get();
    for (auto const& line : res.Lines()) {
        bool any = false;
        for (auto const& word : line.Words()) {
            auto br = word.BoundingRect();
            Word w;
            w.text = std::wstring(word.Text());
            w.rc.left = (LONG)std::floor(br.X / scale);
            w.rc.top = (LONG)std::floor(br.Y / scale) + offY;
            w.rc.right = (LONG)std::ceil((br.X + br.Width) / scale);
            w.rc.bottom = (LONG)std::ceil((br.Y + br.Height) / scale) + offY;
            w.line = lineNo;
            out.words.push_back(std::move(w));
            any = true;
        }
        if (any) ++lineNo;
    }
}

Result Recognize(const img::Image& src) {
    Result out;
    if (src.empty()) return out;
    auto eng = MakeEngine();
    if (!eng) return out;
    try {
        out.lang = std::wstring(eng.RecognizerLanguage().LanguageTag());
        int maxDim = (int)wmo::OcrEngine::MaxImageDimension();
        if (maxDim <= 0) maxDim = 2600;
        // 작은 글자는 두 배로 키우면 더 잘 읽음
        double scale = 1.0;
        if (src.w * 2 <= maxDim && src.h * 2 <= maxDim * 6 && std::max(src.w, src.h) < 1400) scale = 2.0;
        img::Image work = scale > 1.0 ? img::Scale(src, src.w * 2, src.h * 2) : src;
        if (work.empty()) { work = src; scale = 1.0; }
        if (work.w > maxDim) {
            // 너무 넓으면 줄여서 (좌표는 비율로 되돌림)
            double s2 = (double)maxDim / work.w;
            work = img::Scale(work, maxDim, std::max(1, (int)(work.h * s2)));
            scale *= s2;
        }
        int lineNo = 0;
        if (work.h <= maxDim) {
            RecognizeTile(eng, work, 0, scale, out, lineNo);
        } else {
            // 긴 그림(스크롤 캡처)은 겹치게 잘라 읽고, 겹친 곳에서 같은 줄은 한 번만
            const int overlap = std::min(200, maxDim / 6);
            int y = 0;
            int lastBottom = -1;   // 원래 좌표에서 이미 받은 줄의 아래 끝
            while (y < work.h) {
                int h = std::min(maxDim, work.h - y);
                img::Image tile = img::Crop(work, {0, y, work.w, y + h});
                Result part;
                int ln = 0;
                RecognizeTile(eng, tile, 0, 1.0, part, ln);
                BuildLines(part);
                for (auto& L : part.lines) {
                    int top = (int)std::floor((L.rc.top + y) / scale);
                    if (top <= lastBottom - 2) continue;   // 앞 조각에서 이미 읽은 줄
                    for (int i = L.first; i < L.first + L.count; ++i) {
                        Word w = part.words[i];
                        w.rc.left = (LONG)std::floor(w.rc.left / scale);
                        w.rc.right = (LONG)std::ceil(w.rc.right / scale);
                        w.rc.top = (LONG)std::floor((w.rc.top + y) / scale);
                        w.rc.bottom = (LONG)std::ceil((w.rc.bottom + y) / scale);
                        w.line = lineNo;
                        out.words.push_back(std::move(w));
                    }
                    ++lineNo;
                    lastBottom = std::max(lastBottom, (int)std::ceil((L.rc.bottom + y) / scale));
                }
                if (y + h >= work.h) break;
                y += h - overlap;
            }
        }
        BuildLines(out);
        out.ok = true;
    } catch (...) {
        out.ok = false;
    }
    return out;
}
#else
bool Available() { return false; }
std::wstring EngineLanguage() { return L""; }
bool KoreanAvailable() { return false; }
Result Recognize(const img::Image&) { return Result{}; }
#endif

// ── JSON (우리 형식만: {"v":1,"lang":"ko","w":[[x,y,r,b,line,"글"],...]}) ──
static void JsonStr(std::string& o, const std::wstring& s) {
    std::string u = util::ToUtf8(s);
    o += '"';
    for (unsigned char c : u) {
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
    o += '"';
}

std::string ToJson(const Result& r) {
    std::string o = "{\"v\":1,\"lang\":";
    JsonStr(o, r.lang);
    o += ",\"w\":[";
    for (size_t i = 0; i < r.words.size(); ++i) {
        const Word& w = r.words[i];
        if (i) o += ',';
        o += '[' + std::to_string(w.rc.left) + ',' + std::to_string(w.rc.top) + ',' + std::to_string(w.rc.right) + ',' +
             std::to_string(w.rc.bottom) + ',' + std::to_string(w.line) + ',';
        JsonStr(o, w.text);
        o += ']';
    }
    o += "]}";
    return o;
}

namespace {
struct P {
    const std::string& s;
    size_t i = 0;
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
    bool eat(char c) { ws(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    bool str(std::string& out) {
        ws();
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c == '\\' && i < s.size()) {
                char e = s[i++];
                switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    if (i + 4 > s.size()) return false;
                    unsigned v = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    if (v < 0x80) out += (char)v;
                    else if (v < 0x800) { out += (char)(0xC0 | (v >> 6)); out += (char)(0x80 | (v & 0x3F)); }
                    else { out += (char)(0xE0 | (v >> 12)); out += (char)(0x80 | ((v >> 6) & 0x3F)); out += (char)(0x80 | (v & 0x3F)); }
                    break;
                }
                default: out += e;
                }
            } else out += c;
        }
        if (i >= s.size()) return false;
        ++i;
        return true;
    }
    bool num(long long& v) {
        ws();
        size_t st = i;
        if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
        while (i < s.size() && isdigit((unsigned char)s[i])) ++i;
        if (st == i) return false;
        v = strtoll(s.substr(st, i - st).c_str(), nullptr, 10);
        return true;
    }
    bool skipValue() {
        ws();
        if (i >= s.size()) return false;
        if (s[i] == '"') { std::string t; return str(t); }
        if (s[i] == '[' || s[i] == '{') {
            char open = s[i], close = open == '[' ? ']' : '}';
            int depth = 0;
            while (i < s.size()) {
                if (s[i] == '"') { std::string t; if (!str(t)) return false; continue; }
                if (s[i] == open) ++depth;
                else if (s[i] == close && --depth == 0) { ++i; return true; }
                ++i;
            }
            return false;
        }
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
        return true;
    }
};
} // namespace

bool FromJson(const std::string& json, Result& r) {
    r = Result{};
    P p{json};
    if (!p.eat('{')) return false;
    while (true) {
        std::string key;
        if (!p.str(key) || !p.eat(':')) return false;
        if (key == "lang") {
            std::string v;
            if (!p.str(v)) return false;
            r.lang = util::FromUtf8(v);
        } else if (key == "w") {
            if (!p.eat('[')) return false;
            if (!p.eat(']')) {
                do {
                    long long a[5];
                    std::string t;
                    if (!p.eat('[')) return false;
                    for (int k = 0; k < 5; ++k) if (!p.num(a[k]) || !p.eat(',')) return false;
                    if (!p.str(t) || !p.eat(']')) return false;
                    Word w;
                    w.rc = {(LONG)a[0], (LONG)a[1], (LONG)a[2], (LONG)a[3]};
                    w.line = (int)a[4];
                    w.text = util::FromUtf8(t);
                    r.words.push_back(std::move(w));
                } while (p.eat(','));
                if (!p.eat(']')) return false;
            }
        } else {
            if (!p.skipValue()) return false;
        }
        if (p.eat(',')) continue;
        if (p.eat('}')) break;
        return false;
    }
    BuildLines(r);
    r.ok = true;
    return true;
}

// ── 표 ──
std::vector<std::vector<std::wstring>> Table(const Result& r) {
    std::vector<std::vector<std::wstring>> rows;
    if (r.lines.empty()) return rows;
    // 1) 줄 묶기: 세로로 겹치는 줄은 같은 행
    struct Row { int top, bottom; std::vector<int> words; };
    std::vector<Row> rs;
    std::vector<int> order(r.words.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        int ca = (r.words[a].rc.top + r.words[a].rc.bottom) / 2, cb = (r.words[b].rc.top + r.words[b].rc.bottom) / 2;
        return ca < cb;
    });
    for (int wi : order) {
        const RECT& rc = r.words[wi].rc;
        int c = (rc.top + rc.bottom) / 2;
        bool placed = false;
        for (auto& row : rs) {
            if (c >= row.top && c <= row.bottom) { row.words.push_back(wi); row.top = std::min<int>(row.top, rc.top); row.bottom = std::max<int>(row.bottom, rc.bottom); placed = true; break; }
        }
        if (!placed) rs.push_back({(int)rc.top, (int)rc.bottom, {wi}});
    }
    std::sort(rs.begin(), rs.end(), [](const Row& a, const Row& b) { return a.top < b.top; });
    // 2) 칸 나누기: 낱말 사이 간격이 글자 높이보다 크게 벌어지면 다음 칸
    struct Cell { int left, right; std::wstring text; };
    std::vector<std::vector<Cell>> cellsPerRow;
    std::vector<int> colStarts;
    for (auto& row : rs) {
        std::sort(row.words.begin(), row.words.end(), [&](int a, int b) { return r.words[a].rc.left < r.words[b].rc.left; });
        std::vector<Cell> cells;
        int lineH = std::max(8, row.bottom - row.top);
        for (int wi : row.words) {
            const Word& w = r.words[wi];
            if (cells.empty() || w.rc.left - cells.back().right > lineH * 1.2) cells.push_back({(int)w.rc.left, (int)w.rc.right, w.text});
            else { cells.back().text += L" " + w.text; cells.back().right = std::max<int>(cells.back().right, w.rc.right); }
        }
        for (auto& c : cells) colStarts.push_back(c.left);
        cellsPerRow.push_back(std::move(cells));
    }
    // 3) 열 위치 모으기 (가까운 시작점끼리 한 열)
    std::sort(colStarts.begin(), colStarts.end());
    std::vector<int> cols;
    for (int x : colStarts) if (cols.empty() || x - cols.back() > 24) cols.push_back(x);
    if (cols.empty()) return rows;
    for (auto& cells : cellsPerRow) {
        std::vector<std::wstring> out(cols.size());
        for (auto& c : cells) {
            size_t best = 0;
            int bd = INT_MAX;
            for (size_t k = 0; k < cols.size(); ++k) {
                int d = std::abs(cols[k] - c.left);
                if (d < bd) { bd = d; best = k; }
            }
            if (!out[best].empty()) out[best] += L" ";
            out[best] += c.text;
        }
        rows.push_back(std::move(out));
    }
    return rows;
}

std::wstring TableTsv(const Result& r) {
    std::wstring s;
    for (auto& row : Table(r)) {
        for (size_t i = 0; i < row.size(); ++i) {
            if (i) s += L'\t';
            std::wstring c = row[i];
            std::replace(c.begin(), c.end(), L'\t', L' ');
            s += c;
        }
        s += L"\r\n";
    }
    return s;
}

static std::string Esc(const std::wstring& s) {
    std::string u = util::ToUtf8(s), o;
    for (char c : u) {
        if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else o += c;
    }
    return o;
}

std::string TableHtml(const Result& r) {
    std::string h = "<table border=\"1\" style=\"border-collapse:collapse\">";
    for (auto& row : Table(r)) {
        h += "<tr>";
        for (auto& c : row) h += "<td>" + Esc(c) + "</td>";
        h += "</tr>";
    }
    h += "</table>";
    return h;
}

} // namespace ocr
