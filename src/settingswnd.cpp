#include "settingswnd.h"
#include "gfx.h"
#include "settings.h"
#include "store.h"
#include "ocr.h"
#include "ocrq.h"
#include "index.h"
#include "toast.h"
#include "ui.h"
#include "prompt.h"
#include "util.h"
#include "translate.h"
#include "aitools.h"

namespace settingswnd {

static std::function<void()> g_apply;
static std::function<void(bool)> g_suspend;
void SetApplyHandler(std::function<void()> fn) { g_apply = std::move(fn); }
void SetSuspendHandler(std::function<void(bool)> fn) { g_suspend = std::move(fn); }

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool AutoStart() {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD sz = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, APP_ID, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS;
}

void SetAutoStart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring v = L"\"" + std::wstring(exe) + L"\" /tray";
        RegSetValueExW(k, APP_ID, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, APP_ID);
    }
    RegCloseKey(k);
}

namespace {

using namespace gfx;

enum class K { Header, Toggle, Choice, Text, Button, Info, Hotkey };

struct Row {
    K kind = K::Info;
    std::wstring label, desc;
    std::function<bool()> getB;
    std::function<void(bool)> setB;
    std::vector<std::wstring> options;
    std::function<int()> getI;
    std::function<void(int)> setI;
    std::function<std::wstring()> getS;
    std::function<void(const std::wstring&)> setS;
    std::function<void()> click;
    std::wstring buttonText;
    int cmd = 0;
    bool password = false;
    bool primary = false;      // 눈에 띄는 파란 단추
    HWND edit = nullptr;
};

const wchar_t* kPages[] = {L"기본 동작", L"저장", L"캡처", L"단축키", L"글자 인식", L"개인정보", L"보관함·되감기", L"번역", L"일반"};
const wchar_t* kPageEmoji[] = {L"1FAB6", L"1F4BE", L"1F4F7", L"2328", L"1F50D", L"1F6E1", L"1F5C2", L"1F310", L"2699"};
const int kPageCount = PageCount;
static_assert(sizeof(kPages) / sizeof(kPages[0]) == PageCount, "쪽 이름 수");

void Changed() {
    Cfg().Save();
    if (g_apply) g_apply();
}

Row Head(const std::wstring& t) { Row r; r.kind = K::Header; r.label = t; return r; }
Row Tog(const std::wstring& l, const std::wstring& d, bool& ref) {
    Row r; r.kind = K::Toggle; r.label = l; r.desc = d;
    bool* p = &ref;
    r.getB = [p] { return *p; };
    r.setB = [p](bool v) { *p = v; Changed(); };
    return r;
}
Row Choice(const std::wstring& l, const std::wstring& d, std::vector<std::wstring> opts, std::function<int()> get, std::function<void(int)> set) {
    Row r; r.kind = K::Choice; r.label = l; r.desc = d; r.options = std::move(opts); r.getI = std::move(get);
    r.setI = [set](int v) { set(v); Changed(); };
    return r;
}
Row ChoiceRef(const std::wstring& l, const std::wstring& d, std::vector<std::wstring> opts, int& ref) {
    int* p = &ref;
    return Choice(l, d, std::move(opts), [p] { return *p; }, [p](int v) { *p = v; });
}
// 값 목록에서 고르기 (보이는 글 ↔ 실제 값)
Row ChoiceVals(const std::wstring& l, const std::wstring& d, std::vector<std::wstring> opts, std::vector<int> vals, int& ref) {
    int* p = &ref;
    return Choice(l, d, std::move(opts),
                  [p, vals] { for (size_t i = 0; i < vals.size(); ++i) if (vals[i] == *p) return (int)i; return 0; },
                  [p, vals](int i) { if (i >= 0 && i < (int)vals.size()) *p = vals[i]; });
}
Row TextRow(const std::wstring& l, const std::wstring& d, std::function<std::wstring()> get, std::function<void(const std::wstring&)> set, bool pw = false) {
    Row r; r.kind = K::Text; r.label = l; r.desc = d; r.getS = std::move(get); r.password = pw;
    r.setS = [set](const std::wstring& v) { set(v); Changed(); };
    return r;
}
Row Button(const std::wstring& l, const std::wstring& d, const std::wstring& bt, std::function<void()> click) {
    Row r; r.kind = K::Button; r.label = l; r.desc = d; r.buttonText = bt; r.click = std::move(click);
    return r;
}
Row Info(const std::wstring& l, const std::wstring& d) { Row r; r.kind = K::Info; r.label = l; r.desc = d; return r; }
Row HotkeyRow(int cmd) { Row r; r.kind = K::Hotkey; r.label = CmdName(cmd); r.cmd = cmd; return r; }
Row AutoStartRow() {
    Row r;
    r.kind = K::Toggle;
    r.label = L"윈도를 켜면 깃털찰칵 실행";
    r.desc = L"알림 영역에서 기다려 단축키·PrtScn이 언제든 먹힘";
    r.getB = [] { return AutoStart(); };
    r.setB = [](bool v) { SetAutoStart(v); };
    return r;
}

class Win;
Win* g_win = nullptr;

class Win : public D2DWindow {
public:
    int page = 0;
    std::vector<Row> rows;
    float scrollY = 0;
    int listening = 0;   // 단축키 받는 중인 명령
    bool welcome = false;                 // 처음 설정 (왼쪽 목록 없이 한 쪽)
    std::function<void()> onDone;         // 처음 설정을 닫으면

