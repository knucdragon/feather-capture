# 깃털 캡처 (FeatherCapture)

깃털x 화면 캡처 프로그램. 알캡처 기본기에 스크롤 캡처 고도화·한국형 개인정보 가림·한글 문서로 바로 보내기·그림 속 글자 검색을 더함.

- C++20 Win32 · Direct2D · DirectWrite · WIC · 윈도 내장 OCR(Windows.Media.Ocr)
- 페이퍼로지(제목)·프리텐다드(본문)·토스페이스(아이콘)
- 캡처는 찍는 즉시 사용자가 고른 폴더에 저장, 판독 결과는 PNG 안과 깃털x 공용 색인(`docs/IMAGE-TEXT-INDEX.md`)에 기록
- 설치: 사용자별 MSI(관리자 권한 불필요) + 우리 스타일 설치 화면, AI 편집 모듈은 선택 설치

## 빌드
- CI(GitHub Actions, MSVC): 핵심 시험 → 프로그램 자체 시험·화면 그림 → MSI → 설치 프로그램 → 설치·지우기 시험 → 릴리스
- 로컬 확인: `tools/build_mingw.sh all` (MinGW 교차 빌드)

## 폴더
- `src/` 프로그램, `aimodule/` AI 편집 모듈(DLL), `setup/` 설치 프로그램, `installer/` WiX 정의, `tests/` 핵심 시험
- 외부: SQLite(공개 도메인), quirc(ISC), HWPX 뼈대는 python-hwpx(Apache-2.0) 구조를 참고해 만듦
