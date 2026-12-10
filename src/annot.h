// 그림 위에 그리기 — 선택 화면(캡처 전 표시)과 편집 창이 함께 씀
//  도형·화살표·선·펜·형광펜·글자·번호·모자이크·흐림·가리기·눈금자·말풍선·돋보기·스포트라이트·워터마크,
//  되돌리기, 합쳐서 그림으로 만들기, 다시 열어도 고칠 수 있게 도형 기록 보관
#pragma once
#include "gfx.h"
#include "image.h"
#include <map>

namespace annot {

enum class Tool : int {
    None = 0, Select, Rect, Ellipse, Arrow, Line, Pen, Marker, Text, Number, Mosaic, Blur, Redact, Ruler, Eraser, Crop,
    Callout, Magnify, Spotlight, Watermark
};
constexpr int kToolCount = 20;   // 저장된 기록을 읽을 때 범위 확인용

struct Shape {
    Tool kind = Tool::Rect;
    std::vector<D2D1_POINT_2F> pts;   // 그림 좌표
    UINT32 color = 0xF04452;
    float width = 4.f;
    bool fill = false;
    std::wstring text;
    float fontSize = 24.f;
    int number = 0;
    float zoom = 2.f;                 // 돋보기 배율 (pts: 원래 구역 두 점 + 렌즈 가운데)
    D2D1_RECT_F Bounds() const;
    bool IsEffect() const { return kind == Tool::Mosaic || kind == Tool::Blur || kind == Tool::Redact; }
    bool IsSpot() const { return kind == Tool::Spotlight; }
    bool HasText() const { return kind == Tool::Text || kind == Tool::Callout || kind == Tool::Watermark; }
    void Offset(float dx, float dy);
};

D2D1_RECT_F Norm(D2D1_POINT_2F a, D2D1_POINT_2F b);
RECT ToRect(const D2D1_RECT_F& r);

// 효과(모자이크·흐림·가리기)를 그림에 바로 입힘 (dx, dy: 도형 좌표 → im 좌표로 옮길 양)
void ApplyEffect(img::Image& im, const Shape& s, float dx = 0, float dy = 0);

// 말풍선: pts[0] 가리키는 끝, pts[1] 상자 왼쪽 위. 상자 크기는 글에 맞춤
D2D1_RECT_F CalloutBox(const Shape& s);
D2D1_POINT_2F TextOrigin(const Shape& s);          // 글자를 쓰기 시작하는 자리 (글자·말풍선·워터마크)
// 돋보기: 원래 구역(정사각형)과 렌즈 반지름, 렌즈 자리 정하기(원래 구역 옆 빈 곳, 그림 안)
D2D1_RECT_F MagnifySource(const Shape& s);
float MagnifyRadius(const Shape& s);
void PlaceLens(Shape& s, int W, int H);
// 워터마크 도형 (pos 0 오른쪽 아래 1 왼쪽 아래 2 가운데) — 밑 그림 밝기에 맞춰 글자색을 정함
Shape MakeWatermark(const img::Image& base, const std::wstring& text, int pos);

struct Doc {
    img::Image base;
    std::vector<Shape> shapes;
    int nextNumber = 1;
    int rev = 0;                         // 바뀔 때마다 늘어남 (자동 저장 판단용)

