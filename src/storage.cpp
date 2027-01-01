#include "data.h"
#include "maintenance.h"
#include "instance.h"
#include <algorithm>
#include <set>
#include <regex>
#include <memory>

namespace {
// Hold directory names stable. Never walk through a junction or a symlink.
// Deletion targets already-open, single-link files, never a wildcard or tree.
struct Handles {
    std::vector<HANDLE> files, dirs;
    Handles() = default;
    Handles(const Handles&) = delete;
    ~Handles() {
        for (auto h : files) CloseHandle(h);
        for (auto h : dirs) CloseHandle(h);
    }
    bool directory(const fs::path &p) {
        HANDLE h = CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        dirs.push_back(h);
        BY_HANDLE_FILE_INFORMATION i{};
        return GetFileInformationByHandle(h,&i) && (i.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            && !(i.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    }
    bool open(const fs::path &p, bool exclusive=false) {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | DELETE, exclusive ? 0 : FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        files.push_back(h);
        BY_HANDLE_FILE_INFORMATION i{};
        return GetFileInformationByHandle(h,&i) && i.nNumberOfLinks==1 &&
            !(i.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY));
    }
    bool erase() {
        FILE_DISPOSITION_INFO flag{TRUE};
        size_t done=0;
        for (auto h:files) {
            if (!SetFileInformationByHandle(h,FileDispositionInfo,&flag,sizeof(flag))) {
                flag.DeleteFile=FALSE;
                for (size_t i=0;i<done;++i)
                    SetFileInformationByHandle(files[i],FileDispositionInfo,&flag,sizeof(flag));
                return false;
            }
            ++done;
        }
        return true;
    }
};

bool root_ok(const fs::path &p, Handles &guard) {
    return p.is_absolute() && p.filename()==L"CellBookViewer" && p==p.lexically_normal()
        && guard.directory(p.parent_path()) && guard.directory(p);
}
bool readable_cache(const fs::path &p, const std::string &name) {
    if (fs::file_size(p) > (32u<<20)) return false;
    if (name.starts_with("glance-") || name.starts_with("layout-") || name.starts_with("opening-")) {
        std::string bytes;
        return verified_cache_read(p,32u<<20,bytes) && !bytes.empty();
    }
    std::string raw;
    if (!read_file(p,raw)) return false;
    if (name.starts_with("page-cache-")) {
        auto eol=raw.find('\n');
        static const std::regex header("[0-9]{1,20}(-[0-9]{1,20}){3}:[0-9]{1,10}");
        return eol<120 && raw.compare(eol+1,3,"\xff\xd8\xff")==0 &&
            std::regex_match(raw.substr(0,eol),header);
    }
    if (name.starts_with("cover-")) return raw.starts_with("\xff\xd8\xff") && raw.ends_with("\xff\xd9");
    auto data=J::parse(raw);
    return data.isArr() && std::all_of(data.a.begin(),data.a.end(),[](const J &v){return v.isStr();});
}

void sweep(const std::string &current, bool migrating) {
    const fs::path profile=profile_dir();
    Handles guard;
    if (!root_ok(profile,guard)) return;
    NamedMutex lock(L"Local\\PDFShelf.Cache."+to_wide(sha256_hex(normcase_path(profile))),migrating?1000:0);
    if (!lock.held) return;
    // Only complete, known cache names. No custom covers, user records or attachments.
    static const std::regex known(
        R"(^(?:(?:find-v[123]|pdfjs-6\.5\.438-v1)-[a-f0-9]{64}\.json|(?:opening-v1|layout-v1)-[a-f0-9]{64}\.bin|cover-v1-[a-f0-9]{64}\.jpg|page-cache-v2-[a-f0-9]{64}-[012]\.bin|glance-v1-[a-f0-9]{64}-[12]\.bin)$)");
    struct Item { fs::path p; std::string name,key; Stamp st; bool legacy; };
    std::vector<Item> items;
    uint64_t total=0;
    for (auto &p:list_dir(profile)) {
        auto name=utf8(p.filename());
        if (!std::regex_match(name,known) || is_reparse(p) || !file_exists(p)) continue;
        bool legacy=!(name.starts_with("opening-") || name.starts_with("cover-") || name.starts_with("find-v3-"));
        const bool slot=name.starts_with("page-cache-") || name.starts_with("glance-");
        auto key=name.substr(name.rfind('.')-64-(slot?2:0),64);
        auto st=file_stamp(p);
        if (!stamp_valid(st)) continue;
        total+=st.size;
        items.push_back({p,name,key,st,legacy});
    }
    bool over=total>(256ull<<20);
    if (!over && !migrating) return;
    std::sort(items.begin(),items.end(),[](const Item &a,const Item &b){
        if (a.legacy!=b.legacy) return a.legacy;
        return a.st.mtime_ns<b.st.mtime_ns;
    });
    for (auto &f:items) {
        if (!(over && total>(230ull<<20)) && !(migrating && f.legacy)) break;
        if (f.key==current || !is_hex_lower(f.key,64)) continue;
        try {
            NamedMutex book(L"Local\\"+to_wide(instance_tag(profile,f.key)));
            Handles file;
            if (!book.held || !file.open(f.p) || !file_stamp(f.p).same_revision(f.st)) continue;
            if (readable_cache(f.p,f.name) && file.erase()) total-=f.st.size;
        } catch (...) {} // Locked, changed or unfamiliar files stay intact.
    }
}

// Retire only the old Chromium blockfile cache, never the browser profile.
// Unknown layout, recent writes or even a single open file cancel the whole batch.
void retire_browser(const fs::path &profile, const fs::path &relative) {
    Handles batch;
    auto dir=profile;
    for (const auto &part:relative) {
        dir/=part;
        if (!batch.directory(dir)) return;
    }
    static const std::regex entry("index|data_[0-3]|f_[a-f0-9]{6}");
    unsigned found=0;
    for (const auto &e:fs::directory_iterator(dir)) {
        auto name=utf8(e.path().filename());
        if (!std::regex_match(name,entry) || batch.files.size()>=8192 || !batch.open(e.path(),true)) return;
        HANDLE h=batch.files.back();
        FILETIME last{};
        if (!GetFileTime(h,nullptr,nullptr,&last)) return;
        uint64_t seconds=(((uint64_t)last.dwHighDateTime<<32)|last.dwLowDateTime)/10000000;
        if (seconds+48*3600>now_epoch()+11644473600.0) return;
        if (name.starts_with("f_")) continue;
        DWORD magic=0,n=0;
        if (!ReadFile(h,&magic,sizeof(magic),&n,nullptr) || n!=4) return;
        if (name=="index") {
            if (magic!=0xc103cac3) return;
            found|=16;
        } else {
            if (magic!=0xc104cac3) return;
            found|=1u<<(name.back()-'0');
        }
    }
    if (found==31) batch.erase();
}

struct RestorePoint {
    Handles hold;
    std::vector<fs::path> directories;
    bool verify(const fs::path &root, const fs::path &app) {
        if (!hold.directory(root)) return false;
        directories.push_back(root);
        std::set<std::string> files,dirs;
        for (auto &e:fs::recursive_directory_iterator(root)) {
            const auto &p=e.path();
            auto rel=utf8(p.lexically_relative(root));
            if (is_reparse(p)) return false;
            if (e.is_directory()) {
                if (!hold.directory(p)) return false;
                directories.push_back(p);
                dirs.insert(rel);
            } else {
                if (!hold.open(p)) return false;
                files.insert(rel);
            }
        }
        // An extra file (including KEEP), local modification, incomplete transaction
        // or new layout excludes this point from both counting and rotation.
        for (auto name:{"manifest.json","retired.json","app\\release.json","data\\manifest.json"})
            if (!files.erase(name)) return false;
        auto meta=J::parse(read_text(root/L"manifest.json"));
        if (meta.at("format").integer()!=1 || meta.at("app").str()!=utf8(app) ||
            !J::parse(read_text(root/L"retired.json")).isObj()) return false;
        auto release=J::parse(read_text(root/L"app"/L"release.json"));
        auto &owned=release.at("files");
        auto &payload=meta.at("files");
        if (!owned.isObj() || !owned.has("PdfShelf.exe") || !payload.isObj() ||
            payload.size()!=owned.size()+1 || !payload.has("release.json")) return false;
        std::set<std::string> expectedDirs{"app","data"};
        for (auto &[name,sum]:payload.o) {
            if (name!="release.json" && (!files.erase("app\\"+name) || owned.at(name).str()!=sum.str())) return false;
            auto rel=fs::path("app")/to_wide(name);
            if (sha256_file(root/rel)!=sum.str()) return false;
            for (auto parent=rel.parent_path();!parent.empty();parent=parent.parent_path())
                expectedDirs.insert(utf8(parent));
        }
        if (dirs!=expectedDirs) return false;
        auto data=J::parse(read_text(root/L"data"/L"manifest.json"));
        if (data.at("version").str()!=meta.at("target").str()) return false;
        for (auto &[name,entry]:maintenance::preview(root/L"data"))
            if (!files.erase("data\\"+name)) return false;
        return files.empty();
    }
};

void rotate(const fs::path &profile,const fs::path &app,const std::string &fresh) {
    auto updates=profile/L"updates";
    Handles guard;
    if (!guard.directory(updates) || fs::exists(updates/L"prepared.json")) return;
    if (fs::exists(updates/L"current.json") &&
        J::parse(read_text(updates/L"current.json")).at("result").str()!="done") return;
    static const std::regex before("before-[0-9]{8}-[0-9]{6}-[a-f0-9]{8}");
    if (!std::regex_match(fresh,before)) return;
    std::vector<fs::path> older;
    for (auto &p:list_dir(updates)) {
        auto name=utf8(p.filename());
        if (std::regex_match(name,before) && name.substr(0,22)<fresh.substr(0,22)) older.push_back(p);
    }
    if (older.size()<2) return;
    std::sort(older.rbegin(),older.rend());
    RestorePoint newest;
    if (!newest.verify(updates/to_wide(fresh),app)) return;
    std::unique_ptr<RestorePoint> previous;
    for (auto &p:older) {
        try {
            auto point=std::make_unique<RestorePoint>();
            if (!point->verify(p,app)) continue;
            if (!previous) { previous=std::move(point); continue; }
            if (fs::exists(updates/L"prepared.json") || fs::exists(p/L"KEEP")) return;
            if (!point->hold.erase()) continue;
            auto dirs=std::move(point->directories);
            point.reset();
            for (auto i=dirs.rbegin();i!=dirs.rend();++i) RemoveDirectoryW(i->c_str());
        } catch (...) {} // Preserve unrecognized or damaged backups for manual recovery.
    }
}
} // namespace

void trim_cache(const std::string &currentKey) {
    try { sweep(currentKey,false); } catch (...) {}
}
void maintenance::storage_after_upgrade(const fs::path &profile,const fs::path &app,const std::string &fresh) {
    try {
        Handles guard;
        if (profile!=profile_dir() || !root_ok(profile,guard)) return;
        NamedMutex lock(L"Local\\PDFShelf.Rotation."+to_wide(sha256_hex(normcase_path(profile))));
        if (!lock.held) return;
        try { rotate(profile,app,fresh); } catch (...) {}
        try { sweep("",true); } catch (...) {}
        for (auto path:{L"Chrome\\Default\\Cache\\Cache_Data",L"WebView2\\EBWebView\\Default\\Cache\\Cache_Data"})
            try { retire_browser(profile,path); } catch (...) {}
    } catch (...) {} // Optional maintenance cannot fail a verified upgrade.
}
