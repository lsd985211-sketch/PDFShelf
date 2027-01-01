#include <windows.h>
#include "util.h"
#include <bcrypt.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <cwctype>
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <mutex>
#include <thread>
#include <chrono>
#include <cstdlib>

#pragma comment(lib, "bcrypt.lib")

std::wstring to_wide(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string to_utf8(const std::wstring &w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::string utf8(const fs::path &p) { return to_utf8(p.native()); }
fs::path to_path(const std::string &u8) { return fs::path(to_wide(u8)); }

double now_epoch() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (double)(u.QuadPart - 116444736000000000ULL) / 1e7;
}
long long now_ns() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) * 100ULL);
}
void sleep_ms(int ms) { Sleep((DWORD)ms); }
std::string random_hex(size_t bytes) {
    std::vector<unsigned char> b(bytes);
    if (BCryptGenRandom(nullptr, b.data(), (ULONG)b.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        for (auto &x : b) x = (unsigned char)(rand() & 0xff);
    return hex_encode(b.data(), b.size());
}
std::string hex_encode(const unsigned char *p, size_t n) {
    static const char *h = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; ++i) { out[2 * i] = h[p[i] >> 4]; out[2 * i + 1] = h[p[i] & 15]; }
    return out;
}
std::vector<unsigned char> hex_decode(const std::string &hex, bool *ok) {
    std::vector<unsigned char> out;
    if (ok) *ok = false;
    if (hex.size() % 2) return out;
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        int a = v(hex[i]), b = v(hex[i + 1]);
        if (a < 0 || b < 0) { out.clear(); return out; }
        out.push_back((unsigned char)((a << 4) | b));
    }
    if (ok) *ok = true;
    return out;
}
bool is_hex_lower(const std::string &s, size_t n) {
    if (s.size() != n) return false;
    for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
static const char *B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64_encode(const std::string &raw) {
    std::string out;
    out.reserve(((raw.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < raw.size()) {
        unsigned v = ((unsigned char)raw[i] << 16) | ((unsigned char)raw[i + 1] << 8) | (unsigned char)raw[i + 2];
        out.push_back(B64[(v >> 18) & 63]); out.push_back(B64[(v >> 12) & 63]);
        out.push_back(B64[(v >> 6) & 63]); out.push_back(B64[v & 63]);
        i += 3;
    }
    if (i + 1 == raw.size()) {
        unsigned v = ((unsigned char)raw[i] << 16);
        out.push_back(B64[(v >> 18) & 63]); out.push_back(B64[(v >> 12) & 63]); out += "==";
    } else if (i + 2 == raw.size()) {
        unsigned v = ((unsigned char)raw[i] << 16) | ((unsigned char)raw[i + 1] << 8);
        out.push_back(B64[(v >> 18) & 63]); out.push_back(B64[(v >> 12) & 63]);
        out.push_back(B64[(v >> 6) & 63]); out.push_back('=');
    }
    return out;
}
bool base64_decode(const std::string &in, std::string &out) {
    out.clear();
    if (in.size() % 4) return false;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        const char *p = strchr(B64, c);
        if (!p) return false;
        val = (val << 6) + (int)(p - B64);
        bits += 6;
        if (bits >= 0) { out.push_back((char)((val >> bits) & 0xff)); bits -= 8; }
    }
    // strict: padding only at the end and lengths valid
    size_t pad = 0;
    for (size_t i = in.size(); i > 0 && in[i - 1] == '='; --i) ++pad;
    if (pad > 2) return false;
    for (size_t i = 0; i + pad < in.size(); ++i) {
        char c = in[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/')) return false;
    }
    if (pad && (in.size() != 4 || (pad == 1 && false))) {}
    return true;
}

// ---------- SHA-256 ----------
namespace {
struct Sha256 {
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t len = 0;
    unsigned char buf[64];
    size_t used = 0;
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const unsigned char *p) {
        static const uint32_t K[64] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) | (uint32_t(p[4 * i + 2]) << 8) | p[4 * i + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const unsigned char *p, size_t n) {
        len += n;
        while (n) {
            size_t k = std::min(n, 64 - used);
            memcpy(buf + used, p, k); used += k; p += k; n -= k;
            if (used == 64) { block(buf); used = 0; }
        }
    }
    std::string finish() {
        uint64_t bits = len * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (used != 56) update(&zero, 1);
        unsigned char l[8];
        for (int i = 0; i < 8; ++i) l[7 - i] = (unsigned char)(bits >> (8 * i));
        update(l, 8);
        unsigned char out[32];
        for (int i = 0; i < 8; ++i) {
            out[4 * i] = (unsigned char)(h[i] >> 24); out[4 * i + 1] = (unsigned char)(h[i] >> 16);
            out[4 * i + 2] = (unsigned char)(h[i] >> 8); out[4 * i + 3] = (unsigned char)h[i];
        }
        return hex_encode(out, 32);
    }
};
}
std::string sha256_hex(const unsigned char *data, size_t len) {
    Sha256 s; s.update(data, len); return s.finish();
}
std::string sha256_hex(const std::string &data) { return sha256_hex((const unsigned char *)data.data(), data.size()); }
std::string sha256_file(const fs::path &path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("无法读取文件: " + utf8(path));
    Sha256 s;
    std::vector<unsigned char> buf(1 << 20);
    DWORD n = 0;
    for (;;) {
        if (!ReadFile(h, buf.data(), (DWORD)buf.size(), &n, nullptr)) {
            CloseHandle(h); throw std::runtime_error("文件校验中断："+utf8(path));
        }
        if (!n) break;
        s.update(buf.data(), n);
    }
    CloseHandle(h);
    return s.finish();
}

// ---------- files ----------
bool read_file(const fs::path &path, std::string &out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    auto failed = [&](DWORD error) {
        CloseHandle(h);
        out.clear();
        SetLastError(error);
        return false;
    };
    if (!GetFileSizeEx(h, &sz)) return failed(ERROR_READ_FAULT);
    if (sz.QuadPart < 0 || sz.QuadPart > (1LL << 31)) return failed(ERROR_FILE_TOO_LARGE);
    try { out.resize((size_t)sz.QuadPart); }
    catch (...) { CloseHandle(h); throw; }
    size_t off = 0;
    while (off < out.size()) {
        DWORD n = 0;
        if (!ReadFile(h, &out[off], (DWORD)std::min<size_t>(out.size() - off, 1u << 24), &n, nullptr) || !n)
            return failed(ERROR_READ_FAULT);
        off += n;
    }
    CloseHandle(h);
    return true;
}
bool read_record(const fs::path &path, std::string &out) {
    for (int attempt=0;;++attempt) {
        if (read_file(path,out)) return true;
        DWORD error=GetLastError();
        if (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return false;
        if ((error!=ERROR_SHARING_VIOLATION && error!=ERROR_LOCK_VIOLATION) || attempt==2)
            throw std::runtime_error("未能读取原有记录，已停止写入。请稍后重试。\n"+utf8(path.filename()));
        sleep_ms(30);
    }
}
std::string read_text(const fs::path &path) {
    std::string s;
    if (!read_file(path, s)) throw std::runtime_error("无法读取: " + utf8(path));
    return s;
}
void write_file(const fs::path &path, const std::string &data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("无法写入: " + utf8(path) + " (" + win_error_text() + ")");
    size_t off = 0;
    while (off < data.size()) {
        DWORD n = 0;
        if (!WriteFile(h, data.data() + off, (DWORD)std::min<size_t>(data.size() - off, 1u << 24), &n, nullptr) || !n) {
            CloseHandle(h);
            throw std::runtime_error("写入失败: " + utf8(path) + " (" + win_error_text() + ")");
        }
        off += n;
    }
    CloseHandle(h);
}
void atomic_write(const fs::path &path, const std::string &data, bool do_fsync, bool retries) {
    fs::path dir = path.parent_path();
    if (!dir.empty()) { std::error_code ec; fs::create_directories(dir, ec); }
    HANDLE h = INVALID_HANDLE_VALUE;
    fs::path tmp;
    for (int k = 0; k < 50; ++k) {
        tmp = dir / (L"~ph" + to_wide(random_hex(6)) + L".tmp");
        h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
    }
    if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("无法创建临时文件: " + utf8(dir));
    bool ok = true;
    size_t off = 0;
    while (off < data.size()) {
        DWORD n = 0;
        if (!WriteFile(h, data.data() + off, (DWORD)std::min<size_t>(data.size() - off, 1u << 24), &n, nullptr) || !n) { ok = false; break; }
        off += n;
    }
    if (ok && do_fsync) ok=FlushFileBuffers(h)!=FALSE;
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); throw std::runtime_error("写入临时文件失败: " + utf8(path)); }
    const int delays[3] = {0, 45, 120};
    DWORD last = 0;
    for (int attempt = 0; attempt < (retries ? 3 : 1); ++attempt) {
        if (delays[attempt]) sleep_ms(delays[attempt]);
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
        last = GetLastError();
        if (last != ERROR_ACCESS_DENIED && last != ERROR_SHARING_VIOLATION) break;
    }
    DeleteFileW(tmp.c_str());
    throw std::runtime_error("无法替换文件: " + utf8(path) + " (" + win_error_text(last) + ")");
}
bool file_exists(const fs::path &path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool dir_exists(const fs::path &path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
bool is_reparse(const fs::path &path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}
void ensure_dir(const fs::path &path) {
    std::error_code ec; fs::create_directories(path, ec);
}
void remove_file(const fs::path &path) {
    DeleteFileW(path.c_str());
}
bool move_replace(const fs::path &from, const fs::path &to, bool retries) {
    const int delays[3] = {0, 45, 120};
    DWORD last = 0;
    for (int attempt = 0; attempt < (retries ? 3 : 1); ++attempt) {
        if (delays[attempt]) sleep_ms(delays[attempt]);
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        last = GetLastError();
        if (last != ERROR_ACCESS_DENIED && last != ERROR_SHARING_VIOLATION) break;
    }
    SetLastError(last);
    return false;
}
std::vector<fs::path> list_dir(const fs::path &dir) {
    std::vector<fs::path> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir / L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        out.emplace_back(dir / fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}
std::wstring lower_wide(const std::wstring &s) {
    std::wstring out = s;
    if (!out.empty()) CharLowerBuffW(&out[0], (DWORD)out.size());
    return out;
}
std::wstring upper_wide(const std::wstring &s) {
    std::wstring out = s;
    if (!out.empty()) CharUpperBuffW(&out[0], (DWORD)out.size());
    return out;
}
std::string normcase_path(const fs::path &p) { return to_utf8(lower_wide(p.native())); }
std::string trim_text(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}
bool stamp_valid(const Stamp &s) { return s.size != 0 || s.ino != 0; }
Stamp file_stamp(const fs::path &path) {
    HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION fi{};
    bool ok = GetFileInformationByHandle(h, &fi);
    FILE_BASIC_INFO basic{};
    bool hasChange = GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic));
    CloseHandle(h);
    if (!ok) return {};
    Stamp s;
    s.size = ((uint64_t)fi.nFileSizeHigh << 32) | fi.nFileSizeLow;
    s.ino = ((uint64_t)fi.nFileIndexHigh << 32) | fi.nFileIndexLow;
    ULARGE_INTEGER mt; mt.LowPart = fi.ftLastWriteTime.dwLowDateTime; mt.HighPart = fi.ftLastWriteTime.dwHighDateTime;
    s.mtime_ns = (mt.QuadPart - 116444736000000000ULL) * 100ULL;
    s.dev = fi.dwVolumeSerialNumber;
    if (hasChange) s.changed = basic.ChangeTime.QuadPart;
    return s;
}
std::string Stamp::text() const {
    return std::to_string(dev) + "-" + std::to_string(ino) + "-" + std::to_string(size) + "-" + std::to_string(mtime_ns);
}
std::string win_error_text(DWORD err) {
    wchar_t *buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&buf, 0, nullptr);
    std::string out = buf ? to_utf8(buf) : ("error " + std::to_string(err));
    if (buf) LocalFree(buf);
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) out.pop_back();
    return out;
}
std::string time_text(const char *fmt) {
    SYSTEMTIME st; GetLocalTime(&st);
    char buf[128];
    // Support the two formats this app needs without depending on locale.
    if (!strcmp(fmt, "%Y%m%d-%H%M%S")) snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    else snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

FileLock::FileLock(const fs::path &path, int attempts, int wait_ms) {
    for (int i = 0; i < attempts; ++i) {
        h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            if (LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) return;
            CloseHandle(h); h = INVALID_HANDLE_VALUE;
        }
        if (i + 1 < attempts) sleep_ms(wait_ms);
    }
    throw std::runtime_error("无法锁定文件: " + utf8(path));
}
FileLock::~FileLock() {
    if (h != INVALID_HANDLE_VALUE) {
        OVERLAPPED ov{};
        UnlockFileEx(h, 0, 1, 0, &ov);
        CloseHandle(h);
    }
}

