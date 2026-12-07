// 깃털 캡처 AI 편집 모듈 (선택 설치) — FeatherCaptureAI.dll
//  배경 지우기 · 화질 개선(2배) · 지우개(주변으로 채우기)
//  지금 판은 학습 모델 없이 영상 처리 방식으로 동작함 (인터넷·외부 서버 쓰지 않음)
//  그림 형식: 32비트 BGRA(직선 알파), 줄 간격 = 너비 × 4
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>
#include <map>
#include <algorithm>

#ifdef _WIN32
#define FCAI_API extern "C" __declspec(dllexport)
#else
#define FCAI_API extern "C"
#endif

namespace {

inline uint32_t Bgra(int r, int g, int b, int a = 255) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
inline int R(uint32_t c) { return (c >> 16) & 0xFF; }
inline int G(uint32_t c) { return (c >> 8) & 0xFF; }
inline int B(uint32_t c) { return c & 0xFF; }
inline int A(uint32_t c) { return (c >> 24) & 0xFF; }
inline int Dist(uint32_t a, uint32_t b) { return std::abs(R(a) - R(b)) + std::abs(G(a) - G(b)) + std::abs(B(a) - B(b)); }

// 둘레 띠에서 가장 흔한 색 (16단계로 묶어 셈)
uint32_t BorderColor(const uint32_t* px, int w, int h, int band) {
    std::map<uint32_t, std::pair<int, uint32_t>> hist;
    auto add = [&](int x, int y) {
        uint32_t c = px[(size_t)y * w + x];
        uint32_t k = ((R(c) >> 4) << 8) | ((G(c) >> 4) << 4) | (B(c) >> 4);
        auto& e = hist[k];
        if (!e.first) e.second = c;
        ++e.first;
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (x < band || y < band || x >= w - band || y >= h - band) add(x, y);
    uint32_t best = 0xFFFFFFFF;
    int n = 0;
    for (auto& kv : hist) if (kv.second.first > n) { n = kv.second.first; best = kv.second.second; }
    return best;
}

float Cubic(float x) {
    x = std::fabs(x);
    if (x < 1) return 1.5f * x * x * x - 2.5f * x * x + 1;
    if (x < 2) return -0.5f * x * x * x + 2.5f * x * x - 4 * x + 2;
    return 0;
}

} // namespace

FCAI_API int FcAi_Version() { return 1; }

// 배경 지우기: 둘레와 이어진 비슷한 색을 투명하게 (가장자리는 부드럽게)
FCAI_API int FcAi_RemoveBackground(uint32_t* px, int w, int h, int tol) {
    if (!px || w <= 0 || h <= 0) return 0;
    tol = std::clamp(tol, 4, 120);
    uint32_t bg = BorderColor(px, w, h, 2);
    std::vector<uint8_t> seen((size_t)w * h, 0);
    std::vector<int> stack;
    auto push = [&](int x, int y) {
        size_t i = (size_t)y * w + x;
        if (seen[i] || Dist(px[i], bg) > tol * 3) return;
        seen[i] = 1;
        stack.push_back((int)i);
    };
    for (int x = 0; x < w; ++x) { push(x, 0); push(x, h - 1); }
    for (int y = 0; y < h; ++y) { push(0, y); push(w - 1, y); }
    while (!stack.empty()) {
        int i = stack.back();
        stack.pop_back();
        int x = i % w, y = i / w;
        if (x > 0) push(x - 1, y);
        if (x + 1 < w) push(x + 1, y);
        if (y > 0) push(x, y - 1);
        if (y + 1 < h) push(x, y + 1);
    }
    int removed = 0;
    for (size_t i = 0; i < seen.size(); ++i) if (seen[i]) { px[i] &= 0x00FFFFFF; ++removed; }
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x) {
            size_t i = (size_t)y * w + x;
            if (seen[i] || !(seen[i - 1] || seen[i + 1] || seen[i - w] || seen[i + w])) continue;
            float a = std::clamp(Dist(px[i], bg) / (tol * 6.f), 0.35f, 1.f);
            px[i] = (px[i] & 0x00FFFFFF) | ((uint32_t)std::lround(A(px[i]) * a) << 24);
        }
    return removed;
}

