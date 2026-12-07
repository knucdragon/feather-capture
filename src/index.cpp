#include "index.h"
#include "util.h"
#include "settings.h"
#include "../third_party/sqlite/sqlite3.h"

namespace idx {

namespace {
sqlite3* g_db = nullptr;
std::recursive_mutex g_mu;

struct Stmt {
    sqlite3_stmt* s = nullptr;
    Stmt(const char* sql) { if (g_db) sqlite3_prepare_v2(g_db, sql, -1, &s, nullptr); }
    ~Stmt() { if (s) sqlite3_finalize(s); }
    explicit operator bool() const { return s != nullptr; }
    void Text(int i, const std::wstring& v) { std::string u = util::ToUtf8(v); sqlite3_bind_text(s, i, u.c_str(), (int)u.size(), SQLITE_TRANSIENT); }
    void TextA(int i, const std::string& v) { sqlite3_bind_text(s, i, v.c_str(), (int)v.size(), SQLITE_TRANSIENT); }
    void Int(int i, int64_t v) { sqlite3_bind_int64(s, i, v); }
    int Step() { return sqlite3_step(s); }
    std::wstring ColW(int i) { auto p = (const char*)sqlite3_column_text(s, i); return p ? util::FromUtf8(p) : L""; }
    std::string ColA(int i) { auto p = (const char*)sqlite3_column_text(s, i); return p ? std::string(p) : ""; }
    int64_t ColI(int i) { return sqlite3_column_int64(s, i); }
};

bool Exec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(g_db, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

const char* kCols = "id,path,size,mtime,width,height,captured_at,app,title,url,source,ocr_state,ocr_lang,text,words,original,sha256";

Rec Read(Stmt& st) {
    Rec r;
    r.id = st.ColI(0);
    r.path = st.ColW(1);
    r.size = st.ColI(2);
    r.mtime = st.ColI(3);
    r.w = (int)st.ColI(4);
    r.h = (int)st.ColI(5);
    r.capturedAt = st.ColI(6);
    r.app = st.ColW(7);
    r.title = st.ColW(8);
    r.url = st.ColW(9);
    r.source = st.ColW(10);
    r.ocrState = (int)st.ColI(11);
    r.lang = st.ColW(12);
    r.text = st.ColW(13);
    r.words = st.ColA(14);
    r.original = st.ColW(15);
    r.sha256 = st.ColA(16);
    return r;
}
} // namespace

int64_t NowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return FileTimeMs(ft);
}
int64_t FileTimeMs(const FILETIME& ft) {
    int64_t t = (int64_t)(((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime);
    return (t - 116444736000000000LL) / 10000;
}

std::wstring DbPath() {
    std::wstring dir = util::Join(KnownFolder(FOLDERID_LocalAppData), L"FeatherX");
    CreateDirectoryW(dir.c_str(), nullptr);
    dir = util::Join(dir, L"search");
    CreateDirectoryW(dir.c_str(), nullptr);
    return util::Join(dir, L"image-text.db");
}

bool Open() { return OpenAt(DbPath()); }

bool OpenAt(const std::wstring& dbPath) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (g_db) return true;
    std::string path = util::ToUtf8(dbPath);
    if (sqlite3_open_v2(path.c_str(), &g_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        if (g_db) sqlite3_close(g_db);
        g_db = nullptr;
        return false;
    }
    sqlite3_busy_timeout(g_db, 3000);
    Exec("PRAGMA journal_mode=WAL;");
    Exec("PRAGMA synchronous=NORMAL;");
    bool ok = Exec(
        "CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);"
        "INSERT OR IGNORE INTO meta(key,value) VALUES('schema','1');"
        "INSERT OR IGNORE INTO meta(key,value) VALUES('writer','FeatherCapture');"
        "CREATE TABLE IF NOT EXISTS images("
        " id INTEGER PRIMARY KEY,"
        " path TEXT NOT NULL UNIQUE COLLATE NOCASE,"
        " size INTEGER DEFAULT 0, mtime INTEGER DEFAULT 0,"
        " width INTEGER DEFAULT 0, height INTEGER DEFAULT 0,"
        " captured_at INTEGER DEFAULT 0,"
        " app TEXT DEFAULT '', title TEXT DEFAULT '', url TEXT DEFAULT '', source TEXT DEFAULT '',"
        " ocr_state INTEGER DEFAULT 0, ocr_lang TEXT DEFAULT '',"
        " text TEXT DEFAULT '', words TEXT DEFAULT '',"
        " original TEXT DEFAULT '', sha256 TEXT DEFAULT '');"
        "CREATE INDEX IF NOT EXISTS images_captured ON images(captured_at DESC);"
        "CREATE INDEX IF NOT EXISTS images_ocr ON images(ocr_state);"
        "CREATE VIRTUAL TABLE IF NOT EXISTS images_fts USING fts5("
        " text, title, app, url, path, content='images', content_rowid='id', tokenize='trigram');"
        "CREATE TRIGGER IF NOT EXISTS images_ai AFTER INSERT ON images BEGIN"
        "  INSERT INTO images_fts(rowid,text,title,app,url,path) VALUES(new.id,new.text,new.title,new.app,new.url,new.path);"
        " END;"
        "CREATE TRIGGER IF NOT EXISTS images_ad AFTER DELETE ON images BEGIN"
        "  INSERT INTO images_fts(images_fts,rowid,text,title,app,url,path) VALUES('delete',old.id,old.text,old.title,old.app,old.url,old.path);"
        " END;"
        "CREATE TRIGGER IF NOT EXISTS images_au AFTER UPDATE OF text,title,app,url,path ON images BEGIN"
        "  INSERT INTO images_fts(images_fts,rowid,text,title,app,url,path) VALUES('delete',old.id,old.text,old.title,old.app,old.url,old.path);"
        "  INSERT INTO images_fts(rowid,text,title,app,url,path) VALUES(new.id,new.text,new.title,new.app,new.url,new.path);"
        " END;");
    if (!ok) { sqlite3_close(g_db); g_db = nullptr; }
    return ok;
}

void Close() {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (g_db) sqlite3_close(g_db);
    g_db = nullptr;
}

bool IsOpen() { return g_db != nullptr; }

int64_t Upsert(const Rec& r) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return 0;
    Stmt st("INSERT INTO images(path,size,mtime,width,height,captured_at,app,title,url,source,sha256) VALUES(?,?,?,?,?,?,?,?,?,?,?)"
            " ON CONFLICT(path) DO UPDATE SET size=excluded.size, mtime=excluded.mtime, width=excluded.width, height=excluded.height,"
            " captured_at=CASE WHEN excluded.captured_at>0 THEN excluded.captured_at ELSE images.captured_at END,"
            " app=CASE WHEN excluded.app<>'' THEN excluded.app ELSE images.app END,"
            " title=CASE WHEN excluded.title<>'' THEN excluded.title ELSE images.title END,"
            " url=CASE WHEN excluded.url<>'' THEN excluded.url ELSE images.url END,"
            " source=CASE WHEN excluded.source<>'' THEN excluded.source ELSE images.source END,"
            " sha256=excluded.sha256");
    if (!st) return 0;
    st.Text(1, r.path);
    st.Int(2, r.size);
    st.Int(3, r.mtime);
    st.Int(4, r.w);
    st.Int(5, r.h);
    st.Int(6, r.capturedAt);
    st.Text(7, r.app);
    st.Text(8, r.title);
    st.Text(9, r.url);
    st.Text(10, r.source);
    st.TextA(11, r.sha256);
    if (st.Step() != SQLITE_DONE) return 0;
    Stmt q("SELECT id FROM images WHERE path=?");
    q.Text(1, r.path);
    return q.Step() == SQLITE_ROW ? q.ColI(0) : 0;
}

bool SetOcr(const std::wstring& path, int state, const std::wstring& lang, const std::wstring& text, const std::string& words) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return false;
    Stmt st("UPDATE images SET ocr_state=?, ocr_lang=?, text=?, words=? WHERE path=?");
    st.Int(1, state);
    st.Text(2, lang);
    st.Text(3, text);
    st.TextA(4, words);
    st.Text(5, path);
    return st.Step() == SQLITE_DONE && sqlite3_changes(g_db) > 0;
}

bool SetFileInfo(const std::wstring& path, int64_t size, int64_t mtime, const std::string& sha) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return false;
    Stmt st("UPDATE images SET size=?, mtime=?, sha256=? WHERE path=?");
    st.Int(1, size);
    st.Int(2, mtime);
    st.TextA(3, sha);
    st.Text(4, path);
    return st.Step() == SQLITE_DONE;
}