NamedMutex::NamedMutex(const std::wstring &name, DWORD wait_ms) {
    h = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!h) return;
    DWORD r = WaitForSingleObject(h, wait_ms);
    held = (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED);
}
NamedMutex::~NamedMutex() {
    if (h) {
        if (held) ReleaseMutex(h);
        CloseHandle(h);
    }
}

Clipboard::Clipboard(HWND hwnd, int attempts) : owner(hwnd) {
    for (int i = 0; i < attempts; ++i) {
        if (OpenClipboard(hwnd)) { opened = true; return; }
        if (i + 1 < attempts) sleep_ms(30);
    }
}
Clipboard::~Clipboard() { if (opened) CloseClipboard(); }

std::string get_env_u8(const wchar_t *name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return {};
    std::wstring w(n, L'\0');
    n = GetEnvironmentVariableW(name, &w[0], n);
    w.resize(n);
    return to_utf8(w);
}
void set_env_u8(const wchar_t *name, const std::string &value) {
    SetEnvironmentVariableW(name, value.empty() ? nullptr : to_wide(value).c_str());
}
bool verified_cache_read(const fs::path &path, size_t limit, std::string &out) {
    out.clear();
    if (is_reparse(path) || !file_exists(path)) return false;
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    uint64_t size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    if (size < 32 || size > limit + 32) return false;
    std::string raw;
    if (!read_file(path, raw) || raw.size() < 32) return false;
    std::string data = raw.substr(32);
    if (data.size() > limit) return false;
    if (sha256_hex(data) != hex_encode((const unsigned char *)raw.data(), 32)) return false;
    out.swap(data);
    return true;
}
bool verified_cache_write(const fs::path &path, const std::string &data) {
    if (data.size() > (8u << 20)) return false;
    auto raw = hex_decode(sha256_hex(data));
    raw.insert(raw.end(), data.begin(), data.end());
    std::string blob((const char *)raw.data(), raw.size());
    try { atomic_write(path, blob, false, false); return true; } catch (...) { return false; }
}

