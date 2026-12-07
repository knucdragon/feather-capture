// 떠 있는 작은 조작 칸 — 스크롤·단계·변화 감지 캡처 중에 상태와 단추를 보여 줌 (캡처에는 찍히지 않음)
#pragma once
#include "gfx.h"
#include "image.h"

namespace panel {

struct Button { int id; std::wstring text; bool primary = false; };

class Panel : public gfx::D2DWindow {
public:
    std::function<void(int)> onClick;
    // avoid: 가리면 안 되는 곳(캡처하는 곳, 화면 좌표) — 그 바깥 가까이에 띄움
    bool Open(const std::wstring& emoji, const std::wstring& title, RECT avoid);
    void SetStatus(const std::wstring& s);
    void SetButtons(std::vector<Button> b);
    void SetThumb(const img::Image& im);   // 진행 미리보기 (작게)
    void Close();
    bool IsOpen() const { return hwnd_ && IsWindowVisible(hwnd_); }

protected:
    void OnPaint(ID2D1DeviceContext* dc) override;
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override;
    void OnDeviceLost() override { thumbBmp_.Reset(); }
    void Relayout();
    std::wstring emoji_, title_, status_;
    std::vector<Button> buttons_;
    std::vector<D2D1_RECT_F> rects_;
    img::Image thumb_;
    Com<ID2D1Bitmap> thumbBmp_;
    int hover_ = -1, press_ = -1;
    bool dragging_ = false;
    POINT dragFrom_{};
};

} // namespace panel
