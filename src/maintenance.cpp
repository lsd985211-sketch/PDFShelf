#include "maintenance.h"
#include "util.h"
#include "sqlite.h"
#include "data.h"
#include "notes.h"
#include "img.h"
#include <shlobj.h>
#include <shellapi.h>
#include <regex>
#include <set>
#include <vector>
#include <algorithm>
#include <cstring>
#include <cwctype>
#include "pdf.h"

namespace maintenance {
const char *VERSION = "2.4.1";

static bool personal(const std::string &n) {
    static const std::regex re(
        R"(^(?:(?:shelf-v1|locations-v1|settings-v1|preferences-v1|position-v2-[0-9a-f]{64}|marks-v1-[0-9a-f]{64}|recent-[0-9a-f]{64})\.(?:json|bak)|annotations-v1-[0-9a-f]{64}\.sqlite3|custom-cover-[0-9a-f]{64}\.(?:jpg|png))$)");
    return std::regex_match(n, re);
}
bool is_personal_file(const std::string &name) { return personal(name); }

// Keep SQLite paths short. Use an exclusive scratch directory and publish
// only a closed, consistent database. No active database is copied directly.
struct CheckDir {
    fs::path path=fs::temp_directory_path()/to_wide("ph-"+random_hex(8));
    CheckDir() {
        if (!CreateDirectoryW(path.c_str(),nullptr)) throw std::runtime_error("无法创建备份核验目录");
    }
    ~CheckDir() { std::error_code ec; fs::remove_all(path,ec); }
};
static fs::path extended(const fs::path &p) {
    auto s=p.native();
    if (s.size()<240 || !p.is_absolute() || s.starts_with(L"\\\\?\\")) return p;
    if (s.starts_with(L"\\\\")) return L"\\\\?\\UNC\\"+s.substr(2);
    return L"\\\\?\\"+s;
}
std::map<std::string, BackupEntry> snapshot(const fs::path &profile, const fs::path &dest) {
    if (dir_exists(dest)) throw std::runtime_error("备份目录已存在");
    ensure_dir(dest);
    std::map<std::string, BackupEntry> files;
    for (auto &f : list_dir(profile)) {
        if (is_reparse(f) || !file_exists(f)) continue;
        std::string name = utf8(f.filename());
        if (!personal(name)) continue;
        fs::path copy = extended(dest / f.filename());
        BackupEntry entry;
        if (f.extension() == L".sqlite3") {
            Db db(f, true, false);
            CheckDir scratch;
            auto image=scratch.path/L"b.db";
            db.backup_to(image);
            if (!CopyFileW(image.c_str(),copy.c_str(),TRUE) || sha256_file(image)!=sha256_file(copy))
                throw std::runtime_error("无法写入批注备份 "+utf8(copy));
            { Db out(image, true, false); Stmt q(out, "pragma integrity_check"); if (!q.step() || q.text(0) != "ok") throw std::runtime_error("批注库损坏"); }
            std::string key = name.substr(15, 64);
            { Db out(image, true, false); Stmt q(out, "select book from identity"); if (!q.step() || q.text(0) != key) throw std::runtime_error("批注书籍标识异常"); Stmt c(out, "select count(*) from notes"); entry.notes = c.step() ? c.integer(0) : 0; entry.hasNotes = true; }
        } else {
            std::string raw;
            if (!read_file(f, raw)) throw std::runtime_error("无法读取文件 "+name+"，请解除占用后重试");
            write_file(copy, raw);
            if (sha256_file(f) != sha256_file(copy)) throw std::runtime_error("备份期间数据发生变化");
        }
        entry.sha256 = sha256_file(copy);
        files[name] = entry;
    }
    J man = J::obj();
    man["format"] = 1; man["version"] = VERSION;
    J fj = J::obj();
    for (auto &kv : files) {
        J e = J::obj();
        if (kv.second.hasNotes) e["notes"] = kv.second.notes;
        e["sha256"] = kv.second.sha256;
        fj[kv.first] = e;
    }
    man["files"] = fj;
    atomic_write(dest / L"manifest.json", man.dump(2, false), true);
    return files;
}

static std::string primary_name(const std::string &name) {
    return name.ends_with(".bak") ? name.substr(0,name.size()-4)+".json" : name;
}
static void validate_record(const std::string &name,const std::string &raw) {
    if (name.size() > 8 && name.substr(name.size() - 8) == ".sqlite3") {
        std::string key = name.substr(15, 64);
        CheckDir scratch;
        auto image=scratch.path/L"v.db";
        write_file(image,raw);
        Db db(image, true, false);
        Stmt q(db, "pragma integrity_check");
        if (!q.step() || q.text(0) != "ok") throw std::runtime_error("批注库损坏");
        Stmt fk(db,"pragma foreign_key_check"); if (fk.step()) throw std::runtime_error("批注关联异常");
        Stmt iq(db, "select book from identity");
        if (!iq.step() || iq.text(0) != key) throw std::runtime_error("书籍标识异常");
        Stmt tq(db, "SELECT 1 FROM sqlite_master WHERE type IN ('trigger','view')");
        if (tq.step()) throw std::runtime_error("批注库结构异常");
        // validate notes via snapshot-style checks
        NoteStore st(scratch.path, key, 1000000); st.path=image;
        for (auto &n : st.snapshot()) {
            if (!note_valid_kind(n.kind) || !note_valid_color(n.color) || n.parts.empty()) throw std::runtime_error("批注库内容异常");
            for (auto &p : n.parts) for (auto &b : p.boxes) if (!(b[0] >= 0 && b[1] >= 0 && b[2] <= 1 && b[3] <= 1 && b[2] > b[0] && b[3] > b[1])) throw std::runtime_error("批注库内容异常");
            for (auto &ph : n.photos) { auto pr = NoteStore::photo_data(st.path, n.id, ph.hash, false); if (sha256_hex(pr.second) != ph.hash) throw std::runtime_error("配图损坏"); }
        }
    } else if (name.size() >= 5 && name.substr(name.size() - 5) == ".json") {
        J data = J::parse(raw);
        if (name == "shelf-v1.json") {
            if (!data.isArr()) throw std::runtime_error("书架记录无效");
            for (auto &v : data.a) if (!v.isStr() || !to_path(v.s).is_absolute()) throw std::runtime_error("书架记录无效");
        } else if (name.rfind("marks-", 0) == 0) {
            if (!data.isArr()) throw std::runtime_error("书签记录无效");
            std::string key = name.substr(9, 64);
            for (auto &m : data.a) if (m.at("book").str() != key || !m.at("id").isStr() || !m.at("name").isStr() || !m.at("p").isNum() || !m.at("z").isInt() || !m.at("u").isNum()) throw std::runtime_error("书签记录无效");
        } else if (!data.isObj()) {
            throw std::runtime_error("数据格式无效");
        } else if (name.rfind("position-", 0) == 0) {
            if (data.at("book").str() != name.substr(12, 64) || data.at("version").integer() != 2 || !data.at("position").isNum() || data.at("position").num(-1)<0) throw std::runtime_error("进度无效");
        }
    } else if (name.size() >= 4 && (name.substr(name.size() - 4) == ".jpg" || name.substr(name.size() - 4) == ".png")) {
        Img im;
        if (!wic_decode_first(raw, im)) throw std::runtime_error("图片损坏");
    } else throw std::runtime_error("不支持的备份类型");
}
std::map<std::string, BackupEntry> preview(const fs::path &dest) {
    std::string raw;
    if (!read_file(dest / L"manifest.json", raw)) throw std::runtime_error("找不到备份清单");
    J j = J::parse(raw);
    if (j.at("format").integer() != 1) throw std::runtime_error("不支持的备份格式");
    std::map<std::string, BackupEntry> out;
    const J *fj = j.get("files");
    if (!fj || !fj->isObj()) throw std::runtime_error("备份清单无效");
    for (auto &kv : fj->o) {
        if (!personal(kv.first)) throw std::runtime_error("备份清单包含未知文件");
        fs::path p = extended(dest / to_wide(kv.first));
        if (is_reparse(p) || !file_exists(p)) throw std::runtime_error("备份不完整");
        std::string expect = kv.second.at("sha256").str();
        if (sha256_file(p) != expect) throw std::runtime_error("备份不完整");
        try { validate_record(primary_name(kv.first),read_text(p)); }
        catch (const std::exception &err) { throw std::runtime_error("无法恢复 "+kv.first+"："+err.what()); }
        BackupEntry e; e.sha256 = expect;
        if (const J *n = kv.second.get("notes"); n && n->isNum()) { e.notes = (int)n->num(); e.hasNotes = true; }
        out[kv.first] = e;
    }
    return out;
}

int recover_missing(const fs::path &profile, const fs::path &source, const std::map<std::string, BackupEntry> &files) {
    ensure_dir(profile);
    fs::path stage = profile / to_wide("restore-" + random_hex(8));
    if (!CreateDirectoryW(stage.c_str(),nullptr)) throw std::runtime_error("无法创建恢复临时目录");
    std::vector<fs::path> added;
    try {
        for (auto &kv : files) {
            const auto name=primary_name(kv.first);
            if (!personal(kv.first)) throw std::runtime_error("备份清单无效");
            if (name!=kv.first && files.count(name)) continue;
            auto target=profile/to_wide(name);
            if (is_reparse(target) || dir_exists(target)) throw std::runtime_error("恢复目标冲突，未写入："+name);
            if (file_exists(target)) continue;
            auto src=extended(source/to_wide(kv.first));
            if (!file_exists(src) || is_reparse(src)) throw std::runtime_error("备份文件缺失");
            std::string raw;
            if (!read_file(src, raw)) throw std::runtime_error("读取备份失败");
            write_file(stage / to_wide(name), raw);
            if (sha256_hex(raw) != kv.second.sha256) throw std::runtime_error("文件已变化，请重新预览");
            validate_record(name,raw);
            added.push_back(stage / to_wide(name));
        }
        int restored = 0;
        for (auto &p : added) {
            auto target=profile/p.filename();
            auto hash=sha256_file(p);
            if (!MoveFileExW(p.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH) || sha256_file(target)!=hash)
                throw std::runtime_error("已核实补回 "+std::to_string(restored)+" 项，未完成："+utf8(p.filename())+"。请排除占用后重试，已存在的文件会跳过。");
            ++restored;
        }
        std::error_code ec; fs::remove_all(stage, ec);
        return restored;
    } catch (...) {
        std::error_code ec; fs::remove_all(stage, ec);
        throw;
    }
}

int verify_release(const fs::path &app) {
    std::string raw;
    if (!read_file(app / L"release.json", raw)) return 4;
    try {
        J j = J::parse(raw);
        if (!j.isObj() || !j.get("files") || !j.at("files").isObj()) return 4;
        if (!j.get("version") || j.at("version").str() != VERSION) return 4;
        for (auto &kv : j.at("files").o) {
            fs::path p = (app / to_wide(kv.first)).lexically_normal();
            if (!file_exists(p)) return 4;
            if (sha256_file(p) != kv.second.str()) return 4;
        }
    } catch (...) { return 4; }
    return 0;
}

// ---------------- upgrade helpers ----------------
static std::wstring canon_lower(const fs::path &p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    if (ec) c = p;
    return lower_wide(c.lexically_normal().native());
}
static bool same_path(const fs::path &a, const fs::path &b) {
    if (canon_lower(a) == canon_lower(b)) return true;
    HANDLE ha = CreateFileW(a.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    HANDLE hb = CreateFileW(b.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    bool same = false;
    if (ha != INVALID_HANDLE_VALUE && hb != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION fa{}, fb{};
        if (GetFileInformationByHandle(ha, &fa) && GetFileInformationByHandle(hb, &fb))
            same = fa.dwVolumeSerialNumber == fb.dwVolumeSerialNumber && fa.nFileIndexHigh == fb.nFileIndexHigh && fa.nFileIndexLow == fb.nFileIndexLow;
    }
    if (ha != INVALID_HANDLE_VALUE) CloseHandle(ha);
    if (hb != INVALID_HANDLE_VALUE) CloseHandle(hb);
    return same;
}
static fs::path real_desktop() {
    try { return desktop_dir(true); }
    catch (...) { return {}; }
}

struct InventoryItem {
    std::wstring kind;
    HWND hwnd;
    DWORD pid;
    ULONG_PTR owner;
    std::wstring created;
    std::wstring token() const {
        return kind + L"|" + std::to_wstring((ULONG_PTR)hwnd) + L"|" + std::to_wstring(pid) + L"|" +
               std::to_wstring(owner) + L"|" + created;
    }
};
static bool process_image_info(DWORD pid, fs::path &image, std::wstring &created) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    wchar_t buf[32768];
    DWORD n = 32768;
    bool ok = QueryFullProcessImageNameW(h, 0, buf, &n) != 0;
    FILETIME c{}, e{}, k{}, u{};
    if (ok && GetProcessTimes(h, &c, &e, &k, &u)) {
        unsigned long long ft = ((unsigned long long)c.dwHighDateTime << 32) | c.dwLowDateTime;
        created = std::to_wstring(ft);
    }
    CloseHandle(h);
    if (ok) image = fs::path(buf);
    return ok;
}
static std::vector<InventoryItem> inventory(const fs::path &app) {
    struct Ctx { fs::path exe; std::vector<InventoryItem> *out; } ctx{app / L"PdfShelf.exe", nullptr};
    std::vector<InventoryItem> items;
    ctx.out = &items;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto *c = (Ctx *)lp;
        ULONG_PTR owner = (ULONG_PTR)GetPropW(h, L"CellBookViewer.ReaderOwner");
        wchar_t cls[128] = {};
        GetClassNameW(h, cls, 128);
        bool pdfClass = wcsncmp(cls, L"PDFShelf.", 9) == 0;
        if (!owner && !pdfClass && wcscmp(cls, L"TkTopLevel") != 0) return TRUE;
        if (!IsWindowVisible(h) && !owner) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        fs::path image; std::wstring created;
        if (!process_image_info(pid, image, created)) return TRUE;
        if (!same_path(image, c->exe)) return TRUE;
        std::wstring kind;
        if (wcscmp(cls, L"PDFShelf.Reader") == 0 || (wcscmp(cls, L"TkTopLevel") == 0 && owner == (ULONG_PTR)pid)) kind = L"reader";
        else kind = L"shelf";
        if (!IsWindowEnabled(h)) kind = L"manual";
        c->out->push_back({kind, h, pid, owner, created});
        return TRUE;
    }, (LPARAM)&ctx);
    std::sort(items.begin(), items.end(), [](const InventoryItem &a, const InventoryItem &b) {
        if (a.kind != b.kind) return a.kind < b.kind;
        if ((ULONG_PTR)a.hwnd != (ULONG_PTR)b.hwnd) return (ULONG_PTR)a.hwnd < (ULONG_PTR)b.hwnd;
        if (a.pid != b.pid) return a.pid < b.pid;
        if (a.owner != b.owner) return a.owner < b.owner;
        return a.created < b.created;
    });
    return items;
}
static std::string describe_items(const std::vector<InventoryItem> &items) {
    int shelf = 0, reader = 0, manual = 0;
    for (auto &it : items) { if (it.kind == L"shelf") ++shelf; else if (it.kind == L"reader") ++reader; else ++manual; }
    std::vector<std::string> parts;
    if (shelf) parts.push_back("书架 " + std::to_string(shelf) + " 个");
    if (reader) parts.push_back("阅读器 " + std::to_string(reader) + " 个");
    if (manual) parts.push_back("需手动处理的窗口 " + std::to_string(manual) + " 个");
    std::string s = "检测到";
    for (size_t i = 0; i < parts.size(); ++i) { if (i) s += "、"; s += parts[i]; }
    return s + "。";
}
static int blocked(const fs::path &staged, int code, const std::string &msg) {
    try { write_file(staged / L"preflight.txt", msg); } catch (...) {}
    return code;
}
static int check_files(const fs::path &app, const fs::path &staged) {
    std::set<fs::path> targets{L"PdfShelf.exe",L"PdfWindow.exe",L"release.json"};
    for (auto &dir:{staged,app}) {
        if (!file_exists(dir/L"release.json")) continue;
        J manifest=J::parse(read_text(dir/L"release.json"));
        for (auto &[name,value]:manifest.at("files").o) {
            fs::path rel=to_wide(name);
            if (rel.has_root_path() || rel.empty() || rel.lexically_normal()!=rel)
                return blocked(staged,24,"安装清单路径无效");
            for (const auto &part:rel) if (part==L"..") return blocked(staged,24,"安装清单路径无效");
            targets.insert(rel);
        }
    }
    for (const auto &name:targets) {
        fs::path exe=app/name;
        if (dir_exists(exe) || is_reparse(exe)) return blocked(staged,24,"安装文件冲突："+utf8(name));
        if (!file_exists(exe)) continue;
        HANDLE h = CreateFileW(exe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            if (err == 32 || err == 33) return blocked(staged, 22, utf8(exe.filename()) + " 仍被占用。请等待后台进程退出，或关闭正在使用该文件的程序后重新检测。");
            return blocked(staged, 24, "无法写入 " + utf8(exe.filename()) + "，请检查安装目录权限。系统错误 " + std::to_string(err) + "。");
        }
        CloseHandle(h);
    }
    return 0;
}
static int validate_install(const fs::path &app, const fs::path &staged) {
    if (!file_exists(app / L"PdfShelf.exe")) return 0;
    if (!file_exists(app / L"release.json")) return blocked(staged, 24, "安装目录中缺少旧版程序或清单，请核对安装位置。");
    if (is_reparse(app)) return blocked(staged, 24, "安装目录为重定向目录，无法安全升级。");
    std::string ver = file_version_of(app / L"PdfShelf.exe");
    int a = 0, b = 0, c = 0;
    if (sscanf(ver.c_str(), "%d.%d.%d", &a, &b, &c) == 3) {
        int cur[3] = {a, b, c}, want[3] = {};
        if (sscanf(VERSION, "%d.%d.%d", &want[0], &want[1], &want[2]) != 3)
            return blocked(staged, 24, "无法读取安装包版本。");
        for (int i = 0; i < 3; ++i) {
            if (cur[i] != want[i]) {
                if (cur[i] > want[i]) return blocked(staged, 23, "当前安装的版本较新。请使用相同或更高版本的安装包。");
                break;
            }
        }
    }
    return 0;
}
static int close_confirmed(const fs::path &app, const fs::path &staged, const std::vector<InventoryItem> &items) {
    std::map<HWND, HANDLE> lastBlocked;
    for (auto &it : items) lastBlocked[it.hwnd] = GetPropW(it.hwnd, L"PDFShelf.CloseBlocked");
    for (auto &it : items) {
        auto cur = inventory(app);
        bool present = false;
        for (auto &c : cur) if (c.hwnd == it.hwnd && c.pid == it.pid && c.created == it.created) present = true;
        if (!present) continue;
        if (!PostMessageW(it.hwnd, WM_CLOSE, 0, 0)) return blocked(staged, 21, "无法通知窗口关闭，请手动保存并关闭后重新检测。");
    }
    ULONGLONG deadline = GetTickCount64() + 19000;
    while (GetTickCount64() < deadline) {
        auto cur = inventory(app);
        if (cur.empty()) {
            if (check_files(app, staged) == 0) return 0;
        } else {
            bool newWindow = false, changed = false;
            for (auto &c : cur) {
                bool was = false;
                for (auto &it : items) if (it.hwnd == c.hwnd && it.pid == c.pid && it.created == c.created) was = true;
                if (!was) newWindow = true;
                if (lastBlocked.count(c.hwnd) && lastBlocked[c.hwnd] != GetPropW(c.hwnd, L"PDFShelf.CloseBlocked")) changed = true;
            }
            if (newWindow || changed) break;
        }
        Sleep(160);
    }
    return blocked(staged, 21, "仍有窗口或后台进程未退出。请切回阅读器，处理未保存的批注、搜索位置选择或其他对话框，再重新检测。");
}
static int prepare_backup(const fs::path &app, const fs::path &profile, const fs::path &staged) {
    try {
        auto folderSize=[](const fs::path &folder) {
            uintmax_t bytes=0;
            if (dir_exists(folder)) for (auto &f:fs::recursive_directory_iterator(folder))
                if (!is_reparse(f.path()) && f.is_regular_file()) bytes+=f.file_size();
            return bytes;
        };
        uintmax_t payload=folderSize(staged), backup=folderSize(app);
        for (auto &p:list_dir(profile)) if (personal(utf8(p.filename())) && file_exists(p)) backup+=fs::file_size(p);
        if (fs::space(profile).available<backup+payload+8*1024*1024 ||
            (dir_exists(app) && fs::space(app).available<payload))
            return blocked(staged,25,"升级需要为原程序、阅读数据和新版本预留空间，请清理后重试。");
        fs::path updates = profile / L"updates";
        ensure_dir(updates);
        fs::path root = updates / to_wide("before-" + time_text("%Y%m%d-%H%M%S") + "-" + random_hex(4));
        ensure_dir(root);
        if (!dir_exists(root)) throw std::runtime_error("无法创建快照目录 "+utf8(root));
        snapshot(profile, root / L"data");
        preview(root / L"data");
        J files = J::obj();
        size_t count = 0;
        for (auto it = fs::recursive_directory_iterator(app, fs::directory_options::skip_permission_denied);
             it != fs::recursive_directory_iterator(); ++it) {
            const fs::path &p = it->path();
            if (it->is_symlink() || is_reparse(p)) return blocked(staged, 25, "安装目录包含重定向文件，无法安全备份旧程序。");
            if (!it->is_regular_file()) continue;
            fs::path rel = fs::relative(p, app);
            std::wstring name = rel.wstring();
            if (name.rfind(L"unins", 0) == 0) continue;
            fs::path target = root / L"app" / rel;
            std::error_code ec;
            fs::create_directories(target.parent_path(), ec);
            if (!CopyFileW(p.c_str(), target.c_str(), TRUE)) return blocked(staged, 25, "无法备份旧程序文件，请检查磁盘空间和写入权限。");
            std::string h = sha256_file(p);
            if (h.empty() || h != sha256_file(target)) return blocked(staged, 25, "旧程序备份未通过校验，请检查磁盘空间和写入权限。");
            files[utf8(rel)] = h;
            ++count;
        }
        J links = J::obj();
        fs::path desktop = real_desktop();
        if (!desktop.empty()) {
            for (auto &lnk : list_dir(desktop)) {
                if (lnk.extension() != L".lnk" || is_reparse(lnk) || !file_exists(lnk)) continue;
                std::error_code ec; auto sz = fs::file_size(lnk, ec);
                if (ec || sz > 4u * 1024 * 1024) continue;
                std::string raw;
                if (!read_file(lnk, raw)) continue;
                std::string low; low.reserve(raw.size());
                for (unsigned char ch : raw) low.push_back((char)towlower(ch));
                std::string u16;
                const wchar_t *nameW = L"pdfshelf.exe";
                for (const wchar_t *q = nameW; *q; ++q) { u16.push_back((char)(*q & 0xff)); u16.push_back(0); }
                if (low.find("pdfshelf.exe") != std::string::npos || low.find(u16) != std::string::npos)
                    links[utf8(lnk.filename())] = sha256_file(lnk);
            }
        }
        J man = J::obj();
        man["format"] = 1; man["target"] = VERSION; man["app"] = utf8(app); man["files"] = files; man["links"] = links;
        atomic_write(root / L"manifest.json", man.dump(2, false), true);
        if (!inventory(app).empty()) return blocked(staged, 21, "备份期间又打开了窗口，请关闭后重新检测。");
        int cf = check_files(app, staged);
        if (cf) return cf;
        J prepared = J::obj();
        prepared["folder"] = utf8(root.filename()); prepared["app"] = utf8(app); prepared["target"] = VERSION;
        atomic_write(updates / L"prepared.json", prepared.dump(2, false), true);
        (void)count;
        return 0;
    } catch (const std::exception &error) {
        return blocked(staged, 25, std::string("升级前备份失败，原程序未覆盖。")+error.what());
    }
}
static bool valid_backup_folder(const std::string &name) {
    std::regex re("before-[0-9]{8}-[0-9]{6}-[0-9a-f]{8}");
    return std::regex_match(name, re);
}
static bool read_prepared(const fs::path &profile, const fs::path &app, std::string &folder) {
    try {
        J p = J::parse(read_text(profile / L"updates" / L"prepared.json"));
        if (p.at("target").str() != VERSION || p.at("app").str() != utf8(app)) return false;
        folder = p.at("folder").str();
        return valid_backup_folder(folder);
    } catch (...) { return false; }
}
static void prune_empty_dirs(const fs::path &root) {
    std::vector<fs::path> dirs;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied);
         it != fs::recursive_directory_iterator(); ++it)
        if (it->is_directory() && !it->is_symlink() && !is_reparse(it->path())) dirs.push_back(it->path());
    std::sort(dirs.begin(), dirs.end(), [](const fs::path &a, const fs::path &b) { return a.wstring().size() > b.wstring().size(); });
    for (auto &d : dirs) { std::error_code ec; if (fs::is_empty(d, ec) && !ec) fs::remove(d, ec); }
}
static void retire_previous_files(const fs::path &app, const fs::path &profile, const std::string &folderName) {
    fs::path folder = profile / L"updates" / to_wide(folderName);
    J oldMan = J::parse(read_text(folder / L"manifest.json"));
    J newMan = J::parse(read_text(app / L"release.json"));
    const J *of = oldMan.get("files"), *nf = newMan.get("files");
    if (!of || !nf || !of->isObj() || !nf->isObj()) return;
    // The backup includes everything in the installation directory. Only
    // remove unchanged files owned by the previous release, never the manifest
    // itself or local files outside the old distribution.
    J previous = J::parse(read_text(folder / L"app" / L"release.json"));
    const J *owned = previous.get("files");
    if (!owned || !owned->isObj()) return;
    J retired = J::obj();
    for (auto &kv : of->o) {
        if (lower_wide(to_wide(kv.first)) == L"release.json" || nf->get(kv.first.c_str())) continue;
        const auto *oldHash = owned->get(kv.first.c_str());
        if (!oldHash || oldHash->str() != kv.second.str()) continue;
        fs::path target = app / to_wide(kv.first);
        if (!file_exists(target) || is_reparse(target)) { retired[kv.first] = "preserved"; continue; }
        if (sha256_file(target) == kv.second.str()) {
            try { remove_file(target); retired[kv.first] = "removed"; } catch (...) { retired[kv.first] = "preserved"; }
        } else retired[kv.first] = "preserved";
    }
    prune_empty_dirs(app);
    try { atomic_write(folder / L"retired.json", retired.dump(2, false)); } catch (...) {}
    // Retire the old runtime start-menu entry when it still points to the previous runtime.
    wchar_t prog[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, prog))) {
        fs::path link = fs::path(prog) / L"PDF 书架" / L"PDF 书架运行环境.lnk";
        if (file_exists(link) && !is_reparse(link)) {
            std::wstring target, args, wd, icon; int idx = 0;
            if (read_shortcut(link, target, args, wd, icon, idx) && same_path(to_path(target), app / L"PdfWindow.exe") && trim_text(to_utf8(args)) == "--runtime") {
                try { fs::copy_file(link, folder / link.filename(), fs::copy_options::overwrite_existing); } catch (...) {}
                try { remove_file(link); } catch (...) {}
            }
        }
    }
}
int finish_files(const fs::path &app, const fs::path &profile) {
    int v = verify_release(app);
    if (v) return v;
    std::string folder;
    if (read_prepared(profile, app, folder)) {
        try { retire_previous_files(app, profile, folder); } catch (...) {}
        if (int result = verify_release(app)) return result;
        try { remove_file(profile / L"updates" / L"prepared.json"); } catch (...) {}
        storage_after_upgrade(profile,app,folder);
    }
    return 0;
}

