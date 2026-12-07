#include "image.h"
#include "gfx.h"
#include "util.h"
#include <bcrypt.h>
#include <cmath>
#include <cstring>

namespace img {

RECT VirtualScreen() {
    RECT r;
    r.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    r.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    r.right = r.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    r.bottom = r.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return r;
}

static HBITMAP MakeDib(HDC dc, int w, int h, void** bits) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // 위에서 아래로
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(dc, &bi, DIB_RGB_COLORS, bits, nullptr, 0);
}

Image GrabScreen(const RECT& r, bool withCursor) {
    Image out;
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return out;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* bits = nullptr;
    HBITMAP bmp = MakeDib(screen, w, h, &bits);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return out;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
    if (withCursor) {
        CURSORINFO ci{sizeof(ci)};
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) {
            ICONINFO ii{};
            if (GetIconInfo(ci.hCursor, &ii)) {
                int cx = ci.ptScreenPos.x - (int)ii.xHotspot - r.left;
                int cy = ci.ptScreenPos.y - (int)ii.yHotspot - r.top;
                DrawIconEx(mem, cx, cy, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                if (ii.hbmMask) DeleteObject(ii.hbmMask);
                if (ii.hbmColor) DeleteObject(ii.hbmColor);
            }
        }
    }
    GdiFlush();
    out.w = w; out.h = h;
    out.px.resize((size_t)w * h);
    const uint32_t* src = (const uint32_t*)bits;
    for (size_t i = 0, n = out.px.size(); i < n; ++i) out.px[i] = src[i] | 0xFF000000u;
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}

Image Crop(const Image& src, RECT r) {
    Image out;
    r.left = std::max<LONG>(0, r.left);
    r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(src.w, r.right);
    r.bottom = std::min<LONG>(src.h, r.bottom);
    if (r.right <= r.left || r.bottom <= r.top) return out;
    out.w = r.right - r.left;
    out.h = r.bottom - r.top;
    out.px.resize((size_t)out.w * out.h);
    for (int y = 0; y < out.h; ++y)
        memcpy(out.row(y), src.row(r.top + y) + r.left, (size_t)out.w * 4);
    return out;
}

static Com<IWICBitmap> WrapWic(const Image& im) {
    Com<IWICBitmap> b;
    if (!gfx::WIC() || im.empty()) return b;
    gfx::WIC()->CreateBitmapFromMemory(im.w, im.h, GUID_WICPixelFormat32bppBGRA, im.w * 4, (UINT)(im.px.size() * 4),
                                      (BYTE*)im.px.data(), b.Put());
    return b;
}

static bool FromSource(IWICBitmapSource* src, Image& out) {
    if (!src || !gfx::WIC()) return false;
    Com<IWICFormatConverter> conv;
    if (FAILED(gfx::WIC()->CreateFormatConverter(conv.Put()))) return false;
    if (FAILED(conv->Initialize(src, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    UINT w = 0, h = 0;
    conv->GetSize(&w, &h);
    if (!w || !h || (uint64_t)w * h > 400ull * 1000 * 1000) return false;
    out.w = (int)w; out.h = (int)h;
    out.px.assign((size_t)w * h, 0);
    return SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)(out.px.size() * 4), (BYTE*)out.px.data()));
}

Image Scale(const Image& src, int w, int h, bool smooth) {
    Image out;
    if (src.empty() || w <= 0 || h <= 0) return out;
    if (w == src.w && h == src.h) return src;
    Com<IWICBitmap> b = WrapWic(src);
    Com<IWICBitmapScaler> sc;
    if (b && SUCCEEDED(gfx::WIC()->CreateBitmapScaler(sc.Put())) &&
        SUCCEEDED(sc->Initialize(b.Get(), w, h, smooth ? (WICBitmapInterpolationMode)4 /*HighQualityCubic*/ : WICBitmapInterpolationModeNearestNeighbor)))
        FromSource(sc.Get(), out);
    if (out.empty() && b && SUCCEEDED(gfx::WIC()->CreateBitmapScaler(sc.Put())) &&
        SUCCEEDED(sc->Initialize(b.Get(), w, h, smooth ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeNearestNeighbor)))
        FromSource(sc.Get(), out);
    return out;
}

void Blit(Image& dst, const Image& src, int x, int y) {
    for (int sy = 0; sy < src.h; ++sy) {
        int dy = y + sy;
        if (dy < 0 || dy >= dst.h) continue;
        int x0 = std::max(0, -x), x1 = std::min(src.w, dst.w - x);
        if (x1 <= x0) continue;
        memcpy(dst.row(dy) + x + x0, src.row(sy) + x0, (size_t)(x1 - x0) * 4);
    }
}

