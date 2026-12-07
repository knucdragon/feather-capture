// 우리 스타일 화면 부품: 대화 상자(확인·알림·선택)와 팝업 메뉴
//  - 제목 페이퍼로지, 본문 프리텐다드, 아이콘 토스페이스
//  - 윈도 기본 대화 상자(TaskDialog·MessageBox)와 기본 메뉴 대신 사용
#pragma once
#include "gfx.h"

namespace ui {

// ── 대화 상자 ──
enum class BtnStyle { Normal, Primary, Danger };
struct DlgButton { int id; std::wstring text; BtnStyle style = BtnStyle::Normal; };
struct DlgOption { int id; std::wstring emoji, title, desc; };   // 큰 선택지(카드)
struct DialogSpec {
    std::wstring emoji;          // 머리 아이콘 (토스페이스 코드, 예: L"26A0")
    std::wstring title, body;
    std::vector<DlgOption> options;
    std::vector<DlgButton> buttons;
    int defaultId = 0;           // Enter
    int cancelId = 0;            // Esc·닫기
    std::wstring checkText;      // 체크 상자 (빈 문자열이면 없음)
    bool checkValue = false;
    std::wstring detail;         // 스크롤되는 상세 목록
};
// 모달로 띄우고 누른 단추(또는 선택지) id를 돌려줌. spec.checkValue에 체크 상태 반영
int ShowDialog(HWND owner, DialogSpec& spec);

// ── 팝업 메뉴 ──
enum class ItemKind { Normal, Toggle, Radio, Separator, Header };
struct MenuItem {
    int id = 0;
    std::wstring emoji, text, hint;
    ItemKind kind = ItemKind::Normal;
    bool checked = false, disabled = false;
    static MenuItem Sep() { MenuItem m; m.kind = ItemKind::Separator; return m; }
    static MenuItem Head(const std::wstring& t) { MenuItem m; m.kind = ItemKind::Header; m.text = t; return m; }
};
// anchor(화면 좌표)에 메뉴를 띄우고 고른 id(취소하면 0)를 돌려줌. above = 위쪽으로 펼침
int PopupMenu(HWND owner, POINT anchor, const std::vector<MenuItem>& items, bool above = false);

// ── 자주 쓰는 대화 상자 ──
// 확인 창. danger면 빨간 단추, 기본 단추는 '아니요'
bool Confirm(HWND owner, const std::wstring& title, const std::wstring& body, const std::wstring& yes, bool danger,
             const std::wstring& emoji = L"");
void Info(HWND owner, const std::wstring& title, const std::wstring& body, bool warn = false, const std::wstring& emoji = L"");

// 화면 확인용: 대화 상자·메뉴를 띄운 채로 그림 저장
void ShotDialog(HWND owner, DialogSpec& spec, const std::wstring& png);
void ShotMenu(HWND owner, POINT anchor, const std::vector<MenuItem>& items, bool above, const std::wstring& png);

} // namespace ui
