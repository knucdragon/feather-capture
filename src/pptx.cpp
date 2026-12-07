#include "pptx.h"
#include "util.h"

namespace docs {

namespace {

const char* kNs = "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
                  "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
                  "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\"";
const char* kHead = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n";
const long long SW = 12192000, SH = 6858000;   // 16:9

std::string Esc(const std::wstring& w) {
    std::string s = util::ToUtf8(w), o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        default:
            if ((unsigned char)c < 0x20 && c != '\t' && c != '\n' && c != '\r') break;
            o += c;
        }
    }
    return o;
}

std::string Theme() {
    std::string s = kHead;
    s += "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"FeatherX\"><a:themeElements>"
         "<a:clrScheme name=\"FeatherX\">"
         "<a:dk1><a:srgbClr val=\"191F28\"/></a:dk1><a:lt1><a:srgbClr val=\"FFFFFF\"/></a:lt1>"
         "<a:dk2><a:srgbClr val=\"333D4B\"/></a:dk2><a:lt2><a:srgbClr val=\"F2F4F6\"/></a:lt2>"
         "<a:accent1><a:srgbClr val=\"3182F6\"/></a:accent1><a:accent2><a:srgbClr val=\"F04452\"/></a:accent2>"
         "<a:accent3><a:srgbClr val=\"15C47E\"/></a:accent3><a:accent4><a:srgbClr val=\"FF8A00\"/></a:accent4>"
         "<a:accent5><a:srgbClr val=\"8B5CF6\"/></a:accent5><a:accent6><a:srgbClr val=\"FFC800\"/></a:accent6>"
         "<a:hlink><a:srgbClr val=\"3182F6\"/></a:hlink><a:folHlink><a:srgbClr val=\"8B5CF6\"/></a:folHlink></a:clrScheme>"
         "<a:fontScheme name=\"FeatherX\">"
         "<a:majorFont><a:latin typeface=\"Paperlogy\"/><a:ea typeface=\"Paperlogy\"/><a:cs typeface=\"\"/></a:majorFont>"
         "<a:minorFont><a:latin typeface=\"Pretendard\"/><a:ea typeface=\"Pretendard\"/><a:cs typeface=\"\"/></a:minorFont></a:fontScheme>"
         "<a:fmtScheme name=\"FeatherX\"><a:fillStyleLst>"
         "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
         "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:fillStyleLst><a:lnStyleLst>"
         "<a:ln w=\"6350\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln>"
         "<a:ln w=\"12700\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln>"
         "<a:ln w=\"19050\"><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:ln></a:lnStyleLst>"
         "<a:effectStyleLst><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle>"
         "<a:effectStyle><a:effectLst/></a:effectStyle></a:effectStyleLst><a:bgFillStyleLst>"
         "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
         "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:bgFillStyleLst></a:fmtScheme></a:themeElements>"
         "<a:objectDefaults/><a:extraClrSchemeLst/></a:theme>";
    return s;
}

std::string EmptyTree() {
    return "<p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>"
           "<p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>";
}

std::string Master() {
    std::string s = kHead;
    s += std::string("<p:sldMaster ") + kNs + "><p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg>" + EmptyTree() +
         "</p:spTree></p:cSld>"
         "<p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" "
         "accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/>"
         "<p:sldLayoutIdLst><p:sldLayoutId id=\"2147483649\" r:id=\"rId1\"/></p:sldLayoutIdLst>"
         "<p:txStyles><p:titleStyle><a:lvl1pPr><a:defRPr sz=\"2800\"><a:latin typeface=\"+mj-lt\"/><a:ea typeface=\"+mj-ea\"/></a:defRPr></a:lvl1pPr></p:titleStyle>"
         "<p:bodyStyle><a:lvl1pPr><a:defRPr sz=\"1800\"><a:latin typeface=\"+mn-lt\"/><a:ea typeface=\"+mn-ea\"/></a:defRPr></a:lvl1pPr></p:bodyStyle>"
         "<p:otherStyle><a:lvl1pPr><a:defRPr sz=\"1800\"><a:latin typeface=\"+mn-lt\"/><a:ea typeface=\"+mn-ea\"/></a:defRPr></a:lvl1pPr></p:otherStyle>"
         "</p:txStyles></p:sldMaster>";
    return s;
}

std::string Layout() {
    std::string s = kHead;
    s += std::string("<p:sldLayout ") + kNs + " type=\"blank\" preserve=\"1\"><p:cSld name=\"빈 화면\">" + EmptyTree() +
         "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>";
    return s;
}

