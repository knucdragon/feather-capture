#include "annot.h"
#include "store.h"
#include "util.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace annot {

static Com<IDWriteTextFormat> TextFormat(float size, bool bold);
static D2D1_SIZE_F TextBox(const std::wstring& t, float fs, bool bold);

const UINT32 kColors[8] = {0xF04452, 0xFF8A00, 0xFFC800, 0x15C47E, 0x3182F6, 0x8B5CF6, 0x191F28, 0xFFFFFF};

const wchar_t* ToolName(Tool t) {
    switch (t) {
    case Tool::Select: return L"고르기";
    case Tool::Rect: return L"네모";
    case Tool::Ellipse: return L"동그라미";
    case Tool::Arrow: return L"화살표";
    case Tool::Line: return L"선";
    case Tool::Pen: return L"펜";
    case Tool::Marker: return L"형광펜";
    case Tool::Text: return L"글자";
    case Tool::Number: return L"번호";
    case Tool::Mosaic: return L"모자이크";
    case Tool::Blur: return L"흐림";
    case Tool::Redact: return L"가리기";
    case Tool::Ruler: return L"눈금자";
    case Tool::Eraser: return L"지우개";
    case Tool::Crop: return L"자르기";
    case Tool::Callout: return L"말풍선";
    case Tool::Magnify: return L"돋보기";
    case Tool::Spotlight: return L"스포트라이트";
    case Tool::Watermark: return L"워터마크";
    default: return L"";
    }
}

D2D1_RECT_F Norm(D2D1_POINT_2F a, D2D1_POINT_2F b) {
    return D2D1::RectF(std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y));
}
RECT ToRect(const D2D1_RECT_F& r) {
    return {(LONG)std::floor(r.left), (LONG)std::floor(r.top), (LONG)std::ceil(r.right), (LONG)std::ceil(r.bottom)};
}

static float NumberRadius(const Shape& s) { return std::max(10.f, s.fontSize * 0.62f); }

D2D1_RECT_F Shape::Bounds() const {
    if (pts.empty()) return D2D1::RectF();
    if (kind == Tool::Number) {
        float r = NumberRadius(*this);
        return D2D1::RectF(pts[0].x - r, pts[0].y - r, pts[0].x + r, pts[0].y + r);
    }
    if (kind == Tool::Text) {
        float w = gfx::MeasureText(gfx::Format(fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD).Get(), text);
        int lines = 1;
        for (wchar_t c : text) if (c == L'\n') ++lines;
        return D2D1::RectF(pts[0].x, pts[0].y, pts[0].x + w + 4, pts[0].y + fontSize * 1.35f * lines);
    }
    if (kind == Tool::Watermark) {
        D2D1_SIZE_F t = TextBox(text, fontSize, true);
        return D2D1::RectF(pts[0].x - 2, pts[0].y - 2, pts[0].x + t.width + 2, pts[0].y + t.height + 2);
    }
    if (kind == Tool::Callout) {
        if (pts.size() < 2) return D2D1::RectF(pts[0].x, pts[0].y, pts[0].x, pts[0].y);
        D2D1_RECT_F b = CalloutBox(*this);
        float pad = std::max(1.5f, width * 0.6f) + 3;
        return D2D1::RectF(std::min(b.left, pts[0].x) - pad, std::min(b.top, pts[0].y) - pad, std::max(b.right, pts[0].x) + pad,
                           std::max(b.bottom, pts[0].y) + pad);
    }
    if (kind == Tool::Spotlight) {
        if (pts.size() < 2) return D2D1::RectF(pts[0].x, pts[0].y, pts[0].x, pts[0].y);
        return Norm(pts[0], pts[1]);
    }
    if (kind == Tool::Magnify) {
        if (pts.size() < 2) return D2D1::RectF(pts[0].x, pts[0].y, pts[0].x, pts[0].y);
        D2D1_RECT_F q = MagnifySource(*this);
        float pad = std::max(2.f, width * 0.75f) + 5;
        D2D1_RECT_F r = D2D1::RectF(q.left - pad, q.top - pad, q.right + pad, q.bottom + pad);
        if (pts.size() >= 3) {
            float R = MagnifyRadius(*this) + pad;
            r.left = std::min(r.left, pts[2].x - R); r.top = std::min(r.top, pts[2].y - R);
            r.right = std::max(r.right, pts[2].x + R); r.bottom = std::max(r.bottom, pts[2].y + R);
        }
        return r;
    }
    D2D1_RECT_F r = D2D1::RectF(pts[0].x, pts[0].y, pts[0].x, pts[0].y);
    for (auto& p : pts) {
        r.left = std::min(r.left, p.x); r.top = std::min(r.top, p.y);
        r.right = std::max(r.right, p.x); r.bottom = std::max(r.bottom, p.y);
    }
    float pad = (kind == Tool::Marker ? width * 2.f : width / 2.f) + 1;
    if (kind == Tool::Arrow) pad += std::max(12.f, width * 4.f);
    if (kind == Tool::Ruler) pad += 30;
    if (!IsEffect()) { r.left -= pad; r.top -= pad; r.right += pad; r.bottom += pad; }
    return r;
}

void Shape::Offset(float dx, float dy) {
    for (auto& p : pts) { p.x += dx; p.y += dy; }
}

void ApplyEffect(img::Image& im, const Shape& s, float dx, float dy) {
    if (s.pts.size() < 2) return;
    D2D1_RECT_F f = Norm(s.pts[0], s.pts[1]);
    RECT r = ToRect(D2D1::RectF(f.left + dx, f.top + dy, f.right + dx, f.bottom + dy));
    int side = std::max(1, (int)std::min(r.right - r.left, r.bottom - r.top));
    switch (s.kind) {
    case Tool::Mosaic: img::Pixelate(im, r, std::clamp(side / 6, 6, 16)); break;
    case Tool::Blur: img::BoxBlur(im, r, std::clamp(side / 10, 4, 14)); break;
    case Tool::Redact: img::Fill(im, r, 0xFF000000u | (s.color & 0xFFFFFF)); break;
    default: break;
    }
}

// ── 말풍선·돋보기·워터마크 자리 ──
D2D1_RECT_F CalloutBox(const Shape& s) {
    if (s.pts.size() < 2) return D2D1::RectF();
    D2D1_SIZE_F t = TextBox(s.text, s.fontSize, false);
    float pad = s.fontSize * 0.5f;
    float w = std::max(t.width, s.fontSize * 2.f) + pad * 2, h = t.height + pad * 1.6f;
    return D2D1::RectF(s.pts[1].x, s.pts[1].y, s.pts[1].x + w, s.pts[1].y + h);
}

D2D1_POINT_2F TextOrigin(const Shape& s) {
    if (s.pts.empty()) return {0, 0};
    if (s.kind == Tool::Callout && s.pts.size() >= 2) {
        D2D1_RECT_F b = CalloutBox(s);
        return {b.left + s.fontSize * 0.5f, b.top + s.fontSize * 0.4f};
    }
    return s.pts[0];
}

D2D1_RECT_F MagnifySource(const Shape& s) {
    if (s.pts.size() < 2) return D2D1::RectF();
    D2D1_RECT_F r = Norm(s.pts[0], s.pts[1]);
    float side = std::max(r.right - r.left, r.bottom - r.top);
    float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    return D2D1::RectF(cx - side / 2, cy - side / 2, cx + side / 2, cy + side / 2);
}

float MagnifyRadius(const Shape& s) {
    D2D1_RECT_F q = MagnifySource(s);
    return (q.right - q.left) * s.zoom / 2;
}

void PlaceLens(Shape& s, int W, int H) {
    if (s.pts.size() < 2) return;
    D2D1_RECT_F q = MagnifySource(s);
    float side = std::max(1.f, q.right - q.left);
    float cap = std::max(120.f, std::min(W, H) * 0.7f);
    float z = side < 60 ? 3.f : 2.f;
    z = std::min(z, cap / side);
    s.zoom = std::clamp(z, 1.25f, 4.f);
    float R = side * s.zoom / 2, gap = 18 + R * 0.12f;
    float cx = (q.left + q.right) / 2, cy = (q.top + q.bottom) / 2;
    auto cl = [](float v, float lo, float hi) { return hi < lo ? (lo + hi) / 2 : std::clamp(v, lo, hi); };
    auto fits = [&](D2D1_POINT_2F c) { return c.x - R >= 0 && c.x + R <= W && c.y - R >= 0 && c.y + R <= H; };
    const D2D1_POINT_2F cand[] = {{q.right + gap + R, cl(cy, R, H - R)}, {q.left - gap - R, cl(cy, R, H - R)},
                                  {cl(cx, R, W - R), q.bottom + gap + R}, {cl(cx, R, W - R), q.top - gap - R}};
    D2D1_POINT_2F pick{cl(q.right + gap + R, R, W - R), cl(cy, R, H - R)};
    for (auto& c : cand) if (fits(c)) { pick = c; break; }
    s.pts.resize(3);
    s.pts[2] = pick;
}

