#include "qr.h"
#include "util.h"
extern "C" {
#include "../third_party/quirc/quirc.h"
}

namespace qr {

static void Run(const img::Image& im, std::vector<Code>& out, int scale) {
    int w = im.w / scale, h = im.h / scale;
    if (w < 21 || h < 21) return;
    struct quirc* q = quirc_new();
    if (!q) return;
    if (quirc_resize(q, w, h) < 0) { quirc_destroy(q); return; }
    int qw = 0, qh = 0;
    uint8_t* buf = quirc_begin(q, &qw, &qh);
    for (int y = 0; y < qh; ++y)
        for (int x = 0; x < qw; ++x) {
            uint32_t c = im.at(std::min(im.w - 1, x * scale), std::min(im.h - 1, y * scale));
            unsigned a = img::A(c);
            // 투명한 곳은 흰색으로
            unsigned l = (img::R(c) * 30 + img::G(c) * 59 + img::B(c) * 11) / 100;
            buf[(size_t)y * qw + x] = (uint8_t)((l * a + 255 * (255 - a)) / 255);
        }
    quirc_end(q);
    int n = quirc_count(q);
    for (int i = 0; i < n; ++i) {
        struct quirc_code code;
        struct quirc_data data;
        quirc_extract(q, i, &code);
        quirc_decode_error_t err = quirc_decode(&code, &data);
        if (err == QUIRC_ERROR_DATA_ECC) {
            quirc_flip(&code);
            err = quirc_decode(&code, &data);
        }
        if (err) continue;
        std::string s((const char*)data.payload, (size_t)data.payload_len);
        Code c;
        c.text = util::FromUtf8(s);
        if (c.text.empty()) {   // UTF-8이 아니면 한 바이트씩
            for (unsigned char ch : s) c.text += (wchar_t)ch;
        }
        LONG l = 1 << 30, t = 1 << 30, r = 0, b = 0;
        for (auto& p : code.corners) {
            l = std::min<LONG>(l, p.x * scale); t = std::min<LONG>(t, p.y * scale);
            r = std::max<LONG>(r, p.x * scale); b = std::max<LONG>(b, p.y * scale);
        }
        c.rc = {l, t, r, b};
        bool dup = false;
        for (auto& o : out) if (o.text == c.text) dup = true;
        if (!dup) out.push_back(c);
    }
    quirc_destroy(q);
}

std::vector<Code> Decode(const img::Image& im) {
    std::vector<Code> out;
    if (im.empty()) return out;
    Run(im, out, 1);
    // 아주 큰 그림에서 못 찾으면 줄여서 한 번 더
    if (out.empty() && (im.w > 1600 || im.h > 1600)) Run(im, out, 2);
    return out;
}

bool IsUrl(const std::wstring& s) {
    std::wstring l = util::Lower(s);
    return l.rfind(L"http://", 0) == 0 || l.rfind(L"https://", 0) == 0;
}

} // namespace qr
