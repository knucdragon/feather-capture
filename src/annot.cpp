#include "annot.h"
#include "util.h"
#include <cmath>

namespace annot {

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

void Painter::Draw(ID2D1RenderTarget* rt, const Doc& doc, const Shape* preview, int selected, float viewScale) {
    if (!rt) return;
    if (rt != rt_) { cache_.clear(); brush_.Reset(); rt_ = rt; }
    if (!brush_) rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), brush_.Put());
    if (!brush_) return;
    auto drawOne = [&](const Shape& s) {
        if (s.IsEffect()) DrawEffect(rt, doc, s);
        else DrawVector(rt, brush_.Get(), s);
    };
    // 효과는 먼저(아래), 선·글자는 그 위
    for (auto& s : doc.shapes) if (s.IsEffect()) drawOne(s);
    if (preview && preview->IsEffect()) drawOne(*preview);
    for (auto& s : doc.shapes) if (!s.IsEffect()) drawOne(s);
    if (preview && !preview->IsEffect()) drawOne(*preview);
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
    for (auto& s : shapes) if (!s.IsEffect()) DrawVector(rt.Get(), br.Get(), s);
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
    if (tool == Tool::Rect || tool == Tool::Ellipse || tool == Tool::Mosaic || tool == Tool::Blur || tool == Tool::Redact) {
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

bool Interaction::Down(D2D1_POINT_2F p, bool shift) {
    (void)shift;
    if (!doc) return false;
    last_ = p;
    if (tool == Tool::Select || tool == Tool::None) {
        selected = HitTest(*doc, p, 4);
        if (selected >= 0) { doc->Push(); dragging_ = true; }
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
    if (tool == Tool::Text) {
        // 이미 있는 글자를 누르면 고쳐 씀
        int hit = HitTest(*doc, p, 2);
        if (hit >= 0 && doc->shapes[hit].kind == Tool::Text) {
            Shape old = doc->shapes[hit];
            if (askText)
                askText(old.pts[0], old.fontSize, old.color, [this, hit, old](const std::wstring& t) {
                    if (!doc || hit >= (int)doc->shapes.size()) return;
                    doc->Push();
                    if (t.empty()) doc->shapes.erase(doc->shapes.begin() + hit);
                    else doc->shapes[hit].text = t;
                    if (changed) changed();
                });
            return true;
        }
        if (askText) {
            UINT32 c = color;
            float fs = fontSize;
            askText(p, fs, c, [this, p, c, fs](const std::wstring& t) {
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
    if (!Draws()) return false;
    cur_ = Shape{};
    cur_.kind = tool;
    cur_.color = tool == Tool::Redact ? 0x191F28 : color;
    cur_.width = width;
    cur_.fontSize = fontSize;
    cur_.fill = fill && (tool == Tool::Rect || tool == Tool::Ellipse);
    cur_.pts = {p, p};
    if (tool == Tool::Pen || tool == Tool::Marker) cur_.pts = {p};
    drawing_ = true;
    return true;
}

bool Interaction::Move(D2D1_POINT_2F p, bool shift) {
    if (dragging_ && doc && selected >= 0 && selected < (int)doc->shapes.size()) {
        doc->shapes[selected].Offset(p.x - last_.x, p.y - last_.y);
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
        if (shift) Constrain(cur_.pts[0], b);
        cur_.pts[1] = b;
    }
    if (changed) changed();
    return true;
}

bool Interaction::Up(D2D1_POINT_2F p, bool shift) {
    if (dragging_) {
        dragging_ = false;
        if (changed) changed();
        return true;
    }
    if (!drawing_) return false;
    Move(p, shift);
    drawing_ = false;
    bool keep = true;
    if (cur_.kind != Tool::Pen && cur_.kind != Tool::Marker) {
        float dx = cur_.pts[1].x - cur_.pts[0].x, dy = cur_.pts[1].y - cur_.pts[0].y;
        bool rectLike = cur_.kind == Tool::Rect || cur_.kind == Tool::Ellipse || cur_.IsEffect();
        keep = rectLike ? (std::fabs(dx) >= 3 && std::fabs(dy) >= 3) : (std::fabs(dx) + std::fabs(dy) >= 4);
    }
    if (keep && doc) {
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

} // namespace annot