void BlendOver(Image& dst, const Image& src, int x, int y) {
    for (int sy = 0; sy < src.h; ++sy) {
        int dy = y + sy;
        if (dy < 0 || dy >= dst.h) continue;
        for (int sx = 0; sx < src.w; ++sx) {
            int dx = x + sx;
            if (dx < 0 || dx >= dst.w) continue;
            uint32_t s = src.at(sx, sy), &d = dst.at(dx, dy);
            unsigned a = A(s);
            if (a == 255) { d = s; continue; }
            if (a == 0) continue;
            unsigned da = A(d);
            unsigned oa = a + da * (255 - a) / 255;
            if (oa == 0) { d = 0; continue; }
            auto mix = [&](unsigned sc, unsigned dc) { return (uint8_t)((sc * a + dc * da * (255 - a) / 255) / oa); };
            d = Bgra(mix(R(s), R(d)), mix(G(s), G(d)), mix(B(s), B(d)), (uint8_t)oa);
        }
    }
}

Image Transpose(const Image& src) {
    Image out;
    if (src.empty()) return out;
    out.w = src.h; out.h = src.w;
    out.px.resize(src.px.size());
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < src.w; ++x) out.px[(size_t)x * out.w + y] = src.px[(size_t)y * src.w + x];
    return out;
}

static RECT Clip(const Image& im, RECT r) {
    r.left = std::max<LONG>(0, r.left); r.top = std::max<LONG>(0, r.top);
    r.right = std::min<LONG>(im.w, r.right); r.bottom = std::min<LONG>(im.h, r.bottom);
    return r;
}

void Fill(Image& dst, RECT r, uint32_t color) {
    r = Clip(dst, r);
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) dst.at(x, y) = color;
}

void Pixelate(Image& im, RECT r, int block) {
    r = Clip(im, r);
    if (block < 2) block = 2;
    for (int by = r.top; by < r.bottom; by += block) {
        for (int bx = r.left; bx < r.right; bx += block) {
            RECT c{bx, by, std::min<LONG>(bx + block, r.right), std::min<LONG>(by + block, r.bottom)};
            uint32_t avg = AverageColor(im, c);
            Fill(im, c, avg);
        }
    }
}

void BoxBlur(Image& im, RECT r, int radius) {
    r = Clip(im, r);
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0 || radius < 1) return;
    std::vector<float> ch[3];
    for (auto& c : ch) c.resize((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint32_t p = im.at(r.left + x, r.top + y);
            ch[0][(size_t)y * w + x] = R(p); ch[1][(size_t)y * w + x] = G(p); ch[2][(size_t)y * w + x] = B(p);
        }
    std::vector<float> tmp((size_t)w * h);
    auto pass = [&](std::vector<float>& c) {
        // 가로
        for (int y = 0; y < h; ++y) {
            float acc = 0; int cnt = 0;
            const float* row = &c[(size_t)y * w];
            float* o = &tmp[(size_t)y * w];
            for (int x = -radius; x < w + radius; ++x) {
                int add = x + radius, rem = x - radius - 1;
                if (add >= 0 && add < w) { acc += row[add]; ++cnt; }
                if (rem >= 0 && rem < w) { acc -= row[rem]; --cnt; }
                if (x >= 0 && x < w) o[x] = cnt ? acc / cnt : row[x];
            }
        }
        // 세로
        for (int x = 0; x < w; ++x) {
            float acc = 0; int cnt = 0;
            for (int y = -radius; y < h + radius; ++y) {
                int add = y + radius, rem = y - radius - 1;
                if (add >= 0 && add < h) { acc += tmp[(size_t)add * w + x]; ++cnt; }
                if (rem >= 0 && rem < h) { acc -= tmp[(size_t)rem * w + x]; --cnt; }
                if (y >= 0 && y < h) c[(size_t)y * w + x] = cnt ? acc / cnt : tmp[(size_t)y * w + x];
            }
        }
    };
    for (auto& c : ch) for (int k = 0; k < 3; ++k) pass(c);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            size_t i = (size_t)y * w + x;
            auto cl = [](float v) { return (uint8_t)std::clamp((int)std::lround(v), 0, 255); };
            im.at(r.left + x, r.top + y) = Bgra(cl(ch[0][i]), cl(ch[1][i]), cl(ch[2][i]), A(im.at(r.left + x, r.top + y)));
        }
}

uint32_t AverageColor(const Image& im, RECT r) {
    r = Clip(im, r);
    uint64_t sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            uint32_t p = im.at(x, y);
            sr += R(p); sg += G(p); sb += B(p); sa += A(p); ++n;
        }
    if (!n) return 0xFFFFFFFF;
    return Bgra((uint8_t)(sr / n), (uint8_t)(sg / n), (uint8_t)(sb / n), (uint8_t)(sa / n));
}

