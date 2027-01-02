#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include "util.h"
#include "ui.h"
#include "instance.h"
#include "data.h"
#include "shelf.h"
#include "maintenance.h"
#include "reader.h"

static void sync_installed_version() {
    // Only the installed executable should update the uninstall entry.
    fs::path exe = to_path(exe_path());
    fs::path want = profile_dir().parent_path() / L"Programs" / L"PDFShelf";
    if (lower_wide(exe.parent_path().native()) != lower_wide(want.native())) return;
    HKEY key = nullptr;
    const wchar_t *sub = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{40BC776B-38A7-4EB9-978A-476CE38C63E8}_is1";
    if (RegOpenKeyExW(HKEY_CURRENT_USER, sub, 0, KEY_READ | KEY_SET_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return;
    wchar_t loc[1024]; DWORD sz = sizeof(loc), type = 0;
    if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, (LPBYTE)loc, &sz) != ERROR_SUCCESS) { RegCloseKey(key); return; }
    // Inno stores InstallLocation with a trailing separator.
    fs::path installed = fs::path(loc).lexically_normal();
    if (!installed.has_filename()) installed = installed.parent_path();
    if (lower_wide(installed.native()) != lower_wide(exe.parent_path().native())) { RegCloseKey(key); return; }
    wchar_t cur[64]; sz = sizeof(cur); type = 0;
    std::wstring curS;
    if (RegQueryValueExW(key, L"DisplayVersion", nullptr, &type, (LPBYTE)cur, &sz) == ERROR_SUCCESS) curS = cur;
    if (curS != L"2.4.3") {
        RegSetValueExW(key, L"DisplayVersion", 0, REG_SZ, (const BYTE *)L"2.4.3", (DWORD)((wcslen(L"2.4.3") + 1) * sizeof(wchar_t)));
        wchar_t label[512]; sz = sizeof(label); type = 0;
        if (RegQueryValueExW(key, L"DisplayName", nullptr, &type, (LPBYTE)label, &sz) == ERROR_SUCCESS) {
            std::wstring l = label;
            if (l.rfind(L"PDF 书架", 0) == 0 && !curS.empty() && l.size() > curS.size() && l.compare(l.size() - curS.size(), curS.size(), curS) == 0) {
                l = l.substr(0, l.size() - curS.size()) + L"2.4.3";
                RegSetValueExW(key, L"DisplayName", 0, REG_SZ, (const BYTE *)l.c_str(), (DWORD)((l.size() + 1) * sizeof(wchar_t)));
            }
        }
    }
    RegCloseKey(key);
}
static void show_fatal(const std::wstring &msg) { msg_error(nullptr, msg.c_str(), L"PDF 书架"); }

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    enable_dpi();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    SetCurrentProcessExplicitAppUserModelID(L"CellBookViewer.Shelf");
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    if (argv) LocalFree(argv);
    try {
        if (!args.empty() && args[0] == L"--preflight" || (!args.empty() && args[0] == L"--preflight-close")) {
            if (args.size() != 2) return 2;
            fs::path staged = to_path(exe_path()).parent_path();
            int rc = maintenance::preflight(to_path(args[1]), staged, args[0] == L"--preflight-close");
            return rc;
        }
        if (args.size() == 1 && !args[0].empty()) {
            fs::path p(args[0]);
            if (lower_wide(p.extension().wstring()) == L".pdf") {
                args = {L"--pdf", args[0]};
            }
        }
        if (!args.empty() && args[0] == L"--finish-files") {
            return maintenance::finish_files(to_path(exe_path()).parent_path(), profile_dir());
        }
        if (!args.empty() && args[0] == L"--verify-only") {
            return maintenance::verify_release(to_path(exe_path()).parent_path());
        }
        if (!args.empty() && (args[0] == L"--upgrade" || args[0] == L"--rollback-links")) {
            bool rollback = args[0] == L"--rollback-links";
            std::string rid = args.size() == 2 ? to_utf8(args[1]) : "";
            return maintenance::upgrade_links(profile_dir(), rollback, rid);
        }
        // Update guard: if the installer holds the per-install update event, ask the user to wait.
        {
            std::wstring guardName = L"Local\\PDFShelf.Update.";
            std::wstring lower = lower_wide(to_path(exe_path()).parent_path().wstring());
            for (auto &c : lower) if (c == L'\\') c = L'|';
            guardName += lower;
            HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE, guardName.c_str());
            if (ev) {
                CloseHandle(ev);
                msg_warn(nullptr, L"正在升级 PDF 书架，请在安装完成后重新打开。", L"PDF 书架");
                return 3;
            }
        }
        sync_installed_version();
        if (args.empty()) {
            return run_shelf();
        }
        if (args[0] == L"--pdf" && (args.size() == 2 || (args.size() == 4 && args[2] == L"--visit"))) {
            fs::path pdf(args[1]);
            try { pdf = fs::weakly_canonical(pdf); } catch (...) {}
            if (!file_exists(pdf) || lower_wide(pdf.extension().wstring()) != L".pdf") { show_fatal(L"请选择本地 PDF 文件"); return 1; }
            std::wstring visit = args.size() == 4 ? args[3] : L"";
            return run_reader(pdf, visit);
        }
        show_fatal(L"请从书架选择 PDF 文件。");
        return 1;
    } catch (const std::exception &e) {
        show_fatal(L"启动失败。\n" + to_wide(std::string(e.what()).substr(0, 450)));
        return 1;
    }
}
