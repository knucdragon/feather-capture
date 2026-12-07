#include "imgtools.h"
#include "annot.h"
#include "gfx.h"
#include <cmath>

namespace fx {

using img::A; using img::R; using img::G; using img::B; using img::Bgra;

const wchar_t* kBackgroundNames[7] = {L"파랑", L"보라", L"노을", L"숲", L"회색", L"흰색", L"투명"};
static const uint32_t kGrad[7][2] = {
    {0x3182F6, 0x6FB6FF}, {0x7B61FF, 0xC084FC}, {0xFF7A59, 0xFFC371}, {0x0FA968, 0x7DDCA8},
    {0x8B95A1, 0xD1D6DB}, {0xFFFFFF, 0xF2F4F6}, {0, 0}};

static int Dist(uint32_t a, uint32_t b) {
    return std::abs(R(a) - R(b)) + std::abs(G(a) - G(b)) + std::abs(B(a) - B(b));
}

static uint32_t Mix(uint32_t a, uint32_t b, float t) {
    auto m = [t](int x, int y) { return (uint8_t)std::clamp((int)std::lround(x + (y - x) * t), 0, 255); };
    return Bgra(m(R(a), R(b)), m(G(a), G(b)), m(B(a), B(b)), m(A(a), A(b)));
}

// 알파 섞기: dst 위에 src(직선 알파)
static uint32_t Over(uint32_t dst, uint32_t src) {
    unsigned sa = A(src);
    if (sa == 255) return src;
    if (sa == 0) return dst;
    unsigned da = A(dst);
    unsigned oa = sa + da * (255 - sa) / 255;
    if (oa == 0) return 0;
    auto ch = [&](unsigned s, unsigned d) { return (uint8_t)((s * sa + d * da * (255 - sa) / 255) / oa); };
    return Bgra(ch(R(src), R(dst)), ch(G(src), G(dst)), ch(B(src), B(dst)), (uint8_t)oa);
}

static void BlurAlpha(std::vector<float>& a, int w, int h, int r) {
    if (r <= 0) return;
    std::vector<float> t(a.size());
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            float s = 0;
            int n = 0;
            for (int x = -r; x <= r; ++x) if (x >= 0 && x < w) { s += a[(size_t)y * w + x]; ++n; }
            for (int x = 0; x < w; ++x) {
                t[(size_t)y * w + x] = s / std::max(1, n);
                int xo = x - r, xi = x + r + 1;
                if (xo >= 0) { s -= a[(size_t)y * w + xo]; --n; }
                if (xi < w) { s += a[(size_t)y * w + xi]; ++n; }
            }
        }
        for (int x = 0; x < w; ++x) {
            float s = 0;
            int n = 0;
            for (int y = -r; y <= r; ++y) if (y >= 0 && y < h) { s += t[(size_t)y * w + x]; ++n; }
            for (int y = 0; y < h; ++y) {
                a[(size_t)y * w + x] = s / std::max(1, n);
                int yo = y - r, yi = y + r + 1;
                if (yo >= 0) { s -= t[(size_t)yo * w + x]; --n; }
                if (yi < h) { s += t[(size_t)yi * w + x]; ++n; }
            }
        }
    }
}

// 둥근 네모 안쪽 정도 (0~1, 가장자리 부드럽게)
static float RoundCover(float x, float y, float w, float h, float r) {
    if (r <= 0) return 1.f;
    float cx = std::clamp(x, r, w - r), cy = std::clamp(y, r, h - r);
    float dx = x - cx, dy = y - cy;
    float d = std::sqrt(dx * dx + dy * dy);
    return std::clamp(r - d + 0.5f, 0.f, 1.f);
}