bool SetOriginal(const std::wstring& path, const std::wstring& original) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return false;
    Stmt st("UPDATE images SET original=? WHERE path=?");
    st.Text(1, original);
    st.Text(2, path);
    return st.Step() == SQLITE_DONE;
}

bool Get(const std::wstring& path, Rec& out) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return false;
    std::string sql = std::string("SELECT ") + kCols + " FROM images WHERE path=?";
    Stmt st(sql.c_str());
    st.Text(1, path);
    if (st.Step() != SQLITE_ROW) return false;
    out = Read(st);
    return true;
}

bool Remove(const std::wstring& path) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return false;
    Stmt st("DELETE FROM images WHERE path=?");
    st.Text(1, path);
    return st.Step() == SQLITE_DONE;
}

bool Rename(const std::wstring& from, const std::wstring& to) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return false;
    Stmt st("UPDATE images SET path=? WHERE path=?");
    st.Text(1, to);
    st.Text(2, from);
    return st.Step() == SQLITE_DONE;
}

std::vector<Rec> Recent(int limit, int days, const std::wstring& source) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    std::vector<Rec> out;
    if (!g_db) return out;
    std::string sql = std::string("SELECT ") + kCols + " FROM images WHERE captured_at>=?" +
                      (source.empty() ? "" : " AND source=?") + " ORDER BY captured_at DESC LIMIT ?";
    Stmt st(sql.c_str());
    int64_t since = days > 0 ? NowMs() - (int64_t)days * 86400000LL : 0;
    int i = 1;
    st.Int(i++, since);
    if (!source.empty()) st.Text(i++, source);
    st.Int(i, limit);
    while (st.Step() == SQLITE_ROW) out.push_back(Read(st));
    return out;
}

