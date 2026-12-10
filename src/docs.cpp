#include "docs.h"
#include "util.h"
#include <cstring>
#include <ctime>
#include <cmath>

namespace docs {

#include "hwpx_skeleton.inc"

// ── ZIP ──
static void Put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); }
static void Put32(std::vector<uint8_t>& v, uint32_t x) { Put16(v, (uint16_t)x); Put16(v, (uint16_t)(x >> 16)); }
static uint16_t Get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t Get32(const uint8_t* p) { return Get16(p) | ((uint32_t)Get16(p + 2) << 16); }

static void DosTime(uint16_t& t, uint16_t& d) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    t = (uint16_t)((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    d = (uint16_t)(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);
}

void ZipWriter::Add(const std::string& name, const std::vector<uint8_t>& data) {
    Entry e{name, img::Crc32(data.data(), data.size()), (uint32_t)data.size(), (uint32_t)out_.size()};
    uint16_t t, d;
    DosTime(t, d);
    Put32(out_, 0x04034b50);
    Put16(out_, 20);          // 필요한 판
    Put16(out_, 0x0800);      // 이름이 UTF-8
    Put16(out_, 0);           // 저장(압축 안 함)
    Put16(out_, t);
    Put16(out_, d);
    Put32(out_, e.crc);
    Put32(out_, e.size);
    Put32(out_, e.size);
    Put16(out_, (uint16_t)name.size());
    Put16(out_, 0);
    out_.insert(out_.end(), name.begin(), name.end());
    out_.insert(out_.end(), data.begin(), data.end());
    entries_.push_back(e);
}

std::vector<uint8_t> ZipWriter::Finish() {
    uint32_t cdStart = (uint32_t)out_.size();
    uint16_t t, d;
    DosTime(t, d);
    for (auto& e : entries_) {
        Put32(out_, 0x02014b50);
        Put16(out_, 20);
        Put16(out_, 20);
        Put16(out_, 0x0800);
        Put16(out_, 0);
        Put16(out_, t);
        Put16(out_, d);
        Put32(out_, e.crc);
        Put32(out_, e.size);
        Put32(out_, e.size);
        Put16(out_, (uint16_t)e.name.size());
        Put16(out_, 0);
        Put16(out_, 0);
        Put16(out_, 0);
        Put16(out_, 0);
        Put32(out_, 0);
        Put32(out_, e.offset);
        out_.insert(out_.end(), e.name.begin(), e.name.end());
    }
    uint32_t cdSize = (uint32_t)out_.size() - cdStart;
    Put32(out_, 0x06054b50);
    Put16(out_, 0);
    Put16(out_, 0);
    Put16(out_, (uint16_t)entries_.size());
    Put16(out_, (uint16_t)entries_.size());
    Put32(out_, cdSize);
    Put32(out_, cdStart);
    Put16(out_, 0);
    std::vector<uint8_t> r;
    r.swap(out_);
    entries_.clear();
    return r;
}

std::vector<std::string> ZipNames(const std::vector<uint8_t>& z) {
    std::vector<std::string> names;
    size_t off = 0;
    while (off + 30 <= z.size() && Get32(&z[off]) == 0x04034b50) {
        uint32_t size = Get32(&z[off + 18]);
        uint16_t nl = Get16(&z[off + 26]), xl = Get16(&z[off + 28]);
        if (off + 30 + nl > z.size()) break;
        names.emplace_back((const char*)&z[off + 30], nl);
        off += 30 + nl + xl + size;
    }
    return names;
}

bool ZipRead(const std::vector<uint8_t>& z, const std::string& name, std::vector<uint8_t>& out) {
    size_t off = 0;
    while (off + 30 <= z.size() && Get32(&z[off]) == 0x04034b50) {
        uint16_t method = Get16(&z[off + 8]);
        uint32_t crc = Get32(&z[off + 14]), size = Get32(&z[off + 18]);
        uint16_t nl = Get16(&z[off + 26]), xl = Get16(&z[off + 28]);
        if (off + 30 + nl + xl + size > z.size()) return false;
        std::string n((const char*)&z[off + 30], nl);
        const uint8_t* data = &z[off + 30 + nl + xl];
        if (n == name) {
            if (method != 0 || img::Crc32(data, size) != crc) return false;
            out.assign(data, data + size);
            return true;
        }
        off += 30 + nl + xl + size;
    }
    return false;
}

// ── PDF ──
std::vector<uint8_t> BuildPdf(const std::vector<img::Image>& pagesIn, const PdfOptions& opt) {
    const float PW = opt.landscape ? 842.f : 595.f, PH = opt.landscape ? 595.f : 842.f;
    const float M = opt.marginPt;
    const float AW = PW - 2 * M, AH = PH - 2 * M;
    // 긴 그림은 쪽 높이에 맞춰 나눔
    std::vector<img::Image> pages;
    for (const auto& im : pagesIn) {
        if (im.empty()) continue;
        float scale = AW / im.w;
        float hPt = im.h * scale;
        if (hPt <= AH * 1.02f || im.h < 64) { pages.push_back(im); continue; }
        int slice = std::max(32, (int)(AH / scale));
        for (int y = 0; y < im.h; y += slice) pages.push_back(img::Crop(im, {0, y, im.w, std::min(im.h, y + slice)}));
    }
    std::string pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<uint8_t> out(pdf.begin(), pdf.end());
    std::vector<size_t> offsets;   // 객체 번호 1부터
    auto beginObj = [&](int) { offsets.push_back(out.size()); };
    auto put = [&](const std::string& s) { out.insert(out.end(), s.begin(), s.end()); };
    int n = (int)pages.size();
    // 1 목록, 2 쪽들, 그다음 쪽마다 3개(쪽·내용·그림)
    beginObj(1);
    put("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    beginObj(2);
    std::string kids;
    for (int i = 0; i < n; ++i) kids += std::to_string(3 + i * 3) + " 0 R ";
    put("2 0 obj\n<< /Type /Pages /Count " + std::to_string(n) + " /Kids [" + kids + "] >>\nendobj\n");
    char buf[256];
    for (int i = 0; i < n; ++i) {
        const auto& im = pages[i];
        int pageObj = 3 + i * 3, contObj = pageObj + 1, imgObj = pageObj + 2;
        float s = std::min(AW / im.w, AH / im.h);
        float w = im.w * s, h = im.h * s;
        float x = (PW - w) / 2, y = PH - M - h;   // 위쪽 붙임
        beginObj(pageObj);
        snprintf(buf, sizeof(buf), "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %.0f %.0f] /Resources << /XObject << /Im%d %d 0 R >> >> /Contents %d 0 R >>\nendobj\n",
                 pageObj, PW, PH, i, imgObj, contObj);
        put(buf);
        snprintf(buf, sizeof(buf), "q\n%.2f 0 0 %.2f %.2f %.2f cm\n/Im%d Do\nQ\n", w, h, x, y, i);
        std::string content = buf;
        beginObj(contObj);
        put(std::to_string(contObj) + " 0 obj\n<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream\nendobj\n");
        std::vector<uint8_t> jpg;
        img::Encode(im, img::Format::Jpg, jpg, opt.jpgQuality);
        beginObj(imgObj);
        snprintf(buf, sizeof(buf), "%d 0 obj\n<< /Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length %zu >>\nstream\n",
                 imgObj, im.w, im.h, jpg.size());
        put(buf);
        out.insert(out.end(), jpg.begin(), jpg.end());
        put("\nendstream\nendobj\n");
    }
    size_t xref = out.size();
    int count = (int)offsets.size() + 1;
    put("xref\n0 " + std::to_string(count) + "\n0000000000 65535 f \n");
    for (size_t off : offsets) {
        snprintf(buf, sizeof(buf), "%010zu 00000 n \n", off);
        put(buf);
    }
    put("trailer\n<< /Size " + std::to_string(count) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n");
    return out;
}

bool WritePdf(const std::wstring& path, const std::vector<img::Image>& pages, const PdfOptions& opt) {
    auto data = BuildPdf(pages, opt);
    return !data.empty() && img::WriteFileAtomic(path, data);
}

// ── HWPX ──
static std::string Esc(const std::wstring& s) {
    std::string u = util::ToUtf8(s), o;
    for (char c : u) {
        switch (c) {
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '&': o += "&amp;"; break;
        case '"': o += "&quot;"; break;
        default: o += c;
        }
    }
    return o;
}

static std::string Part(const char* name) {
    for (auto& p : kHwpxParts) if (!strcmp(p.name, name)) return std::string((const char*)p.data, p.size);
    return "";
}

static void ReplaceFirst(std::string& s, const std::string& from, const std::string& to) {
    size_t at = s.find(from);
    if (at != std::string::npos) s.replace(at, from.size(), to);
}

static std::string Matrix(const char* tag) {
    return std::string("<hc:") + tag + " e1=\"1\" e2=\"0\" e3=\"0\" e4=\"0\" e5=\"1\" e6=\"0\"/>";
}

static std::string Paragraph(int id, int paraPr, int charPr, const std::string& inner) {
    return "<hp:p id=\"" + std::to_string(id) + "\" paraPrIDRef=\"" + std::to_string(paraPr) +
           "\" styleIDRef=\"0\" pageBreak=\"0\" columnBreak=\"0\" merged=\"0\"><hp:run charPrIDRef=\"" + std::to_string(charPr) + "\">" + inner +
           "</hp:run></hp:p>";
}

std::vector<uint8_t> BuildHwpx(const std::wstring& title, const std::vector<HwpxItem>& items) {
    std::string header = Part("Contents/header.xml");
    std::string section = Part("Contents/section0.xml");
    std::string content = Part("Contents/content.hpf");
    if (header.empty() || section.empty() || content.empty()) return {};

    // 가운데 맞춤 문단 모양: 0번을 본떠 끝 번호로 덧붙임
    int centerId = 20;
    {
        size_t a = header.find("<hh:paraPr id=\"0\"");
        size_t b = header.find("</hh:paraPr>", a);
        size_t cntAt = header.find("<hh:paraProperties itemCnt=\"");
        if (a != std::string::npos && b != std::string::npos && cntAt != std::string::npos) {
            size_t q0 = cntAt + strlen("<hh:paraProperties itemCnt=\"");
            size_t q1 = header.find('"', q0);
            int cnt = atoi(header.substr(q0, q1 - q0).c_str());
            centerId = cnt;
            std::string pp = header.substr(a, b + strlen("</hh:paraPr>") - a);
            ReplaceFirst(pp, "<hh:paraPr id=\"0\"", "<hh:paraPr id=\"" + std::to_string(cnt) + "\"");
            ReplaceFirst(pp, "horizontal=\"JUSTIFY\"", "horizontal=\"CENTER\"");
            header.replace(q0, q1 - q0, std::to_string(cnt + 1));
            size_t end = header.find("</hh:paraProperties>");
            if (end != std::string::npos) header.insert(end, pp);
        } else {
            centerId = 0;
        }
    }

    docs::ZipWriter zip;
    zip.Add("mimetype", std::string("application/hwp+zip"));
    std::string manifestItems, binList, body;
    int pid = 1, objId = 1700000000, binCount = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        if (it.image.empty()) continue;
        char idBuf[16];
        snprintf(idBuf, sizeof(idBuf), "BIN%04d", (int)i + 1);
        std::string binId = idBuf, file = binId + ".png";
        std::vector<uint8_t> png;
        img::Encode(it.image, img::Format::Png, png);
        zip.Add("BinData/" + file, png);
        manifestItems += "<opf:item id=\"" + binId + "\" href=\"BinData/" + file + "\" media-type=\"image/png\" isEmbeded=\"1\"/>";
        binList += "<hh:binItem id=\"" + std::to_string(binCount++) + "\" Type=\"Embedding\" BinData=\"" + file + "\" Format=\"png\"/>";
        // 크기: 96dpi 기준 1점 = 75 HWPUNIT, 쪽 본문 폭(42520)을 넘지 않게
        long long W = (long long)it.image.w * 75, H = (long long)it.image.h * 75;
        const long long maxW = 42520, maxH = 62000;
        if (it.widthMm > 0) {
            // 정한 너비에 꼭 맞춤 (1mm = 7200/25.4 HWPUNIT)
            long long want = (long long)std::llround(it.widthMm * 7200.0 / 25.4);
            H = std::max(1LL, H * want / std::max(1LL, W));
            W = want;
        } else if (W > maxW) { H = H * maxW / W; W = maxW; }
        if (H > maxH) { W = W * maxH / H; H = maxH; }
        std::string w = std::to_string(W), h = std::to_string(H), id = std::to_string(++objId);
        std::string pic =
            "<hp:pic id=\"" + id + "\" zOrder=\"" + std::to_string(i) + "\" numberingType=\"PICTURE\" textWrap=\"SQUARE\" textFlow=\"BOTH_SIDES\" lock=\"0\""
            " dropcapstyle=\"None\" href=\"\" groupLevel=\"0\" instid=\"" + id + "\" reverse=\"0\">"
            "<hp:offset x=\"0\" y=\"0\"/><hp:orgSz width=\"" + w + "\" height=\"" + h + "\"/><hp:curSz width=\"" + w + "\" height=\"" + h + "\"/>"
            "<hp:flip horizontal=\"0\" vertical=\"0\"/>"
            "<hp:rotationInfo angle=\"0\" centerX=\"" + std::to_string(W / 2) + "\" centerY=\"" + std::to_string(H / 2) + "\" rotateimage=\"1\"/>"
            "<hp:renderingInfo>" + Matrix("transMatrix") + Matrix("scaMatrix") + Matrix("rotMatrix") + "</hp:renderingInfo>"
            "<hp:imgRect><hc:pt0 x=\"0\" y=\"0\"/><hc:pt1 x=\"" + w + "\" y=\"0\"/><hc:pt2 x=\"" + w + "\" y=\"" + h + "\"/><hc:pt3 x=\"0\" y=\"" + h + "\"/></hp:imgRect>"
            "<hp:imgClip left=\"0\" right=\"" + w + "\" top=\"0\" bottom=\"" + h + "\"/>"
            "<hp:inMargin left=\"0\" right=\"0\" top=\"0\" bottom=\"0\"/>"
            "<hp:imgDim dimwidth=\"" + w + "\" dimheight=\"" + h + "\"/>"
            "<hc:img binaryItemIDRef=\"" + binId + "\" bright=\"0\" contrast=\"0\" effect=\"REAL_PIC\" alpha=\"0\"/>"
            "<hp:effects/>"
            "<hp:sz width=\"" + w + "\" widthRelTo=\"ABSOLUTE\" height=\"" + h + "\" heightRelTo=\"ABSOLUTE\" protect=\"0\"/>"
            "<hp:pos treatAsChar=\"1\" affectLSpacing=\"0\" flowWithText=\"1\" allowOverlap=\"0\" holdAnchorAndSO=\"0\" vertRelTo=\"PARA\""
            " horzRelTo=\"COLUMN\" vertAlign=\"TOP\" horzAlign=\"LEFT\" vertOffset=\"0\" horzOffset=\"0\"/>"
            "<hp:outMargin left=\"0\" right=\"0\" top=\"0\" bottom=\"0\"/>"
            "<hp:shapeComment/></hp:pic>";
        body += Paragraph(pid++, centerId, 0, pic + "<hp:t/>");
        if (!it.caption.empty()) body += Paragraph(pid++, centerId, 0, "<hp:t>" + Esc(it.caption) + "</hp:t>");
        if (!it.note.empty()) body += Paragraph(pid++, 0, 0, "<hp:t>" + Esc(it.note) + "</hp:t>");
        body += Paragraph(pid++, 0, 0, "<hp:t/>");
    }
    // 첫 문단(쪽 설정)에 제목을 넣고 줄 배치 정보는 한글이 다시 계산하게 뺌
    ReplaceFirst(section, "<hp:run charPrIDRef=\"0\"><hp:t/></hp:run>", "<hp:run charPrIDRef=\"5\"><hp:t>" + Esc(title) + "</hp:t></hp:run>");
    {
        size_t a = section.find("<hp:linesegarray>");
        size_t b = section.find("</hp:linesegarray>");
        if (a != std::string::npos && b != std::string::npos) section.erase(a, b + strlen("</hp:linesegarray>") - a);
    }
    ReplaceFirst(section, "</hs:sec>", body + "</hs:sec>");
    if (!binList.empty()) {
        std::string list = "<hh:binDataList itemCnt=\"" + std::to_string(binCount) + "\">" + binList + "</hh:binDataList>";
        ReplaceFirst(header, "</hh:refList>", list + "</hh:refList>");
    }
    ReplaceFirst(content, "</opf:manifest>", manifestItems + "</opf:manifest>");
    ReplaceFirst(content, "<opf:title/>", "<opf:title>" + Esc(title) + "</opf:title>");
    ReplaceFirst(content, "synthetic-fixture-author", "FeatherCapture");
    ReplaceFirst(content, "synthetic-fixture-author", "FeatherCapture");

    zip.Add("version.xml", Part("version.xml"));
    zip.Add("Contents/header.xml", header);
    zip.Add("Contents/section0.xml", section);
    zip.Add("Contents/content.hpf", content);
    zip.Add("settings.xml", Part("settings.xml"));
    zip.Add("META-INF/container.xml", Part("META-INF/container.xml"));
    zip.Add("META-INF/container.rdf", Part("META-INF/container.rdf"));
    zip.Add("META-INF/manifest.xml", Part("META-INF/manifest.xml"));
    std::wstring prv = title;
    for (auto& it : items) if (!it.caption.empty()) prv += L"\r\n" + it.caption;
    zip.Add("Preview/PrvText.txt", util::ToUtf8(prv));
    std::string pimg = Part("Preview/PrvImage.png");
    zip.Add("Preview/PrvImage.png", std::vector<uint8_t>(pimg.begin(), pimg.end()));
    return zip.Finish();
}

bool WriteHwpx(const std::wstring& path, const std::wstring& title, const std::vector<HwpxItem>& items) {
    auto data = BuildHwpx(title, items);
    return !data.empty() && img::WriteFileAtomic(path, data);
}

} // namespace docs
