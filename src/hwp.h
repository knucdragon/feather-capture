// 한글(HWP/HWPX) 바로 보내기: 열린 한글 문서의 커서 자리에 그림 + '그림 N. 제목' 캡션,
// 한글이 닫혀 있으면 HWPX 파일로 만들어 엶
#pragma once
#include "image.h"
#include "docs.h"

namespace hwp {

enum class Outcome { Inserted, SavedHwpx, Failed };

struct Item {
    img::Image image;
    std::wstring caption;   // 비면 캡션 없음 (번호는 자동)
    std::wstring note;      // 그림 아래 설명 (단계 캡처 등)
    double widthMm = -1;    // 그림 너비 mm (음수 = 설정값, 0 = 쪽 너비에 맞춤)
};

bool Running();   // 열린 한글 문서가 있는지
// items를 차례로 넣음. 한글이 닫혀 있으면 HWPX로 저장(outPath)
Outcome Send(const std::vector<Item>& items, const std::wstring& title, std::wstring* outPath, std::wstring* err);

// 캡션 번호: 문서 글 안의 '그림 N.' 가운데 가장 큰 N 다음 (시험용으로 공개)
int NextFigureNumber(const std::wstring& docText);
// HWP가 쪽 너비에 맞게 붙이도록 DIB 해상도를 정함 (가로 최대 mm)
int DpmForWidth(int widthPx, double maxMm = 160.0);
// 정한 너비(mm)에 꼭 맞게 붙이는 해상도 (widthMm <= 0이면 DpmForWidth)
int DpmForExact(int widthPx, double widthMm);
// 한글로 보낼 때 고를 수 있는 너비 (0 = 쪽 너비에 맞춤)
extern const int kWidthChoices[7];

} // namespace hwp
