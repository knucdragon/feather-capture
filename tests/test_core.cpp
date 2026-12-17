// 깃털찰칵 — 핵심 기능 자동 시험 (이어 붙이기, PNG 글자 덩어리, ZIP·PDF·HWPX, 개인정보, 색인 검색, 표, 파일 이름)
#include "../src/common.h"
#include "../src/image.h"
#include "../src/stitch.h"
#include "../src/docs.h"
#include "../src/pii.h"
#include "../src/ocr.h"
#include "../src/index.h"
#include "../src/store.h"
#include "../src/settings.h"
#include "../src/gfx.h"
#include "../src/util.h"
#include "../src/annot.h"
#include "../src/imgtools.h"
#include "../src/hwp.h"
#include "../src/pptx.h"
#include "../src/translate.h"
#include "../src/clip.h"
#include "../src/qr.h"
#include <cstdio>
#include <cstring>
#include <cmath>

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, what)                                                         \
    do {                                                                          \
        if (cond) { ++g_pass; }                                                   \
        else { ++g_fail; printf("  실패: %s (%s:%d)\n", what, __FILE__, __LINE__); } \
    } while (0)

void RunOnUi(std::function<void()> fn) { fn(); }

// 줄마다 다른 무늬 (글자처럼 드문드문)
static img::Image MakePage(int w, int h, uint32_t seed) {
    img::Image im(w, h);
    for (int y = 0; y < h; ++y) {
        uint32_t s = (uint32_t)y * 2654435761u ^ seed;
        for (int x = 0; x < w; ++x) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            bool ink = (s & 7) == 0;
            im.at(x, y) = ink ? img::Bgra((uint8_t)(s >> 8), (uint8_t)(y & 255), 40) : 0xFFFFFFFF;
        }
    }
    return im;
}

static bool Same(const img::Image& a, const img::Image& b) {
    return a.w == b.w && a.h == b.h && a.px == b.px;
}

static void TestStitch() {
    printf("■ 스크롤 이어 붙이기\n");
    const int W = 320, H = 400, HEAD = 36, FOOT = 24, C = 2600;
    img::Image page = MakePage(W, C, 7);
    img::Image head = MakePage(W, HEAD, 99), foot = MakePage(W, FOOT, 123);
    const int view = H - HEAD - FOOT;
    auto frame = [&](int s) {
        img::Image f(W, H);
        img::Blit(f, head, 0, 0);
        img::Blit(f, img::Crop(page, {0, s, W, s + view}), 0, HEAD);
        img::Blit(f, foot, 0, H - FOOT);
        return f;
    };
    Stitcher st(false, 100000);
    int s = 0;
    st.Feed(frame(0));
    while (s < C - view) {
        s = std::min(C - view, s + 137);
        st.Feed(frame(s));
    }
    img::Image got = st.Compose();
    img::Image want(W, HEAD + C + FOOT);
    img::Blit(want, head, 0, 0);
    img::Blit(want, page, 0, HEAD);
    img::Blit(want, foot, 0, HEAD + C);
    CHECK(st.Header() == HEAD, "머리글 높이");
    CHECK(st.Footer() == FOOT, "바닥글 높이");
    CHECK(Same(got, want), "고정 머리글·바닥글이 한 번만 들어간 긴 그림");

    // 되감기: 600까지 내렸다가 400으로 올림 → 400까지만
    Stitcher r(false, 100000);
    r.Feed(frame(0));
    r.Feed(frame(300));
    r.Feed(frame(600));
    int sh = 0;
    auto res = r.Feed(frame(400), &sh);
    CHECK(res == Stitcher::Rewound && sh == -200, "되감으면 잘라 냄");
    img::Image g2 = r.Compose();
    CHECK(g2.h == HEAD + 400 + view + FOOT, "되감은 뒤 길이");

    // 같은 화면이면 Same
    CHECK(r.Feed(frame(400)) == Stitcher::Same, "움직임 없음 알아챔");

    // 가로 스크롤
    img::Image wide = img::Transpose(page);
    Stitcher hz(true, 100000);
    for (int x = 0; x <= wide.w - 300; x += 120) hz.Feed(img::Crop(wide, {x, 0, x + 300, wide.h}));
    hz.Feed(img::Crop(wide, {wide.w - 300, 0, wide.w, wide.h}));
    CHECK(Same(hz.Compose(), wide), "가로 스크롤 이어 붙이기");

    // 최대 길이
    Stitcher cap(false, 900);
    Stitcher::Result last = Stitcher::First;
    for (int y = 0; y <= C - view; y += 150) last = cap.Feed(frame(y));
    CHECK(last == Stitcher::Full && cap.Compose().h == 900, "최대 길이에서 멈춤");
}

