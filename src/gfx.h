// 그래픽 공통: Direct2D·DirectWrite·WIC, 글꼴(프리텐다드·페이퍼로지), 토스페이스 아이콘(SVG), 밝은·어두운 테마,
// 사용자 그리기 창 기본형
#pragma once
#include "common.h"
#if __has_include(<d2d1_3.h>)
#include <d2d1_3.h>
#define FE_HAS_SVG 1   // 윈도 10 1703+ Direct2D SVG (MSVC 빌드)
#else
#include <d2d1_1.h>
#define FE_HAS_SVG 0   // 헤더가 오래된 컴파일러: 이모지 글꼴로 대신 그림
#endif
#include <dwrite_3.h>
#include <wincodec.h>
#include <map>

namespace gfx {

bool Init();                 // 프로그램 폴더 fonts\ 의 글꼴 사용
bool InitFromResources();    // 실행 파일 안 글꼴(RCDATA "FONT_*") 사용 — 설치 프로그램용
void Shutdown();
ID2D1Factory1* D2D();
IDWriteFactory* DW();
IWICImagingFactory* WIC();

const wchar_t* BodyFont();   // 프리텐다드 (없으면 맑은 고딕)
const wchar_t* TitleFont();  // 페이퍼로지 (없으면 본문 글꼴)
void EnsureGdiFonts();       // 윈도 입력 상자(이름 바꾸기·주소)에도 같은 글꼴을 쓰도록 처음 쓸 때 등록

Com<IDWriteTextFormat> Format(float sizeDip, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                              const wchar_t* family = nullptr, bool noWrap = true, bool ellipsis = true);
// 여러 줄 본문 (긴 경로도 줄바꿈)
Com<IDWriteTextFormat> WrapFormat(float sizeDip, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, const wchar_t* family = nullptr);

// 색 (0xRRGGBB) — 토스 디자인 색 체계를 따름
struct Palette {
    UINT32 bg, bgSub, bgBar, line;
    UINT32 text, text2, text3, disabled;
    UINT32 accent, accentHover, accentSoft, onAccent;
    UINT32 select, selectIdle, hover, hoverStrong;
    UINT32 danger, dangerSoft, dangerSoftHover;
    UINT32 hiddenText, overlay, overlayText, shadow;
};
const Palette& C();
bool IsDark();
void SetDark(bool dark);
bool SystemPrefersDark();
// 창 틀 색(제목 표시줄·테두리)을 테마에 맞춤. roundSmall = 작은 둥근 모서리(메뉴)
void ApplyFrame(HWND hwnd, bool roundSmall = false);
// 윈도 기본 메뉴(우클릭 메뉴 등)도 어두운 테마를 따르게 함 (지원하는 윈도에서만)
void AllowDarkMenus(bool dark);

inline D2D1_COLOR_F Col(UINT32 rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a);
}

// 텍스트 폭 측정 (DIP)
float MeasureText(IDWriteTextFormat* fmt, const std::wstring& s, float maxW = 10000.f);
// 여러 줄 텍스트 높이 (DIP)
float MeasureHeight(IDWriteTextFormat* fmt, const std::wstring& s, float width);

// Direct2D로 그리는 사용자 창 기본형
class D2DWindow {
public:
    virtual ~D2DWindow();
    HWND hwnd() const { return hwnd_; }
    bool CreateChild(HWND parent, int id = 0, DWORD style = 0, DWORD exStyle = 0);
    bool CreateTop(const wchar_t* title, DWORD style, DWORD exStyle, HWND owner, int x, int y, int w, int h);
    void Invalidate() { if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }
    float Scale() const { return scale_; }
    float ClientW() const;  // DIP
    float ClientH() const;  // DIP
    void Move(int x, int y, int w, int h) { if (hwnd_) MoveWindow(hwnd_, x, y, w, h, TRUE); }
    void ThemeChanged() { OnThemeChanged(); Invalidate(); }

protected:
    virtual void OnPaint(ID2D1DeviceContext* dc) = 0;
    virtual LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp);
    virtual void OnDeviceLost() {}
    virtual void OnThemeChanged() {}

    // 그리기 도우미 (DIP)
    void Fill(const D2D1_RECT_F& r, UINT32 rgb, float a = 1.f);
    void FillRound(const D2D1_RECT_F& r, float radius, UINT32 rgb, float a = 1.f);
    void Stroke(const D2D1_RECT_F& r, UINT32 rgb, float w = 1.f);
    void StrokeRound(const D2D1_RECT_F& r, float radius, UINT32 rgb, float w = 1.f, float a = 1.f);
    void LineH(float x1, float x2, float y, UINT32 rgb, float w = 1.f);
    void LineV(float x, float y1, float y2, UINT32 rgb, float w = 1.f);
    void Line(D2D1_POINT_2F a, D2D1_POINT_2F b, UINT32 rgb, float w = 1.f);
    void Text(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, UINT32 rgb,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float a = 1.f);
    // 여러 줄 텍스트 (위쪽 정렬)
    void TextTop(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, UINT32 rgb,
                 DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    void Chevron(float cx, float cy, float size, int dir, UINT32 rgb, float w = 1.4f); // dir 0→ 1↓ 2← 3↑
    void Cross(float cx, float cy, float size, UINT32 rgb, float w = 1.4f);
    // 원호 (각도: 0 = 오른쪽, 시계 방향으로 늘어남) — 새로 고침 같은 선 아이콘용
    void Arc(float cx, float cy, float r, float startDeg, float sweepDeg, UINT32 rgb, float w = 1.4f);
    void Circle(float cx, float cy, float r, UINT32 rgb, float w = 1.4f);
    // 선 아이콘 (16 DIP 안팎, 밝은 바탕에서도 또렷하게): 0 복사(겹친 두 장) 1 붙여넣기(클립보드) 2 되돌리기(↶)
    enum { kIconCopy, kIconPaste, kIconUndo };
    void LineIcon(int kind, float cx, float cy, UINT32 rgb);
    void Check(float cx, float cy, float size, UINT32 rgb, float w = 1.6f);
    // 토스페이스 아이콘 (code 예: L"1F4C1") — 실행 파일에 넣은 원본 SVG를 그대로 그림
    void Emoji(const wchar_t* code, const D2D1_RECT_F& r, float alpha = 1.f);
    // 토글 스위치
    void Toggle(const D2D1_RECT_F& r, bool on, bool hover);
    float Dip(int px) const { return px / scale_; }
    // true면 DPI와 상관없이 1 DIP = 실제 화면 점 1개 (캡처 선택 화면처럼 점 단위로 정확해야 할 때)
    bool pixelExact_ = false;
    ID2D1RenderTarget* RT() const { return rt_.Get(); }
    int PxI(float dip) const { return (int)(dip * scale_ + 0.5f); }
    ID2D1DeviceContext* dc_ = nullptr; // 그리기 중에만 유효
    HWND hwnd_ = nullptr;
    float scale_ = 1.f;

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    bool EnsureTarget();
    void ResetTarget();
    Com<ID2D1HwndRenderTarget> rt_;
    Com<ID2D1DeviceContext> dctx_;
    Com<ID2D1SolidColorBrush> brush_;
#if FE_HAS_SVG
    Com<ID2D1DeviceContext5> dc5_;
    std::map<std::wstring, Com<ID2D1SvgDocument>> svgs_;
#endif
};

// 창 그림을 PNG로 저장 (화면 확인용)
// fromScreen: 화면에 보이는 그대로(위에 뜬 다른 창까지) 찍음
bool CaptureWindowPng(HWND hwnd, const std::wstring& path, bool fromScreen = false);

} // namespace gfx