Shape MakeWatermark(const img::Image& base, const std::wstring& text, int pos) {
    Shape s;
    s.kind = Tool::Watermark;
    s.text = text;
    int W = std::max(1, base.w), H = std::max(1, base.h);
    float fs = std::clamp(std::min(W, H) * 0.032f, 13.f, 36.f);
    if (pos == 2) fs = std::min(fs * 1.6f, 56.f);
    s.fontSize = fs;
    D2D1_SIZE_F t = TextBox(text, fs, true);
    float m = std::max(10.f, fs * 0.7f);
    D2D1_POINT_2F p{W - t.width - m, H - t.height - m};
    if (pos == 1) p = {m, H - t.height - m};
    else if (pos == 2) p = {(W - t.width) / 2, (H - t.height) / 2};
    p.x = std::max(0.f, p.x);
    p.y = std::max(0.f, p.y);
    s.pts = {p};
    // 밑이 어두우면 흰 글자, 밝으면 짙은 글자
    s.color = 0x191F28;
    if (!base.empty()) {
        RECT r = ToRect(D2D1::RectF(p.x, p.y, p.x + t.width, p.y + t.height));
        r.left = std::max<LONG>(0, r.left); r.top = std::max<LONG>(0, r.top);
        r.right = std::min<LONG>(base.w, r.right); r.bottom = std::min<LONG>(base.h, r.bottom);
        if (r.right > r.left && r.bottom > r.top) {
            uint32_t a = img::AverageColor(base, r);
            int lum = (img::R(a) * 30 + img::G(a) * 59 + img::B(a) * 11) / 100;
            if (lum < 110) s.color = 0xFFFFFF;
        }
    }
    return s;
}

// ── 되돌리기 ──
void Doc::Push(bool withBase) {
    State st{shapes, withBase ? base : img::Image{}, withBase, nextNumber};
    undo_.push_back(std::move(st));
    // 그림까지 담은 기록은 메모리를 많이 쓰니 오래된 것부터 버림
    size_t baseCount = 0;
    for (auto& u : undo_) if (u.hasBase) ++baseCount;
    if (undo_.size() > 80 || baseCount > 12) undo_.erase(undo_.begin());
    redo_.clear();
    dirty_ = true;
    ++rev;
}

bool Doc::Undo() {
    if (undo_.empty()) return false;
    State st = std::move(undo_.back());
    undo_.pop_back();
    State cur{shapes, st.hasBase ? base : img::Image{}, st.hasBase, nextNumber};
    redo_.push_back(std::move(cur));
    shapes = std::move(st.shapes);
    if (st.hasBase) base = std::move(st.base);
    nextNumber = st.nextNumber;
    dirty_ = true;
    ++rev;
    return true;
}

bool Doc::Redo() {
    if (redo_.empty()) return false;
    State st = std::move(redo_.back());
    redo_.pop_back();
    State cur{shapes, st.hasBase ? base : img::Image{}, st.hasBase, nextNumber};
    undo_.push_back(std::move(cur));
    shapes = std::move(st.shapes);
    if (st.hasBase) base = std::move(st.base);
    nextNumber = st.nextNumber;
    dirty_ = true;
    ++rev;
    return true;
}

// ── 그리기 ──
static Com<ID2D1StrokeStyle> RoundStroke() {
    static Com<ID2D1StrokeStyle> st;
    if (!st && gfx::D2D())
        gfx::D2D()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                  D2D1_LINE_JOIN_ROUND), nullptr, 0, st.Put());
    return st;
}

static Com<IDWriteTextFormat> TextFormat(float size, bool bold) {
    static std::map<int, Com<IDWriteTextFormat>> cache;
    int key = (int)(size * 10) * 2 + (bold ? 1 : 0);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    auto f = gfx::Format(size, bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD, nullptr, false, false);
    if (f) f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    if (cache.size() > 64) cache.clear();
    cache[key] = f;
    return f;
}

static Com<IDWriteTextLayout> Layout(const std::wstring& t, float fs, bool bold) {
    Com<IDWriteTextLayout> lay;
    auto f = TextFormat(fs, bold);
    const std::wstring s = t.empty() ? std::wstring(L" ") : t;
    if (f && gfx::DW()) gfx::DW()->CreateTextLayout(s.c_str(), (UINT32)s.size(), f.Get(), 4000.f, 4000.f, lay.Put());
    return lay;
}

static D2D1_SIZE_F TextBox(const std::wstring& t, float fs, bool bold) {
    auto lay = Layout(t, fs, bold);
    if (!lay) return {fs * 0.6f * std::max<size_t>(1, t.size()), fs * 1.35f};
    DWRITE_TEXT_METRICS m{};
    lay->GetMetrics(&m);
    return {m.widthIncludingTrailingWhitespace, m.height};
}

static int Luma(UINT32 c) { return (int)(((c >> 16) & 0xFF) * 30 + ((c >> 8) & 0xFF) * 59 + (c & 0xFF) * 11) / 100; }

// 말풍선 모양 (둥근 상자 + 가리키는 꼬리)
static Com<ID2D1Geometry> CalloutGeometry(const Shape& s, D2D1_RECT_F b, float rad) {
    Com<ID2D1Geometry> out;
    Com<ID2D1RoundedRectangleGeometry> rr;
    if (FAILED(gfx::D2D()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(b, rad, rad), rr.Put()))) return out;
    D2D1_POINT_2F tip = s.pts[0];
    bool inside = tip.x >= b.left && tip.x <= b.right && tip.y >= b.top && tip.y <= b.bottom;
    if (inside) { out = Com<ID2D1Geometry>(rr.Detach()); return out; }
    D2D1_POINT_2F c{(b.left + b.right) / 2, (b.top + b.bottom) / 2};
    float dx = tip.x - c.x, dy = tip.y - c.y, len = std::sqrt(dx * dx + dy * dy);
    float ux = dx / len, uy = dy / len;
    float half = std::max(4.f, std::min(b.right - b.left, b.bottom - b.top) * 0.2f);
    Com<ID2D1PathGeometry> tri, uni;
    Com<ID2D1GeometrySink> sk;
    if (FAILED(gfx::D2D()->CreatePathGeometry(tri.Put())) || FAILED(tri->Open(sk.Put()))) { out = Com<ID2D1Geometry>(rr.Detach()); return out; }
    sk->BeginFigure({c.x - uy * half, c.y + ux * half}, D2D1_FIGURE_BEGIN_FILLED);
    sk->AddLine(tip);
    sk->AddLine({c.x + uy * half, c.y - ux * half});
    sk->EndFigure(D2D1_FIGURE_END_CLOSED);
    sk->Close();
    sk.Reset();
    if (FAILED(gfx::D2D()->CreatePathGeometry(uni.Put())) || FAILED(uni->Open(sk.Put()))) { out = Com<ID2D1Geometry>(rr.Detach()); return out; }
    if (FAILED(rr->CombineWithGeometry(tri.Get(), D2D1_COMBINE_MODE_UNION, nullptr, sk.Get())) || FAILED(sk->Close())) {
        out = Com<ID2D1Geometry>(rr.Detach());
        return out;
    }
    out = Com<ID2D1Geometry>(uni.Detach());
    return out;
}