static void TestPng() {
    printf("■ PNG 안 글자 기록\n");
    img::Image im = MakePage(64, 48, 3);
    std::vector<uint8_t> png;
    CHECK(img::Encode(im, img::Format::Png, png), "PNG 만들기");
    std::string text = "{\"글\":\"SEED LAB 사업계획서\"}";
    CHECK(img::PngSetText(png, "FeatherX:OCR", text), "글자 넣기");
    CHECK(img::PngSetText(png, "FeatherX:OCR", text + "x"), "같은 열쇠말 바꾸기");
    std::string got;
    CHECK(img::PngGetText(png, "FeatherX:OCR", got) && got == text + "x", "글자 읽기");
    std::wstring tmp = util::Join(util::ExpandEnv(L"%TEMP%"), L"fc_test.png");
    CHECK(img::WriteFileAtomic(tmp, png), "파일로 쓰기");
    img::Image back;
    CHECK(img::Load(tmp, back) && Same(back, im), "그림은 그대로");
    DeleteFileW(tmp.c_str());
    // JPG: XMP 안에 기록하고 다시 읽기, 그림은 그대로 열림
    std::vector<uint8_t> jpg;
    CHECK(img::Encode(im, img::Format::Jpg, jpg, 0.9f), "JPG 만들기");
    CHECK(img::SetText(jpg, "FeatherX:Source", "{\"app\":\"chrome & <a>\"}") && img::SetText(jpg, "FeatherX:OCR", text), "JPG에 기록");
    CHECK(img::SetText(jpg, "FeatherX:OCR", text + "y"), "JPG 기록 바꾸기");
    std::string g1, g2;
    CHECK(img::GetText(jpg, "FeatherX:Source", g1) && g1 == "{\"app\":\"chrome & <a>\"}" && img::GetText(jpg, "FeatherX:OCR", g2) && g2 == text + "y",
          "JPG 기록 읽기");
    std::wstring tj = util::Join(util::ExpandEnv(L"%TEMP%"), L"fc_test.jpg");
    img::Image jb;
    CHECK(img::WriteFileAtomic(tj, jpg) && img::Load(tj, jb) && jb.w == im.w && jb.h == im.h, "기록한 JPG도 열림");
    DeleteFileW(tj.c_str());
    CHECK(!img::JpgSetText(jpg, "FeatherX:OCR", std::string(70000, 'a')), "XMP 한도 넘으면 기록 안 함");
    CHECK(img::Crc32((const uint8_t*)"123456789", 9) == 0xCBF43926u, "CRC32");
    std::string h = img::Sha256Hex("abc", 3);
    CHECK(h == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256");
}

static bool WellFormed(const std::string& xml) {
    // 태그 짝 맞춤만 봄 (간단 검사)
    std::vector<std::string> st;
    size_t i = 0;
    while ((i = xml.find('<', i)) != std::string::npos) {
        size_t e = xml.find('>', i);
        if (e == std::string::npos) return false;
        std::string tag = xml.substr(i + 1, e - i - 1);
        i = e + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        if (tag[0] == '/') {
            std::string name = tag.substr(1);
            if (st.empty() || st.back() != name) return false;
            st.pop_back();
            continue;
        }
        bool selfClose = tag.back() == '/';
        std::string name = tag.substr(0, tag.find_first_of(" /"));
        if (!selfClose) st.push_back(name);
    }
    return st.empty();
}

static void TestDocs() {
    printf("■ ZIP·PDF·HWPX\n");
    docs::ZipWriter z;
    z.Add("mimetype", std::string("application/hwp+zip"));
    z.Add("a/b.txt", std::string("hello"));
    auto zip = z.Finish();
    auto names = docs::ZipNames(zip);
    CHECK(names.size() == 2 && names[0] == "mimetype", "ZIP 목록과 순서");
    std::vector<uint8_t> got;
    CHECK(docs::ZipRead(zip, "a/b.txt", got) && std::string(got.begin(), got.end()) == "hello", "ZIP 읽기");

    std::vector<img::Image> pages = {MakePage(600, 400, 1), MakePage(400, 3000, 2)};
    auto pdf = docs::BuildPdf(pages);
    std::string s(pdf.begin(), pdf.end());
    CHECK(s.rfind("%PDF-1.4", 0) == 0, "PDF 머리");
    CHECK(s.find("%%EOF") != std::string::npos, "PDF 끝");
    CHECK(s.find("/Count 1 ") == std::string::npos && s.find("/Type /Pages /Count") != std::string::npos, "PDF 쪽 목록");
    // 긴 그림은 여러 쪽으로
    size_t pagesN = 0, at = 0;
    while ((at = s.find("/Type /Page /Parent", at)) != std::string::npos) { ++pagesN; ++at; }
    CHECK(pagesN >= 3, "긴 그림은 여러 쪽");
    // xref가 가리키는 곳이 객체 시작인지
    size_t xr = s.find("\nxref\n");
    bool xrefOk = xr != std::string::npos;
    if (xrefOk) {
        size_t line = s.find('\n', s.find('\n', xr + 6) + 1) + 1;   // 0번 다음 줄
        for (int k = 1; k <= 3 && xrefOk; ++k) {
            size_t off = std::strtoull(s.substr(line, 10).c_str(), nullptr, 10);
            xrefOk = s.compare(off, std::to_string(k).size() + 6, std::to_string(k) + " 0 obj") == 0;
            line += 20;
        }
    }
    CHECK(xrefOk, "PDF 상호 참조 위치");

    std::vector<docs::HwpxItem> items = {{MakePage(800, 300, 4), L"그림 1. 로그인 화면", L"설명 <특수문자> & 확인"},
                                         {MakePage(200, 200, 5), L"그림 2. 결과", L""}};
    auto hwpx = docs::BuildHwpx(L"단계 캡처 — 시험", items);
    auto hn = docs::ZipNames(hwpx);
    CHECK(!hn.empty() && hn[0] == "mimetype", "HWPX mimetype이 맨 앞");
    std::vector<uint8_t> mt;
    CHECK(docs::ZipRead(hwpx, "mimetype", mt) && std::string(mt.begin(), mt.end()) == "application/hwp+zip", "HWPX mimetype 내용");
    std::vector<uint8_t> sec, head, cont, bin;
    CHECK(docs::ZipRead(hwpx, "Contents/section0.xml", sec), "본문 있음");
    CHECK(docs::ZipRead(hwpx, "Contents/header.xml", head), "머리 있음");
    CHECK(docs::ZipRead(hwpx, "Contents/content.hpf", cont), "목록 있음");
    CHECK(docs::ZipRead(hwpx, "BinData/BIN0001.png", bin) && bin.size() > 100, "그림 들어감");
    std::string ss(sec.begin(), sec.end()), hs(head.begin(), head.end()), cs(cont.begin(), cont.end());
    CHECK(ss.find("binaryItemIDRef=\"BIN0002\"") != std::string::npos, "그림 참조");
    CHECK(ss.find("그림 1. 로그인 화면") != std::string::npos, "캡션");
    CHECK(ss.find("&lt;특수문자&gt; &amp;") != std::string::npos, "특수 문자 바꿈");
    CHECK(hs.find("<hh:binDataList itemCnt=\"2\">") != std::string::npos, "그림 목록");
    CHECK(hs.find("paraProperties itemCnt=\"21\"") != std::string::npos && hs.find("<hh:paraPr id=\"20\"") != std::string::npos, "가운데 문단 모양");
    CHECK(cs.find("href=\"BinData/BIN0001.png\" media-type=\"image/png\" isEmbeded=\"1\"") != std::string::npos, "목록 등록");
    CHECK(WellFormed(ss) && WellFormed(hs) && WellFormed(cs), "XML 짝 맞음");
}

static void TestPii() {
    printf("■ 개인정보 찾기\n");
    auto kinds = [](const std::wstring& line, const std::wstring& ctx = L"") {
        std::wstring k;
        for (auto& s : pii::FindInText(line, ctx)) k += s.kind + L"|";
        return k;
    };
    CHECK(kinds(L"주민번호 900101-1234567") == L"주민등록번호|", "주민등록번호");
    CHECK(kinds(L"주민번호 900101 - 2******") == L"", "가린 번호는 형식이 다르면 안 잡음");
    CHECK(kinds(L"연락처: 010-1234-5678") == L"휴대폰 번호|", "휴대폰");
    CHECK(kinds(L"사무실 053-810-1234") == L"전화번호|", "전화");
    CHECK(kinds(L"사업자등록번호 123-45-67890") == L"사업자등록번호|", "사업자등록번호");
    CHECK(kinds(L"국민은행 123401-04-567890") == L"계좌번호|", "계좌번호(은행 이름 있음)");
    CHECK(kinds(L"문서번호 123401-04-567890") == L"", "은행 말이 없으면 계좌로 보지 않음");
    CHECK(kinds(L"카드 1234-5678-9012-3456") == L"카드번호|", "카드번호");
    CHECK(kinds(L"메일 knuc.dragon@yu.ac.kr 로") == L"이메일|", "이메일");
    CHECK(kinds(L"차량 12가 3456 주차") == L"차량번호|", "차량번호");
    CHECK(kinds(L"작성일 2026-12-07, 금액 1,234,000원") == L"", "날짜·금액은 안 잡음");
    // OCR 결과 → 위치
    ocr::Result r;
    r.words = {{L"연락처", {0, 0, 50, 20}, 0}, {L"010-1234-5678", {60, 0, 200, 20}, 0}, {L"끝", {210, 0, 230, 20}, 0}};
    ocr::BuildLines(r);
    auto hits = pii::Find(r);
    CHECK(hits.size() == 1 && hits[0].rc.left <= 60 && hits[0].rc.right >= 200 && hits[0].rc.left > 40, "가릴 위치");
}

static void TestOcrJsonAndTable() {
    printf("■ 판독 결과 형식·표\n");
    ocr::Result r;
    r.lang = L"ko";
    // 2행 3열 표
    r.words = {{L"이름", {10, 10, 60, 30}, 0}, {L"부서", {200, 10, 250, 30}, 0}, {L"연락처", {400, 10, 470, 30}, 0},
               {L"홍길동", {10, 50, 70, 70}, 1}, {L"기술사업팀", {200, 50, 300, 70}, 1}, {L"053", {400, 50, 440, 70}, 1}};
    ocr::BuildLines(r);
    CHECK(r.lines.size() == 2 && r.lines[0].text == L"이름 부서 연락처", "줄 만들기");
    std::string j = ocr::ToJson(r);
    ocr::Result back;
    CHECK(ocr::FromJson(j, back) && back.words.size() == 6 && back.lang == L"ko" && back.words[4].text == L"기술사업팀" &&
              back.words[5].rc.right == 440,
          "JSON 오가기");
    auto t = ocr::Table(r);
    CHECK(t.size() == 2 && t[0].size() == 3 && t[1][1] == L"기술사업팀", "표 나누기");
    CHECK(ocr::TableTsv(r) == L"이름\t부서\t연락처\r\n홍길동\t기술사업팀\t053\r\n", "TSV");
    CHECK(ocr::TableHtml(r).find("<td>") != std::string::npos, "HTML 표");
    ocr::Result bad;
    CHECK(!ocr::FromJson("{\"w\":[[1,2]]}", bad), "깨진 JSON은 거부");
}

static void TestIndex() {
    printf("■ 공용 색인 검색\n");
    std::wstring db = util::Join(util::ExpandEnv(L"%TEMP%"), L"fc_test_index.db");
    DeleteFileW(db.c_str());
    DeleteFileW((db + L"-wal").c_str());
    DeleteFileW((db + L"-shm").c_str());
    CHECK(idx::OpenAt(db), "색인 열기");
    auto add = [](const wchar_t* path, const wchar_t* text, int64_t t) {
        idx::Rec r;
        r.path = path; r.capturedAt = t; r.app = L"chrome"; r.title = L"제목";
        idx::Upsert(r);
        idx::SetOcr(path, idx::OcrDone, L"ko", text, "");
    };
    add(L"C:\\캡처\\a.png", L"사업계획서 SEED LAB 발표 자료", 3000);
    add(L"C:\\캡처\\b.png", L"SEED 지원과 LAB 운영은 따로", 2000);
    add(L"C:\\캡처\\c.png", L"영남대학교기술지주 기술사업팀", 1000);
    auto paths = [](const std::vector<idx::Rec>& v) {
        std::wstring s;
        for (auto& r : v) s += util::FileName(r.path);
        return s;
    };
    CHECK(paths(idx::Search(L"SEED LAB", 10)) == L"a.png", "띄어 쓴 구절은 붙은 그대로만");
    CHECK(paths(idx::Search(L"seed lab", 10)) == L"a.png", "대소문자 무시");
    CHECK(paths(idx::Search(L"계획", 10)) == L"a.png", "두 글자 검색");
    CHECK(paths(idx::Search(L"기술지주", 10)) == L"c.png", "한글 낱말 가운데");
    CHECK(paths(idx::Search(L"LAB", 10)) == L"a.pngb.png", "세 글자 검색, 최신 순");
    CHECK(paths(idx::Recent(2)) == L"a.pngb.png", "최근 목록");
    CHECK(idx::Rename(L"C:\\캡처\\c.png", L"C:\\새 폴더\\c.png") && paths(idx::Search(L"새 폴더", 10)) == L"c.png", "경로 바꾸기도 검색");
    idx::Rec r;
    CHECK(idx::Get(L"c:\\새 폴더\\C.PNG", r) && r.text.find(L"기술사업팀") != std::wstring::npos, "경로 대소문자 무시");
    CHECK(idx::Remove(L"C:\\캡처\\a.png") && paths(idx::Search(L"SEED LAB", 10)).empty(), "지우면 검색에서도 빠짐");
    idx::Close();
    DeleteFileW(db.c_str());
}

static void TestNames() {
    printf("■ 파일 이름 규칙\n");
    store::Meta m;
    m.app = L"chrome";
    m.title = L"사업계획서: 최종 <수정>?";
    // 2026-12-07 20:35:12 (한국 시각) 근처 — 시간대에 따라 다르므로 형식만 봄
    m.timeMs = 1796643312000LL;
    std::wstring n = store::FileName(L"{날짜}_{시각}_{앱}", m, 7, L"png");
    CHECK(n.size() == wcslen(L"2026-12-07_203512_chrome.png") && n.substr(n.size() - 11) == L"_chrome.png", "기본 규칙");
    std::wstring t = store::FileName(L"{제목} {번호}", m, 7, L"jpg");
    CHECK(t == L"사업계획서 최종 수정 0007.jpg", "쓸 수 없는 글자 바꿈");
    CHECK(store::FileName(L"con", m, 1, L"png") == L"con_.png", "예약 이름 피함");
    CHECK(store::CleanName(L"  a  .. ") == L"a", "끝 점·빈칸 정리");
    // 같은 이름 피하기: 없으면 그대로, 있으면 (2)·(3)
    std::wstring dir = util::Join(util::ExpandEnv(L"%TEMP%"), L"fc_test_names");
    CreateDirectoryW(dir.c_str(), nullptr);
    DeleteFileW(util::Join(dir, L"캡처.png").c_str());
    DeleteFileW(util::Join(dir, L"캡처 (2).png").c_str());
    CHECK(util::UniqueName(dir, L"캡처.png", false) == L"캡처.png", "같은 이름이 없으면 그대로");
    CloseHandle(CreateFileW(util::Join(dir, L"캡처.png").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    CHECK(util::UniqueName(dir, L"캡처.png", false) == L"캡처 (2).png", "있으면 (2)");
    CloseHandle(CreateFileW(util::Join(dir, L"캡처 (2).png").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    CHECK(util::UniqueName(dir, L"캡처.png", false) == L"캡처 (3).png", "있으면 (3)");
    DeleteFileW(util::Join(dir, L"캡처.png").c_str());
    DeleteFileW(util::Join(dir, L"캡처 (2).png").c_str());
}

static void TestImageOps() {
    printf("■ 그림 다루기\n");
    img::Image im(10, 10, 0xFFFF0000);
    img::Fill(im, {2, 2, 5, 5}, 0xFF00FF00);
    CHECK(im.at(3, 3) == 0xFF00FF00 && im.at(6, 6) == 0xFFFF0000, "채우기");
    img::Image c = img::Crop(im, {2, 2, 5, 5});
    CHECK(c.w == 3 && c.h == 3 && c.at(0, 0) == 0xFF00FF00, "자르기");
    img::Image t = img::Transpose(MakePage(7, 5, 9));
    CHECK(t.w == 5 && t.h == 7 && Same(img::Transpose(t), MakePage(7, 5, 9)), "돌리기");
    img::Image p = MakePage(40, 40, 11);
    img::Pixelate(p, {0, 0, 40, 40}, 8);
    CHECK(p.at(0, 0) == p.at(7, 7) && p.at(0, 0) == p.at(3, 5), "모자이크");
    CHECK(img::DiffRatio(MakePage(200, 100, 1), MakePage(200, 100, 1)) == 0.0, "같은 그림 차이 0");
    CHECK(img::DiffRatio(MakePage(200, 100, 1), img::Image(200, 100, 0xFF000000)) > 0.5, "다른 그림 차이 큼");
    img::Image s = img::Scale(MakePage(100, 50, 3), 50, 25);
    CHECK(s.w == 50 && s.h == 25, "크기 바꾸기");
}

#if defined(_MSC_VER)
static void TestOcrEngine() {
    printf("■ 윈도 글자 인식\n");
    if (!ocr::Available()) { printf("  (이 PC에 글자 인식 엔진이 없어 건너뜀)\n"); return; }
    printf("  엔진 언어: %ls, 한국어: %s\n", ocr::EngineLanguage().c_str(), ocr::KoreanAvailable() ? "있음" : "없음");
    // GDI로 글자를 그려 읽어 봄
    const int W = 900, H = 160;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    RECT rc{0, 0, W, H};
    FillRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    HFONT f = CreateFontW(64, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Arial");
    SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, 30, 40, L"FEATHER CAPTURE 2026", 20);
    GdiFlush();
    img::Image im(W, H);
    memcpy(im.px.data(), bits, (size_t)W * H * 4);
    for (auto& p : im.px) p |= 0xFF000000u;
    SelectObject(dc, old);
    DeleteObject(f);
    DeleteObject(bmp);
    DeleteDC(dc);
    auto r = ocr::Recognize(im);
    std::wstring text = util::Upper(r.Text(false));
    printf("  읽은 글: %ls\n", text.c_str());
    CHECK(r.ok && text.find(L"FEATHER") != std::wstring::npos && text.find(L"2026") != std::wstring::npos, "영문·숫자 읽기");
    CHECK(!r.words.empty() && r.words[0].rc.left >= 20 && r.words[0].rc.left <= 50, "낱말 위치");
}
#endif


// AI 편집 모듈 (FeatherCaptureAI.dll 안의 함수를 직접 시험)
extern "C" int FcAi_Version();
extern "C" int FcAi_RemoveBackground(uint32_t* px, int w, int h, int tol);
extern "C" int FcAi_Upscale2x(const uint32_t* src, int w, int h, uint32_t* dst);
extern "C" int FcAi_Inpaint(uint32_t* px, int w, int h, const uint8_t* mask);

static void TestTools() {
    printf("■ 그림 손질·그리기\n");
    // 꾸미기: 여백만큼 커지고, 투명 배경이면 모서리가 투명
    img::Image src(100, 60, 0xFF3182F6);
    fx::DecorOptions o;
    o.padding = 20; o.radius = 10; o.background = 6; o.balance = false; o.shadow = false;
    img::Image d = fx::Decorate(src, o);
    CHECK(d.w == 140 && d.h == 100, "꾸미기 크기");
    CHECK(img::A(d.at(0, 0)) == 0 && img::A(d.at(20, 20)) < 255 && img::A(d.at(70, 50)) == 255, "투명 바탕·둥근 모서리");
    // 자동 균형: 같은 색 테두리 걷기
    img::Image framed(200, 120, 0xFFFFFFFF);
    img::Fill(framed, RECT{60, 30, 140, 90}, 0xFF000000);
    RECT t = fx::TrimUniform(framed);
    CHECK(t.left == 54 && t.top == 24 && t.right == 146 && t.bottom == 96, "같은 색 테두리 걷기");
    // 이어 붙이기·돌리기
    img::Image m = fx::Merge({src, img::Image(50, 40, 0xFF000000)}, true, 5);
    CHECK(m.w == 100 && m.h == 105, "세로 이어 붙이기");
    img::Image mh = fx::Merge({src, img::Image(50, 40, 0xFF000000)}, false, 5);
    CHECK(mh.w == 155 && mh.h == 60, "가로 이어 붙이기");
    img::Image r = fx::Rotate90(MakePage(30, 20, 7), true);
    img::Image back = fx::Rotate90(fx::Rotate90(fx::Rotate90(r, true), true), true);
    CHECK(r.w == 20 && r.h == 30 && Same(back, MakePage(30, 20, 7)), "90도 돌리기");
    // 전후 비교
    img::Image a = MakePage(200, 150, 3), b = a;
    img::Fill(b, RECT{20, 20, 60, 50}, 0xFF000000);
    img::Fill(b, RECT{150, 100, 180, 130}, 0xFF000000);
    double ratio = 0;
    std::vector<RECT> boxes;
    fx::DiffHighlight(a, b, &ratio, &boxes);
    CHECK(boxes.size() == 2 && ratio > 0.03 && ratio < 0.12, "바뀐 곳 두 덩어리");
    // 글자 색 추정
    img::Image tc(40, 20, 0xFFFFFFFF);
    img::Fill(tc, RECT{10, 5, 30, 15}, 0xFF191F28);
    CHECK((fx::TextColor(tc, RECT{0, 0, 40, 20}, 0xFFFFFFFF) & 0xFFFFFF) == 0x191F28, "글자 색 추정");
    // 그리기: 되돌리기·다시 하기·합치기
    annot::Doc doc;
    doc.base = img::Image(80, 60, 0xFFFFFFFF);
    annot::Shape s;
    s.kind = annot::Tool::Mosaic;
    s.pts = {{0, 0}, {40, 30}};
    doc.Push();
    doc.shapes.push_back(s);
    CHECK(doc.CanUndo() && doc.Undo() && doc.shapes.empty() && doc.Redo() && doc.shapes.size() == 1, "되돌리기·다시 하기");
    annot::Shape red;
    red.kind = annot::Tool::Redact;
    red.color = 0x000000;
    red.pts = {{50, 10}, {70, 30}};
    doc.shapes.push_back(red);
    img::Image flat = doc.Flatten();
    CHECK((flat.at(60, 20) & 0xFFFFFF) == 0 && (flat.at(75, 55) & 0xFFFFFF) == 0xFFFFFF, "가리기 합치기");
    // 증빙 띠
    store::Meta meta;
    meta.timeMs = 1765000000000LL;
    meta.url = L"https://example.com";
    img::Image ev = fx::EvidenceBand(img::Image(400, 200, 0xFFFFFFFF), meta, fx::PixelSha(src));
    CHECK(ev.w == 400 && ev.h > 240, "증빙 띠");
    CHECK(fx::PixelSha(src).size() == 64 && fx::PixelSha(src) != fx::PixelSha(d), "점 자료 해시");
}

static void TestAiModule() {
    printf("■ AI 편집 모듈\n");
    CHECK(FcAi_Version() >= 1, "모듈 버전");
    img::Image im(60, 40, 0xFFFFFFFF);
    img::Fill(im, RECT{20, 10, 40, 30}, 0xFFF04452);
    FcAi_RemoveBackground(im.px.data(), im.w, im.h, 24);
    CHECK(img::A(im.at(2, 2)) == 0 && img::A(im.at(30, 20)) == 255, "배경 지우기");
    img::Image src = MakePage(20, 10, 9), up(40, 20, 0);
    CHECK(FcAi_Upscale2x(src.px.data(), 20, 10, up.px.data()) == 1, "2배 키우기");
    img::Image flat(30, 30, 0xFF808080);
    img::Fill(flat, RECT{10, 10, 20, 20}, 0xFFFF0000);
    std::vector<uint8_t> mask(900, 0);
    for (int y = 10; y < 20; ++y) for (int x = 10; x < 20; ++x) mask[y * 30 + x] = 1;
    FcAi_Inpaint(flat.px.data(), 30, 30, mask.data());
    uint32_t c = flat.at(15, 15);
    CHECK(std::abs((int)img::R(c) - 128) < 8 && std::abs((int)img::G(c) - 128) < 8, "지우개(주변으로 채우기)");
}

static void TestHwpPptx() {
    printf("■ 한글 캡션·PowerPoint\n");
    CHECK(hwp::NextFigureNumber(L"") == 1, "첫 그림 번호");
    CHECK(hwp::NextFigureNumber(L"그림 1. 가\r\n그림 3) 나\n그림 표") == 4, "그림 번호 잇기");
    CHECK(hwp::NextFigureNumber(L"그림12. 붙여 씀") == 13, "띄어쓰기 없는 번호");
    CHECK(hwp::DpmForWidth(400) == 3780, "작은 그림은 96DPI");
    CHECK(hwp::DpmForWidth(1920) > 3780 && 1920.0 / hwp::DpmForWidth(1920) * 1000.0 <= 160.5, "큰 그림은 쪽 너비에 맞춤");
    std::vector<docs::HwpxItem> items = {{MakePage(80, 50, 1), L"1. '저장' 단추 누르기", L"설명 & <확인>"}, {MakePage(40, 90, 2), L"2. 끝", L""}};
    auto zip = docs::BuildPptx(L"단계 캡처", items);
    auto names = docs::ZipNames(zip);
    auto has = [&](const char* n) { return std::find(names.begin(), names.end(), n) != names.end(); };
    CHECK(has("[Content_Types].xml") && has("ppt/presentation.xml") && has("ppt/slides/slide2.xml") && has("ppt/media/image1.png") &&
              has("ppt/theme/theme1.xml") && has("ppt/slideLayouts/slideLayout1.xml"), "PowerPoint 묶음 구성");
    std::vector<uint8_t> slide;
    CHECK(docs::ZipRead(zip, "ppt/slides/slide1.xml", slide), "쪽 꺼내기");
    std::string xs(slide.begin(), slide.end());
    CHECK(xs.find("&amp; &lt;확인&gt;") != std::string::npos && xs.find("r:embed=\"rId2\"") != std::string::npos, "글 상자·그림 연결");
}

static void TestNewTools() {
    printf("■ 말풍선·돋보기·스포트라이트·워터마크·편집 기록\n");
    using annot::Tool;
    // 돋보기: 배율·렌즈 자리
    annot::Doc d;
    d.base = img::Image(300, 200, 0xFFFFFFFF);
    img::Fill(d.base, RECT{25, 25, 45, 45}, 0xFFF04452);
    annot::Shape m;
    m.kind = Tool::Magnify; m.color = 0x3182F6; m.width = 4;
    m.pts = {{20, 20}, {50, 50}};
    annot::PlaceLens(m, 300, 200);
    float R = annot::MagnifyRadius(m);
    D2D1_RECT_F q = annot::MagnifySource(m);
    CHECK(m.pts.size() == 3 && m.zoom >= 2.f, "돋보기 배율");
    CHECK(m.pts[2].x - R >= 0 && m.pts[2].x + R <= 300 && m.pts[2].y - R >= 0 && m.pts[2].y + R <= 200, "렌즈가 그림 안");
    CHECK(m.pts[2].x - R >= q.right, "렌즈는 원래 구역 옆");
    d.shapes.push_back(m);
    img::Image flat = d.Flatten();
    uint32_t lc = flat.at((int)m.pts[2].x, (int)m.pts[2].y);
    CHECK(img::R(lc) > 200 && img::G(lc) < 120, "렌즈 가운데에 원래 구역이 크게 보임");
    CHECK((flat.at(290, 190) & 0xFFFFFF) == 0xFFFFFF, "렌즈 밖은 그대로");
    // 스포트라이트
    annot::Doc sd;
    sd.base = img::Image(100, 100, 0xFFFFFFFF);
    annot::Shape sp;
    sp.kind = Tool::Spotlight;
    sp.pts = {{20, 20}, {60, 60}};
    sd.shapes.push_back(sp);
    img::Image sf = sd.Flatten();
    CHECK((sf.at(40, 40) & 0xFFFFFF) == 0xFFFFFF && img::R(sf.at(90, 90)) < 160, "스포트라이트: 고른 곳만 밝게");
    // 말풍선
    annot::Shape c;
    c.kind = Tool::Callout; c.fontSize = 20; c.text = L"안녕\n둘째 줄";
    c.pts = {{10, 190}, {60, 20}};
    D2D1_RECT_F cb = annot::CalloutBox(c), cbd = c.Bounds();
    CHECK(cb.left == 60 && cb.top == 20 && cb.right - cb.left > 40 && cb.bottom - cb.top > 40, "말풍선 상자는 글에 맞춤");
    CHECK(cbd.left <= 10 && cbd.bottom >= 190, "말풍선 범위에 꼬리 끝 포함");
    annot::Doc cd;
    cd.base = img::Image(300, 220, 0xFF000000);
    cd.shapes.push_back(c);
    img::Image cf = cd.Flatten();
    CHECK((cf.at((int)cb.right - 4, (int)(cb.top + cb.bottom) / 2) & 0xFFFFFF) == 0xFFFFFF, "말풍선 안은 흰 바탕");
    // 워터마크: 어두운 그림엔 흰 글자, 오른쪽 아래 안쪽
    annot::Shape wm = annot::MakeWatermark(img::Image(400, 300, 0xFF101010), L"㈜영남대학교기술지주 · 2026.12.10", 0);
    D2D1_RECT_F wb = wm.Bounds();
    CHECK(wm.color == 0xFFFFFF && wb.right <= 401 && wb.bottom <= 301 && wb.left > 150 && wb.top > 200, "워터마크 자리·글자색");
    // 편집 기록 글로 바꾸기·되살리기
    annot::Doc sdoc;
    sdoc.base = img::Image(50, 40, 0xFFFFFFFF);
    annot::Shape t;
    t.kind = Tool::Text; t.text = L"줄\t바꿈\n\\끝"; t.color = 0x15C47E; t.fontSize = 30.5f; t.pts = {{3.25f, 7.5f}};
    sdoc.shapes = {m, t, c, sp, wm};
    sdoc.shapes[3].fill = true;
    sdoc.nextNumber = 4;
    std::string ser = annot::Serialize(sdoc, "열쇠");
    annot::Doc back;
    std::string key;
    bool ok = annot::Deserialize(ser, back, key) && key == "열쇠" && back.shapes.size() == 5 && back.nextNumber == 4;
    ok = ok && back.shapes[1].text == t.text && back.shapes[1].kind == Tool::Text && std::fabs(back.shapes[1].pts[0].x - 3.25f) < 0.01f &&
         std::fabs(back.shapes[1].fontSize - 30.5f) < 0.01f && back.shapes[1].color == 0x15C47E;
    ok = ok && back.shapes[0].pts.size() == 3 && std::fabs(back.shapes[0].zoom - m.zoom) < 0.01f && back.shapes[3].fill && back.shapes[4].kind == Tool::Watermark;
    CHECK(ok, "도형 기록 글로 바꾸고 되살리기");
    CHECK(!annot::Deserialize("FXL1\ns 99 0 0 0 0 0 0 1 0 0\t\n", back, key) && !annot::Deserialize("엉뚱한 글", back, key), "잘못된 기록은 읽지 않음");
    // 파일과 따로 보관한 바탕 그림·도형 기록
    wchar_t tmpDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpDir);
    std::wstring file = util::Join(tmpDir, L"fc_layers_test.png");
    annot::Doc ld;
    ld.base = MakePage(120, 80, 11);
    annot::Shape box;
    box.kind = Tool::Rect; box.pts = {{10, 10}, {60, 50}};
    ld.shapes.push_back(box);
    img::Image lflat = ld.Flatten();
    CHECK(img::Save(lflat, file, img::Format::Png) && annot::SaveLayers(file, ld, lflat) && store::HasLayers(file), "편집 기록 보관");
    annot::Doc lo;
    CHECK(img::Load(file, lo.base) && annot::LoadLayers(file, lo) && lo.shapes.size() == 1 && Same(lo.base, ld.base), "다시 열면 바탕 그림·도형 되살림");
    // 파일을 밖에서 고치면 기록은 쓰지 않음
    img::Save(MakePage(120, 80, 12), file, img::Format::Png);
    annot::Doc lo2;
    CHECK(img::Load(file, lo2.base) && !annot::LoadLayers(file, lo2) && lo2.shapes.empty(), "밖에서 고친 파일은 기록을 쓰지 않음");
    annot::Doc empty;
    empty.base = ld.base;
    annot::SaveLayers(file, empty, ld.base);
    CHECK(!store::HasLayers(file), "도형이 없으면 기록을 지움");
    DeleteFileW(file.c_str());
    // 찍은 구역 기록 (같은 자리 다시 찍기)
    store::Meta sm;
    sm.app = L"chrome"; sm.title = L"주간 보고"; sm.timeMs = 1765000000000LL; sm.region = {-1920, 10, -900, 700};
    std::vector<uint8_t> png;
    img::Encode(img::Image(4, 4, 0xFFFFFFFF), img::Format::Png, png);
    img::SetText(png, "FeatherX:Source", store::SourceJson(sm));
    std::wstring sfile = util::Join(tmpDir, L"fc_region_test.png");
    img::WriteFileAtomic(sfile, png);
    store::Meta rm;
    CHECK(store::ReadSource(sfile, rm) && rm.HasRegion() && rm.region.left == -1920 && rm.region.bottom == 700 && rm.title == L"주간 보고", "찍은 구역 기록·읽기");
    DeleteFileW(sfile.c_str());
    // 한글: 정한 너비에 꼭 맞춤
    CHECK(std::fabs(1500.0 / hwp::DpmForExact(1500, 150) * 1000.0 - 150.0) < 0.2, "한글 그림 너비 150mm");
    CHECK(hwp::DpmForExact(400, 0) == hwp::DpmForWidth(400), "너비 0은 쪽 너비 맞춤");
    docs::HwpxItem hx;
    hx.image = MakePage(300, 100, 4);
    hx.widthMm = 75;
    auto hz = docs::BuildHwpx(L"너비", {hx});
    std::vector<uint8_t> sec;
    docs::ZipRead(hz, "Contents/section0.xml", sec);
    std::string ss(sec.begin(), sec.end());
    CHECK(ss.find("curSz width=\"21260\"") != std::string::npos, "HWPX 그림 너비 75mm");
}

static void TestBasicSettings() {
    printf("■ 기본 동작 설정 (실행하면·영역을 고르면·캡처하면·창을 닫으면·처음 설정)\n");
    std::wstring ini = util::Join(Settings::Dir(), L"settings.ini");
    std::vector<uint8_t> keep;
    bool had = img::ReadFileBytes(ini, keep);
    Settings a;
    a.Load();
    a.launchAction = 2; a.afterSelect = 1; a.afterCapture = 3; a.closeAction = 1; a.setupVer = 1;
    a.Save();
    Settings b;
    b.Load();
    CHECK(b.launchAction == 2 && b.afterSelect == 1 && b.afterCapture == 3 && b.closeAction == 1 && b.setupVer == 1, "기본 동작 저장·읽기");
    // 엉뚱한 값은 범위 안으로
    std::string bad = "launchAction=9\nafterSelect=-3\nafterCapture=7\ncloseAction=5\n";
    img::WriteFileAtomic(ini, std::vector<uint8_t>(bad.begin(), bad.end()));
    Settings c;
    c.Load();
    CHECK(c.launchAction == 4 && c.afterSelect == 0 && c.afterCapture == 3 && c.closeAction == 1 && c.setupVer == 0, "범위 밖 값은 고쳐 읽음");
    Settings d;
    CHECK(d.launchAction == 0 && d.afterSelect == 0 && d.afterCapture == 0 && d.closeAction == 0 && d.setupVer == 0, "처음 값: 영역·도구 막대·편집 창·알림 영역");
    if (had) img::WriteFileAtomic(ini, keep);
    else DeleteFileW(ini.c_str());
}

static void TestJsonClip() {
    printf("■ 번역 응답·클립보드 형식\n");
    CHECK(tr::JsonString(L"가\"\\\n") == "\"가\\\"\\\\\\n\"", "JSON 문자열 만들기");
    auto v = tr::JsonStrings("{\"translatedText\":[\"안녕\",\"a\\\"b\",\"\\uD55C\"]}", "translatedText");
    CHECK(v.size() == 3 && v[0] == L"안녕" && v[1] == L"a\"b" && v[2] == L"한", "번역 결과 배열 읽기");
    auto d = tr::JsonStrings("{\"translations\":[{\"detected\":\"EN\",\"text\":\"하나\"},{\"text\":\"둘\"}]}", "text");
    CHECK(d.size() == 2 && d[1] == L"둘", "DeepL 응답 읽기");
    std::string h = clip::HtmlClipboard("<table><tr><td>1</td></tr></table>");
    int sf = atoi(h.c_str() + h.find("StartFragment:") + 14), ef = atoi(h.c_str() + h.find("EndFragment:") + 12);
    CHECK(h.substr(sf, ef - sf) == "<table><tr><td>1</td></tr></table>", "HTML 클립보드 위치");
    CHECK(qr::IsUrl(L"HTTPS://a.kr") && !qr::IsUrl(L"ftp://a"), "주소 판별");
    CHECK(qr::Decode(img::Image(100, 100, 0xFFFFFFFF)).empty(), "QR 없는 그림");
}

int wmain() {
    SetConsoleOutputCP(CP_UTF8);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    gfx::Init();
    TestStitch();
    TestPng();
    TestDocs();
    TestPii();
    TestOcrJsonAndTable();
    TestIndex();
    TestNames();
    TestImageOps();
    TestTools();
    TestAiModule();
    TestHwpPptx();
    TestNewTools();
    TestBasicSettings();
    TestJsonClip();
#if defined(_MSC_VER)
    TestOcrEngine();
#endif
    printf("\n통과 %d · 실패 %d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
