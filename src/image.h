// 그림 다루기: 화면 찍기, 자르기·크기 바꾸기, 파일 읽기·쓰기(WIC), 클립보드, PNG 안 글자 기록(iTXt), SHA-256
#pragma once
#include "common.h"
#include <d2d1.h>
#include <string>
#include <vector>


namespace img {

// 32비트 BGRA (알파는 곧은 값 — 화면 그림은 늘 255)
struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> px;
    Image() = default;
    Image(int W, int H, uint32_t fill = 0xFFFFFFFF) : w(W), h(H), px((size_t)W * H, fill) {}
    bool empty() const { return w <= 0 || h <= 0 || px.empty(); }
    uint32_t* row(int y) { return px.data() + (size_t)y * w; }
    const uint32_t* row(int y) const { return px.data() + (size_t)y * w; }
    uint32_t at(int x, int y) const { return px[(size_t)y * w + x]; }
    uint32_t& at(int x, int y) { return px[(size_t)y * w + x]; }
};

inline uint32_t Bgra(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}
inline uint8_t R(uint32_t c) { return (c >> 16) & 0xFF; }
inline uint8_t G(uint32_t c) { return (c >> 8) & 0xFF; }
inline uint8_t B(uint32_t c) { return c & 0xFF; }
inline uint8_t A(uint32_t c) { return (c >> 24) & 0xFF; }

// 화면의 한 구역을 찍음 (가상 화면 좌표, 실제 점 단위). withCursor면 마우스 포인터도 그림
Image GrabScreen(const RECT& r, bool withCursor = false);
// 가상 화면 전체 구역 (모든 모니터)
RECT VirtualScreen();

Image Crop(const Image& src, RECT r);                // r은 src 좌표, 밖은 잘림
Image Scale(const Image& src, int w, int h, bool smooth = true);
void Blit(Image& dst, const Image& src, int x, int y); // 알파 섞기 없이 덮어씀
void BlendOver(Image& dst, const Image& src, int x, int y); // 알파 섞기
Image Transpose(const Image& src);
void Fill(Image& dst, RECT r, uint32_t color);
void Pixelate(Image& im, RECT r, int block);         // 모자이크
void BoxBlur(Image& im, RECT r, int radius);          // 흐림 (상자 흐림 3번 ≈ 가우스)
uint32_t AverageColor(const Image& im, RECT r);
// 둘레 띠의 가장 흔한 색 (배경색 추정)
uint32_t BorderColor(const Image& im, RECT r, int band = 3);

// 파일
enum class Format { Png, Jpg, WebP, Bmp };
Format FormatFromName(const std::wstring& ext);      // "png" → Png
const wchar_t* Ext(Format f);
bool Load(const std::wstring& path, Image& out, int maxSide = 0);   // maxSide>0이면 줄여서(썸네일)
bool Encode(const Image& im, Format f, std::vector<uint8_t>& out, float jpgQuality = 0.92f);
bool WriteFileAtomic(const std::wstring& path, const std::vector<uint8_t>& data);  // 임시 파일에 쓰고 바꿈
bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes = 512u * 1024 * 1024);
bool Save(const Image& im, const std::wstring& path, Format f, float jpgQuality = 0.92f);

// PNG 글자 덩어리(iTXt, UTF-8): 같은 열쇠말이 있으면 바꿈. 그림 자료는 건드리지 않음
bool PngSetText(std::vector<uint8_t>& png, const std::string& keyword, const std::string& utf8);
bool PngGetText(const std::vector<uint8_t>& png, const std::string& keyword, std::string& utf8);
uint32_t Crc32(const uint8_t* p, size_t n, uint32_t crc = 0);
// JPG: XMP(APP1) 안에 같은 열쇠말로 기록 (깃털x 이름공간). XMP 한 덩어리(약 64KB)를 넘으면 false
bool JpgSetText(std::vector<uint8_t>& jpg, const std::string& keyword, const std::string& utf8);
bool JpgGetText(const std::vector<uint8_t>& jpg, const std::string& keyword, std::string& utf8);
// 파일 형식(PNG·JPG)을 보고 알맞게 기록·읽기
bool SetText(std::vector<uint8_t>& data, const std::string& keyword, const std::string& utf8);
bool GetText(const std::vector<uint8_t>& data, const std::string& keyword, std::string& utf8);

// 클립보드 (PNG + DIBV5 — 투명도도 살림)
bool ToClipboard(HWND owner, const Image& im);
bool FromClipboard(Image& out);

// 그리기용
HBITMAP ToHBitmap(const Image& im);
Com<ID2D1Bitmap> ToD2D(ID2D1RenderTarget* rt, const Image& im);

// 아주 긴 그림(스크롤 캡처)도 그릴 수 있게 조각으로 나눈 비트맵 (Direct2D 비트맵 한 장의 최대 크기를 넘지 않게)
struct TiledBitmap {
    struct Tile { RECT r; Com<ID2D1Bitmap> bmp; };
    std::vector<Tile> tiles;
    int w = 0, h = 0;
    bool Build(ID2D1RenderTarget* rt, const Image& im, int maxSide = 4096);
    // src(그림 좌표)를 dest에 그림. src를 비우면 그림 전체
    void Draw(ID2D1RenderTarget* rt, const D2D1_RECT_F& dest, const D2D1_RECT_F* src = nullptr, float opacity = 1.f,
              int interpolation = 1 /*D2D1_BITMAP_INTERPOLATION_MODE_LINEAR*/) const;
    bool empty() const { return tiles.empty(); }
    void Reset() { tiles.clear(); w = h = 0; }
};

// 해시
std::string Sha256Hex(const void* data, size_t n);
std::string Sha256File(const std::wstring& path);

// 두 그림이 얼마나 다른지 (0~1, 바뀐 점 비율 — 작게 줄여 비교)
double DiffRatio(const Image& a, const Image& b, int threshold = 24);

} // namespace img
