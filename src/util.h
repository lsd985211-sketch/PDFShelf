#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <filesystem>
#include <cstdint>
#include <stdexcept>
#include <optional>

namespace fs = std::filesystem;

std::wstring to_wide(const std::string &s);      // UTF-8 -> UTF-16
std::string to_utf8(const std::wstring &s);      // UTF-16 -> UTF-8
std::string utf8(const fs::path &p);
fs::path to_path(const std::string &u8);
inline fs::path to_path(const std::wstring &w) { return fs::path(w); }
inline fs::path to_path(const wchar_t *w) { return fs::path(w); }

double now_epoch();
long long now_ns();
void sleep_ms(int ms);
std::string time_text(const char *fmt = "%Y%m%d-%H%M%S");
std::string random_hex(size_t bytes);
std::string hex_encode(const unsigned char *p, size_t n);
std::vector<unsigned char> hex_decode(const std::string &hex, bool *ok = nullptr);
bool is_hex_lower(const std::string &s, size_t n);
std::string base64_encode(const std::string &raw);
bool base64_decode(const std::string &b64, std::string &out);

// SHA-256
std::string sha256_hex(const std::string &data);
std::string sha256_hex(const unsigned char *data, size_t len);
std::string sha256_file(const fs::path &path);
// Header compatible with startup_cache.py: 32 raw hash bytes + payload.
bool verified_cache_read(const fs::path &path, size_t limit, std::string &out);
bool verified_cache_write(const fs::path &path, const std::string &data);

// Files
bool read_file(const fs::path &path, std::string &out);
// A writer must distinguish a missing record from an unreadable one.
bool read_record(const fs::path &path, std::string &out);
std::string read_text(const fs::path &path);
void write_file(const fs::path &path, const std::string &data);
void atomic_write(const fs::path &path, const std::string &data, bool do_fsync = false, bool retries = true);
bool file_exists(const fs::path &path);
bool dir_exists(const fs::path &path);
bool is_reparse(const fs::path &path);
void ensure_dir(const fs::path &path);
void remove_file(const fs::path &path);
bool move_replace(const fs::path &from, const fs::path &to, bool retries = true);
std::vector<fs::path> list_dir(const fs::path &path);
std::string normcase_path(const fs::path &p);
std::wstring lower_wide(const std::wstring &s);
std::wstring upper_wide(const std::wstring &s);
std::string trim_text(const std::string &s);

struct Stamp {
    uint64_t dev = 0, ino = 0, size = 0, mtime_ns = 0;
    long long changed = 0; // filesystem change time, for metadata cache invalidation
    bool operator==(const Stamp &o) const {
        return ino == o.ino && size == o.size && mtime_ns == o.mtime_ns;
    }
    bool same_revision(const Stamp &o) const {
        return *this==o && dev==o.dev && changed==o.changed;
    }
    bool operator!=(const Stamp &o) const { return !(*this == o); }
    std::string text() const;
};
Stamp file_stamp(const fs::path &path);
bool stamp_valid(const Stamp &s);

std::string win_error_text(DWORD err = GetLastError());

// Non-blocking exclusive file lock (msvcrt.locking compatible region semantics).
struct FileLock {
    HANDLE h = INVALID_HANDLE_VALUE;
    FileLock() = default;
    explicit FileLock(const fs::path &path, int attempts = 10, int wait_ms = 30);
    ~FileLock();
    FileLock(const FileLock &) = delete;
    FileLock &operator=(const FileLock &) = delete;
};

struct NamedMutex {
    HANDLE h = nullptr;
    bool held = false;
    explicit NamedMutex(const std::wstring &name, DWORD wait_ms = 0);
    ~NamedMutex();
    NamedMutex(const NamedMutex &) = delete;
    NamedMutex &operator=(const NamedMutex &) = delete;
};

// Clipboard helper: retries a few times; caller owns opened clipboard for the guard's lifetime.
struct Clipboard {
    HWND owner = nullptr;
    bool opened = false;
    explicit Clipboard(HWND hwnd, int attempts = 6);
    ~Clipboard();
    Clipboard(const Clipboard &) = delete;
    Clipboard &operator=(const Clipboard &) = delete;
};

std::string get_env_u8(const wchar_t *name);
void set_env_u8(const wchar_t *name, const std::string &value);

// Launch a child process with inherited environment plus extra entries.
struct Child {
    HANDLE process = nullptr;
    DWORD pid = 0;
    bool valid() const { return process != nullptr; }
    DWORD wait(int ms = INFINITE) const;
    DWORD exit_code() const;
    void close();
    ~Child() { close(); }
};
Child launch_child(const fs::path &exe, const std::wstring &cmdline, const fs::path &cwd,
                   const std::vector<std::pair<std::wstring, std::wstring>> &env_extra = {});
bool file_of_process(DWORD pid, fs::path &out);
bool run_self_wait(const fs::path &exe, const std::wstring &args, const fs::path &cwd, DWORD &code, int timeout_ms = 30000);

// URL/markdown helpers
std::string url_quote(const std::string &s, const std::string &safe);
std::string html_escape(const std::string &s);

// Shell shortcuts
bool read_shortcut(const fs::path &lnk, std::wstring &target, std::wstring &args, std::wstring &wcwd,
                   std::wstring &icon, int &icon_index);
bool write_shortcut(const fs::path &lnk, const std::wstring &target, const std::wstring &args,
                    const std::wstring &cwd, const std::wstring &icon, const std::wstring &desc);
void shell_notify_created(const fs::path &path);
void shell_notify_update(const fs::path &path);
bool recycle_file(const fs::path &path);
void reveal_in_explorer(const fs::path &path);

// Registry / windows
std::wstring exe_path();
std::wstring exe_dir();
std::wstring system_default_path();
std::string file_version_of(const fs::path &path); // "a.b.c.d" or empty

fs::path desktop_dir(bool requireKnownFolder = false);