RECT TrimUniform(const img::Image& im, int tol) {
    RECT r{0, 0, im.w, im.h};
    if (im.empty()) return r;
    uint32_t c = im.at(0, 0);
    auto rowSame = [&](int y) { for (int x = r.left; x < r.right; ++x) if (Dist(im.at(x, y), c) > tol) return false; return true; };
    auto colSame = [&](int x) { for (int y = r.top; y < r.bottom; ++y) if (Dist(im.at(x, y), c) > tol) return false; return true; };
    while (r.bottom - r.top > 1 && rowSame(r.top)) ++r.top;
    while (r.bottom - r.top > 1 && rowSame(r.bottom - 1)) --r.bottom;
    while (r.right - r.left > 1 && colSame(r.left)) ++r.left;
    while (r.right - r.left > 1 && colSame(r.right - 1)) --r.right;
    // 너무 많이 걷히면(전부 같은 색) 그대로
    if ((r.right - r.left) * (long long)(r.bottom - r.top) < (long long)im.w * im.h / 20) return RECT{0, 0, im.w, im.h};
    // 둘레를 조금 남김
    int m = 6;
    r.left = std::max(0, (int)r.left - m); r.top = std::max(0, (int)r.top - m);
    r.right = std::min(im.w, (int)r.right + m); r.bottom = std::min(im.h, (int)r.bottom + m);
    return r;
}

img::Image Decorate(const img::Image& src0, const DecorOptions& o) {
    if (src0.empty()) return src0;
    img::Image src = o.balance ? img::Crop(src0, TrimUniform(src0)) : src0;
    int pad = std::max(0, o.padding), w = src.w, h = src.h;
    int W = w + pad * 2, H = h + pad * 2;
    int bgi = std::clamp(o.background, 0, 6);
    img::Image out(W, H, 0);
    if (bgi != 6) {
        uint32_t c0 = 0xFF000000u | kGrad[bgi][0], c1 = 0xFF000000u | kGrad[bgi][1];
        for (int y = 0; y < H; ++y) {
            uint32_t* row = out.row(y);
            for (int x = 0; x < W; ++x) row[x] = Mix(c0, c1, (float)(x + y) / std::max(1, W + H - 2));
        }
    }
    // 그림자
    if (o.shadow && pad > 0) {
        std::vector<float> a((size_t)W * H, 0.f);
        int off = std::max(2, pad / 6);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int X = x + pad, Y = y + pad + off;
                if (Y < H) a[(size_t)Y * W + X] = RoundCover(x + 0.5f, y + 0.5f, (float)w, (float)h, (float)o.radius);
            }
        BlurAlpha(a, W, H, std::max(2, pad / 4));
        float strength = bgi == 5 || bgi == 6 ? 0.22f : 0.35f;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i] > 0.002f) out.px[i] = Over(out.px[i], Bgra(0, 0, 0, (uint8_t)std::lround(std::min(1.f, a[i]) * 255 * strength)));
    }
    // 본문 (둥근 모서리)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint32_t c = src.at(x, y);
            float cov = RoundCover(x + 0.5f, y + 0.5f, (float)w, (float)h, (float)o.radius);
            if (cov <= 0) continue;
            unsigned a = (unsigned)std::lround(A(c) * cov);
            uint32_t s = (c & 0xFFFFFF) | (a << 24);
            uint32_t& d = out.at(x + pad, y + pad);
            d = Over(d, s);
        }
    return out;
}

img::Image Merge(const std::vector<img::Image>& list, bool vertical, int gap, uint32_t bg) {
    int W = 0, H = 0, n = 0;
    for (auto& im : list) {
        if (im.empty()) continue;
        if (vertical) { W = std::max(W, im.w); H += im.h; }
        else { H = std::max(H, im.h); W += im.w; }
        ++n;
    }
    if (n == 0) return {};
    if (vertical) H += gap * (n - 1); else W += gap * (n - 1);
    img::Image out(W, H, bg);
    int pos = 0;
    for (auto& im : list) {
        if (im.empty()) continue;
        if (vertical) { img::Blit(out, im, (W - im.w) / 2, pos); pos += im.h + gap; }
        else { img::Blit(out, im, pos, (H - im.h) / 2); pos += im.w + gap; }
    }
    return out;
}

img::Image Rotate90(const img::Image& s, bool cw) {
    img::Image o(s.h, s.w, 0);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            if (cw) o.at(s.h - 1 - y, x) = s.at(x, y);
            else o.at(y, s.w - 1 - x) = s.at(x, y);
        }
    return o;
}

img::Image Flip(const img::Image& s, bool horizontal) {
    img::Image o(s.w, s.h, 0);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) o.at(horizontal ? s.w - 1 - x : x, horizontal ? y : s.h - 1 - y) = s.at(x, y);
    return o;
}