uint32_t BorderColor(const Image& im, RECT r, int band) {
    r = Clip(im, r);
    // 4비트로 줄인 색의 개수를 세어 가장 흔한 색 (글자 둘레의 바탕색 추정)
    std::vector<uint32_t> counts(4096, 0);
    std::vector<uint64_t> sums(4096 * 3, 0);
    auto add = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= im.w || y >= im.h) return;
        uint32_t p = im.at(x, y);
        int k = ((R(p) >> 4) << 8) | ((G(p) >> 4) << 4) | (B(p) >> 4);
        counts[k]++; sums[k * 3] += R(p); sums[k * 3 + 1] += G(p); sums[k * 3 + 2] += B(p);
    };
    for (int b = 1; b <= band; ++b) {
        for (int x = r.left - b; x < r.right + b; ++x) { add(x, r.top - b); add(x, r.bottom - 1 + b); }
        for (int y = r.top - b; y < r.bottom + b; ++y) { add(r.left - b, y); add(r.right - 1 + b, y); }
    }
    int best = -1;
    for (int k = 0; k < 4096; ++k) if (counts[k] && (best < 0 || counts[k] > counts[best])) best = k;
    if (best < 0) return AverageColor(im, r);
    uint32_t n = counts[best];
    return Bgra((uint8_t)(sums[best * 3] / n), (uint8_t)(sums[best * 3 + 1] / n), (uint8_t)(sums[best * 3 + 2] / n));
}

Format FormatFromName(const std::wstring& ext) {
    std::wstring e = util::Lower(ext);
    if (e == L"jpg" || e == L"jpeg") return Format::Jpg;
    if (e == L"webp") return Format::WebP;
    if (e == L"bmp") return Format::Bmp;
    return Format::Png;
}
const wchar_t* Ext(Format f) {
    switch (f) {
    case Format::Jpg: return L"jpg";
    case Format::WebP: return L"webp";
    case Format::Bmp: return L"bmp";
    default: return L"png";
    }
}

bool Load(const std::wstring& path, Image& out, int maxSide) {
    if (!gfx::WIC()) return false;
    Com<IWICBitmapDecoder> dec;
    if (FAILED(gfx::WIC()->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.Put())))
        return false;
    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, frame.Put()))) return false;
    if (maxSide > 0) {
        UINT w = 0, h = 0;
        frame->GetSize(&w, &h);
        if ((int)w > maxSide || (int)h > maxSide) {
            double s = (double)maxSide / std::max(w, h);
            UINT nw = std::max(1u, (UINT)(w * s)), nh = std::max(1u, (UINT)(h * s));
            Com<IWICBitmapScaler> sc;
            if (SUCCEEDED(gfx::WIC()->CreateBitmapScaler(sc.Put())) &&
                SUCCEEDED(sc->Initialize(frame.Get(), nw, nh, WICBitmapInterpolationModeFant)))
                return FromSource(sc.Get(), out);
        }
    }
    return FromSource(frame.Get(), out);
}

static bool IsOpaque(const Image& im) {
    for (uint32_t p : im.px) if (A(p) != 255) return false;
    return true;
}

bool Encode(const Image& im, Format f, std::vector<uint8_t>& out, float jpgQuality) {
    out.clear();
    if (im.empty() || !gfx::WIC()) return false;
    if (f == Format::WebP) f = Format::Png;   // 윈도에는 WebP 저장 기능이 없어 PNG로
    GUID container = f == Format::Jpg ? GUID_ContainerFormatJpeg : f == Format::Bmp ? GUID_ContainerFormatBmp : GUID_ContainerFormatPng;
    Com<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.Put()))) return false;
    Com<IWICBitmapEncoder> enc;
    Com<IWICBitmapFrameEncode> frame;
    Com<IPropertyBag2> props;
    if (FAILED(gfx::WIC()->CreateEncoder(container, nullptr, enc.Put())) || FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(frame.Put(), props.Put())))
        return false;
    if (f == Format::Jpg && props) {
        PROPBAG2 opt{};
        wchar_t name[] = L"ImageQuality";
        opt.pstrName = name;
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = jpgQuality;
        props->Write(1, &opt, &v);
    }
    if (FAILED(frame->Initialize(props.Get())) || FAILED(frame->SetSize(im.w, im.h))) return false;
    bool opaque = f != Format::Png || IsOpaque(im);
    WICPixelFormatGUID want = opaque ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    WICPixelFormatGUID got = want;
    frame->SetPixelFormat(&got);
    Com<IWICBitmap> src = WrapWic(im);
    if (!src) return false;
    Com<IWICFormatConverter> conv;
    if (FAILED(gfx::WIC()->CreateFormatConverter(conv.Put())) ||
        FAILED(conv->Initialize(src.Get(), got, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(frame->WriteSource(conv.Get(), nullptr)) || FAILED(frame->Commit()) || FAILED(enc->Commit()))
        return false;
    HGLOBAL hg = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.Get(), &hg)) || !hg) return false;
    STATSTG st{};
    stream->Stat(&st, STATFLAG_NONAME);
    size_t n = (size_t)st.cbSize.QuadPart;
    void* p = GlobalLock(hg);
    if (!p) return false;
    out.assign((uint8_t*)p, (uint8_t*)p + n);
    GlobalUnlock(hg);
    return !out.empty();
}

