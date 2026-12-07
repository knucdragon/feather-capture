// 스크롤 캡처 이어 붙이기
//  - 위·아래 고정 띠(따라다니는 머리글·바닥글)를 찾아 한 번만 넣음
//  - 너무 내려간 뒤 되감으면(위로 스크롤) 그만큼 잘라 냄
//  - 가로 스크롤은 그림을 돌려 같은 방법으로 처리
#pragma once
#include "image.h"

class Stitcher {
public:
    explicit Stitcher(bool horizontal = false, int maxLength = 30000) : horizontal_(horizontal), maxLen_(maxLength) {}
    enum Result { First, Moved, Rewound, Same, NoMatch, Full };
    // 새 화면 한 장을 넣음. 돌려주는 값으로 움직였는지 알 수 있음 (shift: 이번에 늘어난(+)·줄어든(-) 점 수)
    Result Feed(const img::Image& frame, int* shift = nullptr);
    img::Image Compose() const;      // 지금까지 이은 그림 (마지막 바닥글 포함)
    int Length() const;              // 이은 길이(점)
    int Frames() const { return frames_; }
    int Header() const { return top_; }
    int Footer() const { return bottom_; }

    // 시험용: 두 화면 사이 이동량 찾기 (못 찾으면 false)
    static bool FindShift(const std::vector<uint64_t>& prev, const std::vector<uint64_t>& cur, int top, int bottom, int& shift);
    static std::vector<uint64_t> RowHashes(const img::Image& im, int skipRight);

private:
    bool horizontal_;
    int maxLen_;
    int frames_ = 0;
    img::Image first_, prev_, body_;     // body_: 첫 화면 위쪽(머리글 포함) + 이어 붙인 가운데
    std::vector<uint64_t> prevHash_;
    int top_ = 0, bottom_ = 0;           // 고정 띠 높이
    bool bandsKnown_ = false;
    int bodyBase_ = 0;                   // body_에서 첫 화면 몫 (이보다 짧게 되감지 않음)
};
