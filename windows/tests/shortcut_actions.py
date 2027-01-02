"""Exercise shelf context commands, non-overwrite, invalidation and real .lnk opening.
Run with -TestBuild only. The desktop, temporary links and both PDFs are isolated.
"""

import json
import sys
import tempfile
import time
from pathlib import Path

import pymupdf
import pythoncom
from win32com.client import Dispatch
from win32com.shell import shell

fixture = tempfile.TemporaryDirectory(prefix="ShellBook-")
base = Path(fixture.name)
books = [base / "分册甲 A11.pdf", base / "分册乙 B22.pdf", base / "实验书 C33.pdf"]
for i, b in enumerate(books, 1):
    with pymupdf.open() as doc:
        for page in range(i + 1):
            doc.new_page().insert_text((50, 90), f"Volume {i} Page {page + 1}")
        doc.save(b)
sys.argv.insert(1, str(books[0]))
import desktop_harness as lab  # noqa: E402  (harness reads the generated fixture path)
from desktop_harness import c, g, q, run, send, wait, window, windows, xy  # noqa: E402

assert lab.exe.parent.name == "test"


def shelf():
    return window("PDFShelf.NativeShelf")


desk = Path(lab.temp.name) / "TestDesktop"
desk.mkdir()
profile = desk.parent / "CellBookViewer"
profile.mkdir()


def save_books(names):
    (profile / "shelf-v1.json").write_text(json.dumps([str(p) for p in names]), "utf8")
    (profile / "preferences-v1.json").write_text('{"auto":false,"version":1}', "utf8")


def opened():
    p = run()
    h = wait(shelf, "shelf")
    wait(lambda: q(h, 4) and not q(h, 8), "cover and desktop check")
    return p, h


def close(h, p=None):
    g.PostMessage(h, c.WM_CLOSE, 0, 0)
    wait(lambda: not g.IsWindow(h), "closed")
    if p:
        assert p.wait(10) == 0


def choose(h, index, settle=True):
    g.SendMessage(g.GetDlgItem(h, 101), c.WM_SETTEXT, 0, ("A11", "B22", "C33")[index])
    wait(lambda: q(h, 2) == 1)
    if settle:
        wait(lambda: q(h, 4) and not q(h, 8) and q(h, 1) == index + 2, "selected title")


def menu(h, create=False):
    pt = xy(g.GetClientRect(h)[2] - 65, 95)
    g.PostMessage(h, c.WM_RBUTTONDOWN, 2, pt)
    g.PostMessage(h, c.WM_RBUTTONUP, 0, pt)
    m = wait(lambda: window("#32768"), "shelf menu")
    hm = send(m, 0x1E1)
    ids = [g.GetMenuItemID(hm, i) for i in range(g.GetMenuItemCount(hm))]
    assert ids.count(303) == 1 and 102 in ids, ids
    buf = lab.ctypes.create_unicode_buffer(100)
    lab.ctypes.windll.user32.GetMenuStringW(hm, 303, buf, len(buf), 0)
    if create:
        assert buf.value == "创建桌面快捷方式" and ids[-1] == 303, buf.value
        # The custom popup accepts arrow navigation. Verify the selected ID.
        for item in ids:
            if item:
                g.PostMessage(m, c.WM_KEYDOWN, c.VK_DOWN, 0)
                time.sleep(0.045)
        assert lab.ctypes.windll.user32.GetMenuState(hm, 303, 0) & 0x80
        g.PostMessage(m, c.WM_KEYDOWN, c.VK_RETURN, 0)
    else:
        g.PostMessage(m, c.WM_KEYDOWN, c.VK_ESCAPE, 0)
    wait(lambda: not window("#32768"))
    return buf.value


def other_link(f, book):
    lnk = Dispatch("WScript.Shell").CreateShortcut(str(f))
    lnk.TargetPath = str(lab.exe)
    lnk.Arguments = f'--pdf "{book}"'
    lnk.WorkingDirectory = str(lab.exe.parent)
    lnk.Save()