bool WriteFileAtomic(const std::wstring& path, const std::vector<uint8_t>& data) {
    std::wstring dir = util::Parent(path);
    std::wstring tmp = util::Join(dir, L"~fc" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L".tmp");
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t off = 0;
    bool ok = true;
    while (off < data.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(data.size() - off, 64u * 1024 * 1024), wrote = 0;
        if (!WriteFile(h, data.data() + off, chunk, &wrote, nullptr) || wrote != chunk) { ok = false; break; }
        off += wrote;
    }
    if (ok) ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    if (ok) {
        SetFileAttributesW(tmp.c_str(), FILE_ATTRIBUTE_NORMAL);
        ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    bool ok = GetFileSizeEx(h, &sz) && (uint64_t)sz.QuadPart <= maxBytes;
    if (ok) {
        out.resize((size_t)sz.QuadPart);
        size_t off = 0;
        while (ok && off < out.size()) {
            DWORD chunk = (DWORD)std::min<size_t>(out.size() - off, 64u * 1024 * 1024), got = 0;
            ok = ReadFile(h, out.data() + off, chunk, &got, nullptr) && got > 0;
            off += got;
        }
    }
    CloseHandle(h);
    if (!ok) out.clear();
    return ok;
}

bool Save(const Image& im, const std::wstring& path, Format f, float q) {
    std::vector<uint8_t> data;
    return Encode(im, f, data, q) && WriteFileAtomic(path, data);
}

// ── PNG 글자 덩어리 ──
uint32_t Crc32(const uint8_t* p, size_t n, uint32_t crc) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static uint32_t Be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void PutBe32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x >> 24)); v.push_back((uint8_t)(x >> 16)); v.push_back((uint8_t)(x >> 8)); v.push_back((uint8_t)x);
}
static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

struct Chunk { size_t start, len; char type[5]; };
static bool Chunks(const std::vector<uint8_t>& png, std::vector<Chunk>& out) {
    if (png.size() < 8 || memcmp(png.data(), kSig, 8) != 0) return false;
    size_t off = 8;
    while (off + 12 <= png.size()) {
        Chunk c{};
        c.start = off;
        c.len = Be32(&png[off]);
        if (off + 12 + c.len > png.size()) return false;
        memcpy(c.type, &png[off + 4], 4);
        c.type[4] = 0;
        out.push_back(c);
        off += 12 + c.len;
        if (!strcmp(c.type, "IEND")) return true;
    }
    return false;
}

static bool ITxtKeyword(const std::vector<uint8_t>& png, const Chunk& c, std::string& kw) {
    const uint8_t* d = &png[c.start + 8];
    size_t n = 0;
    while (n < c.len && n < 80 && d[n]) ++n;
    if (n >= c.len) return false;
    kw.assign((const char*)d, n);
    return true;
}

bool PngSetText(std::vector<uint8_t>& png, const std::string& keyword, const std::string& utf8) {
    std::vector<Chunk> cs;
    if (!Chunks(png, cs) || keyword.empty() || keyword.size() > 79) return false;
    std::vector<uint8_t> out(png.begin(), png.begin() + 8);
    for (auto& c : cs) {
        if (!strcmp(c.type, "iTXt")) {
            std::string kw;
            if (ITxtKeyword(png, c, kw) && kw == keyword) continue;   // 예전 것 빼고
        }
        if (!strcmp(c.type, "IEND")) {
            std::vector<uint8_t> body;
            const char* t = "iTXt";
            body.insert(body.end(), t, t + 4);
            body.insert(body.end(), keyword.begin(), keyword.end());
            body.push_back(0);   // 열쇠말 끝
            body.push_back(0);   // 압축 안 함
            body.push_back(0);   // 압축 방식
            body.push_back(0);   // 언어 꼬리표 (비움)
            body.push_back(0);   // 번역된 열쇠말 (비움)
            body.insert(body.end(), utf8.begin(), utf8.end());
            PutBe32(out, (uint32_t)(body.size() - 4));
            out.insert(out.end(), body.begin(), body.end());
            PutBe32(out, Crc32(body.data(), body.size()));
        }
        out.insert(out.end(), png.begin() + c.start, png.begin() + c.start + 12 + c.len);
    }
    png.swap(out);
    return true;
}

