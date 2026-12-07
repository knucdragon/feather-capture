// 선택 화면: 붙잡은 화면 위에서 영역·창·UI 요소를 고르고, 고른 자리에서 바로 그리기(캡처 전 표시)
#pragma once
#include "gfx.h"
#include "annot.h"
#include "capture.h"

namespace ov {

enum class Purpose {
    Capture,    // 영역 (창·UI 요소 자동 감지) + 그리기 도구
    Freeform,   // 자유형
    Element,    // 단위 영역(UI 요소)
    Window,     // 창
    Fixed,      // 지정 크기
    Multi,      // 다중 영역
    Evidence,   // 증빙 (끝낼 때 정보 띠)
    Ocr,        // 바로 글자 추출 (고르면 바로 끝)
    Color,      // 색상 추출 (누르면 바로 끝)
    Scroll,     // 스크롤 캡처할 곳
    Watch,      // 변화 감지할 곳
    Compare,    // 전후 비교할 곳
};

enum class Action { Cancel, Done, Pin, Edit, Ocr, Hwp, SaveAs, Table, Qr, Region, Color };

struct Result {
    Action action = Action::Cancel;
    Purpose purpose = Purpose::Capture;
    RECT screen{};                  // 고른 곳 (가상 화면 좌표)
    img::Image image;               // 그린 것까지 합친 그림
    annot::Doc doc;                 // 편집 창으로 이어서 고칠 때 (원본 + 도형)
    std::shared_ptr<cap::Snapshot> snap;
    UINT32 color = 0;               // 색상 추출 (0xRRGGBB)
    bool colorRgb = false;          // Shift: RGB 꼴로
};

using Done = std::function<void(Result&)>;

// 선택 화면 띄우기 (이미 떠 있으면 무시)
bool Start(Purpose p, std::shared_ptr<cap::Snapshot> snap, Done done);
bool Active();
// 화면 확인용: 고른 상태를 흉내 내 그림으로 저장
bool Shot(std::shared_ptr<cap::Snapshot> snap, const std::wstring& png);

} // namespace ov