std::vector<Rec> Search(const std::wstring& query, int limit) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    std::vector<Rec> out;
    std::wstring q = util::Trim(query);
    if (!g_db || q.empty()) return out;
    // trigram은 세 글자 이상부터 색인으로 찾음 — 그보다 짧으면 LIKE로 (모두 대소문자 무시)
    if (q.size() >= 3) {
        std::wstring phrase = L"\"";
        for (wchar_t c : q) { if (c == L'"') phrase += L"\"\""; else phrase += c; }
        phrase += L"\"";
        std::string sql = std::string("SELECT ") + kCols +
                          " FROM images WHERE id IN (SELECT rowid FROM images_fts WHERE images_fts MATCH ?) ORDER BY captured_at DESC LIMIT ?";
        Stmt st(sql.c_str());
        st.Text(1, phrase);
        st.Int(2, limit);
        while (st.Step() == SQLITE_ROW) out.push_back(Read(st));
    } else {
        std::wstring like = L"%";
        for (wchar_t c : q) { if (c == L'%' || c == L'_' || c == L'\\') like += L'\\'; like += c; }
        like += L"%";
        std::string sql = std::string("SELECT ") + kCols +
                          " FROM images WHERE text LIKE ?1 ESCAPE '\\' OR title LIKE ?1 ESCAPE '\\' OR app LIKE ?1 ESCAPE '\\'"
                          " OR url LIKE ?1 ESCAPE '\\' OR path LIKE ?1 ESCAPE '\\' ORDER BY captured_at DESC LIMIT ?2";
        Stmt st(sql.c_str());
        st.Text(1, like);
        st.Int(2, limit);
        while (st.Step() == SQLITE_ROW) out.push_back(Read(st));
    }
    return out;
}

std::vector<std::wstring> PendingOcr(int limit) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    std::vector<std::wstring> out;
    if (!g_db) return out;
    Stmt st("SELECT path FROM images WHERE ocr_state=0 ORDER BY captured_at DESC LIMIT ?");
    st.Int(1, limit);
    while (st.Step() == SQLITE_ROW) out.push_back(st.ColW(0));
    return out;
}

int64_t Count() {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if (!g_db) return 0;
    Stmt st("SELECT COUNT(*) FROM images");
    return st.Step() == SQLITE_ROW ? st.ColI(0) : 0;
}

} // namespace idx
