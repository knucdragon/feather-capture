#include "stitch.h"
#include <unordered_map>
#include <cstring>

std::vector<uint64_t> Stitcher::RowHashes(const img::Image& im, int skipRight) {
    std::vector<uint64_t> h(im.h);
    int w = std::max(1, im.w - skipRight);
    for (int y = 0; y < im.h; ++y) {
        uint64_t x = 1469598103934665603ull;
        const uint32_t* r = im.row(y);
        for (int i = 0; i < w; ++i) {
            x ^= (r[i] & 0x00FFFFFFu);
            x *= 1099511628211ull;
        }
        h[y] = x;
    }
    return h;
}

// prev의 [top, H-bottom) 가운데에서 cur가 얼마나 올라갔는지(shift>0) 또는 내려갔는지(shift<0)
bool Stitcher::FindShift(const std::vector<uint64_t>& prev, const std::vector<uint64_t>& cur, int top, int bottom, int& shift) {
    int H = (int)std::min(prev.size(), cur.size());
    int lo = top, hi = H - bottom;
    if (hi - lo < 8) return false;
    // prev 가운데 줄 → 위치 목록 (같은 줄이 너무 많으면(빈 줄) 기준으로 쓰지 않음)
    std::unordered_map<uint64_t, std::vector<int>> pos;
    for (int y = lo; y < hi; ++y) pos[prev[y]].push_back(y);
    // 후보 이동량 투표: cur의 흔하지 않은 줄들이 prev 어디에 있는지
    std::unordered_map<int, int> votes;
    for (int y = lo; y < hi; ++y) {
        auto it = pos.find(cur[y]);
        if (it == pos.end() || it->second.size() > 3) continue;
        for (int py : it->second) votes[py - y]++;
    }
    int best = 0, bestScore = 0;
    bool found = false;
    for (auto& kv : votes) {
        int s = kv.first;
        if (s == 0) continue;
        // 겹치는 구간 전체로 확인
        int a0 = std::max(lo, lo - s), a1 = std::min(hi, hi - s);
        int len = a1 - a0;
        if (len < 8) continue;
        int match = 0;
        for (int y = a0; y < a1; ++y) if (cur[y] == prev[y + s]) ++match;
        if (match * 100 >= len * 92 && match > bestScore) { bestScore = match; best = s; found = true; }
    }
    if (found) shift = best;
    return found;
}

int Stitcher::Length() const { return body_.h + bottom_; }

Stitcher::Result Stitcher::Feed(const img::Image& frameIn, int* shiftOut) {
    if (shiftOut) *shiftOut = 0;
    img::Image frame = horizontal_ ? img::Transpose(frameIn) : frameIn;
    if (frame.empty()) return NoMatch;
    const int skipRight = std::min(24, frame.w / 10);   // 스크롤 막대는 비교에서 뺌
    auto hash = RowHashes(frame, skipRight);
    if (frames_ == 0) {
        first_ = frame;
        prev_ = frame;
        prevHash_ = hash;
        body_ = frame;
        bodyBase_ = frame.h;
        frames_ = 1;
        return First;
    }
    if (frame.w != prev_.w || frame.h != prev_.h) return NoMatch;
    const int H = frame.h;
    // 같은지
    bool same = true;
    for (int y = 0; y < H; ++y) if (hash[y] != prevHash_[y]) { same = false; break; }
    if (same) return Same;
    // 고정 띠: 위·아래에서 그대로인 줄
    int t = 0;
    while (t < H && hash[t] == prevHash_[t]) ++t;
    int b = 0;
    while (b < H - t && hash[H - 1 - b] == prevHash_[H - 1 - b]) ++b;
    // 띠가 화면 절반을 넘으면 띠로 보지 않음 (내용이 우연히 같은 경우)
    if (t > H / 2) t = 0;
    if (b > H / 2) b = 0;
    int shift = 0;
    if (!FindShift(prevHash_, hash, t, b, shift)) {
        // 띠 없이 다시
        if (!FindShift(prevHash_, hash, 0, 0, shift)) return NoMatch;
        t = b = 0;
    }
    if (!bandsKnown_) {
        top_ = t;
        bottom_ = b;
        bandsKnown_ = true;
        // 첫 화면에서 바닥글은 body에서 빼 두고 마지막에 붙임
        body_ = img::Crop(first_, {0, 0, first_.w, first_.h - bottom_});
        bodyBase_ = body_.h;
    }
    Result res;
    if (shift > 0) {
        // 내용이 shift만큼 올라감 → cur의 [H-bottom-shift, H-bottom) 줄을 붙임
        int from = std::max(top_, H - bottom_ - shift), to = H - bottom_;
        if (to > from) {
            img::Image add = img::Crop(frame, {0, from, frame.w, to});
            img::Image nb(body_.w, body_.h + add.h);
            img::Blit(nb, body_, 0, 0);
            img::Blit(nb, add, 0, body_.h);
            body_.px.swap(nb.px);
            body_.h = nb.h;
        }
        if (shiftOut) *shiftOut = to - from;
        res = Moved;
    } else {
        // 되감기: 이은 끝에서 |shift|만큼 잘라 냄 (첫 화면보다 짧게는 안 함)
        int cut = std::min(-shift, body_.h - bodyBase_);
        if (cut > 0) { body_.h -= cut; body_.px.resize((size_t)body_.w * body_.h); }
        if (shiftOut) *shiftOut = -cut;
        res = Rewound;
    }
    prev_ = frame;
    prevHash_ = hash;
    ++frames_;
    if (Length() >= maxLen_) return Full;
    return res;
}

img::Image Stitcher::Compose() const {
    if (frames_ == 0) return img::Image{};
    img::Image out;
    if (!bandsKnown_ || bottom_ == 0) {
        out = body_;
    } else {
        img::Image foot = img::Crop(prev_, {0, prev_.h - bottom_, prev_.w, prev_.h});
        out = img::Image(body_.w, body_.h + foot.h);
        img::Blit(out, body_, 0, 0);
        img::Blit(out, foot, 0, body_.h);
    }
    if (out.h > maxLen_) { out.h = maxLen_; out.px.resize((size_t)out.w * out.h); }
    return horizontal_ ? img::Transpose(out) : out;
}