// 스포트라이트: 고른 곳을 뺀 나머지를 어둡게
static void DrawSpots(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, int W, int H, const std::vector<const Shape*>& spots) {
    if (spots.empty() || W <= 0 || H <= 0) return;
    Com<ID2D1RectangleGeometry> full;
    if (FAILED(gfx::D2D()->CreateRectangleGeometry(D2D1::RectF(0, 0, (float)W, (float)H), full.Put()))) return;
    Com<ID2D1Geometry> cur(full.Detach());
    for (const Shape* s : spots) {
        if (s->pts.size() < 2) continue;
        D2D1_RECT_F r = Norm(s->pts[0], s->pts[1]);
        if (r.right - r.left < 1 || r.bottom - r.top < 1) continue;
        Com<ID2D1RoundedRectangleGeometry> hole;
        Com<ID2D1PathGeometry> next;
        Com<ID2D1GeometrySink> sk;
        if (FAILED(gfx::D2D()->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, 6, 6), hole.Put())) ||
            FAILED(gfx::D2D()->CreatePathGeometry(next.Put())) || FAILED(next->Open(sk.Put())))
            continue;
        if (FAILED(cur->CombineWithGeometry(hole.Get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sk.Get())) || FAILED(sk->Close())) continue;
        cur = Com<ID2D1Geometry>(next.Detach());
    }
    br->SetColor(gfx::Col(0x000000, 0.55f));
    rt->FillGeometry(cur.Get(), br);
}

// 돋보기에 넣을 조각: 원래 구역(효과 반영)을 배율만큼 키운 그림. cr: 실제로 자른 구역(그림 좌표)
static img::Image MagnifyPatch(const Doc& d, const Shape& s, D2D1_RECT_F* cr) {
    if (s.pts.size() < 2 || d.base.empty()) return {};
    RECT r = ToRect(MagnifySource(s));
    r.left = std::max<LONG>(0, r.left); r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(d.base.w, r.right); r.bottom = std::min<LONG>(d.base.h, r.bottom);
    if (r.right - r.left < 1 || r.bottom - r.top < 1) return {};
    img::Image p = img::Crop(d.base, r);
    for (auto& e : d.shapes) if (e.IsEffect()) ApplyEffect(p, e, -(float)r.left, -(float)r.top);
    int zw = std::clamp((int)std::lround(p.w * s.zoom), 1, 4096), zh = std::clamp((int)std::lround(p.h * s.zoom), 1, 4096);
    if (cr) *cr = D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom);
    return img::Scale(p, zw, zh, true);
}

// 돋보기 그리기: 원래 구역 테두리 · 잇는 선 · 둥근 렌즈 (patch가 없으면 테두리만)
static void DrawMagnifyShape(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, const Shape& s, ID2D1Bitmap* patch, D2D1_RECT_F cr) {
    if (s.pts.size() < 2) return;
    D2D1_RECT_F q = MagnifySource(s);
    float lw = std::max(2.f, s.width * 0.75f);
    auto round = RoundStroke();
    br->SetColor(gfx::Col(s.color));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(q, 3, 3), br, std::max(1.5f, lw * 0.7f), round.Get());
    if (s.pts.size() < 3) return;
    D2D1_POINT_2F c = s.pts[2];
    float R = MagnifyRadius(s);
    // 잇는 선 (원래 구역 가장자리 → 렌즈 가장자리)
    D2D1_POINT_2F sc{(q.left + q.right) / 2, (q.top + q.bottom) / 2};
    float dx = c.x - sc.x, dy = c.y - sc.y, len = std::sqrt(dx * dx + dy * dy);
    float half = (q.right - q.left) / 2;
    if (len > R + half * 1.42f + 4) {
        float ux = dx / len, uy = dy / len;
        float t = std::min(std::fabs(ux) > 1e-4f ? half / std::fabs(ux) : 1e9f, std::fabs(uy) > 1e-4f ? half / std::fabs(uy) : 1e9f);
        br->SetColor(gfx::Col(s.color, 0.85f));
        rt->DrawLine({sc.x + ux * t, sc.y + uy * t}, {c.x - ux * R, c.y - uy * R}, br, std::max(1.5f, lw * 0.6f), round.Get());
    }
    auto e = D2D1::Ellipse(c, R, R);
    D2D1_MATRIX_3X2_F m0;
    rt->GetTransform(&m0);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(0, std::max(2.f, R * 0.04f)) * m0);
    br->SetColor(gfx::Col(0x000000, 0.18f));
    rt->FillEllipse(e, br);
    rt->SetTransform(m0);
    br->SetColor(gfx::Col(0xFFFFFF));
    rt->FillEllipse(e, br);
    if (patch) {
        D2D1_SIZE_F bs = patch->GetSize();
        float dl = c.x - R + (cr.left - q.left) * s.zoom, dt = c.y - R + (cr.top - q.top) * s.zoom;
        float dw = (cr.right - cr.left) * s.zoom, dh = (cr.bottom - cr.top) * s.zoom;
        Com<ID2D1BitmapBrush> bb;
        if (bs.width > 0 && bs.height > 0 &&
            SUCCEEDED(rt->CreateBitmapBrush(patch, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                                               D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), bb.Put()))) {
            bb->SetTransform(D2D1::Matrix3x2F::Scale(dw / bs.width, dh / bs.height) * D2D1::Matrix3x2F::Translation(dl, dt));
            Com<ID2D1EllipseGeometry> eg;
            Com<ID2D1RectangleGeometry> rg;
            Com<ID2D1PathGeometry> both;
            Com<ID2D1GeometrySink> sk;
            if (SUCCEEDED(gfx::D2D()->CreateEllipseGeometry(e, eg.Put())) &&
                SUCCEEDED(gfx::D2D()->CreateRectangleGeometry(D2D1::RectF(dl, dt, dl + dw, dt + dh), rg.Put())) &&
                SUCCEEDED(gfx::D2D()->CreatePathGeometry(both.Put())) && SUCCEEDED(both->Open(sk.Put())) &&
                SUCCEEDED(eg->CombineWithGeometry(rg.Get(), D2D1_COMBINE_MODE_INTERSECT, nullptr, sk.Get())) && SUCCEEDED(sk->Close()))
                rt->FillGeometry(both.Get(), bb.Get());
        }
    }
    br->SetColor(gfx::Col(s.color));
    rt->DrawEllipse(e, br, lw);
}

static void Polyline(ID2D1RenderTarget* rt, ID2D1Brush* br, const std::vector<D2D1_POINT_2F>& pts, float w) {
    if (pts.size() == 1) {
        rt->FillEllipse(D2D1::Ellipse(pts[0], w / 2, w / 2), br);
        return;
    }
    Com<ID2D1PathGeometry> g;
    Com<ID2D1GeometrySink> sk;
    if (FAILED(gfx::D2D()->CreatePathGeometry(g.Put())) || FAILED(g->Open(sk.Put()))) return;
    sk->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_HOLLOW);
    // 가운데 점을 이어 부드럽게 (2차 곡선)
    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        D2D1_POINT_2F mid{(pts[i].x + pts[i + 1].x) / 2, (pts[i].y + pts[i + 1].y) / 2};
        sk->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pts[i], mid));
    }
    sk->AddLine(pts.back());
    sk->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sk->Close())) return;
    rt->DrawGeometry(g.Get(), br, w, RoundStroke().Get());
}

