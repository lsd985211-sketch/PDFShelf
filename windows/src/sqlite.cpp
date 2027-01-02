#include "sqlite.h"
#include "util.h"
#include <stdexcept>
#include <mutex>

namespace sqlx {
static Api A;
static HMODULE mod = nullptr;
Api &api() { ensure_loaded(); return A; }
void ensure_loaded() {
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t buf[32768];
        DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
        std::filesystem::path dir = std::filesystem::path(std::wstring(buf, n)).parent_path();
        // Windows ships winsqlite3.dll; prefer it (full SQLite API, no extra DLL).
        mod = LoadLibraryW(L"winsqlite3.dll");
        if (!mod) mod = LoadLibraryW((dir / L"sqlite3.dll").c_str());
        if (!mod) throw std::runtime_error("无法加载 SQLite 运行库");
        auto get = [&](auto &fn, const char *name) {
            fn = (std::remove_reference_t<decltype(fn)>)GetProcAddress(mod, name);
            if (!fn) throw std::runtime_error(std::string("SQLite 缺少函数: ") + name);
        };
        get(A.open_v2, "sqlite3_open_v2"); get(A.close, "sqlite3_close");
        A.close_v2 = (decltype(A.close_v2))GetProcAddress(mod, "sqlite3_close_v2");
        get(A.errmsg, "sqlite3_errmsg"); get(A.busy_timeout, "sqlite3_busy_timeout");
        get(A.exec, "sqlite3_exec"); get(A.prepare_v2, "sqlite3_prepare_v2");
        get(A.finalize_v2, "sqlite3_finalize"); get(A.step, "sqlite3_step");
        get(A.reset, "sqlite3_reset"); get(A.clear_bindings, "sqlite3_clear_bindings");
        get(A.bind_null, "sqlite3_bind_null"); get(A.bind_int64, "sqlite3_bind_int64");
        get(A.bind_double, "sqlite3_bind_double"); get(A.bind_text, "sqlite3_bind_text");
        get(A.bind_blob, "sqlite3_bind_blob"); get(A.column_count, "sqlite3_column_count");
        get(A.column_type, "sqlite3_column_type"); get(A.column_int64, "sqlite3_column_int64");
        get(A.column_double, "sqlite3_column_double"); get(A.column_text, "sqlite3_column_text");
        get(A.column_blob, "sqlite3_column_blob"); get(A.column_bytes, "sqlite3_column_bytes");
        get(A.changes, "sqlite3_changes"); get(A.last_insert_rowid, "sqlite3_last_insert_rowid");
        get(A.backup_init, "sqlite3_backup_init"); get(A.backup_step, "sqlite3_backup_step");
        get(A.backup_finish, "sqlite3_backup_finish"); get(A.free_mem, "sqlite3_free");
        get(A.libversion, "sqlite3_libversion");
    });
}
}

void *sql_transient() { return (void *)(intptr_t)-1; }