def assert_book(path, b):
    # Use the same Unicode Shell APIs as the program. WScript.Shell can
    # reject a legal UTF-16 name after a multibyte conversion.
    obj = pythoncom.CoCreateInstance(
        shell.CLSID_ShellLink, None, pythoncom.CLSCTX_INPROC_SERVER, shell.IID_IShellLink
    )
    obj.QueryInterface(pythoncom.IID_IPersistFile).Load(str(path))
    assert Path(obj.GetPath(4)[0]).samefile(lab.exe)
    assert obj.GetArguments() == f'--pdf "{b}"', (path, obj.GetArguments())
    assert Path(obj.GetIconLocation()[0]).is_file()


def run_book(path, count):
    original = lab.exe
    try:
        lab.exe = Path(sys.executable)
        request = run("-B", "-c", "import os,sys;os.startfile(sys.argv[1])", str(path))
        assert request.wait(8) == 0
        h = wait(lambda: window("PDFShelf.Reader"), "opened via .lnk")
        wait(lambda: q(h, 10) == count and q(h, 61), "right book")
        close(h)
    finally:
        lab.exe = original


def test():
    save_books(books)
    conflict = desk / (books[0].stem + "（PDF 阅读）.lnk")
    other_link(conflict, books[2])
    preserved = conflict.read_bytes()
    a = desk / (conflict.stem + " (2).lnk")
    p, h = opened()
    try:
        for i in (2, 1, 0) * 8:
            choose(h, i, False)
        choose(h, 0)
        assert not q(h, 7)
        menu(h, True)
        wait(lambda: a.is_file() and q(h, 7), "right click to create")
        assert_book(a, books[0])
        assert conflict.read_bytes() == preserved
        assert menu(h) == "定位桌面快捷方式"
        assert len(list(desk.glob("*.lnk"))) == 2
        print("PASS rapid switches, context create/locate, preserved collision, correct cover", flush=True)
        choose(h, 1)
        # A new, user-renamed shortcut can arrive while the selection stays active.
        arrived = desk / "自定义书名.LNK"
        other_link(arrived, books[1])
        data = arrived.read_bytes()
        assert q(h, 5) and arrived.read_bytes() == data and len(list(desk.glob("*.lnk"))) == 3
        choose(h, 0)
        choose(h, 1)
        assert q(h, 7)
        # A changed target must not be treated as the old link.
        other_link(arrived, books[2])
        changed = arrived.read_bytes()
        g.PostMessage(h, 0x8000 + 91, 5, 0)
        dialog = wait(lambda: window("#32770"), "deletion confirmation")
        g.PostMessage(dialog, c.WM_COMMAND, c.IDYES, 0)
        wait(lambda: not window("#32770") and not q(h, 7), "skip stale removal")
        assert arrived.read_bytes() == changed
        assert q(h, 5)
        assert_book(desk / (books[1].stem + "（PDF 阅读）.lnk"), books[1])
        assert not list(desk.glob("~ph*"))
        print("PASS concurrent arrival, uppercase extension, modified link preserved, fresh lookup", flush=True)
    finally:
        close(h, p)
    run_book(a, 2)
    print("PASS real .lnk launches intended PDF", flush=True)

    # Place a surrogate pair exactly at the possible name cut. Truncate the
    # shortcut label only. The --pdf argument must always remain intact.
    def units(s):
        return len(str(s).encode("utf-16-le")) // 2

    cap = min(160, 259 - units(desk / "（PDF 阅读）.lnk"))
    assert cap > 20
    long = desk.parent / ("中" * (cap - 1) + "📘中文长题名.pdf")
    assert units(long) < 260
    long.write_bytes(books[1].read_bytes())
    for f in list(desk.glob("*.lnk")):
        assert f.parent == desk
        f.unlink()
    save_books([long])
    p, h = opened()
    try:
        assert q(h, 5)
        (path,) = desk.glob("*.lnk")
        assert units(path) < 260
        assert path.stem == "中" * (cap - 1) + "（PDF 阅读）", path
        assert_book(path, long)
    finally:
        close(h, p)
    run_book(path, 3)
    print("PASS long Unicode label, surrogate pair and full PDF argument", flush=True)


if __name__ == "__main__":
    try:
        test()
    finally:
        for h, cl, *_ in windows():
            if cl in ("#32770", "PDFShelf.NativeShelf", "PDFShelf.Reader"):
                g.PostMessage(h, c.WM_CLOSE, 0, 0)