static bool owned_link(const fs::path &lnk, const fs::path &exe, const fs::path &profile, fs::path &bookOut, std::wstring &targetOut, std::wstring &argsOut, std::wstring &wdOut, std::wstring &iconOut) {
    int idx = 0;
    if (!read_shortcut(lnk, targetOut, argsOut, wdOut, iconOut, idx)) return false;
    if (idx != 0) return false;
    if (!same_path(to_path(targetOut), exe)) return false;
    if (!wdOut.empty() && !same_path(to_path(wdOut), exe.parent_path()) && !same_path(to_path(wdOut), exe.parent_path() / L"_internal")) return false;
    std::vector<std::wstring> argv;
    int n = 0;
    LPWSTR *a = CommandLineToArgvW((L"app " + argsOut).c_str(), &n);
    if (a) { for (int i = 1; i < n; ++i) argv.push_back(a[i]); LocalFree(a); }
    bool isBook = false;
    if (!argv.empty()) {
        if (argv.size() != 2 || argv[0] != L"--pdf") return false;
        fs::path p(argv[1]);
        if (!p.is_absolute() || lower_wide(p.extension().wstring()) != L".pdf") return false;
        isBook = true; bookOut = p;
    }
    fs::path icon = to_path(iconOut);
    std::wstring res = isBook ? L"pdf-reader.ico" : L"pdf-shelf.ico";
    std::vector<std::wstring> known = {canon_lower(exe.parent_path()), canon_lower(exe.parent_path() / L"_internal"), canon_lower(exe.parent_path() / L"assets")};
    bool dirKnown = false;
    for (auto &k : known) if (canon_lower(icon.parent_path()) == k) dirKnown = true;
    std::wstring iconDir = canon_lower(icon.parent_path());
    bool managed = iconDir == canon_lower(profile / L"icons" / L"v1") &&
                   std::regex_match(utf8(icon.filename()), std::regex("[0-9a-f]{64}-[0-9a-f]{20}\\.ico"));
    // A shortcut without an explicit icon inherits the executable icon.
    bool emptyIcon = iconOut.empty() || trim_text(to_utf8(iconOut)) == ",0";
    if (emptyIcon) return true;
    if (!((lower_wide(icon.filename().wstring()) == res && dirKnown) || (isBook && managed))) return false;
    return true;
}
static std::string cover_icon_for(const fs::path &profile, const fs::path &book, const fs::path &exe) {
    try {
        if (!file_exists(book)) return {};
        std::string key = sha256_file(book);
        if (!is_hex_lower(key, 64)) return {};
        fs::path icons = profile / L"icons" / L"v1";
        fs::path cached = profile / to_wide("cover-v1-" + key + ".jpg");
        Img cover;
        if (file_exists(cached)) { std::string raw; if (read_file(cached, raw)) wic_decode_first(raw, cover); }
        if (cover.empty()) {
            PdfDoc doc; doc.open(book);
            cover = doc.render_page_width(0, 320);
        }
        if (cover.empty()) return {};
        std::string ico = img_make_ico(cover);
        if (ico.empty()) return {};
        std::string h = sha256_hex(ico);
        ensure_dir(icons);
        fs::path ip = icons / to_wide(key + "-" + h.substr(0, 20) + ".ico");
        if (!file_exists(ip)) atomic_write(ip, ico);
        return utf8(ip);
    } catch (...) { return {}; }
}
int upgrade_links(const fs::path &profile, bool rollback, const std::string &rollbackId) {
    fs::path app = to_path(exe_dir());
    fs::path exe = to_path(exe_path());
    fs::path desktop = real_desktop();
    if (rollback) {
        if (!std::regex_match(rollbackId, std::regex("[0-9]{8}-[0-9]{6}-[0-9a-f]{8}"))) return 2;
        fs::path folder = profile / L"updates" / to_wide(rollbackId);
        try {
            J job = J::parse(read_text(folder / L"transaction.json"));
            if (job.at("installation").str() != utf8(exe) || job.at("format").integer() != 1) return 2;
            if (!job.get("entries") || !job.at("entries").isArr()) return 2;
            J &entries = job["entries"];
            for (auto &e : entries.a) {
                std::string state = e.get("state") ? e.at("state").str() : "";
                if (state != "committed" && state != "staged") continue;
                std::string name = e.at("name").str(), backup = e.at("backup").str(), after = e.at("after").str(), before = e.at("before").str();
                if (utf8(fs::path(to_wide(name)).filename()) != name || utf8(fs::path(to_wide(backup)).filename()) != backup) continue;
                fs::path link = desktop / to_wide(name), saved = folder / to_wide(backup);
                if (!file_exists(link) || !file_exists(saved) || sha256_file(link) != after) { e["state"] = "preserved"; continue; }
                fs::path tmp = desktop / to_wide("~pr" + random_hex(6) + ".lnk");
                std::error_code ec;
                fs::copy_file(saved, tmp, fs::copy_options::overwrite_existing, ec);
                if (ec || sha256_file(tmp) != before) { if (file_exists(tmp)) remove_file(tmp); e["state"] = "preserved"; continue; }
                if (MoveFileExW(tmp.c_str(), link.c_str(), MOVEFILE_REPLACE_EXISTING)) { e["state"] = "restored"; shell_notify_update(link); }
                else { remove_file(tmp); e["state"] = "preserved"; }
            }
            job["result"] = "done";
            for (auto &e : entries.a) if (e.get("state") && e.at("state").str() == "preserved" && e.get("rollback_error")) job["result"] = "retry";
            atomic_write(folder / L"transaction.json", job.dump(2, false));
            return 0;
        } catch (...) { return 1; }
    }
    int r = verify_release(app);
    if (r) return r;
    if (desktop.empty()) return 0;
    std::string runId = time_text("%Y%m%d-%H%M%S") + "-" + random_hex(4);
    fs::path folder = profile / L"updates" / to_wide(runId);
    ensure_dir(folder);
    J entries = J::arr();
    int n = 0;
    for (auto &lnk : list_dir(desktop)) {
        if (lnk.extension() != L".lnk" || is_reparse(lnk) || !file_exists(lnk)) continue;
        fs::path book; std::wstring target, args, wd, icon;
        if (!owned_link(lnk, exe, profile, book, target, args, wd, icon)) continue;
        fs::path currentIcon = to_path(icon);
        fs::path desired;
        if (book.empty()) {
            fs::path a = exe.parent_path() / L"assets" / L"pdf-shelf.ico";
            if (file_exists(a)) desired = a;
            else desired = exe.parent_path() / L"_internal" / L"pdf-shelf.ico";
        } else {
            if (canon_lower(currentIcon.parent_path()) == canon_lower(profile / L"icons" / L"v1") && file_exists(currentIcon)) desired = currentIcon;
            else {
                std::string ico = cover_icon_for(profile, book, exe);
                if (!ico.empty()) desired = to_path(ico);
                else {
                    fs::path a = exe.parent_path() / L"assets" / L"pdf-reader.ico";
                    desired = file_exists(a) ? a : exe.parent_path() / L"_internal" / L"pdf-reader.ico";
                }
            }
        }
        if (!file_exists(desired) && !desired.empty() && canon_lower(desired) != canon_lower(currentIcon)) continue;
        if (desired.empty()) desired = currentIcon;
        std::wstring newWd = exe.parent_path().wstring();
        bool wdOk = wd.empty() || canon_lower(to_path(wd)) == canon_lower(exe.parent_path());
        bool iconOk = !desired.empty() && canon_lower(currentIcon) == canon_lower(desired);
        if (desired.empty()) iconOk = false;
        if (iconOk && wdOk) continue;
        std::string before = sha256_file(lnk);
        std::string backup = std::to_string(n) + ".lnk";
        try {
            std::error_code ec;
            fs::copy_file(lnk, folder / to_wide(backup), fs::copy_options::overwrite_existing, ec);
            if (ec || sha256_file(folder / to_wide(backup)) != before) throw std::runtime_error("backup");
            J e = J::obj();
            e["name"] = utf8(lnk.filename()); e["before"] = before; e["backup"] = backup; e["icon"] = utf8(desired); e["state"] = "planned";
            fs::path tmp = desktop / to_wide(".pdfshelf-" + random_hex(6) + ".lnk");
            if (!write_shortcut(tmp, target, args, newWd, desired.wstring(), L"PDF 书架")) throw std::runtime_error("write");
            std::string after = sha256_file(tmp);
            if (!MoveFileExW(tmp.c_str(), lnk.c_str(), MOVEFILE_REPLACE_EXISTING)) { remove_file(tmp); throw std::runtime_error("replace"); }
            if (sha256_file(lnk) != after) throw std::runtime_error("verify");
            e["after"] = after; e["state"] = "committed";
            shell_notify_update(lnk);
            entries.push(e);
            ++n;
        } catch (...) {
            J e = J::obj();
            e["name"] = utf8(lnk.filename()); e["before"] = before; e["backup"] = backup; e["state"] = "deferred";
            entries.push(e);
        }
    }
    J job = J::obj();
    job["version"] = VERSION; job["format"] = 1; job["installation"] = utf8(exe); job["entries"] = entries;
    bool retry = false;
    for (auto &e : entries.a) if (e.get("state") && e.at("state").str() == "deferred") retry = true;
    job["result"] = retry ? "retry" : "done";
    try { atomic_write(folder / L"transaction.json", job.dump(2, false)); } catch (...) {}
    J cur = J::obj(); cur["version"] = VERSION; cur["run"] = runId; cur["result"] = job["result"];
    try { atomic_write(profile / L"updates" / L"current.json", cur.dump(2, false)); } catch (...) {}
    std::string prev;
    if (read_prepared(profile, app, prev)) {
        try { retire_previous_files(app, profile, prev); } catch (...) {}
        if (int result = verify_release(app)) return result;
        try { remove_file(profile / L"updates" / L"prepared.json"); } catch (...) {}
        if (!retry) storage_after_upgrade(profile,app,prev);
    }
    return 0;
}
int preflight(const fs::path &app, const fs::path &staged, bool close) {
    try {
        remove_file(staged / L"preflight.txt");
        std::error_code ec;
        if (!app.is_absolute() || fs::exists(staged, ec) && same_path(app, staged))
            return blocked(staged, 24, "无效的安装目录。");
        if (verify_release(staged)) return blocked(staged, 24, "新版程序校验失败或无法启动。");
        int vc = validate_install(app, staged);
        if (vc) return vc;
        fs::path ticket = staged / L"running.json";
        if (!close) remove_file(ticket);
        auto items = inventory(app);
        auto anyManual = [](const std::vector<InventoryItem> &v) { for (auto &x : v) if (x.kind == L"manual") return true; return false; };
        if (items.empty() || anyManual(items)) {
            for (int i = 0; i < 6; ++i) {
                if (items.empty()) {
                    fs::path msg;
                    // check_files writes detailed text on failure, so only stop when it passes or reports a hard error.
                    int cf = check_files(app, staged);
                    if (cf == 0) break;
                    if (cf != 22) return cf;
                }
                Sleep(130);
                items = inventory(app);
                if (!items.empty() && !anyManual(items)) break;
            }
        }
        if (!items.empty()) {
            if (anyManual(items)) return blocked(staged, 21, describe_items(items) + "请先处理对话框并关闭旧阅读窗口。");
            std::vector<std::string> cur;
            for (auto &it : items) cur.push_back(utf8(it.token()));
            bool matches = false;
            if (close && file_exists(ticket)) {
                try {
                    J t = J::parse(read_text(ticket));
                    if (t.at("app").str() == utf8(app) && t.get("items") && t.at("items").isArr()) {
                        std::vector<std::string> old;
                        for (auto &x : t.at("items").a) if (x.isStr()) old.push_back(x.s);
                        matches = old == cur;
                    }
                } catch (...) {}
            }
            if (!close || !matches) {
                J t = J::obj(); t["app"] = utf8(app);
                J arr = J::arr(); for (auto &s : cur) arr.push(s);
                t["items"] = arr;
                atomic_write(ticket, t.dump(2, false));
                return blocked(staged, 20, describe_items(items) + "阅读器会先保存进度。若有未完成的批注或导出，安装会暂停。");
            }
            remove_file(ticket);
            int cc = close_confirmed(app, staged, items);
            if (cc) return cc;
        }
        int cf = check_files(app, staged);
        if (cf) return cf;
        auto profile=profile_dir();
        ensure_dir(profile);
        std::string prior;
        if (read_prepared(profile,app,prior) && file_exists(app/L"release.json")) {
            fs::path root=profile/L"updates"/to_wide(prior);
            J old=J::parse(read_text(root/L"manifest.json"));
            bool unchanged=true;
            for (auto &[rel,hash]:old.at("files").o) {
                fs::path name=to_wide(rel);
                if (name.has_root_path() || name.empty() || name.lexically_normal()!=name || *name.begin()==L"..")
                    return blocked(staged,25,"升级快照的路径无效");
                if (sha256_file(root/L"app"/name)!=hash.str()) return blocked(staged,25,"升级快照不完整，请先核对备份");
                if (!file_exists(app/name) || sha256_file(app/name)!=hash.str()) unchanged=false;
            }
            if (!unchanged && verify_release(app)!=0) {
                preview(root/L"data");
                remove_file(staged/L"preflight.txt");
                return 0; // resume installation, never snapshot a partially replaced app
            }
        }
        int pr = prepare_backup(app, profile, staged);
        if (pr == 0) remove_file(staged / L"preflight.txt");
        return pr;
    } catch (const std::exception &) {
        return blocked(staged, 25, "升级前检查失败，请检查磁盘空间和写入权限。");
    }
}
}