std::string Rels(const std::vector<std::pair<std::string, std::string>>& items) {
    std::string s = kHead;
    s += "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
    int i = 1;
    for (auto& it : items)
        s += "<Relationship Id=\"rId" + std::to_string(i++) + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" +
             it.first + "\" Target=\"" + it.second + "\"/>";
    return s + "</Relationships>";
}

std::string TextBox(int id, const char* name, long long x, long long y, long long w, long long h, const std::wstring& text, int sz, bool bold,
                    bool title, const char* color) {
    std::string font = title ? "+mj-ea" : "+mn-ea", latin = title ? "+mj-lt" : "+mn-lt";
    std::string s = "<p:sp><p:nvSpPr><p:cNvPr id=\"" + std::to_string(id) + "\" name=\"" + name + "\"/><p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr>"
                    "<p:spPr><a:xfrm><a:off x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(y) + "\"/><a:ext cx=\"" + std::to_string(w) +
                    "\" cy=\"" + std::to_string(h) + "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/></p:spPr>"
                    "<p:txBody><a:bodyPr wrap=\"square\" lIns=\"0\" tIns=\"0\" rIns=\"0\" bIns=\"0\" anchor=\"" + std::string(title ? "b" : "t") +
                    "\"><a:normAutofit/></a:bodyPr><a:lstStyle/>";
    // 줄마다 문단
    std::wstring line;
    auto para = [&](const std::wstring& t) {
        s += "<a:p><a:r><a:rPr lang=\"ko-KR\" altLang=\"en-US\" sz=\"" + std::to_string(sz) + "\"" + (bold ? " b=\"1\"" : "") +
             " dirty=\"0\"><a:solidFill><a:srgbClr val=\"" + color + "\"/></a:solidFill><a:latin typeface=\"" + latin + "\"/><a:ea typeface=\"" + font +
             "\"/></a:rPr><a:t>" + Esc(t) + "</a:t></a:r></a:p>";
    };
    for (wchar_t c : text) {
        if (c == L'\n') { para(line); line.clear(); }
        else if (c != L'\r') line += c;
    }
    para(line);
    return s + "</p:txBody></p:sp>";
}

} // namespace