Child launch_child(const fs::path &exe, const std::wstring &cmdline, const fs::path &cwd,
                   const std::vector<std::pair<std::wstring, std::wstring>> &env_extra) {
    // Build an environment block from the current environment plus overrides.
    std::vector<std::wstring> envs;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (LPWCH p = block; *p; p += wcslen(p) + 1) {
            std::wstring e = p;
            auto eq = e.find(L'=');
            if (eq != std::wstring::npos) {
                std::wstring key = e.substr(0, eq);
                bool replaced = false;
                for (auto &kv : env_extra) {
                    if (_wcsicmp(kv.first.c_str(), key.c_str()) == 0) { replaced = true; break; }
                }
                if (replaced) continue;
            }
            envs.push_back(e);
        }
        FreeEnvironmentStringsW(block);
    }
    for (auto &kv : env_extra) envs.push_back(kv.first + L"=" + kv.second);
    std::sort(envs.begin(), envs.end(), [](const std::wstring &a, const std::wstring &b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    std::wstring envblock;
    for (auto &e : envs) { envblock += e; envblock.push_back(L'\0'); }
    envblock.push_back(L'\0');
    std::wstring cmd = cmdline;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    Child child;
    if (!CreateProcessW(exe.c_str(), cmd.empty() ? nullptr : &cmd[0], nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, envblock.empty() ? nullptr : &envblock[0],
                        cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) return child;
    CloseHandle(pi.hThread);
    child.process = pi.hProcess;
    child.pid = pi.dwProcessId;
    return child;
}
DWORD Child::wait(int ms) const {
    if (!process) return WAIT_FAILED;
    return WaitForSingleObject(process, (DWORD)ms);
}
DWORD Child::exit_code() const {
    DWORD c = 0;
    if (process) GetExitCodeProcess(process, &c);
    return c;
}
void Child::close() {
    if (process) { CloseHandle(process); process = nullptr; }
}
bool file_of_process(DWORD pid, fs::path &out) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    wchar_t buf[32768];
    DWORD n = 32768;
    bool ok = QueryFullProcessImageNameW(h, 0, buf, &n) != 0;
    CloseHandle(h);
    if (ok) out = fs::path(buf);
    return ok;
}
bool run_self_wait(const fs::path &exe, const std::wstring &args, const fs::path &cwd, DWORD &code, int timeout_ms) {
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    if (!args.empty()) cmd += L" " + args;
    Child c = launch_child(exe, cmd, cwd, {});
    if (!c.valid()) return false;
    bool done = c.wait(timeout_ms) == WAIT_OBJECT_0;
    if (!done) {
        TerminateProcess(c.process, 1);
        c.wait(2000);
    }
    code = c.exit_code();
    return done;
}

std::string url_quote(const std::string &s, const std::string &safe) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            strchr(safe.c_str(), c)) out.push_back((char)c);
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}
std::string html_escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (c == '\'') out += "&#x27;";
        else out.push_back(c);
    }
    return out;
}