bool PngGetText(const std::vector<uint8_t>& png, const std::string& keyword, std::string& utf8) {
    std::vector<Chunk> cs;
    if (!Chunks(png, cs)) return false;
    for (auto& c : cs) {
        if (strcmp(c.type, "iTXt")) continue;
        std::string kw;
        if (!ITxtKeyword(png, c, kw) || kw != keyword) continue;
        const uint8_t* d = &png[c.start + 8];
        size_t i = kw.size() + 1;
        if (i + 2 > c.len) return false;
        bool compressed = d[i] != 0;
        i += 2;
        while (i < c.len && d[i]) ++i;   // 언어 꼬리표
        ++i;
        while (i < c.len && d[i]) ++i;   // 번역된 열쇠말
        ++i;
        if (i > c.len || compressed) return false;   // 압축된 글은 우리가 쓰지 않음
        utf8.assign((const char*)d + i, c.len - i);
        return true;
    }
    return false;
}

// ── 클립보드 ──
static bool OpenClip(HWND owner) {
    for (int i = 0; i < 20; ++i) {
        if (OpenClipboard(owner)) return true;
        Sleep(15);
    }
    return false;
}

static HGLOBAL GlobalFromBytes(const void* data, size_t n) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
    if (!g) return nullptr;
    void* p = GlobalLock(g);
    if (!p) { GlobalFree(g); return nullptr; }
    memcpy(p, data, n);
    GlobalUnlock(g);
    return g;
}

bool ToClipboard(HWND owner, const Image& im) {
    if (im.empty()) return false;
    std::vector<uint8_t> png;
    Encode(im, Format::Png, png);
    bool opaque = IsOpaque(im);
    // DIB
    std::vector<uint8_t> dib;
    if (opaque) {
        int stride = ((im.w * 3) + 3) & ~3;
        BITMAPINFOHEADER bh{sizeof(bh)};
        bh.biWidth = im.w; bh.biHeight = im.h; bh.biPlanes = 1; bh.biBitCount = 24; bh.biCompression = BI_RGB;
        bh.biSizeImage = stride * im.h;
        dib.resize(sizeof(bh) + (size_t)stride * im.h);
        memcpy(dib.data(), &bh, sizeof(bh));
        for (int y = 0; y < im.h; ++y) {
            uint8_t* dst = dib.data() + sizeof(bh) + (size_t)(im.h - 1 - y) * stride;
            const uint32_t* s = im.row(y);
            for (int x = 0; x < im.w; ++x) { dst[x * 3] = B(s[x]); dst[x * 3 + 1] = G(s[x]); dst[x * 3 + 2] = R(s[x]); }
        }
    } else {
        BITMAPV5HEADER bh{};
        bh.bV5Size = sizeof(bh);
        bh.bV5Width = im.w; bh.bV5Height = im.h; bh.bV5Planes = 1; bh.bV5BitCount = 32; bh.bV5Compression = BI_BITFIELDS;
        bh.bV5RedMask = 0x00FF0000; bh.bV5GreenMask = 0x0000FF00; bh.bV5BlueMask = 0x000000FF; bh.bV5AlphaMask = 0xFF000000;
        bh.bV5CSType = LCS_sRGB;
        bh.bV5SizeImage = im.w * 4 * im.h;
        dib.resize(sizeof(bh) + (size_t)im.w * 4 * im.h);
        memcpy(dib.data(), &bh, sizeof(bh));
        for (int y = 0; y < im.h; ++y)
            memcpy(dib.data() + sizeof(bh) + (size_t)(im.h - 1 - y) * im.w * 4, im.row(y), (size_t)im.w * 4);
    }
    if (!OpenClip(owner)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL g = GlobalFromBytes(dib.data(), dib.size())) {
        if (SetClipboardData(opaque ? CF_DIB : CF_DIBV5, g)) ok = true; else GlobalFree(g);
    }
    if (!png.empty()) {
        UINT cf = RegisterClipboardFormatW(L"PNG");
        if (HGLOBAL g = GlobalFromBytes(png.data(), png.size())) {
            if (SetClipboardData(cf, g)) ok = true; else GlobalFree(g);
        }
    }
    CloseClipboard();
    return ok;
}

static bool DecodeBytes(const void* data, size_t n, Image& out) {
    if (!gfx::WIC() || !data || !n) return false;
    Com<IWICStream> st;
    Com<IWICBitmapDecoder> dec;
    Com<IWICBitmapFrameDecode> frame;
    if (FAILED(gfx::WIC()->CreateStream(st.Put())) || FAILED(st->InitializeFromMemory((BYTE*)data, (DWORD)n)) ||
        FAILED(gfx::WIC()->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, dec.Put())) ||
        FAILED(dec->GetFrame(0, frame.Put())))
        return false;
    return FromSource(frame.Get(), out);
}