Db::Db(const std::filesystem::path &path, bool readOnly, bool create) { open(path, readOnly, create); }
Db::~Db() { close(); }
void Db::open(const std::filesystem::path &path, bool readOnly, bool create) {
    close();
    sqlx::ensure_loaded();
    int flags = readOnly ? 1 /*SQLITE_OPEN_READONLY*/ : (2 | 4 /*READWRITE|CREATE*/);
    if (!create && !readOnly) flags = 2;
    int rc = sqlx::A.open_v2(utf8(path).c_str(), &db, flags, nullptr);
    if (rc != 0) {
        std::string msg = db ? sqlx::A.errmsg(db) : "open failed";
        if (db) { sqlx::A.close(db); db = nullptr; }
        throw std::runtime_error("无法打开批注库: " + msg);
    }
    sqlx::A.busy_timeout(db, 3000);
    sqlx::A.exec(db, "PRAGMA foreign_keys=ON", nullptr, nullptr, nullptr);
}
void Db::busy_timeout(int ms) { sqlx::A.busy_timeout(db,ms); }
void Db::close() {
    if (db) {
        if (sqlx::A.close_v2) sqlx::A.close_v2(db);
        else sqlx::A.close(db);
        db = nullptr;
    }
}
std::string Db::err() { return db ? sqlx::A.errmsg(db) : "db closed"; }
void Db::exec(const std::string &sql) {
    char *msg = nullptr;
    int rc = sqlx::A.exec(db, sql.c_str(), nullptr, nullptr, &msg);
    if (rc != 0) {
        std::string m = msg ? msg : err();
        if (msg) sqlx::A.free_mem(msg);
        throw std::runtime_error("SQLite: " + m);
    }
}
void Db::begin(bool immediate) { exec(immediate ? "BEGIN IMMEDIATE" : "BEGIN"); }
void Db::commit() { exec("COMMIT"); }
void Db::rollback() { try { exec("ROLLBACK"); } catch (...) {} }
void Db::backup_to(const std::filesystem::path &dest) {
    Db out(dest);
    void *bk = sqlx::A.backup_init(out.raw(), "main", db, "main");
    if (!bk) throw std::runtime_error("无法备份批注库: " + out.err());
    bool ok = false;
    for (int tries = 0; tries < 20; ++tries) {
        int rc = sqlx::A.backup_step(bk, -1);
        if (rc == 101 /*DONE*/) { ok = true; break; }
        if (rc == 5 /*BUSY*/ || rc == 6 /*LOCKED*/) { sleep_ms(50); continue; }
        break;
    }
    int finish = sqlx::A.backup_finish(bk);
    if (!ok || finish != 0) throw std::runtime_error("批注库备份失败");
}

Stmt::Stmt(Db &d, const std::string &sql) : db(d.raw()) {
    int rc = sqlx::A.prepare_v2(db, sql.c_str(), -1, &st, nullptr);
    if (rc != 0) throw std::runtime_error("SQLite prepare: " + std::string(sqlx::A.errmsg(db)));
}
Stmt::~Stmt() { finalize(); }
void Stmt::finalize() {
    if (st) { sqlx::A.finalize_v2(st); st = nullptr; }
}
void Stmt::reset() {
    sqlx::A.reset(st);
    sqlx::A.clear_bindings(st);
}
void Stmt::bind(int i, long long v) { sqlx::A.bind_int64(st, i, v); }
void Stmt::bind(int i, double v) { sqlx::A.bind_double(st, i, v); }
void Stmt::bind(int i, const std::string &v) { bind_text(i, v); }
void Stmt::bind_text(int i, const std::string &v) {
    sqlx::A.bind_text(st, i, v.data(), (int)v.size(), (void (*)(void *))sql_transient());
}
void Stmt::bind_blob(int i, const void *p, size_t n) {
    sqlx::A.bind_blob(st, i, p, (int)n, (void (*)(void *))sql_transient());
}
void Stmt::bind_null(int i) { sqlx::A.bind_null(st, i); }
bool Stmt::step() {
    int rc = sqlx::A.step(st);
    if (rc == 100 /*ROW*/) return true;
    if (rc == 101 /*DONE*/) return false;
    throw std::runtime_error("SQLite step: " + std::string(sqlx::A.errmsg(db)));
}
int Stmt::cols() { return sqlx::A.column_count(st); }
int Stmt::type(int i) { return sqlx::A.column_type(st, i); }
long long Stmt::i64(int i) { return sqlx::A.column_int64(st, i); }
double Stmt::dbl(int i) { return sqlx::A.column_double(st, i); }
std::string Stmt::text(int i) {
    const unsigned char *p = sqlx::A.column_text(st, i);
    if (!p) return {};
    int n = sqlx::A.column_bytes(st, i);
    return std::string((const char *)p, (size_t)n);
}
std::string Stmt::blob(int i) {
    const void *p = sqlx::A.column_blob(st, i);
    if (!p) return {};
    int n = sqlx::A.column_bytes(st, i);
    return std::string((const char *)p, (size_t)n);
}
void Stmt::exec_done() { while (step()) {} }