std::string PixelSha(const img::Image& im) {
    std::vector<uint8_t> buf(8 + im.px.size() * 4);
    memcpy(buf.data(), &im.w, 4);
    memcpy(buf.data() + 4, &im.h, 4);
    if (!im.px.empty()) memcpy(buf.data() + 8, im.px.data(), im.px.size() * 4);
    return img::Sha256Hex(buf.data(), buf.size());
}

// 글이 칸을 넘으면 뒤를 줄임
static std::wstring Fit(const std::wstring& s, float fs, float maxW) {
    auto f = gfx::Format(fs, DWRITE_FONT_WEIGHT_SEMI_BOLD, nullptr, true, false);
    if (!f || gfx::MeasureText(f.Get(), s) <= maxW) return s;
    std::wstring t = s;
    while (t.size() > 4 && gfx::MeasureText(f.Get(), t + L"…") > maxW) t.pop_back();
    return t + L"…";
}

img::Image EvidenceBand(const img::Image& src, const store::Meta& m, const std::string& sha) {
    if (src.empty()) return src;
    float fs = std::clamp(src.w / 70.f, 12.f, 18.f);
    float lh = fs * 1.5f;
    std::vector<std::wstring> lines;
    std::wstring l1 = L"캡처 시각 " + store::FormatTime(m.timeMs, L"yyyy-MM-dd HH:mm:ss");
    if (!m.app.empty()) l1 += L"  ·  앱 " + m.app;
    lines.push_back(l1);
    if (!m.url.empty()) lines.push_back(L"주소 " + m.url);
    if (!m.title.empty()) lines.push_back(L"창 제목 " + m.title);
    if (!sha.empty()) lines.push_back(L"SHA-256 " + std::wstring(sha.begin(), sha.end()));
    int pad = (int)(fs * 0.9f);
    int band = (int)std::ceil(pad * 2 + lh * lines.size());
    annot::Doc d;
    d.base = img::Image(src.w, src.h + band, 0xFFF2F4F6);
    img::Blit(d.base, src, 0, 0);
    img::Fill(d.base, RECT{0, src.h, src.w, src.h + 1}, 0xFFD1D6DB);
    for (size_t i = 0; i < lines.size(); ++i) {
        annot::Shape t;
        t.kind = annot::Tool::Text;
        bool hashLine = i + 1 == lines.size() && !sha.empty();
        t.fontSize = hashLine ? fs * 0.85f : fs;
        t.color = hashLine ? 0x8B95A1 : 0x333D4B;
        t.text = Fit(lines[i], t.fontSize, src.w - pad * 2.f);
        t.pts = {{(float)pad, src.h + pad + lh * i}};
        d.shapes.push_back(t);
    }
    return d.Flatten();
}

img::Image DiffHighlight(const img::Image& before, const img::Image& after, double* ratio, std::vector<RECT>* boxes) {
    img::Image out = after;
    if (out.empty()) return out;
    int w = after.w, h = after.h;
    const int cell = 8;
    int gw = (w + cell - 1) / cell, gh = (h + cell - 1) / cell;
    std::vector<uint8_t> grid((size_t)gw * gh, 0);
    size_t changed = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            bool diff = x >= before.w || y >= before.h || Dist(before.at(x, y), after.at(x, y)) > 48;
            if (!diff) continue;
            ++changed;
            out.at(x, y) = Mix(after.at(x, y) | 0xFF000000u, 0xFFF04452, 0.55f);
            grid[(size_t)(y / cell) * gw + x / cell] = 1;
        }
    if (ratio) *ratio = (double)changed / std::max<size_t>(1, (size_t)w * h);
    // 바뀐 칸 덩어리마다 네모
    std::vector<RECT> found;
    std::vector<int> stack;
    for (int gy = 0; gy < gh; ++gy)
        for (int gx = 0; gx < gw; ++gx) {
            if (grid[(size_t)gy * gw + gx] != 1) continue;
            RECT b{gx, gy, gx + 1, gy + 1};
            stack.push_back(gy * gw + gx);
            grid[(size_t)gy * gw + gx] = 2;
            while (!stack.empty()) {
                int i = stack.back();
                stack.pop_back();
                int cx = i % gw, cy = i / gw;
                b.left = std::min<LONG>(b.left, cx); b.top = std::min<LONG>(b.top, cy);
                b.right = std::max<LONG>(b.right, cx + 1); b.bottom = std::max<LONG>(b.bottom, cy + 1);
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx) {
                        int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= gw || ny >= gh) continue;
                        if (grid[(size_t)ny * gw + nx] == 1) { grid[(size_t)ny * gw + nx] = 2; stack.push_back(ny * gw + nx); }
                    }
            }
            found.push_back({b.left * cell - 4, b.top * cell - 4, std::min(w, (int)b.right * cell) + 4, std::min(h, (int)b.bottom * cell) + 4});
        }
    for (auto& r : found) {
        int t = std::max(2, std::min(w, h) / 400);
        RECT rr{std::max(0, (int)r.left), std::max(0, (int)r.top), std::min(w, (int)r.right), std::min(h, (int)r.bottom)};
        img::Fill(out, RECT{rr.left, rr.top, rr.right, rr.top + t}, 0xFFF04452);
        img::Fill(out, RECT{rr.left, rr.bottom - t, rr.right, rr.bottom}, 0xFFF04452);
        img::Fill(out, RECT{rr.left, rr.top, rr.left + t, rr.bottom}, 0xFFF04452);
        img::Fill(out, RECT{rr.right - t, rr.top, rr.right, rr.bottom}, 0xFFF04452);
    }
    if (boxes) *boxes = found;
    return out;
}

