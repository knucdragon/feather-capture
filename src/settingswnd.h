// 설정 창 (우리 스타일): 기본 동작·저장·캡처·단축키·글자 인식·개인정보·보관함·되감기·번역·일반, 처음 설정
#pragma once
#include "common.h"

namespace settingswnd {

enum Page { PageBasic = 0, PageSave, PageCapture, PageKeys, PageOcr, PagePrivacy, PageLibrary, PageTranslate, PageGeneral, PageCount };

void Show(int page = PageBasic);
// 처음 설정 (캡처 단축키·실행하면·캡처하면) — 닫으면 done을 부름
void ShowWelcome(std::function<void()> done);
bool IsOpen();
// 설정이 바뀔 때마다 부름 (단축키 다시 등록, 되감기 켜기·끄기 등)
void SetApplyHandler(std::function<void()> fn);
// 단축키를 받는 동안 등록한 단축키를 잠시 풀고(true) 다시 거는(false) 일
void SetSuspendHandler(std::function<void(bool)> fn);

bool AutoStart();
void SetAutoStart(bool on);

// 화면 확인용 (page -1 = 처음 설정)
bool Shot(int page, const std::wstring& png);

} // namespace settingswnd