static void DrawLabel(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, const std::wstring& s, D2D1_POINT_2F center, float size, UINT32 bg, UINT32 fg) {
    auto f = TextFormat(size, true);
    if (!f) return;
    float w = gfx::MeasureText(f.Get(), s) + size * 0.9f, h = size * 1.6f;
    D2D1_RECT_F r = D2D1::RectF(center.x - w / 2, center.y - h / 2, center.x + w / 2, center.y + h / 2);
    br->SetColor(gfx::Col(bg, 0.92f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, h / 2, h / 2), br);
    br->SetColor(gfx::Col(fg));
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    rt->DrawText(s.c_str(), (UINT32)s.size(), f.Get(), r, br);
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

void DrawVector(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, const Shape& s) {
    if (s.pts.empty() || !br) return;
    br->SetColor(gfx::Col(s.color));
    auto round = RoundStroke();
    switch (s.kind) {
    case Tool::Rect: case Tool::Ellipse: {
        if (s.pts.size() < 2) return;
        D2D1_RECT_F r = Norm(s.pts[0], s.pts[1]);
        if (s.kind == Tool::Rect) {
            auto rr = D2D1::RoundedRect(r, 3, 3);
            if (s.fill) { br->SetColor(gfx::Col(s.color, 0.22f)); rt->FillRoundedRectangle(rr, br); br->SetColor(gfx::Col(s.color)); }
            rt->DrawRoundedRectangle(rr, br, s.width, round.Get());
        } else {
            auto e = D2D1::Ellipse({(r.left + r.right) / 2, (r.top + r.bottom) / 2}, (r.right - r.left) / 2, (r.bottom - r.top) / 2);
            if (s.fill) { br->SetColor(gfx::Col(s.color, 0.22f)); rt->FillEllipse(e, br); br->SetColor(gfx::Col(s.color)); }
            rt->DrawEllipse(e, br, s.width, round.Get());
        }
        break;
    }
    case Tool::Line:
        if (s.pts.size() >= 2) rt->DrawLine(s.pts[0], s.pts[1], br, s.width, round.Get());
        break;
    case Tool::Arrow: {
        if (s.pts.size() < 2) return;
        D2D1_POINT_2F a = s.pts[0], b = s.pts[1];
        float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        if (len < 1) return;
        float ux = dx / len, uy = dy / len;
        float head = std::min(len * 0.6f, std::max(14.f, s.width * 4.2f)), half = head * 0.55f;
        D2D1_POINT_2F base{b.x - ux * head, b.y - uy * head};
        rt->DrawLine(a, {b.x - ux * head * 0.6f, b.y - uy * head * 0.6f}, br, s.width, round.Get());
        Com<ID2D1PathGeometry> g;
        Com<ID2D1GeometrySink> sk;
        if (SUCCEEDED(gfx::D2D()->CreatePathGeometry(g.Put())) && SUCCEEDED(g->Open(sk.Put()))) {
            sk->BeginFigure(b, D2D1_FIGURE_BEGIN_FILLED);
            sk->AddLine({base.x - uy * half, base.y + ux * half});
            sk->AddLine({base.x + uy * half, base.y - ux * half});
            sk->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sk->Close())) {
                rt->FillGeometry(g.Get(), br);
                rt->DrawGeometry(g.Get(), br, std::max(1.f, s.width * 0.35f), round.Get());
            }
        }
        break;
    }
    case Tool::Pen:
        Polyline(rt, br, s.pts, s.width);
        break;
    case Tool::Marker:
        br->SetColor(gfx::Col(s.color, 0.38f));
        Polyline(rt, br, s.pts, s.width * 4.f);
        break;
    case Tool::Text: {
        auto f = TextFormat(s.fontSize, false);
        if (!f || s.text.empty()) return;
        Com<IDWriteTextLayout> lay;
        if (FAILED(gfx::DW()->CreateTextLayout(s.text.c_str(), (UINT32)s.text.size(), f.Get(), 4000.f, 4000.f, lay.Put()))) return;
        // 밝은 글자에는 어두운 그림자, 어두운 글자에는 흰 테두리 느낌으로 읽기 쉽게
        int lum = (int)(((s.color >> 16) & 0xFF) * 30 + ((s.color >> 8) & 0xFF) * 59 + (s.color & 0xFF) * 11) / 100;
        br->SetColor(lum > 150 ? gfx::Col(0x000000, 0.55f) : gfx::Col(0xFFFFFF, 0.85f));
        for (float o : {-1.f, 1.f}) {
            rt->DrawTextLayout({s.pts[0].x + o, s.pts[0].y}, lay.Get(), br);
            rt->DrawTextLayout({s.pts[0].x, s.pts[0].y + o}, lay.Get(), br);
        }
        br->SetColor(gfx::Col(s.color));
        rt->DrawTextLayout(s.pts[0], lay.Get(), br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        break;
    }
    case Tool::Number: {
        float r = NumberRadius(s);
        auto e = D2D1::Ellipse(s.pts[0], r, r);
        rt->FillEllipse(e, br);
        br->SetColor(gfx::Col(0xFFFFFF));
        rt->DrawEllipse(e, br, std::max(1.5f, r * 0.12f));
        auto f = TextFormat(r * 1.05f, true);
        if (f) {
            std::wstring t = std::to_wstring(s.number);
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rt->DrawText(t.c_str(), (UINT32)t.size(), f.Get(), D2D1::RectF(s.pts[0].x - r, s.pts[0].y - r - r * 0.06f, s.pts[0].x + r, s.pts[0].y + r), br);
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
        break;
    }
    case Tool::Ruler: {
        if (s.pts.size() < 2) return;
        D2D1_POINT_2F a = s.pts[0], b = s.pts[1];
        float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        float w = std::max(1.5f, s.width * 0.5f);
        rt->DrawLine(a, b, br, w, round.Get());
        if (len > 0.5f) {
            float ux = dx / len, uy = dy / len, t = 8.f;
            rt->DrawLine({a.x - uy * t, a.y + ux * t}, {a.x + uy * t, a.y - ux * t}, br, w, round.Get());
            rt->DrawLine({b.x - uy * t, b.y + ux * t}, {b.x + uy * t, b.y - ux * t}, br, w, round.Get());
        }
        wchar_t buf[64];
        float ang = std::atan2(-dy, dx) * 180.f / 3.14159265f;
        if (std::fabs(dx) < 0.5f || std::fabs(dy) < 0.5f) swprintf(buf, 64, L"%d px", (int)std::lround(len));
        else swprintf(buf, 64, L"%d px · %.1f°", (int)std::lround(len), ang);
        DrawLabel(rt, br, buf, {(a.x + b.x) / 2, (a.y + b.y) / 2 - 18}, 14.f, s.color, 0xFFFFFF);
        break;
    }
    case Tool::Callout: {
        if (s.pts.size() < 2) return;
        D2D1_RECT_F b = CalloutBox(s);
        float rad = std::min(s.fontSize * 0.55f, (b.bottom - b.top) / 2);
        auto g = CalloutGeometry(s, b, rad);
        if (!g) return;
        D2D1_MATRIX_3X2_F m0;
        rt->GetTransform(&m0);
        rt->SetTransform(D2D1::Matrix3x2F::Translation(0, std::max(1.5f, s.fontSize * 0.08f)) * m0);
        br->SetColor(gfx::Col(0x000000, 0.16f));
        rt->FillGeometry(g.Get(), br);
        rt->SetTransform(m0);
        br->SetColor(gfx::Col(s.fill ? s.color : 0xFFFFFF));
        rt->FillGeometry(g.Get(), br);
        br->SetColor(gfx::Col(s.color));
        rt->DrawGeometry(g.Get(), br, std::max(1.5f, s.width * 0.6f), round.Get());
        if (!s.text.empty()) {
            auto lay = Layout(s.text, s.fontSize, false);
            if (lay) {
                UINT32 tc = s.fill ? (Luma(s.color) > 150 ? 0x191F28 : 0xFFFFFF) : 0x191F28;
                br->SetColor(gfx::Col(tc));
                rt->DrawTextLayout(TextOrigin(s), lay.Get(), br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
        }
        break;
    }
    case Tool::Watermark: {
        if (s.text.empty()) return;
        auto lay = Layout(s.text, s.fontSize, true);
        if (!lay) return;
        br->SetColor(Luma(s.color) > 150 ? gfx::Col(0x000000, 0.32f) : gfx::Col(0xFFFFFF, 0.5f));
        for (float o : {-1.f, 1.f}) {
            rt->DrawTextLayout({s.pts[0].x + o, s.pts[0].y}, lay.Get(), br);
            rt->DrawTextLayout({s.pts[0].x, s.pts[0].y + o}, lay.Get(), br);
        }
        br->SetColor(gfx::Col(s.color, 0.62f));
        rt->DrawTextLayout(s.pts[0], lay.Get(), br);
        break;
    }
    case Tool::Magnify:
        // 그리는 중(렌즈 자리를 아직 안 정함)에는 원래 구역 테두리만
        DrawMagnifyShape(rt, br, s, nullptr, D2D1::RectF());
        break;
    default:
        break;
    }
}

void Painter::DrawEffect(ID2D1RenderTarget* rt, const Doc& doc, const Shape& s) {
    if (s.pts.size() < 2 || doc.base.empty()) return;
    RECT r = ToRect(Norm(s.pts[0], s.pts[1]));
    r.left = std::max<LONG>(0, r.left); r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(doc.base.w, r.right); r.bottom = std::min<LONG>(doc.base.h, r.bottom);
    if (r.right - r.left < 1 || r.bottom - r.top < 1) return;
    if (s.kind == Tool::Redact) {
        brush_->SetColor(gfx::Col(s.color));
        rt->FillRectangle(D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom), brush_.Get());
        return;
    }
    char key[96];
    snprintf(key, sizeof(key), "%d:%ld,%ld,%ld,%ld", (int)s.kind, r.left, r.top, r.right, r.bottom);
    auto it = cache_.find(key);
    if (it == cache_.end()) {
        img::Image patch = img::Crop(doc.base, r);
        Shape local = s;
        local.pts = {{0, 0}, {(float)patch.w, (float)patch.h}};
        ApplyEffect(patch, local);
        if (cache_.size() > 48) cache_.clear();
        it = cache_.emplace(key, img::ToD2D(rt, patch)).first;
    }
    if (it->second)
        rt->DrawBitmap(it->second.Get(), D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom), 1.f,
                       D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
}

void Painter::DrawMagnify(ID2D1RenderTarget* rt, const Doc& doc, const Shape& s) {
    if (s.pts.size() < 3) { DrawVector(rt, brush_.Get(), s); return; }
    RECT r = ToRect(MagnifySource(s));
    std::string key = "G:" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom) +
                      ":" + std::to_string((int)std::lround(s.zoom * 100)) + ":" + std::to_string(doc.base.w) + "x" + std::to_string(doc.base.h);
    // 원래 구역에 걸친 효과가 바뀌면 다시 만듦
    for (auto& e : doc.shapes) {
        if (!e.IsEffect() || e.pts.size() < 2) continue;
        RECT er = ToRect(Norm(e.pts[0], e.pts[1])), x;
        if (IntersectRect(&x, &er, &r))
            key += "|" + std::to_string((int)e.kind) + ":" + std::to_string(er.left) + "," + std::to_string(er.top) + "," + std::to_string(er.right) + "," +
                   std::to_string(er.bottom) + ":" + std::to_string(e.color);
    }
    auto it = cache_.find(key);
    D2D1_RECT_F cr = D2D1::RectF((float)std::max<LONG>(0, r.left), (float)std::max<LONG>(0, r.top), (float)std::min<LONG>(doc.base.w, r.right),
                                 (float)std::min<LONG>(doc.base.h, r.bottom));
    if (it == cache_.end()) {
        D2D1_RECT_F got{};
        img::Image p = MagnifyPatch(doc, s, &got);
        if (cache_.size() > 48) cache_.clear();
        it = cache_.emplace(key, p.empty() ? Com<ID2D1Bitmap>() : img::ToD2D(rt, p)).first;
    }
    DrawMagnifyShape(rt, brush_.Get(), s, it->second.Get(), cr);
}

void Painter::Draw(ID2D1RenderTarget* rt, const Doc& doc, const Shape* preview, int selected, float viewScale) {
    if (!rt) return;
    if (rt != rt_) { cache_.clear(); brush_.Reset(); rt_ = rt; }
    if (!brush_) rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), brush_.Put());
    if (!brush_) return;
    auto drawOne = [&](const Shape& s) {
        if (s.IsEffect()) DrawEffect(rt, doc, s);
        else if (s.kind == Tool::Magnify) DrawMagnify(rt, doc, s);
        else DrawVector(rt, brush_.Get(), s);
    };
    // 효과는 먼저(아래), 스포트라이트 어둡게, 선·글자는 그 위
    for (auto& s : doc.shapes) if (s.IsEffect()) drawOne(s);
    if (preview && preview->IsEffect()) drawOne(*preview);
    std::vector<const Shape*> spots;
    for (auto& s : doc.shapes) if (s.IsSpot()) spots.push_back(&s);
    if (preview && preview->IsSpot()) spots.push_back(preview);
    DrawSpots(rt, brush_.Get(), doc.base.w, doc.base.h, spots);
    for (auto& s : doc.shapes) if (!s.IsEffect() && !s.IsSpot()) drawOne(s);
    if (preview && !preview->IsEffect() && !preview->IsSpot()) drawOne(*preview);
    if (selected >= 0 && selected < (int)doc.shapes.size()) {
        D2D1_RECT_F b = doc.shapes[selected].Bounds();
        float pad = 4.f / viewScale;
        b.left -= pad; b.top -= pad; b.right += pad; b.bottom += pad;
        static Com<ID2D1StrokeStyle> dash;
        if (!dash) {
            float d[] = {3.f, 3.f};
            gfx::D2D()->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                                      D2D1_LINE_JOIN_MITER, 10.f, D2D1_DASH_STYLE_CUSTOM), d, 2, dash.Put());
        }
        brush_->SetColor(gfx::Col(0xFFFFFF));
        rt->DrawRectangle(b, brush_.Get(), 1.5f / viewScale);
        brush_->SetColor(gfx::Col(0x3182F6));
        rt->DrawRectangle(b, brush_.Get(), 1.5f / viewScale, dash.Get());
    }
}