bool read_shortcut(const fs::path &lnk, std::wstring &target, std::wstring &args, std::wstring &wcwd,
                   std::wstring &icon, int &icon_index) {
    IShellLinkW *link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&link))) return false;
    IPersistFile *file = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void **)&file))) {
        if (SUCCEEDED(file->Load(lnk.c_str(), STGM_READ))) {
            wchar_t buf[32768] = {};
            if (SUCCEEDED(link->GetPath(buf, 32768, nullptr, SLGP_RAWPATH)) && *buf) {
                target = buf;
                *buf = 0;
                if (SUCCEEDED(link->GetArguments(buf, 32768))) {
                    args = buf;
                    *buf = 0;
                    if (SUCCEEDED(link->GetWorkingDirectory(buf, 32768))) wcwd = buf;
                    *buf = 0;
                    if (SUCCEEDED(link->GetIconLocation(buf, 32768, &icon_index))) icon = buf;
                    ok = true;
                }
            }
        }
        file->Release();
    }
    link->Release();
    return ok;
}
bool write_shortcut(const fs::path &lnk, const std::wstring &target, const std::wstring &args,
                    const std::wstring &cwd, const std::wstring &icon, const std::wstring &desc) {
    IShellLinkW *link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&link))) return false;
    bool ok = false;
    // IPersistFile::Save would notify Explorer of a temporary .lnk. Serialize
    // privately instead. The caller publishes just the committed name.
    IPersistStream *persist = nullptr;
    if (SUCCEEDED(link->SetPath(target.c_str())) &&
        SUCCEEDED(link->SetArguments(args.c_str())) &&
        SUCCEEDED(link->SetWorkingDirectory(cwd.c_str())) &&
        SUCCEEDED(link->SetIconLocation(icon.c_str(), 0)) &&
        SUCCEEDED(link->SetDescription(desc.c_str())) &&
        SUCCEEDED(link->QueryInterface(IID_IPersistStream, (void **)&persist))) {
        IStream *stream = nullptr;
        DWORD mode = STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_FAILIFTHERE;
        if (SUCCEEDED(SHCreateStreamOnFileEx(lnk.c_str(), mode, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream))) {
            ok = SUCCEEDED(persist->Save(stream, TRUE)) && SUCCEEDED(stream->Commit(STGC_DEFAULT));
            stream->Release();
            if (!ok) remove_file(lnk);
        }
        persist->Release();
    }
    link->Release();
    return ok;
}
void shell_notify_created(const fs::path &path) {
    // Publish the final item only. Never wait for Explorer or refresh every desktop icon.
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path.c_str(), nullptr);
}
void shell_notify_update(const fs::path &path) {
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path.c_str(), nullptr);
}
bool recycle_file(const fs::path &path) {
    std::wstring from = path.wstring();
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    int r = SHFileOperationW(&op);
    return r == 0 && !op.fAnyOperationsAborted && !file_exists(path);
}
void reveal_in_explorer(const fs::path &path) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) {
        if (dir_exists(path.parent_path())) ShellExecuteW(nullptr, L"open", path.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    CoTaskMemFree(pidl);
    if (FAILED(hr) && dir_exists(path.parent_path()))
        ShellExecuteW(nullptr, L"open", path.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
std::wstring exe_path() {
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    return std::wstring(buf, n);
}
std::wstring exe_dir() {
    fs::path p(exe_path());
    return p.parent_path().wstring();
}
std::wstring system_default_path() {
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(L"PATH", buf, 32768);
    return std::wstring(buf, n);
}
std::string file_version_of(const fs::path &path) {
    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!size) return {};
    std::vector<unsigned char> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    VS_FIXEDFILEINFO *info = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\", (void **)&info, &len) || !info) return {};
    char buf[64];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
             (unsigned)(info->dwFileVersionMS >> 16), (unsigned)(info->dwFileVersionMS & 0xffff),
             (unsigned)(info->dwFileVersionLS >> 16), (unsigned)(info->dwFileVersionLS & 0xffff));
    return buf;
}

fs::path desktop_dir(bool requireKnownFolder) {
#ifdef PDFSHELF_TEST
    auto dir = to_path(get_env_u8(L"LOCALAPPDATA")) / L"TestDesktop";
    ensure_dir(dir);
    return dir;
#else
    PWSTR raw = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &raw);
    fs::path dir;
    if (SUCCEEDED(hr) && raw) dir = raw;
    CoTaskMemFree(raw);
    if (dir.is_absolute()) return dir;
    // Never create a link in a guessed folder if the desktop is redirected or offline.
    if (requireKnownFolder) throw std::runtime_error("无法确定当前账户的桌面位置，请检查桌面文件夹是否可用。");
    return to_path(get_env_u8(L"USERPROFILE")) / L"Desktop";
#endif
}
