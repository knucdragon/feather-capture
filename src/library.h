// 보관함: 캡처 목록(개수·기간), 그림 속 글자·앱·제목·주소 검색, 다시 복사·편집·핀, 원본 되돌리기,
//        이어 붙이기, PDF·한글로 묶기(증빙: 과제명_항목_날짜 + SHA-256 목록)
#pragma once
#include "common.h"

namespace library {

void Show(const std::wstring& query = L"");
void OnIndexChanged();     // 판독이 끝나거나 새 캡처가 저장되었을 때 (보이고 있으면 다시 읽음)
bool Visible();

bool Shot(const std::wstring& png);

} // namespace library
