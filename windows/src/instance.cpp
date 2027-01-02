#include "instance.h"
#include "util.h"

std::string instance_tag(const fs::path &profile, const std::string &key) {
    // realpath(profile) casefold, + '\0' + key
    fs::path real = profile;
    std::error_code ec;
    fs::path can = fs::weakly_canonical(profile, ec);
    if (!ec) real = can;
    std::string norm = normcase_path(real);
    std::string s = norm;
    s.push_back('\0');
    s += key;
    return "PDFShelf.Instance." + sha256_hex(s);
}
static bool same_file_path(const fs::path &a, const fs::path &b) {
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
    if (same) return true;
    // Paths may reach the same exe through a directory junction or different letter case.
    std::error_code ec;
    fs::path ca = fs::weakly_canonical(a, ec); if (ec) ca = a;
    fs::path cb = fs::weakly_canonical(b, ec); if (ec) cb = b;
    return lower_wide(ca.lexically_normal().native()) == lower_wide(cb.lexically_normal().native());
}
static bool process_is_self(DWORD pid) {
    fs::path p;
    if (!file_of_process(pid, p)) return false;
    return same_file_path(p, to_path(exe_path()));
}
HWND find_instance_window(const std::string &tag, bool reader, DWORD *pidOut) {
    struct Ctx { const std::string *tag; bool reader; DWORD pid = 0; HWND found = nullptr; };
    Ctx ctx{&tag, reader};
    std::wstring wtag = to_wide(tag);
    std::wstring paint = wtag + L".Paint";
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        Ctx *c = (Ctx *)lp;
        if (!IsWindowVisible(h)) return TRUE;
        if (GetPropW(h, to_wide(*c->tag).c_str()) != (HANDLE)1) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (c->reader) {
            if (GetPropW(h, L"CellBookViewer.ReaderOwner") != (HANDLE)(ULONG_PTR)pid) return TRUE;
            if (GetPropW(h, (to_wide(*c->tag) + L".Paint").c_str()) != (HANDLE)1) return TRUE;
        }
        if (!process_is_self(pid)) return TRUE;
        c->found = h; c->pid = pid;
        return FALSE;
    }, (LPARAM)&ctx);
    if (ctx.found && pidOut) *pidOut = ctx.pid;
    return ctx.found;
}
bool activate_instance(const std::string &tag, bool reader) {
    DWORD pid = 0;
    HWND h = find_instance_window(tag, reader, &pid);
    if (!h) return false;
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    HWND target = h;
    for (int i = 0; i < 4; ++i) {
        HWND child = GetLastActivePopup(target);
        if (!child || child == target || !IsWindowVisible(child)) break;
        DWORD cpid = 0; GetWindowThreadProcessId(child, &cpid);
        if (cpid != pid) break;
        target = child;
    }
    if (target != h && IsIconic(target)) ShowWindowAsync(target, SW_RESTORE);
    if (!SetForegroundWindow(target)) FlashWindow(target, TRUE);
    SetLastError(0);
    return IsWindow(h) && GetPropW(h, to_wide(tag).c_str()) == (HANDLE)1;
}
InstanceGate::InstanceGate(const fs::path &profile, const std::string &key, bool reader) {
    tag = instance_tag(profile, key);
    std::wstring name = L"Local\\" + to_wide(tag);
    gate = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!gate) { result = InstanceResult::Owned; held = false; return; }
    ULONGLONG start = GetTickCount64();
    DWORD wait = 0;
    while (true) {
        DWORD r = WaitForSingleObject(gate, wait);
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) { held = true; result = InstanceResult::Owned; return; }
        if (r != WAIT_TIMEOUT) { result = InstanceResult::Busy; return; }
        if (activate_instance(tag, reader)) { result = InstanceResult::Activated; return; }
        if (GetTickCount64() - start >= 20000) { result = InstanceResult::Busy; return; }
        wait = std::min<DWORD>(160, wait + 24);
        sleep_ms(wait);
    }
}
InstanceGate::~InstanceGate() {
    if (gate) {
        if (held) ReleaseMutex(gate);
        CloseHandle(gate);
    }
}
