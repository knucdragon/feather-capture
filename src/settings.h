// 설정 — %APPDATA%\FeatherCapture\settings.ini (UTF-8)
#pragma once
#include "common.h"

// 단축키로 부르는 명령
enum Cmd : int {
    CmdNone = 0,
    CmdRegion,      // 영역(직접 지정) — 창·UI 요소 자동 감지 포함
    CmdFreeform,    // 자유형
    CmdElement,     // 단위 영역(UI 요소)
    CmdWindow,      // 창
    CmdFull,        // 전체 화면(모든 모니터)
    CmdMonitor,     // 마우스가 있는 모니터
    CmdScroll,      // 스크롤
    CmdFixed,       // 지정 크기
    CmdLast,        // 직전 영역
    CmdOcr,         // 바로 글자 추출
    CmdColor,       // 색상 추출
    CmdPin,         // 클립보드 그림(또는 마지막 캡처) 화면에 고정
    CmdLibrary,     // 보관함
    CmdDraw,        // 화면 판서
    CmdRewind,      // 되감기 캡처
    CmdDelay,       // 지연 캡처
    CmdSteps,       // 단계 캡처
    CmdWatch,       // 변화 감지 자동 캡처
    CmdCompare,     // 전후 비교
    CmdEvidence,    // 증빙 캡처
    CmdMulti,       // 다중 영역
    CmdSettings,
    CmdCount
};

struct Hotkey {
    UINT mods = 0;   // MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_WIN
    UINT vk = 0;
    bool empty() const { return vk == 0; }
};

struct Settings {
    // ── 저장 ──
    std::wstring saveDir;               // 비면 사진\깃털 캡처
    int subfolder = 0;                  // 0 없음 1 월별(2026-12) 2 날짜별(2026-12-07) 3 앱별
    std::wstring namePattern = L"{날짜}_{시각}_{앱}";
    int format = 0;                     // 0 PNG 1 JPG 2 BMP
    int jpgQuality = 92;
    bool copyToClipboard = true;
    // ── 캡처 ──
    bool hideDesktopIcons = false;
    bool includeCursor = false;
    bool showToast = true;
    int afterCapture = 0;               // 0 편집 창(캡처 목록)에 띄움 1 화면 구석 미리보기만 2 화면에 고정 3 저장만(아무것도 안 띄움)
    // ── 기본 동작 ──
    int launchAction = 0;               // 프로그램을 실행하면: 0 영역 고르기 1 편집 창 2 창 고르기 3 전체 화면 찍기 4 알림 영역에서 기다리기
    int afterSelect = 0;                // 영역을 고르면: 0 도구 막대 1 바로 편집 창 2 바로 저장
    int closeAction = 0;                // 창을 모두 닫으면: 0 알림 영역에서 단축키 기다리기 1 깃털찰칵 끝내기
    int setupVer = 0;                   // 처음 설정을 마친 판 (0이면 다음에 직접 실행할 때 처음 설정 창)
    int toastSeconds = 6;
    bool autoDetect = true;             // 창·UI 요소 자동 감지
    bool magnifier = true;
    int fixedW = 1280, fixedH = 720;
    int delaySeconds = 3;
    RECT lastRegion{0, 0, 0, 0};
    bool beforeMarkup = true;           // 영역을 고른 뒤 바로 그리기 도구 보이기
    // ── 단축키 ──
    Hotkey keys[CmdCount];
    bool usePrintScreen = true;         // PrtScn → 영역 캡처
    // ── 글자 인식·검색 ──
    bool ocrEnabled = true;             // 저장된 스크린샷 자동 판독
    bool embedOcr = true;               // 판독 결과를 PNG 안에도 기록
    bool ocrBacklog = true;             // 저장 폴더의 기존 그림도 판독
    bool ocrRemoveLineBreaks = false;   // 바로 글자 추출 때 줄바꿈 없애기
    // ── 개인정보 ──
    bool piiDetect = true;
    bool piiWarn = true;                // 복사·저장 전에 알림
    // ── 보관함 ──
    int keepCount = 2000;               // 보관함 목록에 보일 최대 개수 (파일은 지우지 않음)
    int keepDays = 0;                   // 0 = 기한 없음
    // ── 스크롤 ──
    int scrollMax = 30000;              // 최대 길이(점)
    // ── 되감기 ──
    bool rewindEnabled = false;
    int rewindSeconds = 10;
    int rewindMemMB = 300;
    // ── 번역 ──
    bool translateConsent = false;      // 글자를 외부 번역 서비스로 보내는 데 동의
    int translateProvider = 1;          // 0 끔 1 내 PC 번역 서버(LibreTranslate) 2 DeepL 3 구글 클라우드 번역
    std::wstring translateUrl = L"http://localhost:5000";
    std::wstring translateKey;          // 파일에는 윈도 암호화(DPAPI)로 저장
    std::wstring translateTarget = L"ko";

    // 꾸미기
    int decorBg = 0, decorPad = 48, decorRadius = 12;
    bool decorShadow = true, decorBalance = true;

    // 한글로 보내기
    bool hwpCaption = true;             // '그림 N. 제목' 캡션
    int hwpWidthMm = 0;                 // 그림 너비 mm (0 = 쪽 너비에 맞춤, 넘치면 160mm로 줄임)
    // 워터마크
    std::wstring wmText = L"㈜영남대학교기술지주";
    bool wmDate = true;                 // 날짜도 함께
    int wmPos = 0;                      // 0 오른쪽 아래 1 왼쪽 아래 2 가운데
    bool wmAuto = false;                // 캡처할 때마다 자동으로 넣기
    // 편집 창 스타일 즐겨찾기 — "도구,색(16진),굵기×100,글자 크기×100,채우기;…"
    std::wstring styleFavs = L"2,F04452,400,2600,0;4,F04452,700,2600,0;7,FFC800,400,2600,0;16,3182F6,400,1800,0";
    // 변화 감지
    int watchSensitivity = 1;           // 0 둔하게 1 보통 2 예민하게
    // 증빙
    std::wstring evidenceProject, evidenceItem;
    // ── 기타 ──
    int theme = 0;                      // 0 윈도 따라가기 1 밝게 2 어둡게
    int tipVersion = 0;
    int captureCounter = 0;             // {번호}
    bool fresh = false;

    void Load();
    void Save() const;
    void ResetKeys();
    static std::wstring Dir();          // %APPDATA%\FeatherCapture
    static std::wstring DataDir();      // %LOCALAPPDATA%\FeatherCapture
    std::wstring SaveFolder() const;    // 실제 저장 폴더 (비면 기본값)
};

Settings& Cfg();
const wchar_t* CmdName(int cmd);        // 화면에 보일 이름
std::wstring HotkeyText(const Hotkey& k);
std::wstring KnownFolder(REFKNOWNFOLDERID id);
