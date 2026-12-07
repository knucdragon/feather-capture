// 그림 손질 모음: 꾸미기, 이어 붙이기, 회전, 증빙 띠, 전후 비교, 글자 고쳐 쓰기·간략화 도움
#pragma once
#include "image.h"
#include "ocr.h"
#include "store.h"

namespace fx {

// ── 꾸미기 ──
struct DecorOptions {
    int background = 0;       // 0 파랑 1 보라 2 노을 3 숲 4 회색 5 흰색 6 투명
    int padding = 48;         // 점
    int radius = 12;
    bool shadow = true;
    bool balance = true;      // 같은 색 테두리를 걷어 내고 가운데 맞춤
};
extern const wchar_t* kBackgroundNames[7];
img::Image Decorate(const img::Image& src, const DecorOptions& o);
// 둘레의 같은 색 띠를 걷어 냄 (자동 균형)
RECT TrimUniform(const img::Image& im, int tolerance = 10);

// ── 이어 붙이기 ──
img::Image Merge(const std::vector<img::Image>& list, bool vertical, int gap = 0, uint32_t bg = 0xFFFFFFFF);

// ── 회전·크기 ──
img::Image Rotate90(const img::Image& src, bool clockwise);
img::Image Flip(const img::Image& src, bool horizontal);

// ── 증빙 띠 ──  아래에 시각·주소·창 제목·SHA-256을 붙임 (sha: 원본 점 자료의 해시)
img::Image EvidenceBand(const img::Image& src, const store::Meta& m, const std::string& sha);
std::string PixelSha(const img::Image& im);

// ── 전후 비교 ──
// 바뀐 곳 표시 그림 (after 위에 바뀐 점을 빨강으로 겹침), 바뀐 비율 돌려줌
img::Image DiffHighlight(const img::Image& before, const img::Image& after, double* ratio = nullptr, std::vector<RECT>* boxes = nullptr);
img::Image SideBySide(const img::Image& before, const img::Image& after);

// ── 글자 손질 ──
uint32_t TextColor(const img::Image& im, RECT r, uint32_t bg);   // 구역 안 글자 색 추정
void Simplify(img::Image& im, const ocr::Result& r);              // 글자를 막대로 바꿔 가림

} // namespace fx