img::Image SideBySide(const img::Image& before, const img::Image& after) {
    int gap = 16, label = 40;
    img::Image body = Merge({before, after}, false, gap, 0xFFFFFFFF);
    if (body.empty()) return body;
    annot::Doc d;
    d.base = img::Image(body.w, body.h + label, 0xFFFFFFFF);
    img::Blit(d.base, body, 0, label);
    const wchar_t* names[2] = {L"바꾸기 전", L"바꾼 뒤"};
    float xs[2] = {0, (float)before.w + gap};
    for (int i = 0; i < 2; ++i) {
        annot::Shape t;
        t.kind = annot::Tool::Text;
        t.fontSize = 18;
        t.color = i ? 0x3182F6 : 0x4E5968;
        t.text = names[i];
        t.pts = {{xs[i] + 8, 9}};
        d.shapes.push_back(t);
    }
    return d.Flatten();
}

uint32_t TextColor(const img::Image& im, RECT r, uint32_t bg) {
    r.left = std::max<LONG>(0, r.left); r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(im.w, r.right); r.bottom = std::min<LONG>(im.h, r.bottom);
    int maxD = 0;
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) maxD = std::max(maxD, Dist(im.at(x, y), bg));
    if (maxD < 30) return (R(bg) + G(bg) + B(bg)) / 3 > 128 ? 0x191F28 : 0xFFFFFF;
    long long sr = 0, sg = 0, sb = 0, n = 0;
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            uint32_t c = im.at(x, y);
            if (Dist(c, bg) >= maxD * 6 / 10) { sr += R(c); sg += G(c); sb += B(c); ++n; }
        }
    if (!n) return 0x191F28;
    return ((uint32_t)(sr / n) << 16) | ((uint32_t)(sg / n) << 8) | (uint32_t)(sb / n);
}

void Simplify(img::Image& im, const ocr::Result& res) {
    for (auto& line : res.lines) {
        RECT lr = line.rc;
        InflateRect(&lr, 2, 2);
        uint32_t bg = img::BorderColor(im, lr) | 0xFF000000u;
        uint32_t tc = TextColor(im, line.rc, bg) | 0xFF000000u;
        img::Fill(im, lr, bg);
        uint32_t bar = Mix(bg, tc, 0.42f);
        int lh = line.rc.bottom - line.rc.top;
        int bh = std::max(4, lh * 45 / 100), top = line.rc.top + (lh - bh) / 2;
        for (int i = line.first; i < line.first + line.count && i < (int)res.words.size(); ++i) {
            const RECT& wr = res.words[i].rc;
            float rad = bh / 2.f;
            for (int y = top; y < top + bh; ++y) {
                if (y < 0 || y >= im.h) continue;
                for (int x = wr.left; x < wr.right; ++x) {
                    if (x < 0 || x >= im.w) continue;
                    float cov = RoundCover(x - wr.left + 0.5f, y - top + 0.5f, (float)(wr.right - wr.left), (float)bh, rad);
                    if (cov > 0) im.at(x, y) = Mix(im.at(x, y), bar, cov);
                }
            }
        }
    }
}

} // namespace fx