bool FromClipboard(Image& out) {
    if (!OpenClip(nullptr)) return false;
    bool ok = false;
    UINT cfPng = RegisterClipboardFormatW(L"PNG");
    if (HANDLE g = GetClipboardData(cfPng)) {
        if (void* p = GlobalLock(g)) { ok = DecodeBytes(p, GlobalSize(g), out); GlobalUnlock(g); }
    }
    if (!ok) {
        UINT fmt = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : CF_DIB;
        if (HANDLE g = GetClipboardData(fmt)) {
            if (auto* bh = (BITMAPINFOHEADER*)GlobalLock(g)) {
                int w = bh->biWidth, h = std::abs(bh->biHeight);
                bool topDown = bh->biHeight < 0;
                int bpp = bh->biBitCount;
                size_t head = bh->biSize + (bh->biCompression == BI_BITFIELDS && bh->biSize == sizeof(BITMAPINFOHEADER) ? 12 : 0) +
                              (bpp <= 8 ? (size_t)(bh->biClrUsed ? bh->biClrUsed : (1u << bpp)) * 4 : 0);
                const uint8_t* bits = (const uint8_t*)bh + head;
                if (w > 0 && h > 0 && (bpp == 24 || bpp == 32) && (uint64_t)w * h < 200ull * 1000 * 1000) {
                    int stride = ((w * bpp / 8) + 3) & ~3;
                    out = Image(w, h);
                    bool anyAlpha = false;
                    for (int y = 0; y < h; ++y) {
                        const uint8_t* s = bits + (size_t)(topDown ? y : h - 1 - y) * stride;
                        for (int x = 0; x < w; ++x) {
                            const uint8_t* q = s + x * (bpp / 8);
                            uint8_t a = bpp == 32 ? q[3] : 255;
                            if (a) anyAlpha = true;
                            out.at(x, y) = Bgra(q[2], q[1], q[0], a);
                        }
                    }
                    if (!anyAlpha) for (auto& p : out.px) p |= 0xFF000000u;   // 알파를 쓰지 않는 32비트
                    ok = true;
                }
                GlobalUnlock(g);
            }
        }
    }
    if (!ok) {
        if (HANDLE g = GetClipboardData(CF_HDROP)) {
            wchar_t path[MAX_PATH * 2] = {};
            if (DragQueryFileW((HDROP)g, 0, path, MAX_PATH * 2)) ok = Load(path, out);
        }
    }
    CloseClipboard();
    return ok;
}

HBITMAP ToHBitmap(const Image& im) {
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP b = MakeDib(dc, im.w, im.h, &bits);
    ReleaseDC(nullptr, dc);
    if (b && bits) memcpy(bits, im.px.data(), im.px.size() * 4);
    return b;
}

// ── JPG 안 XMP 기록 ──
static const char kXmpNs[] = "http://ns.adobe.com/xap/1.0/";   // 뒤에 0 한 바이트

static std::string XmlEsc(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        default: o += c;
        }
    }
    return o;
}
static std::string XmlUnesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { o += s[i]; continue; }
        if (!s.compare(i, 5, "&amp;")) { o += '&'; i += 4; }
        else if (!s.compare(i, 4, "&lt;")) { o += '<'; i += 3; }
        else if (!s.compare(i, 4, "&gt;")) { o += '>'; i += 3; }
        else if (!s.compare(i, 6, "&quot;")) { o += '"'; i += 5; }
        else o += '&';
    }
    return o;
}
// "FeatherX:OCR" → "OCR"
static std::string XmpName(const std::string& keyword) {
    size_t c = keyword.find(':');
    return c == std::string::npos ? keyword : keyword.substr(c + 1);
}

// XMP 덩어리 찾기: [시작, 끝) (FF E1 표지부터 덩어리 끝까지), 없으면 false
static bool FindXmp(const std::vector<uint8_t>& j, size_t& segStart, size_t& segEnd, size_t& payload) {
    if (j.size() < 4 || j[0] != 0xFF || j[1] != 0xD8) return false;
    size_t p = 2;
    while (p + 4 <= j.size() && j[p] == 0xFF) {
        uint8_t m = j[p + 1];
        if (m == 0xDA || m == 0xD9) break;   // 그림 자료 시작 → 더 없음
        size_t len = ((size_t)j[p + 2] << 8) | j[p + 3];
        if (len < 2 || p + 2 + len > j.size()) break;
        if (m == 0xE1 && len >= 2 + sizeof(kXmpNs) && !memcmp(&j[p + 4], kXmpNs, sizeof(kXmpNs))) {
            segStart = p;
            segEnd = p + 2 + len;
            payload = p + 4 + sizeof(kXmpNs);
            return true;
        }
        p += 2 + len;
    }
    return false;
}

