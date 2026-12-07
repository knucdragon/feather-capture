// 스크롤 캡처: 자동으로 내리며(또는 직접 스크롤하며) 긴 화면을 한 장으로
//  고정 머리글 처리·되감아 자르기·가로 스크롤·창 안 칸 스크롤·최대 길이
#pragma once
#include "image.h"
#include "store.h"

namespace scroll {

using Done = std::function<void(img::Image, store::Meta, RECT region)>;
// region: 화면 좌표. meta: 찍을 때 정보
bool Start(RECT region, store::Meta meta, Done done);
bool Active();
void Finish();    // 지금까지 이은 것으로 끝냄
void Cancel();

} // namespace scroll
