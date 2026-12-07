#pragma once
#include "common.h"

namespace util {

// ── 경로 ──
std::wstring Join(const std::wstring& dir, const std::wstring& name);
std::wstring Parent(const std::wstring& path);          // "C:\a\b" → "C:\a", "C:\a" → "C:\", 루트 → ""
std::wstring FileName(const std::wstring& path);        // 마지막 구성 요소
std::wstring Extension(const std::wstring& name);       // "a.txt" → "txt" (폴더는 호출 쪽에서 구분)
std::wstring StripExtension(const std::wstring& name);
bool IsDriveRoot(const std::wstring& path);
std::wstring Normalize(const std::wstring& path);       // 전체 경로화, 끝 구분자 제거(루트 제외)
std::wstring LongPath(const std::wstring& path);        // \\?\ 접두어 (긴 경로 지원)
bool PathEquals(const std::wstring& a, const std::wstring& b);
bool IsSameOrInside(const std::wstring& child, const std::wstring& parent); // child가 parent 자신이거나 그 안
std::vector<std::wstring> SplitPath(const std::wstring& path); // 브레드크럼용
bool SameVolume(const std::wstring& a, const std::wstring& b);
std::wstring VolumeRoot(const std::wstring& path);
std::wstring ExpandEnv(const std::wstring& s);

// ── 파일명 ──
// 잘못된 이름이면 이유를, 괜찮으면 빈 문자열을 돌려줌
std::wstring ValidateName(const std::wstring& name);
// "이름 (2).ext" 식으로 dir 안에서 겹치지 않는 이름 생성
std::wstring UniqueName(const std::wstring& dir, const std::wstring& name, bool isDir);

// 빠른 거르기: 이름이 조건에 맞는지 (대소문자 무시, 띄어 쓴 낱말은 모두 포함, * ? 무늬, 한글 초성 'ㅅㅇ' → '사업')
bool MatchFilter(const std::wstring& name, const std::wstring& query);

// ── 표시 형식 ──
std::wstring FormatSize(uint64_t bytes);
std::wstring FormatSizeShort(uint64_t bytes);
std::wstring FormatBytesExact(uint64_t bytes);
std::wstring FormatTime(const FILETIME& ft);
std::wstring FormatAttrs(DWORD attrs);
std::wstring ErrorText(DWORD err);

// ── 문자열 ──
std::wstring Lower(const std::wstring& s);
std::wstring Upper(const std::wstring& s);
bool StartsWithNoCase(const std::wstring& s, const std::wstring& prefix);
bool ContainsNoCase(const std::wstring& s, const std::wstring& sub);
std::wstring Trim(const std::wstring& s);
std::string ToUtf8(const std::wstring& s);
std::wstring FromUtf8(const std::string& s);

inline uint64_t ToU64(DWORD hi, DWORD lo) { return ((uint64_t)hi << 32) | lo; }
inline int64_t FileTimeToI64(const FILETIME& ft) { return (int64_t)ToU64(ft.dwHighDateTime, ft.dwLowDateTime); }

} // namespace util