img::Image Doc::Flatten(const RECT* crop) const {
    RECT r = crop ? *crop : RECT{0, 0, base.w, base.h};
    img::Image out = img::Crop(base, r);
    if (out.empty()) return out;
    float dx = -(float)r.left, dy = -(float)r.top;
    for (auto& s : shapes) if (s.IsEffect()) ApplyEffect(out, s, dx, dy);
    bool anyVector = false;
    for (auto& s : shapes) if (!s.IsEffect()) { anyVector = true; break; }
    if (!anyVector || !gfx::WIC() || !gfx::D2D()) return out;
    // 선·글자는 Direct2D로 그림 위에 그려 합침
    Com<IWICBitmap> wb;
    if (FAILED(gfx::WIC()->CreateBitmap(out.w, out.h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, wb.Put()))) return out;
    {
        WICRect lr{0, 0, out.w, out.h};
        Com<IWICBitmapLock> lock;
        if (FAILED(wb->Lock(&lr, WICBitmapLockWrite, lock.Put()))) return out;
        UINT stride = 0, size = 0;
        BYTE* p = nullptr;
        lock->GetStride(&stride);
        lock->GetDataPointer(&size, &p);
        for (int y = 0; y < out.h; ++y) {
            uint32_t* d = (uint32_t*)(p + (size_t)y * stride);
            const uint32_t* s = out.row(y);
            for (int x = 0; x < out.w; ++x) {
                uint32_t c = s[x];
                unsigned a = img::A(c);
                d[x] = a == 255 ? c : img::Bgra((uint8_t)(img::R(c) * a / 255), (uint8_t)(img::G(c) * a / 255), (uint8_t)(img::B(c) * a / 255), (uint8_t)a);
            }
        }
    }
    Com<ID2D1RenderTarget> rt;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    if (FAILED(gfx::D2D()->CreateWicBitmapRenderTarget(wb.Get(), props, rt.Put()))) return out;
    Com<ID2D1SolidColorBrush> br;
    rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), br.Put());
    rt->BeginDraw();
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(dx, dy));
    std::vector<const Shape*> spots;
    for (auto& s : shapes) if (s.IsSpot()) spots.push_back(&s);
    DrawSpots(rt.Get(), br.Get(), base.w, base.h, spots);
    for (auto& s : shapes) {
        if (s.IsEffect() || s.IsSpot()) continue;
        if (s.kind == Tool::Magnify && s.pts.size() >= 3) {
            D2D1_RECT_F cr{};
            img::Image p = MagnifyPatch(*this, s, &cr);
            Com<ID2D1Bitmap> bmp = p.empty() ? Com<ID2D1Bitmap>() : img::ToD2D(rt.Get(), p);
            DrawMagnifyShape(rt.Get(), br.Get(), s, bmp.Get(), cr);
        } else {
            DrawVector(rt.Get(), br.Get(), s);
        }
    }
    if (FAILED(rt->EndDraw())) return out;
    rt.Reset();
    WICRect lr{0, 0, out.w, out.h};
    Com<IWICBitmapLock> lock;
    if (SUCCEEDED(wb->Lock(&lr, WICBitmapLockRead, lock.Put()))) {
        UINT stride = 0, size = 0;
        BYTE* p = nullptr;
        lock->GetStride(&stride);
        lock->GetDataPointer(&size, &p);
        for (int y = 0; y < out.h; ++y) {
            const uint32_t* s = (const uint32_t*)(p + (size_t)y * stride);
            uint32_t* d = out.row(y);
            for (int x = 0; x < out.w; ++x) {
                uint32_t c = s[x];
                unsigned a = img::A(c);
                d[x] = (a == 255 || a == 0) ? c : img::Bgra((uint8_t)std::min(255u, img::R(c) * 255 / a), (uint8_t)std::min(255u, img::G(c) * 255 / a),
                                                            (uint8_t)std::min(255u, img::B(c) * 255 / a), (uint8_t)a);
            }
        }
    }
    return out;
}