std::vector<uint8_t> BuildPptx(const std::wstring& title, const std::vector<HwpxItem>& items) {
    ZipWriter z;
    size_t n = items.size();
    std::string ct = kHead;
    ct += "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
          "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
          "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
          "<Default Extension=\"png\" ContentType=\"image/png\"/>"
          "<Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>"
          "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml\"/>"
          "<Override PartName=\"/ppt/slideMasters/slideMaster1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slideMaster+xml\"/>"
          "<Override PartName=\"/ppt/slideLayouts/slideLayout1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slideLayout+xml\"/>"
          "<Override PartName=\"/ppt/theme/theme1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.theme+xml\"/>"
          "<Override PartName=\"/ppt/presProps.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.presProps+xml\"/>"
          "<Override PartName=\"/ppt/viewProps.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.viewProps+xml\"/>"
          "<Override PartName=\"/ppt/tableStyles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.tableStyles+xml\"/>"
          "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
          "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>";
    for (size_t i = 1; i <= n; ++i)
        ct += "<Override PartName=\"/ppt/slides/slide" + std::to_string(i) +
              ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.presentationml.slide+xml\"/>";
    ct += "</Types>";
    z.Add("[Content_Types].xml", ct);
    z.Add("_rels/.rels", std::string(kHead) +
                             "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                             "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"ppt/presentation.xml\"/>"
                             "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
                             "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties\" Target=\"docProps/app.xml\"/>"
                             "</Relationships>");
    z.Add("docProps/core.xml", std::string(kHead) +
                                   "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
                                   "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" "
                                   "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>" + Esc(title) +
                                   "</dc:title><dc:creator>깃털 캡처</dc:creator></cp:coreProperties>");
    z.Add("docProps/app.xml", std::string(kHead) +
                                  "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>깃털 캡처</Application>"
                                  "<Slides>" + std::to_string(n) + "</Slides></Properties>");
    // 발표 자료
    std::string pres = kHead;
    pres += std::string("<p:presentation ") + kNs + " saveSubsetFonts=\"1\"><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" r:id=\"rId1\"/></p:sldMasterIdLst><p:sldIdLst>";
    for (size_t i = 0; i < n; ++i) pres += "<p:sldId id=\"" + std::to_string(256 + i) + "\" r:id=\"rId" + std::to_string(2 + i) + "\"/>";
    pres += "</p:sldIdLst><p:sldSz cx=\"" + std::to_string(SW) + "\" cy=\"" + std::to_string(SH) + "\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/>"
            "<p:defaultTextStyle><a:lvl1pPr><a:defRPr lang=\"ko-KR\"/></a:lvl1pPr></p:defaultTextStyle></p:presentation>";
    z.Add("ppt/presentation.xml", pres);
    std::vector<std::pair<std::string, std::string>> rels = {{"slideMaster", "slideMasters/slideMaster1.xml"}};
    for (size_t i = 0; i < n; ++i) rels.push_back({"slide", "slides/slide" + std::to_string(i + 1) + ".xml"});
    rels.push_back({"theme", "theme/theme1.xml"});
    rels.push_back({"presProps", "presProps.xml"});
    rels.push_back({"viewProps", "viewProps.xml"});
    rels.push_back({"tableStyles", "tableStyles.xml"});
    z.Add("ppt/_rels/presentation.xml.rels", Rels(rels));
    z.Add("ppt/presProps.xml", std::string(kHead) + "<p:presentationPr " + kNs + "/>");
    z.Add("ppt/viewProps.xml", std::string(kHead) + "<p:viewPr " + kNs + "><p:normalViewPr><p:restoredLeft sz=\"15620\"/><p:restoredTop sz=\"94660\"/></p:normalViewPr><p:gridSpacing cx=\"76200\" cy=\"76200\"/></p:viewPr>");
    z.Add("ppt/tableStyles.xml", std::string(kHead) +
                                     "<a:tblStyleLst xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" def=\"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}\"/>");
    z.Add("ppt/theme/theme1.xml", Theme());
    z.Add("ppt/slideMasters/slideMaster1.xml", Master());
    z.Add("ppt/slideMasters/_rels/slideMaster1.xml.rels", Rels({{"slideLayout", "../slideLayouts/slideLayout1.xml"}, {"theme", "../theme/theme1.xml"}}));
    z.Add("ppt/slideLayouts/slideLayout1.xml", Layout());
    z.Add("ppt/slideLayouts/_rels/slideLayout1.xml.rels", Rels({{"slideMaster", "../slideMasters/slideMaster1.xml"}}));
    // 쪽
    const long long M = 457200;
    for (size_t i = 0; i < n; ++i) {
        const auto& it = items[i];
        std::string num = std::to_string(i + 1);
        std::vector<uint8_t> png;
        img::Encode(it.image, img::Format::Png, png);
        z.Add("ppt/media/image" + num + ".png", png);
        bool hasNote = !it.note.empty();
        long long titleH = 640000, top = M + titleH + 120000, bottom = SH - M - (hasNote ? 640000 : 0);
        long long boxW = SW - M * 2, boxH = bottom - top;
        double k = std::min((double)boxW / std::max(1, it.image.w), (double)boxH / std::max(1, it.image.h));
        long long w = (long long)(it.image.w * k), h = (long long)(it.image.h * k);
        long long x = (SW - w) / 2, y = top + (boxH - h) / 2;
        std::string s = kHead;
        s += std::string("<p:sld ") + kNs + "><p:cSld>" + EmptyTree();
        std::wstring cap = it.caption.empty() ? title : it.caption;
        s += TextBox(2, "제목", M, M, SW - M * 2, titleH, cap, 2400, true, true, "191F28");
        s += "<p:pic><p:nvPicPr><p:cNvPr id=\"3\" name=\"그림 " + num + "\"/><p:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr><p:nvPr/></p:nvPicPr>"
             "<p:blipFill><a:blip r:embed=\"rId2\"/><a:stretch><a:fillRect/></a:stretch></p:blipFill>"
             "<p:spPr><a:xfrm><a:off x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(y) + "\"/><a:ext cx=\"" + std::to_string(w) + "\" cy=\"" +
             std::to_string(h) + "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom>"
             "<a:ln w=\"9525\"><a:solidFill><a:srgbClr val=\"D1D6DB\"/></a:solidFill></a:ln></p:spPr></p:pic>";
        if (hasNote) s += TextBox(4, "설명", M, SH - M - 560000, SW - M * 2, 560000, it.note, 1600, false, false, "4E5968");
        s += "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>";
        z.Add("ppt/slides/slide" + num + ".xml", s);
        z.Add("ppt/slides/_rels/slide" + num + ".xml.rels",
              Rels({{"slideLayout", "../slideLayouts/slideLayout1.xml"}, {"image", "../media/image" + num + ".png"}}));
    }
    return z.Finish();
}

bool WritePptx(const std::wstring& path, const std::wstring& title, const std::vector<HwpxItem>& items) {
    auto data = BuildPptx(title, items);
    return !data.empty() && img::WriteFileAtomic(path, data);
}

} // namespace docs