    bool Create(int p, bool wel = false) {
        page = p;
        welcome = wel;
        POINT c;
        GetCursorPos(&c);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        RECT wa = mi.rcWork;
        float s = DpiScale(nullptr);
        int w = (int)(880 * s), h = std::min((int)(700 * s), (int)(wa.bottom - wa.top - 40));
        if (welcome) {
            w = (int)(720 * s);
            h = std::min((int)(820 * s), (int)(wa.bottom - wa.top - 40));
        }
        if (!CreateTop(welcome ? L"깃털찰칵 시작하기" : L"설정 — 깃털찰칵", WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, 0, nullptr, wa.left + (wa.right - wa.left - w) / 2,
                       wa.top + (wa.bottom - wa.top - h) / 2, w, h))
            return false;
        EnsureGdiFonts();
        font_ = CreateFontW(-PxI(13.5f), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, BodyFont());
        Build();
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        return true;
    }

    void Build() {
        for (auto& r : rows) if (r.edit) DestroyWindow(r.edit);
        rows.clear();
        scrollY = 0;
        if (listening) Listen(0);
        auto& c = Cfg();
        if (welcome) { BasicRows(true); FinishBuild(); return; }
        switch (page) {
        case PageBasic: BasicRows(false); break;
        case PageSave:
            rows.push_back(Head(L"저장 폴더"));
            rows.push_back(Button(L"캡처를 저장할 폴더", c.SaveFolder(), L"바꾸기", [this] { PickFolder(); }));
            rows.push_back(ChoiceRef(L"하위 폴더", L"저장 폴더 안을 나누는 방법", {L"나누지 않음", L"월별 (2026-12)", L"날짜별 (2026-12-07)", L"앱별 (chrome)"}, c.subfolder));
            rows.push_back(TextRow(L"파일 이름 규칙", L"{날짜} {시각} {앱} {제목} {번호}를 쓸 수 있음", [] { return Cfg().namePattern; },
                                   [](const std::wstring& v) { Cfg().namePattern = util::Trim(v).empty() ? L"{날짜}_{시각}_{앱}" : util::Trim(v); }));
            rows.push_back(Head(L"파일 형식"));
            rows.push_back(ChoiceRef(L"그림 형식", L"PNG는 글자가 또렷하고 판독 정보를 그림 안에 담을 수 있음", {L"PNG", L"JPG", L"BMP"}, c.format));
            rows.push_back(ChoiceVals(L"JPG 화질", L"높을수록 또렷하고 파일이 커짐", {L"80", L"90", L"92", L"95", L"100"}, {80, 90, 92, 95, 100}, c.jpgQuality));
            rows.push_back(Info(L"자동 저장은 늘 켜져 있음", L"캡처는 찍는 즉시 저장되고, 편집한 내용도 같은 파일에 바로 반영됨. 처음 모습은 보관함에서 '원본으로'로 되돌릴 수 있음"));
            break;
        case PageCapture:
            rows.push_back(Head(L"영역 고르기"));
            rows.push_back(Tog(L"창·UI 요소 자동 감지", L"마우스를 올린 창·칸·단추에 테두리를 그려 누르기만 하면 고름", c.autoDetect));
            rows.push_back(Tog(L"돋보기", L"점 단위로 맞출 수 있게 마우스 둘레를 크게 보여 줌", c.magnifier));
            rows.push_back(Head(L"찍기"));
            rows.push_back(Tog(L"마우스 포인터 넣기", L"", c.includeCursor));
            rows.push_back(Tog(L"캡처하는 동안 바탕 화면 아이콘 숨기기", L"찍고 나면 다시 보임", c.hideDesktopIcons));
            rows.push_back(TextRow(L"지정 크기", L"너비×높이 (예: 1280×720)", [] { return std::to_wstring(Cfg().fixedW) + L"×" + std::to_wstring(Cfg().fixedH); },
                                   [](const std::wstring& v) {
                                       int w = 0, h = 0;
                                       if (swscanf_s(v.c_str(), L"%d%*[^0-9]%d", &w, &h) == 2 && w >= 16 && h >= 16) { Cfg().fixedW = w; Cfg().fixedH = h; }
                                   }));
            rows.push_back(ChoiceVals(L"지연 캡처 시간", L"", {L"3초", L"5초", L"10초"}, {3, 5, 10}, c.delaySeconds));
            rows.push_back(Head(L"스크롤 캡처"));
            rows.push_back(ChoiceVals(L"최대 길이", L"이 길이가 되면 멈춤 (점)", {L"10,000", L"30,000", L"60,000", L"100,000"}, {10000, 30000, 60000, 100000}, c.scrollMax));
            break;
        case PageKeys:
            rows.push_back(Head(L"PrtScn 키"));
            rows.push_back(Tog(L"PrtScn 키를 깃털찰칵이 씀", L"PrtScn 영역 · Alt+PrtScn 창 · Shift+PrtScn 전체 화면 · Ctrl+PrtScn 모니터", c.usePrintScreen));
            rows.push_back(Head(L"캡처 단축키 (누르고 새 키 조합 입력 · Delete 지우기)"));
            for (int cmd = CmdRegion; cmd < CmdCount; ++cmd) rows.push_back(HotkeyRow(cmd));
            rows.push_back(Button(L"알캡처 방식 기본값으로", L"Ctrl+Shift+글자", L"되돌리기", [this] {
                Cfg().ResetKeys();
                Changed();
                Invalidate();
            }));
            break;
        case PageOcr: {
            rows.push_back(Head(L"저장한 캡처 판독"));
            rows.push_back(Tog(L"저장한 캡처의 글자 자동 판독", L"깃털파인더와 보관함에서 그림 속 글자로 찾을 수 있게 됨", c.ocrEnabled));
            rows.push_back(Tog(L"판독 결과를 PNG 안에도 기록", L"파일을 옮기거나 MYBOX로 다른 PC에 가도 글자 정보가 따라감", c.embedOcr));
            rows.push_back(Tog(L"저장 폴더의 예전 그림도 판독", L"뒤에서 천천히 진행함", c.ocrBacklog));
            rows.push_back(Head(L"바로 글자 추출"));
            rows.push_back(Tog(L"줄바꿈 없애고 복사", L"문단 글을 붙여 넣을 때 편함", c.ocrRemoveLineBreaks));
            rows.push_back(Head(L"글자 인식 엔진"));
            std::wstring eng = ocr::Available() ? (L"윈도 내장 OCR · " + ocr::EngineLanguage()) : L"이 PC에는 윈도 OCR 엔진이 없음";
            std::wstring ko = ocr::KoreanAvailable() ? L"한국어 인식 사용 중" : L"한국어 인식이 설치되어 있지 않음 — 영어로만 읽음";
            rows.push_back(Info(eng, ko));
            if (!ocr::KoreanAvailable())
                rows.push_back(Button(L"한국어 인식 설치", L"윈도 설정 → 시간 및 언어 → 언어 및 지역 → 한국어 → 언어 옵션 → 광학 문자 인식", L"설정 열기",
                                      [] { ShellExecuteW(nullptr, L"open", L"ms-settings:regionlanguage", nullptr, nullptr, SW_SHOWNORMAL); }));
            wchar_t buf[96];
            swprintf(buf, 96, L"색인 %lld장 · 판독 기다리는 그림 %d장", (long long)idx::Count(), ocrq::Pending());
            rows.push_back(Info(L"공용 검색 색인", std::wstring(buf) + L"\n" + idx::DbPath()));
            break;
        }
        case PagePrivacy:
            rows.push_back(Head(L"한국형 개인정보"));
            rows.push_back(Tog(L"개인정보로 보이는 글자 찾기", L"주민·외국인등록번호, 휴대폰·전화, 계좌, 카드, 사업자·법인등록번호, 여권, 운전면허, 차량번호, 이메일", c.piiDetect));
            rows.push_back(Tog(L"찾으면 알려 주기", L"캡처 직후 미리보기에 '가리기' 단추를 보여 줌. 누르면 가린 그림으로 다시 저장·복사", c.piiWarn));
            rows.push_back(Info(L"모든 판독은 이 PC 안에서만 함", L"글자 인식과 개인정보 찾기는 인터넷으로 보내지 않음"));
            break;
        case PageLibrary:
            rows.push_back(Head(L"보관함"));
            rows.push_back(ChoiceVals(L"목록에 보일 최대 개수", L"파일은 지우지 않음", {L"500장", L"2,000장", L"10,000장", L"100,000장"}, {500, 2000, 10000, 100000}, c.keepCount));
            rows.push_back(ChoiceVals(L"보일 기간", L"", {L"모두", L"최근 30일", L"최근 90일", L"최근 1년"}, {0, 30, 90, 365}, c.keepDays));
            rows.push_back(Head(L"되감기 캡처 (타임머신)"));
            rows.push_back(Tog(L"최근 장면 보관", L"켜면 최근 몇 초를 메모리에만 보관함 (디스크에 쓰지 않음). 사라진 알림·오류 창을 되감아 캡처", c.rewindEnabled));
            rows.push_back(ChoiceVals(L"보관 시간", L"", {L"5초", L"10초", L"20초", L"30초"}, {5, 10, 20, 30}, c.rewindSeconds));
            rows.push_back(ChoiceVals(L"메모리 한도", L"넘으면 오래된 장면부터 버림", {L"150MB", L"300MB", L"600MB"}, {150, 300, 600}, c.rewindMemMB));
            break;
        case PageTranslate:
            rows.push_back(Head(L"번역 덧씌우기"));
            rows.push_back(ChoiceRef(L"번역 방식", L"내 PC 번역 서버(LibreTranslate)를 먼저 권함 — 글이 밖으로 나가지 않음",
                                     {L"끔", L"내 PC 번역 서버", L"DeepL", L"구글 클라우드 번역"}, c.translateProvider));
            rows.push_back(TextRow(L"번역 서버 주소", L"내 PC 번역 서버를 쓸 때 (기본 http://localhost:5000)", [] { return Cfg().translateUrl; },
                                   [](const std::wstring& v) { Cfg().translateUrl = util::Trim(v); }));
            rows.push_back(TextRow(L"API 키", L"DeepL·구글을 쓸 때. 윈도 사용자 계정으로 암호화해 저장함", [] { return Cfg().translateKey; },
                                   [](const std::wstring& v) { Cfg().translateKey = util::Trim(v); }, true));
            rows.push_back(Choice(L"번역할 언어", L"", {L"한국어", L"영어", L"일본어", L"중국어(간체)"},
                                  [] { const std::wstring& t = Cfg().translateTarget; return t == L"en" ? 1 : t == L"ja" ? 2 : t == L"zh" ? 3 : 0; },
                                  [](int i) { const wchar_t* v[] = {L"ko", L"en", L"ja", L"zh"}; Cfg().translateTarget = v[std::clamp(i, 0, 3)]; }));
            rows.push_back(Tog(L"글자를 바깥 번역 서비스로 보내는 데 동의", L"DeepL·구글 또는 다른 PC의 번역 서버를 쓸 때만 필요함. 끄면 보내지 않음", c.translateConsent));
            break;
        case PageGeneral: {
            rows.push_back(Head(L"화면"));
            rows.push_back(Choice(L"테마", L"", {L"윈도 설정 따라가기", L"밝게", L"어둡게"}, [] { return Cfg().theme; }, [](int v) { Cfg().theme = v; }));
            rows.push_back(Head(L"한글로 보내기"));
            rows.push_back(Tog(L"'그림 N. 제목' 캡션 넣기", L"열린 한글 문서의 그림 번호를 이어서 매김", c.hwpCaption));
            rows.push_back(ChoiceVals(L"그림 너비", L"표 칸 너비에 맞추려면 그 너비를 고르기 (편집 창 '한글' 단추에서도 고를 수 있음)",
                                      {L"쪽 너비에 맞춤", L"160mm", L"150mm", L"120mm", L"100mm", L"80mm", L"60mm"}, {0, 160, 150, 120, 100, 80, 60}, c.hwpWidthMm));
            rows.push_back(Head(L"워터마크"));
            rows.push_back(TextRow(L"넣을 글", L"회사·팀 이름 등 (편집 창 '더 보기 → 워터마크 넣기')", [] { return Cfg().wmText; },
                                   [](const std::wstring& v) { Cfg().wmText = util::Trim(v); }));
            rows.push_back(Tog(L"날짜 함께 넣기", L"찍은 날짜 (예: 2026.12.10)", c.wmDate));
            rows.push_back(ChoiceRef(L"자리", L"넣은 뒤에도 끌어서 옮길 수 있음", {L"오른쪽 아래", L"왼쪽 아래", L"가운데"}, c.wmPos));
            rows.push_back(Tog(L"캡처할 때마다 자동으로 넣기", L"넣은 워터마크는 편집 창에서 고르거나 지울 수 있음", c.wmAuto));
            rows.push_back(Head(L"AI 편집 모듈"));
            rows.push_back(Info(ai::Available() ? L"설치되어 있음" : L"설치되어 있지 않음",
                                L"배경 지우기·화질 개선·AI 지우개 (선택 설치). 설치 프로그램을 다시 실행해 고를 수 있음"));
            rows.push_back(Head(L"정보"));
            rows.push_back(Info(std::wstring(L"깃털찰칵 ") + APP_VERSION, L"깃털x 프로그램 · 글꼴 페이퍼로지·프리텐다드 · 아이콘 토스페이스"));
            rows.push_back(Button(L"설정 파일", util::Join(Settings::Dir(), L"settings.ini"), L"폴더 열기",
                                  [] { ShellExecuteW(nullptr, L"open", Settings::Dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); }));
            break;
        }
        }
        FinishBuild();
    }