bool DrawToolIcon(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, Tool t, D2D1_RECT_F r, UINT32 col, float u) {
    float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, s = 8 * u, w = 1.7f * u;
    br->SetColor(gfx::Col(col));
    auto line = [&](float x1, float y1, float x2, float y2) { rt->DrawLine({x1, y1}, {x2, y2}, br, w, RoundStroke().Get()); };
    switch (t) {
    case Tool::Select: {
        Com<ID2D1PathGeometry> g;
        Com<ID2D1GeometrySink> sk;
        if (SUCCEEDED(gfx::D2D()->CreatePathGeometry(g.Put())) && SUCCEEDED(g->Open(sk.Put()))) {
            sk->BeginFigure({cx - s * 0.6f, cy - s}, D2D1_FIGURE_BEGIN_FILLED);
            sk->AddLine({cx - s * 0.6f, cy + s * 0.7f});
            sk->AddLine({cx - s * 0.15f, cy + s * 0.25f});
            sk->AddLine({cx + s * 0.25f, cy + s});
            sk->AddLine({cx + s * 0.5f, cy + s * 0.85f});
            sk->AddLine({cx + s * 0.1f, cy + s * 0.1f});
            sk->AddLine({cx + s * 0.75f, cy + s * 0.1f});
            sk->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sk->Close())) rt->DrawGeometry(g.Get(), br, w * 0.9f, RoundStroke().Get());
        }
        return true;
    }
    case Tool::Crop:
        line(cx - s * 0.55f, cy - s, cx - s * 0.55f, cy + s * 0.55f);
        line(cx - s * 0.55f, cy + s * 0.55f, cx + s, cy + s * 0.55f);
        line(cx - s, cy - s * 0.55f, cx + s * 0.55f, cy - s * 0.55f);
        line(cx + s * 0.55f, cy - s * 0.55f, cx + s * 0.55f, cy + s);
        return true;
    case Tool::Rect: rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s, cy - s * 0.75f, cx + s, cy + s * 0.75f), 2 * u, 2 * u), br, w); return true;
    case Tool::Ellipse: rt->DrawEllipse(D2D1::Ellipse({cx, cy}, s, s * 0.78f), br, w); return true;
    case Tool::Line: line(cx - s, cy + s, cx + s, cy - s); return true;
    case Tool::Arrow:
        line(cx - s, cy + s, cx + s, cy - s);
        line(cx + s, cy - s, cx + s - 6 * u, cy - s);
        line(cx + s, cy - s, cx + s, cy - s + 6 * u);
        return true;
    case Tool::Text: {
        auto f = TextFormat(16 * u, true);
        if (!f) return true;
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rt->DrawText(L"가", 1, f.Get(), r, br);
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return true;
    }
    case Tool::Number: {
        rt->FillEllipse(D2D1::Ellipse({cx, cy}, s + 1, s + 1), br);
        auto f = TextFormat(11 * u, true);
        if (!f) return true;
        br->SetColor(gfx::Col(gfx::IsDark() ? 0x191F28 : 0xFFFFFF));
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rt->DrawText(L"1", 1, f.Get(), r, br);
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return true;
    }
    case Tool::Mosaic:
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                br->SetColor(gfx::Col(col, (i + j) % 2 ? 0.35f : 0.9f));
                rt->FillRectangle(D2D1::RectF(cx - s + i * s * 0.67f, cy - s + j * s * 0.67f, cx - s + (i + 1) * s * 0.67f - 1, cy - s + (j + 1) * s * 0.67f - 1), br);
            }
        return true;
    case Tool::Blur:
        br->SetColor(gfx::Col(col, 0.25f));
        rt->FillEllipse(D2D1::Ellipse({cx, cy}, s, s), br);
        br->SetColor(gfx::Col(col, 0.45f));
        rt->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.62f, s * 0.62f), br);
        br->SetColor(gfx::Col(col, 0.9f));
        rt->FillEllipse(D2D1::Ellipse({cx, cy}, s * 0.3f, s * 0.3f), br);
        return true;
    case Tool::Redact:
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s, cy - s * 0.45f, cx + s, cy + s * 0.45f), 2 * u, 2 * u), br);
        return true;
    case Tool::Callout: {
        Com<ID2D1PathGeometry> g;
        Com<ID2D1GeometrySink> sk;
        if (SUCCEEDED(gfx::D2D()->CreatePathGeometry(g.Put())) && SUCCEEDED(g->Open(sk.Put()))) {
            float l = cx - s, t = cy - s * 0.8f, r2 = cx + s, b = cy + s * 0.35f, rr = 3 * u;
            sk->BeginFigure({l + rr, t}, D2D1_FIGURE_BEGIN_HOLLOW);
            sk->AddLine({r2 - rr, t});
            sk->AddArc(D2D1::ArcSegment({r2, t + rr}, {rr, rr}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sk->AddLine({r2, b - rr});
            sk->AddArc(D2D1::ArcSegment({r2 - rr, b}, {rr, rr}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sk->AddLine({cx - s * 0.1f, b});
            sk->AddLine({cx - s * 0.55f, cy + s});
            sk->AddLine({cx - s * 0.45f, b});
            sk->AddLine({l + rr, b});
            sk->AddArc(D2D1::ArcSegment({l, b - rr}, {rr, rr}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sk->AddLine({l, t + rr});
            sk->AddArc(D2D1::ArcSegment({l + rr, t}, {rr, rr}, 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sk->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sk->Close())) rt->DrawGeometry(g.Get(), br, w, RoundStroke().Get());
        }
        line(cx - s * 0.5f, cy - s * 0.28f, cx + s * 0.5f, cy - s * 0.28f);
        return true;
    }
    case Tool::Magnify:
        rt->DrawEllipse(D2D1::Ellipse({cx - s * 0.18f, cy - s * 0.18f}, s * 0.62f, s * 0.62f), br, w);
        line(cx + s * 0.28f, cy + s * 0.28f, cx + s * 0.9f, cy + s * 0.9f);
        line(cx - s * 0.18f, cy - s * 0.48f, cx - s * 0.18f, cy + s * 0.12f);
        line(cx - s * 0.48f, cy - s * 0.18f, cx + s * 0.12f, cy - s * 0.18f);
        return true;
    case Tool::Spotlight:
        br->SetColor(gfx::Col(col, 0.28f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s, cy - s * 0.8f, cx + s, cy + s * 0.8f), 2 * u, 2 * u), br);
        br->SetColor(gfx::Col(gfx::IsDark() ? 0x2C2C35 : 0xFFFFFF));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s * 0.45f, cy - s * 0.35f, cx + s * 0.45f, cy + s * 0.35f), 1.5f * u, 1.5f * u), br);
        br->SetColor(gfx::Col(col));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s * 0.45f, cy - s * 0.35f, cx + s * 0.45f, cy + s * 0.35f), 1.5f * u, 1.5f * u), br, w * 0.8f);
        return true;
    default:
        return false;
    }
}

