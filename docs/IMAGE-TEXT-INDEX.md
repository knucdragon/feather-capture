# 깃털x 공용 그림 글자 색인 (깃털파인더 연동용)

깃털 캡처가 저장한 스크린샷의 글자 판독 결과를 깃털파인더가 읽어 그림 속 글자까지 검색하도록 정한 약속임.

## 위치
- `%LOCALAPPDATA%\FeatherX\search\image-text.db` (SQLite 3, WAL)
- 쓰는 쪽: 깃털 캡처 / 읽는 쪽: 깃털파인더 (읽기만, `SQLITE_OPEN_READONLY` 권장)
- 다른 프로그램이 쓰는 중일 수 있으므로 `busy_timeout` 3초 이상

## 표 `images`
| 열 | 형식 | 내용 |
|---|---|---|
| id | INTEGER | 줄 번호 |
| path | TEXT (대소문자 무시, 겹치지 않음) | 그림 파일 전체 경로 |
| size, mtime | INTEGER | 파일 크기, 고친 시각(유닉스 밀리초) — 바뀌었으면 다시 판독 필요 |
| width, height | INTEGER | 그림 크기(점) |
| captured_at | INTEGER | 찍은 시각(유닉스 밀리초) |
| app, title, url | TEXT | 찍을 때 앱 이름·창 제목·브라우저 주소 |
| source | TEXT | `feather-capture`, `feather-capture/evidence`·`steps`·`watch`·`compare`, 폴더에서 찾은 그림은 `folder` |
| ocr_state | INTEGER | 0 기다림 · 1 끝남 · 2 실패 · 3 건너뜀 |
| ocr_lang | TEXT | 판독 언어 (예: ko) |
| text | TEXT | 판독한 글 (줄은 `\n`, 낱말 사이는 띄어쓰기 그대로) |
| words | TEXT | 낱말 좌표 JSON (아래) |
| original | TEXT | 편집 전 원본 사본 경로 (없으면 빈 글) |
| sha256 | TEXT | 저장할 때의 파일 SHA-256 |

## 전문 검색 `images_fts`
- FTS5 `tokenize='trigram'` — 한국어·영어 모두 3글자 이상은 부분·구절 검색이 그대로 맞음 (`"SEED LAB"`처럼 따옴표로 구절)
- 2글자 이하는 `images.text LIKE '%…%'`로 찾음
- 열: text, title, app, url, path (content='images')

예시:
```sql
SELECT i.path, i.title, i.captured_at FROM images_fts f JOIN images i ON i.id = f.rowid
WHERE images_fts MATCH '"사업계획서"' ORDER BY i.captured_at DESC LIMIT 50;
```

## 낱말 좌표 `words` (PNG 안 `FeatherX:OCR`와 같은 꼴)
```json
{"v":1,"lang":"ko","w":[[left,top,right,bottom,line,"낱말"], ...]}
```
- 좌표는 그림 점 단위, `line`은 줄 번호(0부터)
- 검색 결과에서 그림 위 일치한 곳에 형광펜을 그릴 때 씀 (깃털 캡처 보관함도 같은 방식)

## 그림 파일 안 기록
- PNG: iTXt 덩어리, 열쇠말 `FeatherX:Source`·`FeatherX:OCR`
- JPG: XMP(APP1) 안 `https://featherx.app/ns/1.0/` 이름공간의 `featherx:Source`·`featherx:OCR` 요소 (XML 이스케이프). XMP 한 덩어리(약 64KB)를 넘는 판독 결과는 색인에만 둠
- `Source` — `{"v":1,"source":…,"app":…,"title":…,"url":…,"time":…}`
- `OCR` — 위 `words` JSON
- 색인에 없는 그림(MYBOX로 들어온 다른 PC의 캡처 등)은 이 기록을 읽어 바로 색인할 수 있음