    // 기본 동작 (처음 설정에도 씀): 실행하면 · 단축키 · 영역을 고르면 · 캡처하면
    void BasicRows(bool wel) {
        auto& c = Cfg();
        rows.push_back(Head(L"캡처 단축키 (누르고 새 키 조합 입력 · Delete 지우기)"));
        rows.push_back(Tog(L"PrtScn 키로 캡처", L"PrtScn 영역 · Alt+PrtScn 창 · Shift+PrtScn 전체 화면 · Ctrl+PrtScn 모니터", c.usePrintScreen));
        for (int cmd : {(int)CmdRegion, (int)CmdWindow, (int)CmdFull}) rows.push_back(HotkeyRow(cmd));
        if (!wel) rows.push_back(Button(L"다른 단축키", L"스크롤·글자 추출·고정·보관함 등 모든 단축키", L"모두 보기", [this] { page = PageKeys; Build(); }));
        rows.push_back(Head(L"프로그램을 실행하면"));
        rows.push_back(ChoiceRef(L"실행하면", L"시작 메뉴·바탕 화면 아이콘을 누를 때 (이미 켜져 있을 때 다시 눌러도 같음)",
                                 {L"바로 영역 고르기", L"편집 창 (캡처 목록) 열기", L"창 고르기", L"전체 화면 바로 찍기", L"알림 영역에서 기다리기"}, c.launchAction));
        rows.push_back(AutoStartRow());
        if (!wel)
            rows.push_back(ChoiceRef(L"창을 모두 닫으면", L"끝내면 단축키·PrtScn도 쉼 — 다시 쓸 때 아이콘으로 실행",
                                     {L"알림 영역에서 단축키 기다리기", L"깃털찰칵 끝내기"}, c.closeAction));
        rows.push_back(Head(L"영역을 고르면"));
        rows.push_back(ChoiceRef(L"영역을 고르면", L"도구 막대: 그리기·편집 창·고정·한글 가운데 고름 (Enter는 저장)",
                                 {L"도구 막대 보이기", L"바로 편집 창으로", L"바로 저장하고 끝내기"}, c.afterSelect));
        if (!wel) rows.push_back(Tog(L"도구 막대에서 그리기 도구 먼저 고르기", L"영역을 고르면 바로 네모·화살표를 그릴 수 있게", c.beforeMarkup));
        rows.push_back(Head(L"캡처하면"));
        rows.push_back(ChoiceRef(L"캡처하면", L"늘 찍는 즉시 저장됨 · 편집 창: 오른쪽 캡처 목록 맨 위에 쌓이고 바로 편집",
                                 {L"편집 창에 띄우기", L"구석 미리보기만", L"화면에 고정", L"저장만 (아무것도 안 띄움)"}, c.afterCapture));
        rows.push_back(Tog(L"클립보드에도 복사", L"자동 저장과 함께 바로 붙여 넣을 수 있게", c.copyToClipboard));
        if (wel) return;   // '시작하기'는 아래 고정 막대에
        rows.push_back(Tog(L"화면 구석에 미리보기", L"'구석 미리보기만'일 때 — 끌어 놓기·편집·고정·한글로 보내기", c.showToast));
        rows.push_back(ChoiceVals(L"미리보기 보이는 시간", L"", {L"4초", L"6초", L"10초", L"20초"}, {4, 6, 10, 20}, c.toastSeconds));
        rows.push_back(Head(L"처음 설정"));
        rows.push_back(Button(L"처음 설정 다시 보기", L"처음 실행할 때 나오는 안내 (단축키·실행하면·캡처하면)", L"열기", [this] {
            welcome = true;
            SetWindowTextW(hwnd_, L"깃털찰칵 시작하기");
            Build();
        }));
    }