int HitTest(const Doc& doc, D2D1_POINT_2F p, float tol) {
    for (int i = (int)doc.shapes.size() - 1; i >= 0; --i) {
        const Shape& s = doc.shapes[i];
        D2D1_RECT_F b = s.Bounds();
        if (p.x < b.left - tol || p.x > b.right + tol || p.y < b.top - tol || p.y > b.bottom + tol) continue;
        // 선 종류는 선 가까이 눌러야 고름
        if ((s.kind == Tool::Line || s.kind == Tool::Arrow || s.kind == Tool::Ruler) && s.pts.size() >= 2) {
            D2D1_POINT_2F a = s.pts[0], c = s.pts[1];
            float dx = c.x - a.x, dy = c.y - a.y, l2 = dx * dx + dy * dy;
            float t = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.f, 1.f) : 0.f;
            float qx = a.x + t * dx - p.x, qy = a.y + t * dy - p.y;
            if (std::sqrt(qx * qx + qy * qy) > tol + s.width) continue;
        } else if (s.kind == Tool::Pen || s.kind == Tool::Marker) {
            bool close = false;
            float lim = tol + (s.kind == Tool::Marker ? s.width * 2 : s.width);
            for (auto& q : s.pts) if (std::fabs(q.x - p.x) <= lim && std::fabs(q.y - p.y) <= lim) { close = true; break; }
            if (!close) continue;
        } else if (s.kind == Tool::Magnify && s.pts.size() >= 2) {
            D2D1_RECT_F q = MagnifySource(s);
            bool inSrc = p.x >= q.left - tol && p.x <= q.right + tol && p.y >= q.top - tol && p.y <= q.bottom + tol;
            bool inLens = false;
            if (s.pts.size() >= 3) {
                float dx = p.x - s.pts[2].x, dy = p.y - s.pts[2].y, R = MagnifyRadius(s) + tol;
                inLens = dx * dx + dy * dy <= R * R;
            }
            if (!inSrc && !inLens) continue;
        } else if (s.kind == Tool::Callout && s.pts.size() >= 2) {
            D2D1_RECT_F b = CalloutBox(s);
            bool inBox = p.x >= b.left - tol && p.x <= b.right + tol && p.y >= b.top - tol && p.y <= b.bottom + tol;
            if (!inBox) {
                // 꼬리 근처
                D2D1_POINT_2F a{(b.left + b.right) / 2, (b.top + b.bottom) / 2}, c = s.pts[0];
                float dx = c.x - a.x, dy = c.y - a.y, l2 = dx * dx + dy * dy;
                float t = l2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.f, 1.f) : 0.f;
                float qx = a.x + t * dx - p.x, qy = a.y + t * dy - p.y;
                if (std::sqrt(qx * qx + qy * qy) > tol + 6) continue;
            }
        } else if (s.kind == Tool::Spotlight && s.pts.size() >= 2) {
            // 스포트라이트는 테두리 근처만 (안쪽 도형을 고를 수 있게)
            D2D1_RECT_F r = Norm(s.pts[0], s.pts[1]);
            float lim = tol + 4;
            bool inner = p.x > r.left + lim && p.x < r.right - lim && p.y > r.top + lim && p.y < r.bottom - lim;
            if (inner) continue;
        } else if ((s.kind == Tool::Rect || s.kind == Tool::Ellipse) && !s.fill && s.pts.size() >= 2) {
            // 빈 네모는 테두리 근처만
            D2D1_RECT_F r = Norm(s.pts[0], s.pts[1]);
            float lim = tol + s.width;
            bool inner = p.x > r.left + lim && p.x < r.right - lim && p.y > r.top + lim && p.y < r.bottom - lim;
            if (inner) continue;
        }
        return i;
    }
    return -1;
}

void Interaction::Constrain(D2D1_POINT_2F a, D2D1_POINT_2F& b) const {
    float dx = b.x - a.x, dy = b.y - a.y;
    if (tool == Tool::Rect || tool == Tool::Ellipse || tool == Tool::Mosaic || tool == Tool::Blur || tool == Tool::Redact || tool == Tool::Magnify ||
        tool == Tool::Spotlight) {
        float s = std::max(std::fabs(dx), std::fabs(dy));
        b = {a.x + (dx < 0 ? -s : s), a.y + (dy < 0 ? -s : s)};
    } else {
        // 선은 45도 단위로
        float ang = std::atan2(dy, dx), len = std::sqrt(dx * dx + dy * dy);
        float step = 3.14159265f / 4;
        ang = std::round(ang / step) * step;
        b = {a.x + std::cos(ang) * len, a.y + std::sin(ang) * len};
    }
}

bool Interaction::EditText(int index) {
    if (!doc || !askText || index < 0 || index >= (int)doc->shapes.size()) return false;
    const Shape old = doc->shapes[index];
    if (!old.HasText()) return false;
    askText(TextOrigin(old), old.fontSize, old.color, old.text, [this, index, old](const std::wstring& t) {
        if (!doc || index >= (int)doc->shapes.size()) return;
        Shape& cur = doc->shapes[index];
        if (cur.kind != old.kind || cur.text != old.text) return;   // 그사이 다른 도형으로 바뀜
        if (t == old.text) return;
        doc->Push();
        if (t.empty()) {
            doc->shapes.erase(doc->shapes.begin() + index);
            if (selected == index) selected = -1;
        } else {
            doc->shapes[index].text = t;
        }
        if (changed) changed();
    });
    return true;
}

bool Interaction::Down(D2D1_POINT_2F p, bool shift) {
    (void)shift;
    if (!doc) return false;
    last_ = p;
    part_ = 0;
    if (tool == Tool::Select || tool == Tool::None) {
        selected = HitTest(*doc, p, 4);
        if (selected >= 0) {
            const Shape& s = doc->shapes[selected];
            if (s.kind == Tool::Magnify && s.pts.size() >= 3) {
                float dx = p.x - s.pts[2].x, dy = p.y - s.pts[2].y, R = MagnifyRadius(s) + 4;
                part_ = dx * dx + dy * dy <= R * R ? 2 : 1;
            } else if (s.kind == Tool::Callout && !s.pts.empty()) {
                float dx = p.x - s.pts[0].x, dy = p.y - s.pts[0].y;
                if (dx * dx + dy * dy <= 12 * 12) part_ = 3;
            }
            doc->Push();
            dragging_ = true;
        }
        if (changed) changed();
        return selected >= 0;
    }
    if (tool == Tool::Eraser) {
        int i = HitTest(*doc, p, 6);
        if (i >= 0) {
            doc->Push();
            doc->shapes.erase(doc->shapes.begin() + i);
            selected = -1;
            if (changed) changed();
        }
        return true;
    }
    if (tool == Tool::Text || tool == Tool::Callout) {
        // 이미 있는 글(글자·말풍선·워터마크)을 누르면 고쳐 씀
        int hit = HitTest(*doc, p, 2);
        if (hit >= 0 && doc->shapes[hit].HasText()) { EditText(hit); return true; }
    }
    if (tool == Tool::Text) {
        if (askText) {
            UINT32 c = color;
            float fs = fontSize;
            askText(p, fs, c, L"", [this, p, c, fs](const std::wstring& t) {
                if (!doc || t.empty()) return;
                Shape s;
                s.kind = Tool::Text;
                s.pts = {p};
                s.color = c;
                s.fontSize = fs;
                s.text = t;
                doc->Push();
                doc->shapes.push_back(s);
                if (changed) changed();
            });
        }
        return true;
    }
    if (tool == Tool::Number) {
        Shape s;
        s.kind = Tool::Number;
        s.pts = {p};
        s.color = color;
        s.fontSize = fontSize;
        doc->Push();
        s.number = doc->nextNumber++;
        doc->shapes.push_back(s);
        if (changed) changed();
        return true;
    }
    if (tool == Tool::Watermark) return false;   // 워터마크는 단추로 넣음
    if (!Draws()) return false;
    if (pending_) return true;                    // 말풍선 글을 쓰는 중
    cur_ = Shape{};
    cur_.kind = tool;
    cur_.color = tool == Tool::Redact ? 0x191F28 : color;
    cur_.width = width;
    cur_.fontSize = fontSize;
    cur_.fill = fill && (tool == Tool::Rect || tool == Tool::Ellipse || tool == Tool::Callout);
    cur_.pts = {p, p};
    if (tool == Tool::Pen || tool == Tool::Marker) cur_.pts = {p};
    drawing_ = true;
    return true;
}

bool Interaction::Move(D2D1_POINT_2F p, bool shift) {
    if (dragging_ && doc && selected >= 0 && selected < (int)doc->shapes.size()) {
        Shape& s = doc->shapes[selected];
        float dx = p.x - last_.x, dy = p.y - last_.y;
        if (part_ == 2 && s.pts.size() >= 3) { s.pts[2].x += dx; s.pts[2].y += dy; }
        else if (part_ == 1 && s.pts.size() >= 2) { for (int k = 0; k < 2; ++k) { s.pts[k].x += dx; s.pts[k].y += dy; } }
        else if (part_ == 3 && !s.pts.empty()) { s.pts[0].x += dx; s.pts[0].y += dy; }
        else s.Offset(dx, dy);
        last_ = p;
        if (changed) changed();
        return true;
    }
    if (!drawing_) return false;
    if (cur_.kind == Tool::Pen || cur_.kind == Tool::Marker) {
        D2D1_POINT_2F q = cur_.pts.back();
        if (std::fabs(q.x - p.x) + std::fabs(q.y - p.y) >= 1.5f) cur_.pts.push_back(p);
        if (shift && cur_.pts.size() >= 2) {
            // Shift: 곧은 선
            D2D1_POINT_2F a = cur_.pts.front();
            Constrain(a, p);
            cur_.pts = {a, p};
        }
    } else {
        D2D1_POINT_2F b = p;
        // 돋보기는 늘 정사각형 (둥근 렌즈에 그대로 담기게)
        if ((shift && cur_.kind != Tool::Callout) || cur_.kind == Tool::Magnify) Constrain(cur_.pts[0], b);
        cur_.pts[1] = b;
    }
    if (changed) changed();
    return true;
}

