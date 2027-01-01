#pragma once
#include <string>
#include <filesystem>
#include <cstdint>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace sqlx {
struct Api {
    int (*open_v2)(const char *, sqlite3 **, int, const char *) = nullptr;
    int (*close)(sqlite3 *) = nullptr;
    int (*close_v2)(sqlite3 *) = nullptr;
    const char *(*errmsg)(sqlite3 *) = nullptr;
    int (*busy_timeout)(sqlite3 *, int) = nullptr;
    int (*exec)(sqlite3 *, const char *, void *, void *, void *) = nullptr;
    int (*prepare_v2)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **) = nullptr;
    int (*finalize_v2)(sqlite3_stmt *) = nullptr;
    int (*step)(sqlite3_stmt *) = nullptr;
    int (*reset)(sqlite3_stmt *) = nullptr;
    int (*clear_bindings)(sqlite3_stmt *) = nullptr;
    int (*bind_null)(sqlite3_stmt *, int) = nullptr;
    int (*bind_int64)(sqlite3_stmt *, int, long long) = nullptr;
    int (*bind_double)(sqlite3_stmt *, int, double) = nullptr;
    int (*bind_text)(sqlite3_stmt *, int, const char *, int, void (*)(void *)) = nullptr;
    int (*bind_blob)(sqlite3_stmt *, int, const void *, int, void (*)(void *)) = nullptr;
    int (*column_count)(sqlite3_stmt *) = nullptr;
    int (*column_type)(sqlite3_stmt *, int) = nullptr;
    long long (*column_int64)(sqlite3_stmt *, int) = nullptr;
    double (*column_double)(sqlite3_stmt *, int) = nullptr;
    const unsigned char *(*column_text)(sqlite3_stmt *, int) = nullptr;
    const void *(*column_blob)(sqlite3_stmt *, int) = nullptr;
    int (*column_bytes)(sqlite3_stmt *, int) = nullptr;
    int (*changes)(sqlite3 *) = nullptr;
    long long (*last_insert_rowid)(sqlite3 *) = nullptr;
    void *(*backup_init)(sqlite3 *, const char *, sqlite3 *, const char *) = nullptr;
    int (*backup_step)(void *, int) = nullptr;
    int (*backup_finish)(void *) = nullptr;
    void (*free_mem)(void *) = nullptr;
    const char *(*libversion)(void) = nullptr;
    bool loaded() const { return open_v2 != nullptr; }
};
Api &api();
void ensure_loaded();
}

// Static binding helpers for sqlite3_destructor_type constants.
inline void (*sql_static())(void *) { return nullptr; }
void *sql_transient();

class Db {
public:
    sqlite3 *db = nullptr;
    Db() = default;
    Db(const std::filesystem::path &path, bool readOnly = false, bool create = true);
    ~Db();
    Db(const Db &) = delete;
    Db &operator=(const Db &) = delete;
    void open(const std::filesystem::path &path, bool readOnly = false, bool create = true);
    void close();
    void exec(const std::string &sql);
    void begin(bool immediate = false);
    void commit();
    void rollback();
    void backup_to(const std::filesystem::path &dest);
    void busy_timeout(int ms);
    sqlite3 *raw() { return db; }
    std::string err();
};

class Stmt {
public:
    sqlite3 *db = nullptr;
    sqlite3_stmt *st = nullptr;
    Stmt() = default;
    Stmt(Db &d, const std::string &sql);
    ~Stmt();
    Stmt(const Stmt &) = delete;
    Stmt &operator=(const Stmt &) = delete;
    Stmt(Stmt &&o) noexcept : db(o.db), st(o.st) { o.db = nullptr; o.st = nullptr; }
    void reset();
    void bind(int i, long long v);
    void bind(int i, int v) { bind(i, (long long)v); }
    void bind(int i, double v);
    void bind(int i, const std::string &v);
    void bind_text(int i, const std::string &v);
    void bind_blob(int i, const void *p, size_t n);
    void bind_null(int i);
    bool step(); // true if a row is available
    int cols();
    int type(int i);
    long long i64(int i);
    int integer(int i) { return (int)i64(i); }
    double dbl(int i);
    std::string text(int i);
    std::string blob(int i);
    void finalize();
    void exec_done(); // step to completion for non-query
};