// 화질 개선: 2배 키우기(캣멀-롬 3차 보간) + 선명하게. dst는 (2w × 2h)
FCAI_API int FcAi_Upscale2x(const uint32_t* src, int w, int h, uint32_t* dst) {
    if (!src || !dst || w <= 0 || h <= 0) return 0;
    int W = w * 2, H = h * 2;
    std::vector<float> tmp((size_t)W * h * 4);
    for (int y = 0; y < h; ++y)
        for (int X = 0; X < W; ++X) {
            float sx = (X + 0.5f) / 2 - 0.5f;
            int x0 = (int)std::floor(sx);
            float acc[4] = {0, 0, 0, 0}, ws = 0;
            for (int k = -1; k <= 2; ++k) {
                int xx = std::clamp(x0 + k, 0, w - 1);
                float wgt = Cubic(sx - (x0 + k));
                uint32_t c = src[(size_t)y * w + xx];
                acc[0] += B(c) * wgt; acc[1] += G(c) * wgt; acc[2] += R(c) * wgt; acc[3] += A(c) * wgt;
                ws += wgt;
            }
            float* d = &tmp[((size_t)y * W + X) * 4];
            for (int i = 0; i < 4; ++i) d[i] = acc[i] / ws;
        }
    for (int Y = 0; Y < H; ++Y) {
        float sy = (Y + 0.5f) / 2 - 0.5f;
        int y0 = (int)std::floor(sy);
        for (int X = 0; X < W; ++X) {
            float acc[4] = {0, 0, 0, 0}, ws = 0;
            for (int k = -1; k <= 2; ++k) {
                int yy = std::clamp(y0 + k, 0, h - 1);
                float wgt = Cubic(sy - (y0 + k));
                const float* p = &tmp[((size_t)yy * W + X) * 4];
                for (int i = 0; i < 4; ++i) acc[i] += p[i] * wgt;
                ws += wgt;
            }
            auto cl = [&](float v) { return std::clamp((int)std::lround(v / ws), 0, 255); };
            dst[(size_t)Y * W + X] = Bgra(cl(acc[2]), cl(acc[1]), cl(acc[0]), cl(acc[3]));
        }
    }
    // 선명하게 (3×3 평균과의 차이를 더함)
    std::vector<uint32_t> blur(dst, dst + (size_t)W * H);
    for (int Y = 1; Y + 1 < H; ++Y)
        for (int X = 1; X + 1 < W; ++X) {
            int r = 0, g = 0, b = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    uint32_t c = dst[(size_t)(Y + dy) * W + X + dx];
                    r += R(c); g += G(c); b += B(c);
                }
            blur[(size_t)Y * W + X] = Bgra(r / 9, g / 9, b / 9);
        }
    const float amount = 0.6f;
    for (size_t i = 0; i < blur.size(); ++i) {
        uint32_t c = dst[i], bl = blur[i];
        auto sh = [&](int v, int bv) { return std::clamp((int)std::lround(v + (v - bv) * amount), 0, 255); };
        dst[i] = Bgra(sh(R(c), R(bl)), sh(G(c), G(bl)), sh(B(c), B(bl)), A(c));
    }
    return 1;
}

// 지우개: mask(1 = 지울 곳)를 바깥 겹부터 주변 색으로 채운 뒤 고르게
FCAI_API int FcAi_Inpaint(uint32_t* px, int w, int h, const uint8_t* mask) {
    if (!px || !mask || w <= 0 || h <= 0) return 0;
    std::vector<uint8_t> unknown(mask, mask + (size_t)w * h);
    std::vector<int> front, next;
    for (int i = 0; i < w * h; ++i) if (unknown[i]) front.push_back(i);
    if (front.empty()) return 0;
    for (int guard = 0; guard < 8000 && !front.empty(); ++guard) {
        std::vector<std::pair<int, uint32_t>> fill;
        next.clear();
        for (int i : front) {
            int x = i % w, y = i / w;
            float acc[4] = {0, 0, 0, 0}, ws = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    int nx = x + dx, ny = y + dy;
                    if ((!dx && !dy) || nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                    size_t j = (size_t)ny * w + nx;
                    if (unknown[j]) continue;
                    float wgt = (dx && dy) ? 0.7f : 1.f;
                    uint32_t c = px[j];
                    acc[0] += R(c) * wgt; acc[1] += G(c) * wgt; acc[2] += B(c) * wgt; acc[3] += A(c) * wgt;
                    ws += wgt;
                }
            if (ws > 0) fill.push_back({i, Bgra((int)(acc[0] / ws), (int)(acc[1] / ws), (int)(acc[2] / ws), (int)(acc[3] / ws))});
            else next.push_back(i);
        }
        if (fill.empty()) break;
        for (auto& f : fill) { px[f.first] = f.second; unknown[f.first] = 0; }
        front.swap(next);
    }
    for (int pass = 0; pass < 6; ++pass)
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x) {
                size_t i = (size_t)y * w + x;
                if (!mask[i]) continue;
                int r = 0, g = 0, b = 0, a = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        uint32_t c = px[i + dy * w + dx];
                        r += R(c); g += G(c); b += B(c); a += A(c);
                    }
                px[i] = Bgra(r / 9, g / 9, b / 9, a / 9);
            }
    return 1;
}
