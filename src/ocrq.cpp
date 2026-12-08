#include "ocrq.h"
#include "ocr.h"
#include "index.h"
#include "store.h"
#include "settings.h"
#include "util.h"
#include <condition_variable>
#include <deque>
#include <thread>
#include <set>

namespace ocrq {

namespace {
std::mutex mu;
std::condition_variable cv;
std::deque<std::wstring> urgentQ, slowQ;
std::set<std::wstring> queued;   // 소문자 경로 (중복 막기)
std::thread worker, scanner;
std::atomic<bool> stopping{false}, busy{false};
HWND notifyWnd = nullptr;

bool IsImage(const std::wstring& name) {
    std::wstring e = util::Lower(util::Extension(name));
    return e == L"png" || e == L"jpg" || e == L"jpeg" || e == L"bmp" || e == L"webp";
}

void Process(const std::wstring& path) {
    if (!Cfg().ocrEnabled) return;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) { idx::Remove(path); return; }
    // PNG 안에 이미 판독 결과가 있으면 다시 읽지 않음 (다른 PC에서 찍어 MYBOX로 들어온 그림 등)
    // (편집하면 판독 결과 덩어리는 옮기지 않으므로 고친 그림은 늘 다시 읽음)
    std::string json;
    if (store::ReadEmbeddedOcr(path, json)) {
        ocr::Result r;
        if (ocr::FromJson(json, r)) {
            idx::SetOcr(path, idx::OcrDone, r.lang, r.Text(), json);
            return;
        }
    }
    img::Image im;
    if (!img::Load(path, im)) { idx::SetOcr(path, idx::OcrFailed, L"", L"", ""); return; }
    if (!ocr::Available()) { idx::SetOcr(path, idx::OcrSkipped, L"", L"", ""); return; }
    ocr::Result r = ocr::Recognize(im);
    if (!r.ok) { idx::SetOcr(path, idx::OcrFailed, L"", L"", ""); return; }
    json = ocr::ToJson(r);
    idx::SetOcr(path, idx::OcrDone, r.lang, r.Text(), json);
    if (Cfg().embedOcr) store::EmbedOcr(path, json);
}

void Run() {
    // COM(작업 스레드) — WIC·OCR
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stopping) {
        std::wstring path;
        bool slow = false;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [] { return stopping || !urgentQ.empty() || !slowQ.empty(); });
            if (stopping) break;
            if (!urgentQ.empty()) { path = urgentQ.front(); urgentQ.pop_front(); }
            else { path = slowQ.front(); slowQ.pop_front(); slow = true; }
            queued.erase(util::Lower(path));
        }
        busy = true;
        Process(path);
        busy = false;
        if (notifyWnd) PostMessageW(notifyWnd, WM_APP_OCR_DONE, 0, (LPARAM) new std::wstring(path));
        if (slow) {
            // 밀린 것은 천천히 (다른 작업을 방해하지 않게)
            for (int i = 0; i < 10 && !stopping; ++i) Sleep(30);
        }
    }
    CoUninitialize();
}
} // namespace

void ProcessNow(const std::wstring& path) { Process(path); }

void Start(HWND notify) {
    notifyWnd = notify;
    if (worker.joinable()) return;
    stopping = false;
    worker = std::thread(Run);
    // 색인에 판독 전으로 남은 것 (지난번에 끄면서 못 끝낸 것)
    for (auto& p : idx::PendingOcr(5000)) Enqueue(p, false);
}

void Stop() {
    stopping = true;
    cv.notify_all();
    if (worker.joinable()) worker.join();
    if (scanner.joinable()) scanner.join();
}

void Enqueue(const std::wstring& path, bool urgent) {
    if (path.empty()) return;
    {
        std::lock_guard<std::mutex> lk(mu);
        std::wstring key = util::Lower(path);
        if (queued.count(key)) {
            if (!urgent) return;
            // 급한 것으로 올림
            auto it = std::find_if(slowQ.begin(), slowQ.end(), [&](const std::wstring& p) { return util::Lower(p) == key; });
            if (it != slowQ.end()) slowQ.erase(it); else return;
        }
        queued.insert(key);
        (urgent ? urgentQ : slowQ).push_back(path);
    }
    cv.notify_one();
}

static void ScanDir(const std::wstring& dir, int depth) {
    if (stopping || depth > 6) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(util::Join(dir, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (stopping) break;
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        std::wstring full = util::Join(dir, name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) ScanDir(full, depth + 1);
            continue;
        }
        if (!IsImage(name) || name.rfind(L"~fc", 0) == 0) continue;
        idx::Rec r;
        if (idx::Get(full, r)) continue;
        // 처음 보는 그림: 색인에 올리고 판독 줄 끝에
        r = idx::Rec{};
        r.path = full;
        r.size = (int64_t)(((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
        r.mtime = idx::FileTimeMs(fd.ftLastWriteTime);
        store::Meta m;
        if (store::ReadSource(full, m)) {
            r.app = m.app; r.title = m.title; r.url = m.url; r.source = m.source; r.capturedAt = m.timeMs;
        } else {
            r.source = L"folder";
            r.capturedAt = r.mtime;
        }
        idx::Upsert(r);
        Enqueue(full, false);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static std::atomic<bool> scanning{false};
static std::deque<std::wstring> scanDirs;   // mu로 지킴

void ScanFolder(const std::wstring& dir) {
    {
        std::lock_guard<std::mutex> lk(mu);
        for (auto& d : scanDirs) if (util::PathEquals(d, dir)) return;
        scanDirs.push_back(dir);
    }
    // 이미 살피는 중이면 그 스레드가 이어서 처리 (화면 스레드를 막지 않음)
    if (scanning.exchange(true)) return;
    if (scanner.joinable()) scanner.join();   // 끝난 스레드라 바로 돌아옴
    scanner = std::thread([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            std::wstring d;
            {
                std::lock_guard<std::mutex> lk(mu);
                if (scanDirs.empty() || stopping) { scanning = false; break; }
                d = scanDirs.front();
                scanDirs.pop_front();
            }
            ScanDir(d, 0);
        }
        CoUninitialize();
    });
}

int Pending() {
    std::lock_guard<std::mutex> lk(mu);
    return (int)(urgentQ.size() + slowQ.size());
}

bool Busy() { return busy; }

} // namespace ocrq