bool JpgGetText(const std::vector<uint8_t>& j, const std::string& keyword, std::string& utf8) {
    size_t a, b, pl;
    if (!FindXmp(j, a, b, pl)) return false;
    std::string x(j.begin() + pl, j.begin() + b);
    std::string name = XmpName(keyword), open = "<featherx:" + name + ">", close = "</featherx:" + name + ">";
    size_t s = x.find(open);
    if (s == std::string::npos) return false;
    s += open.size();
    size_t e = x.find(close, s);
    if (e == std::string::npos) return false;
    utf8 = XmlUnesc(x.substr(s, e - s));
    return true;
}

bool JpgSetText(std::vector<uint8_t>& j, const std::string& keyword, const std::string& utf8) {
    if (j.size() < 4 || j[0] != 0xFF || j[1] != 0xD8) return false;
    // 지금 있는 깃털x 값들을 모아 새 값으로 바꿈
    std::vector<std::pair<std::string, std::string>> fields;
    for (const char* k : {"FeatherX:Source", "FeatherX:OCR"}) {
        std::string v;
        if (keyword != k && JpgGetText(j, k, v)) fields.push_back({XmpName(k), v});
    }
    if (keyword != "FeatherX:Source" && keyword != "FeatherX:OCR") return false;
    fields.push_back({XmpName(keyword), utf8});
    std::string x = "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
                    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
                    "<rdf:Description rdf:about=\"\" xmlns:featherx=\"https://featherx.app/ns/1.0/\">";
    for (auto& f : fields) x += "<featherx:" + f.first + ">" + XmlEsc(f.second) + "</featherx:" + f.first + ">";
    x += "</rdf:Description></rdf:RDF></x:xmpmeta><?xpacket end=\"w\"?>";
    size_t len = 2 + sizeof(kXmpNs) + x.size();
    if (len > 0xFFFF) return false;
    std::vector<uint8_t> seg = {0xFF, 0xE1, (uint8_t)(len >> 8), (uint8_t)(len & 0xFF)};
    seg.insert(seg.end(), kXmpNs, kXmpNs + sizeof(kXmpNs));
    seg.insert(seg.end(), x.begin(), x.end());
    size_t a, b, pl;
    if (FindXmp(j, a, b, pl)) {
        j.erase(j.begin() + a, j.begin() + b);
        j.insert(j.begin() + a, seg.begin(), seg.end());
        return true;
    }
    // APP0(JFIF) 뒤, 없으면 SOI 뒤에 넣음
    size_t at = 2;
    if (j.size() > 6 && j[2] == 0xFF && j[3] == 0xE0) at = 4 + (((size_t)j[4] << 8) | j[5]);
    if (at > j.size()) at = 2;
    j.insert(j.begin() + at, seg.begin(), seg.end());
    return true;
}

bool SetText(std::vector<uint8_t>& data, const std::string& keyword, const std::string& utf8) {
    if (data.size() > 8 && data[0] == 0x89 && data[1] == 'P') return PngSetText(data, keyword, utf8);
    if (data.size() > 4 && data[0] == 0xFF && data[1] == 0xD8) return JpgSetText(data, keyword, utf8);
    return false;
}

bool GetText(const std::vector<uint8_t>& data, const std::string& keyword, std::string& utf8) {
    if (data.size() > 8 && data[0] == 0x89 && data[1] == 'P') return PngGetText(data, keyword, utf8);
    if (data.size() > 4 && data[0] == 0xFF && data[1] == 0xD8) return JpgGetText(data, keyword, utf8);
    return false;
}

Com<ID2D1Bitmap> ToD2D(ID2D1RenderTarget* rt, const Image& im) {
    Com<ID2D1Bitmap> b;
    if (!rt || im.empty()) return b;
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (IsOpaque(im)) {
        rt->CreateBitmap(D2D1::SizeU(im.w, im.h), im.px.data(), im.w * 4, bp, b.Put());
    } else {
        std::vector<uint32_t> pm(im.px.size());
        for (size_t i = 0; i < pm.size(); ++i) {
            uint32_t p = im.px[i];
            unsigned a = A(p);
            pm[i] = Bgra((uint8_t)(R(p) * a / 255), (uint8_t)(G(p) * a / 255), (uint8_t)(B(p) * a / 255), (uint8_t)a);
        }
        rt->CreateBitmap(D2D1::SizeU(im.w, im.h), pm.data(), im.w * 4, bp, b.Put());
    }
    return b;
}

