// 편집 창: 그리기·자르기·꾸미기·글자 뽑기·개인정보 가리기·글자 고쳐 쓰기·번역 덧씌우기·AI 편집
//  고친 내용은 같은 파일에 바로 반영(실시간 자동 저장), 편집 전 원본은 보관함에서 되돌릴 수 있음
#pragma once
#include "annot.h"
#include "store.h"

namespace editor {

struct Args {
    annot::Doc doc;          // 원본 그림 + 그린 것
    std::wstring path;       // 자동 저장할 파일 (비면 처음 고칠 때 저장 폴더에 새로 저장)
    store::Meta meta;
};

void Open(Args a);
bool OpenFile(const std::wstring& path);
int Count();
void CloseAll();   // 저장할 것은 저장하고 닫음

bool Shot(const img::Image& im, const std::wstring& png, bool withPanel);

} // namespace editor
