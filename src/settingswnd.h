// 설정 창 (우리 스타일): 저장·캡처·단축키·글자 인식·개인정보·보관함·되감기·번역·일반
#pragma once
#include "common.h"

namespace settingswnd {

void Show(int page = 0);
// 설정이 바뀔 때마다 부름 (단축키 다시 등록, 되감기 켜기·끄기 등)
void SetApplyHandler(std::function<void()> fn);

bool AutoStart();
void SetAutoStart(bool on);

bool Shot(int page, const std::wstring& png);

} // namespace settingswnd
