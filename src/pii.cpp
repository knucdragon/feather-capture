#include "pii.h"
#include "util.h"
#include <regex>

namespace pii {

namespace {
struct Rule {
    const wchar_t* kind;
    const wchar_t* pattern;
    const wchar_t* needContext;   // 이 말이 줄(또는 앞뒤 줄)에 있어야 인정 (비면 늘 인정)
};

// 숫자 사이 구분: 하이픈·공백·점 (OCR이 하이픈을 다른 대시로 읽기도 함)
#define SEP L"[-‐‑‒–− .]?"

const Rule kRules[] = {
    {L"주민등록번호", L"(?:^|[^0-9])([0-9]{2}(?:0[1-9]|1[0-2])(?:0[1-9]|[12][0-9]|3[01])" SEP L"[1-8][0-9*]{6})(?![0-9])", L""},
    {L"카드번호", L"(?:^|[^0-9])([0-9]{4}" SEP L"[0-9*]{4}" SEP L"[0-9*]{4}" SEP L"[0-9]{3,4})(?![0-9])", L""},
    {L"운전면허번호", L"(?:^|[^0-9])([0-9]{2}" SEP L"[0-9]{2}" SEP L"[0-9]{6}" SEP L"[0-9]{2})(?![0-9])", L""},
    {L"휴대폰 번호", L"(?:^|[^0-9])(01[016789]" SEP L"[0-9]{3,4}" SEP L"[0-9]{4})(?![0-9])", L""},
    {L"전화번호", L"(?:^|[^0-9])(0(?:2|[3-6][1-5]|70|50[0-9]?)" SEP L"[0-9]{3,4}" SEP L"[0-9]{4})(?![0-9])", L""},
    {L"사업자등록번호", L"(?:^|[^0-9])([0-9]{3}-[0-9]{2}-[0-9]{5})(?![0-9])", L""},
    {L"계좌번호", L"(?:^|[^0-9])([0-9]{2,6}-[0-9]{2,6}-[0-9]{2,8}(?:-[0-9]{1,4})?)(?![0-9])", L"계좌|은행|예금|입금|송금|농협|국민|신한|우리|하나|기업|카카오|토스|케이뱅크|새마을|우체국|수협|신협"},
    {L"계좌번호", L"(?:^|[^0-9])([0-9]{10,14})(?![0-9])", L"계좌|은행|예금|입금|송금"},
    {L"여권번호", L"(?:^|[^A-Z0-9])([MSRODG][0-9]{3}[A-Z0-9][0-9]{4})(?![0-9])", L"여권|passport|PASSPORT|Passport"},
    {L"차량번호", L"(?:^|[^0-9])([0-9]{2,3}\\s?[가-힣]\\s?[0-9]{4})(?![0-9])", L""},
    {L"이메일", L"([A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,})", L""},
};
} // namespace

std::vector<Span> FindInText(const std::wstring& line, const std::wstring& context) {
    std::vector<Span> out;
    for (const Rule& r : kRules) {
        if (r.needContext[0]) {
            std::wregex ctx(r.needContext);
            if (!std::regex_search(line, ctx) && !std::regex_search(context, ctx)) continue;
        }
        std::wregex re(r.pattern);
        for (auto it = std::wsregex_iterator(line.begin(), line.end(), re); it != std::wsregex_iterator(); ++it) {
            const auto& m = *it;
            size_t s = (size_t)m.position(1), e = s + (size_t)m.length(1);
            // 다른 규칙이 이미 잡은 곳과 겹치면 넘김 (앞 규칙 우선)
            bool overlap = false;
            for (auto& o : out) if (s < o.end && o.start < e) { overlap = true; break; }
            if (!overlap) out.push_back({r.kind, s, e});
        }
    }
    std::sort(out.begin(), out.end(), [](const Span& a, const Span& b) { return a.start < b.start; });
    return out;
}

std::vector<Hit> Find(const ocr::Result& r) {
    std::vector<Hit> hits;
    for (size_t li = 0; li < r.lines.size(); ++li) {
        const ocr::Line& L = r.lines[li];
        std::wstring ctx;
        if (li > 0) ctx += r.lines[li - 1].text + L" ";
        if (li + 1 < r.lines.size()) ctx += r.lines[li + 1].text;
        // 줄 글자 위치 → 낱말 번호 (BuildLines가 낱말 사이에 띄어쓰기 한 칸을 넣음)
        std::vector<std::pair<size_t, size_t>> wordSpan;   // 줄 안의 [시작, 끝)
        size_t pos = 0;
        for (int k = 0; k < L.count; ++k) {
            const ocr::Word& w = r.words[L.first + k];
            size_t at = L.text.find(w.text, pos);
            if (at == std::wstring::npos) at = pos;
            wordSpan.push_back({at, at + w.text.size()});
            pos = at + w.text.size();
        }
        for (auto& sp : FindInText(L.text, ctx)) {
            RECT u{0, 0, 0, 0};
            bool any = false;
            for (int k = 0; k < L.count; ++k) {
                if (wordSpan[k].first < sp.end && sp.start < wordSpan[k].second) {
                    const RECT& wr = r.words[L.first + k].rc;
                    if (!any) { u = wr; any = true; } else UnionRect(&u, &u, &wr);
                }
            }
            if (!any) continue;
            InflateRect(&u, 3, 2);
            hits.push_back({sp.kind, L.text.substr(sp.start, sp.end - sp.start), u});
        }
    }
    return hits;
}

} // namespace pii