bool TiledBitmap::Build(ID2D1RenderTarget* rt, const Image& im, int maxSide) {
    Reset();
    if (!rt || im.empty()) return false;
    if (auto* dc = rt) maxSide = std::min<int>(maxSide, (int)dc->GetMaximumBitmapSize());
    maxSide = std::max(256, maxSide);
    w = im.w;
    h = im.h;
    for (int y = 0; y < im.h; y += maxSide)
        for (int x = 0; x < im.w; x += maxSide) {
            RECT r{x, y, std::min(im.w, x + maxSide), std::min(im.h, y + maxSide)};
            Tile t{r, (r.right - r.left == im.w && r.bottom - r.top == im.h) ? ToD2D(rt, im) : ToD2D(rt, Crop(im, r))};
            if (!t.bmp) { Reset(); return false; }
            tiles.push_back(std::move(t));
        }
    return true;
}

void TiledBitmap::Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& dest, const D2D1_RECT_F* src, float opacity, int interp) const {
    if (!rt || tiles.empty() || w <= 0 || h <= 0) return;
    D2D1_RECT_F s = src ? *src : D2D1::RectF(0, 0, (float)w, (float)h);
    float sw = s.right - s.left, sh = s.bottom - s.top;
    if (sw <= 0 || sh <= 0) return;
    float kx = (dest.right - dest.left) / sw, ky = (dest.bottom - dest.top) / sh;
    for (auto& t : tiles) {
        // 이 조각과 src가 겹치는 곳
        float l = std::max(s.left, (float)t.r.left), tp = std::max(s.top, (float)t.r.top);
        float r = std::min(s.right, (float)t.r.right), b = std::min(s.bottom, (float)t.r.bottom);
        if (r <= l || b <= tp) continue;
        D2D1_RECT_F d = D2D1::RectF(dest.left + (l - s.left) * kx, dest.top + (tp - s.top) * ky, dest.left + (r - s.left) * kx, dest.top + (b - s.top) * ky);
        D2D1_RECT_F ts = D2D1::RectF(l - t.r.left, tp - t.r.top, r - t.r.left, b - t.r.top);
        rt->DrawBitmap(t.bmp.Get(), d, opacity, (D2D1_BITMAP_INTERPOLATION_MODE)interp, ts);
    }
}

// ── SHA-256 ──
std::string Sha256Hex(const void* data, size_t n) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    uint8_t digest[32] = {};
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return hex;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        const uint8_t* p = (const uint8_t*)data;
        size_t off = 0;
        bool ok = true;
        while (off < n) {
            ULONG chunk = (ULONG)std::min<size_t>(n - off, 1u << 30);
            if (BCryptHashData(hash, (PUCHAR)p + off, chunk, 0) != 0) { ok = false; break; }
            off += chunk;
        }
        if (ok && BCryptFinishHash(hash, digest, 32, 0) == 0) {
            static const char* h = "0123456789abcdef";
            for (uint8_t b : digest) { hex += h[b >> 4]; hex += h[b & 15]; }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return hex;
}

std::string Sha256File(const std::wstring& path) {
    std::vector<uint8_t> data;
    if (!ReadFileBytes(path, data)) return "";
    return Sha256Hex(data.data(), data.size());
}

double DiffRatio(const Image& a, const Image& b, int threshold) {
    if (a.empty() || b.empty()) return 1.0;
    const int W = 160;
    int H = std::max(1, (int)((double)a.h * W / std::max(1, a.w)));
    auto gray = [&](const Image& im) {
        std::vector<uint8_t> g((size_t)W * H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                // 작은 칸의 평균 (넓이 평균)
                int x0 = x * im.w / W, x1 = std::max(x0 + 1, (x + 1) * im.w / W);
                int y0 = y * im.h / H, y1 = std::max(y0 + 1, (y + 1) * im.h / H);
                uint32_t s = 0, n = 0;
                for (int yy = y0; yy < y1 && yy < im.h; yy += std::max(1, (y1 - y0) / 3))
                    for (int xx = x0; xx < x1 && xx < im.w; xx += std::max(1, (x1 - x0) / 3)) {
                        uint32_t p = im.at(xx, yy);
                        s += (R(p) * 30 + G(p) * 59 + B(p) * 11) / 100;
                        ++n;
                    }
                g[(size_t)y * W + x] = (uint8_t)(n ? s / n : 0);
            }
        return g;
    };
    auto ga = gray(a), gb = gray(b);
    size_t changed = 0;
    for (size_t i = 0; i < ga.size(); ++i) if (std::abs((int)ga[i] - (int)gb[i]) > threshold) ++changed;
    return (double)changed / ga.size();
}

} // namespace img