    void FinishBuild() {
        // 글 칸 만들기
        for (auto& r : rows) {
            if (r.kind != K::Text) continue;
            DWORD st = WS_CHILD | ES_AUTOHSCROLL | (r.password ? ES_PASSWORD : 0);
            r.edit = CreateWindowExW(0, L"EDIT", r.getS().c_str(), st, 0, 0, 10, 10, hwnd_, (HMENU)(INT_PTR)(1000 + (&r - rows.data())), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(r.edit, WM_SETFONT, (WPARAM)font_, TRUE);
        }
        LayoutEdits();
        Invalidate();
    }

    void PickFolder() {
        std::wstring dir = Cfg().SaveFolder();
        if (!ui::PickFolder(hwnd_, L"캡처를 저장할 폴더", dir)) return;
        std::wstring old = Cfg().SaveFolder();
        if (util::PathEquals(old, dir)) return;
        Cfg().saveDir = dir;
        Changed();
        // 예전 캡처를 옮길지
        ui::DialogSpec spec;
        spec.emoji = L"1F4C2";
        spec.title = L"예전 캡처도 새 폴더로 옮길까?";
        spec.body = L"옮기지 않아도 예전 캡처는 보관함·깃털파인더에서 그대로 찾을 수 있음";
        spec.buttons = {{2, L"그대로 두기"}, {1, L"옮기기", ui::BtnStyle::Primary}};
        spec.defaultId = 2;
        spec.cancelId = 2;
        if (ui::ShowDialog(hwnd_, spec) == 1) {
            int n = store::MoveCaptures(old, dir);
            toast::Notice(L"1F4C2", std::to_wstring(n) + L"장을 새 폴더로 옮김");
        }
        if (Cfg().ocrEnabled && Cfg().ocrBacklog) ocrq::ScanFolder(dir);
        Build();
    }

    // ── 배치 ──
    const float kPad = 28;
    float NavW() const { return welcome ? 0.f : 210.f; }
    float RowH(const Row& r) const {
        switch (r.kind) {
        case K::Header: return 46;
        case K::Info: return r.desc.find(L'\n') != std::wstring::npos || r.desc.size() > 60 ? 70 : 58;
        default: return r.desc.empty() ? 50 : 64;
        }
    }
    float RowTop(size_t i) const {
        float y = 76 - scrollY;
        for (size_t k = 0; k < i; ++k) y += RowH(rows[k]);
        return y;
    }
    float ContentH() const { float h = 76; for (auto& r : rows) h += RowH(r); return h + 30; }
    // 처음 설정: 아래에 늘 보이는 '시작하기' 막대
    float FootH() const { return welcome ? 68.f : 0.f; }
    D2D1_RECT_F FootBtn() const { float W = ClientW(), H = ClientH(); return D2D1::RectF(W - kPad - 150, H - 54, W - kPad, H - 14); }
    bool hoverFoot_ = false;
    float MaxScroll() const { return std::max(0.f, ContentH() - (ClientH() - FootH())); }
    D2D1_RECT_F ControlRect(size_t i) const {
        const Row& r = rows[i];
        float top = RowTop(i), h = RowH(r), right = ClientW() - kPad;
        float cy = top + h / 2;
        switch (r.kind) {
        case K::Toggle: return D2D1::RectF(right - 44, cy - 12, right, cy + 12);
        case K::Choice: return D2D1::RectF(right - 220, cy - 18, right, cy + 18);
        case K::Text: return D2D1::RectF(right - 300, cy - 18, right, cy + 18);
        case K::Button: return D2D1::RectF(right - 110, cy - 18, right, cy + 18);
        case K::Hotkey: return D2D1::RectF(right - 220, cy - 17, right, cy + 17);
        default: return {};
        }
    }
    void LayoutEdits() {
        for (size_t i = 0; i < rows.size(); ++i) {
            if (!rows[i].edit) continue;
            D2D1_RECT_F r = ControlRect(i);
            bool vis = r.top >= 64 && r.bottom <= ClientH() - FootH();
            MoveWindow(rows[i].edit, PxI(r.left + 12), PxI(r.top + 9), PxI(r.right - r.left - 24), PxI(r.bottom - r.top - 16), TRUE);
            ShowWindow(rows[i].edit, vis ? SW_SHOWNA : SW_HIDE);
        }
    }

    int hoverRow_ = -1, hoverNav_ = -1;

    void OnPaint(ID2D1DeviceContext*) override {
        const auto& c = C();
        float W = ClientW(), H = ClientH();
        Fill(D2D1::RectF(0, 0, W, H), c.bg);
        const float kNavW = NavW();
        auto ft = Format(19.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, TitleFont());
        auto fn = Format(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        // 왼쪽 목록 (처음 설정에는 없음)
        if (!welcome) {
            Fill(D2D1::RectF(0, 0, kNavW, H), c.bgSub);
            Text(L"설정", ft.Get(), D2D1::RectF(24, 18, kNavW, 56), c.text);
        }
        for (int i = 0; i < (welcome ? 0 : kPageCount); ++i) {
            D2D1_RECT_F r = NavRect(i);
            if (i == page) FillRound(r, 10, c.accentSoft);
            else if (i == hoverNav_) FillRound(r, 10, c.hover);
            Emoji(kPageEmoji[i], D2D1::RectF(r.left + 12, r.top + 10, r.left + 32, r.top + 30));
            Text(kPages[i], fn.Get(), D2D1::RectF(r.left + 42, r.top, r.right - 8, r.bottom), i == page ? c.accent : c.text);
        }
        // 오른쪽 줄
        float x0 = kNavW + kPad;
        if (welcome) {
            Emoji(L"1FAB6", D2D1::RectF(x0, 16 - scrollY, x0 + 30, 46 - scrollY));
            Text(L"깃털찰칵 시작하기", ft.Get(), D2D1::RectF(x0 + 40, 12 - scrollY, W - kPad, 50 - scrollY), c.text);
            auto fs = Format(12.5f);
            Text(L"자주 쓰는 방식을 먼저 정해 두기 — 모두 나중에 바꿀 수 있음", fs.Get(), D2D1::RectF(x0 + 40, 46 - scrollY, W - kPad, 68 - scrollY), c.text2);
        } else {
            Text(kPages[page], ft.Get(), D2D1::RectF(x0, 18 - scrollY, W - kPad, 56 - scrollY), c.text);
        }
        dc_->PushAxisAlignedClip(D2D1::RectF(kNavW, 0, W, H - FootH()), D2D1_ANTIALIAS_MODE_ALIASED);
        auto fh = Format(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fl = Format(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fd = WrapFormat(12.f);
        auto fc = Format(13.f);
        for (size_t i = 0; i < rows.size(); ++i) {
            const Row& r = rows[i];
            float top = RowTop(i), h = RowH(r);
            if (top + h < 0 || top > H) continue;
            if (r.kind == K::Header) {
                Text(r.label, fh.Get(), D2D1::RectF(x0, top + 18, W - kPad, top + h), c.text3);
                continue;
            }
            D2D1_RECT_F cr = ControlRect(i);
            float labelRight = r.kind == K::Info ? W - kPad : cr.left - 16;
            if ((int)i == hoverRow_ && r.kind != K::Info) FillRound(D2D1::RectF(x0 - 12, top + 2, W - kPad + 12, top + h - 2), 10, c.hover, 0.6f);
            if (r.desc.empty()) Text(r.label, fl.Get(), D2D1::RectF(x0, top, labelRight, top + h), c.text);
            else {
                Text(r.label, fl.Get(), D2D1::RectF(x0, top + 10, labelRight, top + 32), c.text);
                TextTop(r.desc, fd.Get(), D2D1::RectF(x0, top + 33, labelRight, top + h - 4), c.text2);
            }
            switch (r.kind) {
            case K::Toggle: Toggle(cr, r.getB(), (int)i == hoverRow_); break;
            case K::Choice: {
                FillRound(cr, 9, c.bgSub);
                StrokeRound(cr, 9, c.line, 1);
                int v = r.getI();
                std::wstring t = v >= 0 && v < (int)r.options.size() ? r.options[v] : L"";
                Text(t, fc.Get(), D2D1::RectF(cr.left + 14, cr.top, cr.right - 30, cr.bottom), c.text);
                Chevron(cr.right - 16, (cr.top + cr.bottom) / 2, 4, 1, c.text2, 1.5f);
                break;
            }
            case K::Text: {
                bool f = GetFocus() == r.edit;
                FillRound(cr, 9, c.bgSub);
                StrokeRound(cr, 9, f ? c.accent : c.line, f ? 2.f : 1.f);
                break;
            }
            case K::Button:
                if (r.primary) {
                    FillRound(cr, 9, (int)i == hoverRow_ ? c.accentHover : c.accent);
                    Text(r.buttonText, fh.Get(), cr, c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    FillRound(cr, 9, (int)i == hoverRow_ ? c.hoverStrong : c.hover);
                    Text(r.buttonText, fh.Get(), cr, c.text, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                break;
            case K::Hotkey: {
                bool on = listening == r.cmd;
                FillRound(cr, 9, on ? c.accentSoft : c.bgSub);
                StrokeRound(cr, 9, on ? c.accent : c.line, on ? 2.f : 1.f);
                const Hotkey& k = Cfg().keys[r.cmd];
                std::wstring t = on ? L"새 키 조합을 누르기…" : HotkeyText(k);
                if (r.cmd == CmdRegion && Cfg().usePrintScreen && !on) t += L"  ·  PrtScn";
                Text(t, fc.Get(), D2D1::RectF(cr.left + 14, cr.top, cr.right - 10, cr.bottom), on ? c.accent : (k.empty() ? c.text3 : c.text));
                break;
            }
            default: break;
            }
        }
        dc_->PopAxisAlignedClip();
        float ms = MaxScroll(), vh = H - FootH();
        if (ms > 0) {
            float bar = std::max(30.f, vh * vh / ContentH()), by = (vh - bar) * scrollY / ms;
            FillRound(D2D1::RectF(W - 8, by, W - 4, by + bar), 2, c.text3, 0.5f);
        }
        if (welcome) {
            // 아래 고정 막대: 안내 + 시작하기
            D2D1_RECT_F fr = D2D1::RectF(0, H - FootH(), W, H);
            Fill(fr, c.bgSub);
            Fill(D2D1::RectF(0, fr.top, W, fr.top + 1), c.line);
            D2D1_RECT_F b = FootBtn();
            auto fd2 = WrapFormat(12.f);
            TextTop(L"나중에 바꾸기: 알림 영역 깃털찰칵 아이콘 → 설정, 편집 창 오른쪽 위 ⚙ 설정, 시작 메뉴 '깃털찰칵 설정'", fd2.Get(),
                    D2D1::RectF(kPad, b.top - 2, b.left - 20, b.bottom + 4), c.text2);
            FillRound(b, 10, hoverFoot_ ? c.accentHover : c.accent);
            auto fb = Format(14.5f, DWRITE_FONT_WEIGHT_BOLD);
            Text(L"시작하기", fb.Get(), b, c.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    D2D1_RECT_F NavRect(int i) const { return D2D1::RectF(12, 72 + i * 44.f, NavW() - 12, 72 + i * 44.f + 40); }

    int RowAt(float x, float y) const {
        if (x < NavW() || y >= ClientH() - FootH()) return -1;
        for (size_t i = 0; i < rows.size(); ++i) {
            float t = RowTop(i);
            if (y >= t && y < t + RowH(rows[i])) return (int)i;
        }
        return -1;
    }

    void ClickRow(int i) {
        Row& r = rows[i];
        switch (r.kind) {
        case K::Toggle: r.setB(!r.getB()); Invalidate(); break;
        case K::Choice: {
            std::vector<ui::MenuItem> items;
            int cur = r.getI();
            for (size_t k = 0; k < r.options.size(); ++k) {
                ui::MenuItem m;
                m.id = (int)k + 1; m.text = r.options[k]; m.kind = ui::ItemKind::Radio; m.checked = (int)k == cur;
                items.push_back(m);
            }
            D2D1_RECT_F cr = ControlRect(i);
            POINT p{PxI(cr.left), PxI(cr.bottom + 4)};
            ClientToScreen(hwnd_, &p);
            int sel = ui::PopupMenu(hwnd_, p, items);
            if (sel > 0) { r.setI(sel - 1); if (page == PageGeneral && r.label == L"테마") ApplyTheme(); Build(); }
            break;
        }
        case K::Button: if (r.click) r.click(); break;
        case K::Text: SetFocus(r.edit); SendMessageW(r.edit, EM_SETSEL, 0, -1); break;
        case K::Hotkey: Listen(r.cmd); break;
        default: break;
        }
    }

    void ApplyTheme() {
        int t = Cfg().theme;
        SetDark(t == 2 || (t == 0 && SystemPrefersDark()));
        ApplyFrame(hwnd_);
        Invalidate();
    }

    void CommitEdit(HWND e) {
        for (auto& r : rows)
            if (r.edit == e) {
                int n = GetWindowTextLengthW(e);
                std::wstring s(n, L'\0');
                GetWindowTextW(e, s.data(), n + 1);
                if (s != r.getS()) r.setS(s);
            }
    }

    void Listen(int cmd) {
        bool was = listening != 0;
        listening = cmd;
        if (cmd && !was && g_suspend) g_suspend(true);
        if (!cmd && was && g_suspend) g_suspend(false);
        if (cmd) SetFocus(hwnd_);
        Invalidate();
    }

    bool KeyForHotkey(UINT vk) {
        if (!listening) return false;
        if (vk == VK_ESCAPE) { Listen(0); return true; }
        if (vk == VK_DELETE || vk == VK_BACK) { Cfg().keys[listening] = {}; Changed(); Listen(0); return true; }
        if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) return true;
        UINT mods = 0;
        if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
        if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
        if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
        if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) mods |= MOD_WIN;
        bool fkey = vk >= VK_F1 && vk <= VK_F24;
        if (!mods && !fkey) { toast::Notice(L"2139", L"Ctrl·Shift·Alt 가운데 하나와 함께 눌러야 함 (F1~F12는 그대로 됨)"); return true; }
        Hotkey k{mods, vk};
        // 다른 명령과 겹치면 그쪽은 비움
        for (int c = 1; c < CmdCount; ++c)
            if (c != listening && Cfg().keys[c].mods == mods && Cfg().keys[c].vk == vk) {
                Cfg().keys[c] = {};
                toast::Notice(L"26A0", std::wstring(CmdName(c)) + L"에 쓰던 " + HotkeyText(k) + L"을 옮김");
            }
        Cfg().keys[listening] = k;
        Changed();
        Listen(0);
        return true;
    }

    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_SIZE: D2DWindow::OnMessage(msg, wp, lp); scrollY = std::min(scrollY, MaxScroll()); LayoutEdits(); return 0;
        case WM_MOUSEWHEEL:
            scrollY = std::clamp(scrollY - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 70.f, 0.f, MaxScroll());
            LayoutEdits();
            Invalidate();
            return 0;
        case WM_MOUSEMOVE: {
            float x = GET_X_LPARAM(lp) / scale_, y = GET_Y_LPARAM(lp) / scale_;
            int hr = RowAt(x, y), hn = -1;
            for (int i = 0; i < (welcome ? 0 : kPageCount); ++i) {
                D2D1_RECT_F r = NavRect(i);
                if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) hn = i;
            }
            D2D1_RECT_F fb = FootBtn();
            bool hf = welcome && x >= fb.left && x < fb.right && y >= fb.top && y < fb.bottom;
            if (hr != hoverRow_ || hn != hoverNav_ || hf != hoverFoot_) { hoverRow_ = hr; hoverNav_ = hn; hoverFoot_ = hf; Invalidate(); }
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE: hoverRow_ = hoverNav_ = -1; hoverFoot_ = false; Invalidate(); return 0;
        case WM_LBUTTONDOWN:
            SetFocus(hwnd_);
            if (hoverFoot_) { if (listening) Listen(0); PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0; }
            if (hoverNav_ >= 0 && hoverNav_ != page) { page = hoverNav_; Build(); return 0; }
            if (hoverRow_ >= 0) { if (listening && rows[hoverRow_].kind != K::Hotkey) Listen(0); ClickRow(hoverRow_); }
            else if (listening) Listen(0);
            return 0;
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (KeyForHotkey((UINT)wp)) return 0;
            if (wp == VK_ESCAPE || (welcome && wp == VK_RETURN)) { PostMessageW(hwnd_, WM_CLOSE, 0, 0); return 0; }
            break;
        case WM_COMMAND:
            if (HIWORD(wp) == EN_KILLFOCUS) { CommitEdit((HWND)lp); Invalidate(); }
            if (HIWORD(wp) == EN_SETFOCUS) Invalidate();
            return 0;
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            const auto& c = C();
            SetTextColor(dc, RGB((c.text >> 16) & 255, (c.text >> 8) & 255, c.text & 255));
            SetBkColor(dc, RGB((c.bgSub >> 16) & 255, (c.bgSub >> 8) & 255, c.bgSub & 255));
            if (!brush_ || brushCol_ != c.bgSub) {
                if (brush_) DeleteObject(brush_);
                brush_ = CreateSolidBrush(RGB((c.bgSub >> 16) & 255, (c.bgSub >> 8) & 255, c.bgSub & 255));
                brushCol_ = c.bgSub;
            }
            return (LRESULT)brush_;
        }
        case WM_CLOSE: {
            if (listening) Listen(0);
            if (HWND f = GetFocus()) CommitEdit(f);
            if (welcome && Cfg().setupVer < 1) { Cfg().setupVer = 1; Changed(); }
            ShowWindow(hwnd_, SW_HIDE);
            std::function<void()> done = welcome ? std::move(onDone) : std::function<void()>();
            onDone = nullptr;
            RunOnUi([done] {
                delete g_win;
                g_win = nullptr;
                if (done) done();
            });
            return 0;
        }
        case WM_NCDESTROY:
            if (font_) { DeleteObject(font_); font_ = nullptr; }
            if (brush_) { DeleteObject(brush_); brush_ = nullptr; }
            break;
        }
        return D2DWindow::OnMessage(msg, wp, lp);
    }

    HFONT font_ = nullptr;
    HBRUSH brush_ = nullptr;
    UINT32 brushCol_ = 0;
};

} // namespace

void Show(int page) {
    page = std::clamp(page, 0, kPageCount - 1);
    if (g_win && g_win->hwnd()) {
        if (g_win->welcome) {
            // 처음 설정 창이면 그대로 앞으로 (고른 것을 잃지 않게)
        } else if (g_win->page != page) {
            g_win->page = page;
            g_win->Build();
        }
        ShowWindow(g_win->hwnd(), SW_RESTORE);
        SetForegroundWindow(g_win->hwnd());
        return;
    }
    g_win = new Win();
    if (!g_win->Create(page)) { delete g_win; g_win = nullptr; }
}

void ShowWelcome(std::function<void()> done) {
    if (g_win && g_win->hwnd()) {
        // 열려 있는 설정 창을 처음 설정으로
        g_win->welcome = true;
        if (done) g_win->onDone = std::move(done);
        SetWindowTextW(g_win->hwnd(), L"깃털찰칵 시작하기");
        g_win->Build();
        ShowWindow(g_win->hwnd(), SW_RESTORE);
        SetForegroundWindow(g_win->hwnd());
        return;
    }
    g_win = new Win();
    g_win->onDone = std::move(done);
    if (!g_win->Create(PageBasic, true)) {
        auto d = std::move(g_win->onDone);
        delete g_win;
        g_win = nullptr;
        if (d) d();
    }
}

bool IsOpen() { return g_win && g_win->hwnd() && IsWindowVisible(g_win->hwnd()); }

bool Shot(int page, const std::wstring& png) {
    if (page < 0) ShowWelcome(nullptr);
    else Show(page);
    if (!g_win) return false;
    MSG m;
    for (int i = 0; i < 20; ++i) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(15);
    }
    bool ok = gfx::CaptureWindowPng(g_win->hwnd(), png);
    delete g_win;
    g_win = nullptr;
    return ok;
}

} // namespace settingswnd
