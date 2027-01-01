"""Regression for announcements of the final link, using a hidden test shelf.
The subscriber and sender need the same Windows shell desktop. The test build
writes to a TemporaryDirectory/TestDesktop, never to the user's desktop.
"""

import ctypes as ct
import json
import os
import subprocess as sp
import sys
import tempfile
import time
from ctypes import wintypes as w
from pathlib import Path

import pymupdf
import win32gui as gui
from win32com.client import Dispatch

sh = ct.WinDLL("shell32")
ptr = ct.c_void_p


class ENTRY(ct.Structure):
    _fields_ = [("pidl", ptr), ("recursive", w.BOOL)]


def api(name, out, *args):
    fn = getattr(sh, name)
    fn.restype = out
    fn.argtypes = args
    return fn


make = api("ILCreateFromPathW", ptr, w.LPCWSTR)
free = api("ILFree", None, ptr)
register = api("SHChangeNotifyRegister", w.ULONG, w.HWND, ct.c_int, w.LONG, w.UINT, ct.c_int, ct.POINTER(ENTRY))
unregister = api("SHChangeNotifyDeregister", w.BOOL, w.ULONG)
lock = api("SHChangeNotification_Lock", ptr, ptr, w.DWORD, ct.POINTER(ct.POINTER(ptr)), ct.POINTER(w.LONG))
unlock = api("SHChangeNotification_Unlock", w.BOOL, ptr)
resolve = api("SHGetPathFromIDListW", w.BOOL, ptr, w.LPWSTR)
notify = api("SHChangeNotify", None, w.LONG, w.UINT, w.LPCWSTR, w.LPCWSTR)


def path(p):
    b = ct.create_unicode_buffer(32768)
    if p and resolve(p, b):
        return Path(b.value).name
    return ""


class Watch:
    def __init__(self, d):
        self.msg = 0x8000 + 531
        self.events = []
        wc = gui.WNDCLASS()
        wc.lpszClassName = "PDFShelf.TestShell." + str(os.getpid()) + "." + str(time.time_ns())
        wc.lpfnWndProc = self.receive
        self.cls = gui.RegisterClass(wc)
        self.h = gui.CreateWindow(self.cls, "", 0, 0, 0, 0, 0, 0, 0, 0, None)
        self.pidl = make(str(d))
        assert self.pidl
        entry = ENTRY(self.pidl, 0)
        self.id = register(self.h, 0x8002, 0x3007, self.msg, 1, ct.byref(entry))
        assert self.id, "No Windows Shell notification service available"

    def receive(self, h, m, a, b):
        if m != self.msg:
            return gui.DefWindowProc(h, m, a, b)
        pair = ct.POINTER(ptr)()
        event = w.LONG()
        handle = lock(a, b, ct.byref(pair), ct.byref(event))
        if handle:
            try:
                self.events.append((event.value, path(pair[0]), path(pair[1])))
            finally:
                unlock(handle)
        return 0

    def poll(self, timeout=0.6, predicate=None):
        start = time.monotonic()
        while time.monotonic() - start < timeout:
            gui.PumpWaitingMessages()
            if predicate and predicate(self.events):
                break
            time.sleep(0.005)
        return self.events

    def close(self):
        assert unregister(self.id)
        free(self.pidl)
        gui.DestroyWindow(self.h)
        gui.UnregisterClass(self.cls, 0)


SHCNE_CREATE = 2
SHCNE_UPDATEITEM = 0x2000


def main():
    with tempfile.TemporaryDirectory(prefix="ShelfNotification-") as folder:
        book = Path(folder) / "图谱 第 1 册.pdf"
        with pymupdf.open() as doc:
            doc.new_page().insert_text((40, 70), "Shelf notifications")
            doc.save(book)
        sys.argv.insert(1, str(book))
        import desktop_harness as lab

        assert lab.exe.parent.name == "test"
        desktop = Path(lab.temp.name) / "TestDesktop"
        desktop.mkdir()
        profile = desktop.parent / "CellBookViewer"
        profile.mkdir()
        (profile / "shelf-v1.json").write_text(json.dumps([str(book)]), "utf8")
        (profile / "preferences-v1.json").write_text('{"version":1,"auto":false}', "utf8")
        startup = sp.STARTUPINFO()
        startup.dwFlags = sp.STARTF_USESHOWWINDOW
        startup.wShowWindow = lab.c.SW_HIDE
        proc = sp.Popen([lab.exe], env=lab.env, startupinfo=startup)

        def find_shelf():
            matches = []

            def collect(h, _):
                if (
                    lab.wp.GetWindowThreadProcessId(h)[1] == proc.pid
                    and gui.GetClassName(h) == "PDFShelf.NativeShelf"
                ):
                    matches.append(h)
                return True

            gui.EnumWindows(collect, None)
            return next(iter(matches), 0)

        try:
            h = lab.wait(find_shelf)
            assert not gui.IsWindowVisible(h)
            lab.wait(lambda: lab.q(h, 4) and not lab.q(h, 8), "test build with synthetic cover")
            watcher = Watch(desktop)
            try:
                control = desktop / "notification-control.txt"
                control.write_text("control", "utf8")
                notify(SHCNE_CREATE, 0x3005, str(control), None)
                assert (SHCNE_CREATE, control.name, "") in watcher.poll(0.6), (
                    "Windows shell event delivery is unavailable"
                )
                paths = [desktop / (book.stem + "（PDF 阅读）.lnk"), desktop / "PDF 书架.lnk"]
                saved = None
                for cmd, path, kind in [
                    (5, paths[0], SHCNE_CREATE),
                    (6, paths[1], SHCNE_CREATE),
                    (6, paths[1], SHCNE_UPDATEITEM),
                ]:
                    watcher.events.clear()
                    assert lab.q(h, cmd)
                    event = (kind, path.name, "")
                    watcher.poll(2, lambda all_events: event in all_events)
                    events = watcher.poll(0.2)
                    assert event in events, (event, events)
                    assert not any(item.startswith("~ph") for _, item, _ in events), events
                    assert not list(desktop.glob("~ph*.lnk"))
                    if cmd == 6:
                        if saved is not None:
                            assert saved == (path.read_bytes(), path.stat().st_mtime_ns)
                            assert (SHCNE_CREATE, path.name, "") not in events
                        saved = (path.read_bytes(), path.stat().st_mtime_ns)
                    link = Dispatch("WScript.Shell").CreateShortcut(str(path))
                    assert Path(link.TargetPath).samefile(lab.exe)
                    assert link.Arguments == (f'--pdf "{book}"' if cmd == 5 else "")
                    assert Path(link.WorkingDirectory).samefile(lab.exe.parent)
                    assert Path(link.IconLocation.rsplit(",", 1)[0]).is_file()
                    print("PASS", path.name, hex(kind), flush=True)
                assert set(desktop.glob("*.lnk")) == set(paths)
            finally:
                watcher.close()
        finally:
            h = find_shelf()
            if h:
                gui.PostMessage(h, lab.c.WM_CLOSE, 0, 0)
            assert proc.wait(12) == 0


if __name__ == "__main__":
    main()
