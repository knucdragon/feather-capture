// PowerPoint(.pptx) 만들기 — 쪽마다 제목(글 상자) + 그림 + 설명(글 상자). 글은 PowerPoint에서 바로 고칠 수 있음
#pragma once
#include "docs.h"

namespace docs {

std::vector<uint8_t> BuildPptx(const std::wstring& title, const std::vector<HwpxItem>& items);
bool WritePptx(const std::wstring& path, const std::wstring& title, const std::vector<HwpxItem>& items);

} // namespace docs