    void Push(bool withBase = false);    // 바꾸기 전에 부름
    bool Undo();
    bool Redo();
    bool CanUndo() const { return !undo_.empty(); }
    bool CanRedo() const { return !redo_.empty(); }
    void ClearHistory() { undo_.clear(); redo_.clear(); }
    // 효과·도형을 합친 그림 (crop: 그림 좌표의 일부만)
    img::Image Flatten(const RECT* crop = nullptr) const;
    bool Dirty() const { return dirty_; }
    void SetClean() { dirty_ = false; }
    void Touch() { dirty_ = true; ++rev; }

private:
    struct State { std::vector<Shape> shapes; img::Image base; bool hasBase; int nextNumber; };
    std::vector<State> undo_, redo_;
    bool dirty_ = false;
};

// 도형 하나 그리기 (rt의 변환은 그림 좌표 → 화면). viewScale: 화면 배율 (테두리 굵기 등)
void DrawVector(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, const Shape& s);

// ── 다시 열어도 고칠 수 있게 ──
//  파일에는 합친 그림을 두고, 바탕 그림과 도형 기록은 따로 보관 (파일 그림이 그대로일 때만 다시 씀)
std::string PixelKey(const img::Image& im);
std::string Serialize(const Doc& d, const std::string& key);
bool Deserialize(const std::string& data, Doc& d, std::string& key);
// 저장한 파일(path, 합친 그림 flat) 기준으로 기록. 도형이 없으면 기록을 지움
bool SaveLayers(const std::wstring& path, const Doc& d, const img::Image& flat);
// d.base에 파일 그림을 읽어 둔 상태에서 부름 — 기록이 맞으면 바탕 그림·도형을 되살림
bool LoadLayers(const std::wstring& path, Doc& d);

class Painter {
public:
    // 도형들 그리기 (효과는 원본에서 계산한 조각을 덧그림)
    void Draw(ID2D1RenderTarget* rt, const Doc& doc, const Shape* preview, int selected, float viewScale);
    void Reset() { cache_.clear(); brush_.Reset(); rt_ = nullptr; }
private:
    void DrawEffect(ID2D1RenderTarget* rt, const Doc& doc, const Shape& s);
    void DrawMagnify(ID2D1RenderTarget* rt, const Doc& doc, const Shape& s);
    ID2D1RenderTarget* rt_ = nullptr;
    Com<ID2D1SolidColorBrush> brush_;
    std::map<std::string, Com<ID2D1Bitmap>> cache_;
};

int HitTest(const Doc& doc, D2D1_POINT_2F p, float tol);

// 마우스로 그리기
class Interaction {
public:
    Tool tool = Tool::None;
    UINT32 color = 0xF04452;
    float width = 4.f;
    float fontSize = 24.f;
    bool fill = false;                   // 네모·동그라미 안쪽 채우기
    Doc* doc = nullptr;
    int selected = -1;
    // 글자 입력을 화면 쪽에 맡김: 입력이 끝나면 done(글) — 빈 글이면 취소
    std::function<void(D2D1_POINT_2F, float fontSize, UINT32 color, const std::wstring& initial, std::function<void(const std::wstring&)>)> askText;
    std::function<void()> changed;

    bool Down(D2D1_POINT_2F p, bool shift);
    bool Move(D2D1_POINT_2F p, bool shift);
    bool Up(D2D1_POINT_2F p, bool shift);
    const Shape* Preview() const { return drawing_ || pending_ ? &cur_ : nullptr; }
    bool Busy() const { return drawing_ || dragging_; }
    bool DeleteSelected();
    void Cancel() { drawing_ = dragging_ = false; }
    bool Draws() const { return tool != Tool::None && tool != Tool::Select && tool != Tool::Crop; }
    // 글이 있는 도형(글자·말풍선·워터마크)의 글 고치기
    bool EditText(int index);

private:
    void Constrain(D2D1_POINT_2F a, D2D1_POINT_2F& b) const;
    bool drawing_ = false, dragging_ = false, pending_ = false;
    int part_ = 0;                       // 옮기는 부분: 0 전체 1 돋보기 원래 구역 2 돋보기 렌즈 3 말풍선 끝
    Shape cur_;
    D2D1_POINT_2F last_{};
};

// 도구 이름
const wchar_t* ToolName(Tool t);
// 선으로 그리는 도구 아이콘 (펜·형광펜·눈금자·지우개는 토스페이스 아이콘을 쓰므로 false)
bool DrawToolIcon(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, Tool t, D2D1_RECT_F r, UINT32 col, float u);
// 기본 색 (토스 색 체계)
extern const UINT32 kColors[8];

} // namespace annot