bool Interaction::Up(D2D1_POINT_2F p, bool shift) {
    if (dragging_) {
        dragging_ = false;
        part_ = 0;
        if (changed) changed();
        return true;
    }
    if (!drawing_) return false;
    Move(p, shift);
    drawing_ = false;
    if (cur_.kind == Tool::Callout) {
        // 누른 곳 = 가리킬 곳, 놓은 곳 = 말풍선 자리. 그냥 누르면 오른쪽 위에 둠
        D2D1_POINT_2F tip = cur_.pts[0], at = cur_.pts[1];
        float dx = at.x - tip.x, dy = at.y - tip.y;
        if (std::fabs(dx) + std::fabs(dy) < 8) { at = {tip.x + cur_.fontSize * 1.2f, tip.y - cur_.fontSize * 3.4f}; dx = 1; dy = -1; }
        cur_.pts[1] = at;
        if (!askText || !doc) { if (changed) changed(); return true; }
        pending_ = true;
        Shape base = cur_;
        askText(TextOrigin(base), base.fontSize, base.color, L"", [this, base, dx, dy](const std::wstring& t) {
            pending_ = false;
            if (doc && !t.empty()) {
                Shape s = base;
                s.text = t;
                // 끈 쪽으로 상자가 놓이게 (왼쪽·위로 끌었으면 상자를 그쪽으로)
                D2D1_RECT_F b = CalloutBox(s);
                if (dx < 0) s.pts[1].x -= b.right - b.left;
                if (dy < 0) s.pts[1].y -= b.bottom - b.top;
                doc->Push();
                doc->shapes.push_back(s);
            }
            if (changed) changed();
        });
        if (changed) changed();
        return true;
    }
    bool keep = true;
    if (cur_.kind != Tool::Pen && cur_.kind != Tool::Marker) {
        float dx = cur_.pts[1].x - cur_.pts[0].x, dy = cur_.pts[1].y - cur_.pts[0].y;
        bool rectLike = cur_.kind == Tool::Rect || cur_.kind == Tool::Ellipse || cur_.IsEffect() || cur_.kind == Tool::Spotlight;
        if (cur_.kind == Tool::Magnify) keep = std::fabs(dx) >= 4 && std::fabs(dy) >= 4;
        else keep = rectLike ? (std::fabs(dx) >= 3 && std::fabs(dy) >= 3) : (std::fabs(dx) + std::fabs(dy) >= 4);
    }
    if (keep && doc) {
        if (cur_.kind == Tool::Magnify) PlaceLens(cur_, doc->base.w, doc->base.h);
        doc->Push();
        doc->shapes.push_back(cur_);
    }
    if (changed) changed();
    return true;
}

bool Interaction::DeleteSelected() {
    if (!doc || selected < 0 || selected >= (int)doc->shapes.size()) return false;
    doc->Push();
    doc->shapes.erase(doc->shapes.begin() + selected);
    selected = -1;
    if (changed) changed();
    return true;
}

// ── 다시 열어도 고칠 수 있게 ──
std::string PixelKey(const img::Image& im) {
    if (im.empty()) return "";
    return img::Sha256Hex(im.px.data(), im.px.size() * sizeof(uint32_t)) + ":" + std::to_string(im.w) + "x" + std::to_string(im.h);
}

static long Fx(float v) { return std::lround(v * 100.f); }
static std::string Esc(const std::wstring& t) {
    std::string u = util::ToUtf8(t), o;
    for (char c : u) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\t') o += "\\t";
        else if (c == '\r') continue;
        else o += c;
    }
    return o;
}
static std::wstring Unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            o += n == 'n' ? '\n' : n == 't' ? '\t' : n;
        } else o += s[i];
    }
    return util::FromUtf8(o);
}

std::string Serialize(const Doc& d, const std::string& key) {
    std::string o = "FXL1\n";
    o += "p " + key + "\n";
    o += "n " + std::to_string(d.nextNumber) + "\n";
    char buf[96];
    for (auto& s : d.shapes) {
        snprintf(buf, sizeof(buf), "s %d %u %ld %d %ld %d %ld %u", (int)s.kind, (unsigned)s.color, Fx(s.width), s.fill ? 1 : 0, Fx(s.fontSize), s.number,
                 Fx(s.zoom), (unsigned)s.pts.size());
        o += buf;
        for (auto& q : s.pts) o += " " + std::to_string(Fx(q.x)) + " " + std::to_string(Fx(q.y));
        o += "\t" + Esc(s.text) + "\n";
    }
    return o;
}

bool Deserialize(const std::string& data, Doc& d, std::string& key) {
    if (data.compare(0, 5, "FXL1\n") != 0) return false;
    std::vector<Shape> shapes;
    int next = 1;
    size_t pos = 5;
    while (pos < data.size()) {
        size_t e = data.find('\n', pos);
        if (e == std::string::npos) e = data.size();
        std::string line = data.substr(pos, e - pos);
        pos = e + 1;
        if (line.size() < 2) continue;
        if (line[0] == 'p') { key = line.substr(2); continue; }
        if (line[0] == 'n') { next = std::max(1, atoi(line.c_str() + 2)); continue; }
        if (line[0] != 's') continue;
        size_t tab = line.find('\t');
        std::string nums = line.substr(2, tab == std::string::npos ? std::string::npos : tab - 2);
        const char* c = nums.c_str();
        char* end = nullptr;
        auto num = [&](long long& out) {
            out = strtoll(c, &end, 10);
            if (end == c) return false;
            c = end;
            return true;
        };
        long long kind, color, width, fill, font, number, zoom, n;
        if (!num(kind) || !num(color) || !num(width) || !num(fill) || !num(font) || !num(number) || !num(zoom) || !num(n)) return false;
        if (kind <= 0 || kind >= kToolCount || n < 0 || n > 200000) return false;
        Shape s;
        s.kind = (Tool)kind;
        s.color = (UINT32)color & 0xFFFFFF;
        s.width = std::clamp(width / 100.f, 0.5f, 200.f);
        s.fill = fill != 0;
        s.fontSize = std::clamp(font / 100.f, 4.f, 400.f);
        s.number = (int)number;
        s.zoom = std::clamp(zoom / 100.f, 1.f, 8.f);
        for (long long k = 0; k < n; ++k) {
            long long x, y;
            if (!num(x) || !num(y)) return false;
            s.pts.push_back({x / 100.f, y / 100.f});
        }
        if (s.pts.empty()) continue;
        if (tab != std::string::npos) s.text = Unesc(line.substr(tab + 1));
        shapes.push_back(std::move(s));
    }
    d.shapes = std::move(shapes);
    d.nextNumber = next;
    return true;
}

bool SaveLayers(const std::wstring& path, const Doc& d, const img::Image& flat) {
    if (path.empty()) return false;
    if (d.shapes.empty() || d.base.empty()) { store::DropLayers(path); return true; }
    // 파일을 다시 읽었을 때 같은 점인지 알아보는 열쇠 (PNG는 그대로, 그 밖은 저장된 파일에서)
    std::string key;
    if (img::FormatFromName(util::Extension(path)) == img::Format::Png) key = PixelKey(flat);
    else {
        img::Image back;
        if (img::Load(path, back)) key = PixelKey(back);
    }
    if (key.empty()) return false;
    return store::SaveLayerFile(path, d.base, Serialize(d, key));
}

bool LoadLayers(const std::wstring& path, Doc& d) {
    if (path.empty() || d.base.empty()) return false;
    img::Image base;
    std::string data, key;
    if (!store::LoadLayerFile(path, base, data)) return false;
    Doc tmp;
    if (!Deserialize(data, tmp, key) || tmp.shapes.empty()) return false;
    if (key != PixelKey(d.base)) return false;   // 파일을 밖에서 고침 → 기록은 쓰지 않음
    d.base = std::move(base);
    d.shapes = std::move(tmp.shapes);
    d.nextNumber = tmp.nextNumber;
    d.ClearHistory();
    d.SetClean();
    return true;
}

} // namespace annot
