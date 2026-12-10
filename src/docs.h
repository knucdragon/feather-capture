// 문서로 내보내기: ZIP(묶음만, 압축 없음), PDF(그림 쪽), HWPX(한글 문서)
#pragma once
#include "image.h"

namespace docs {

// ── ZIP (저장 방식 — 압축하지 않음. HWPX의 mimetype처럼 맨 앞·무압축이어야 하는 형식에도 맞음) ──
class ZipWriter {
public:
    void Add(const std::string& name, const std::vector<uint8_t>& data);
    void Add(const std::string& name, const std::string& text) { Add(name, std::vector<uint8_t>(text.begin(), text.end())); }
    std::vector<uint8_t> Finish();
private:
    struct Entry { std::string name; uint32_t crc, size, offset; };
    std::vector<Entry> entries_;
    std::vector<uint8_t> out_;
};
// 시험용: 저장 방식 ZIP에서 파일 하나 꺼내기
bool ZipRead(const std::vector<uint8_t>& zip, const std::string& name, std::vector<uint8_t>& out);
std::vector<std::string> ZipNames(const std::vector<uint8_t>& zip);

// ── PDF: 그림마다 A4 쪽 (긴 그림은 여러 쪽으로 나눔) ──
struct PdfOptions {
    bool landscape = false;
    float marginPt = 28.f;
    float jpgQuality = 0.9f;
};
bool WritePdf(const std::wstring& path, const std::vector<img::Image>& pages, const PdfOptions& opt = {});
std::vector<uint8_t> BuildPdf(const std::vector<img::Image>& pages, const PdfOptions& opt = {});

// ── HWPX ──
struct HwpxItem {
    img::Image image;
    std::wstring caption;   // 그림 아래 (예: "그림 1. 로그인 화면")
    std::wstring note;      // 그 아래 설명 (없어도 됨)
    double widthMm = 0;     // 그림 너비 mm (0 = 쪽 본문 너비 150mm를 넘지 않게 원래 크기)
};
std::vector<uint8_t> BuildHwpx(const std::wstring& title, const std::vector<HwpxItem>& items);
bool WriteHwpx(const std::wstring& path, const std::wstring& title, const std::vector<HwpxItem>& items);

} // namespace docs
