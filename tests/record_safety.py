"""Run after -TestBuild on Windows with NTFS. All files are synthetic."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import time

import pymupdf
import win32file

fixture = tempfile.TemporaryDirectory()
sample = Path(fixture.name) / 'replace.pdf'
with pymupdf.open() as doc:
    for i in range(12):
        page = doc.new_page(width=600, height=850)
        page.insert_text((60,68), f'Chapter {i+1}')
        if not i:
            page.insert_text((65,114), 'proteinX')
    doc.save(sample, deflate=False, expand=255)

sys.argv.insert(1, str(sample))
from desktop_harness import book, temp, run, window, wait, q, press, g, c, key

profile = Path(temp.name) / 'CellBookViewer'
original = hashlib.sha256(book.read_bytes()).hexdigest()
marks = profile / f'marks-v1-{original}.json'
position = profile / f'position-v2-{original}.json'


def start():
    global proc, h
    proc = run('--pdf', book)
    h = wait(lambda: window('PDFShelf.Reader'))
    wait(lambda: q(h,14) and q(h,61) and q(h,9), 'ready')


def close():
    g.PostMessage(h, c.WM_CLOSE, 0, 0)
    assert proc.wait(10) == 0


def search(word):
    g.SendMessage(g.GetDlgItem(h,203), c.WM_SETTEXT, 0, word)
    time.sleep(.1)
    wait(lambda: not q(h,24), 'search')
    return q(h,5)


def bookmark(name, block=False):
    press(h,44)
    dialog = wait(lambda: window('PDFShelf.Prompt'))
    editor = g.GetDlgItem(dialog,100)
    g.SendMessage(editor, c.WM_SETTEXT, 0, name)
    if block:
        # Deny reads briefly, but allow replacements as a sync client might.
        lock = win32file.CreateFile(str(marks), win32file.GENERIC_WRITE,
            win32file.FILE_SHARE_WRITE | win32file.FILE_SHARE_DELETE,
            None, win32file.OPEN_EXISTING, 0, None)
        release = threading.Timer(.023, lock.Close)
        release.start()
    try:
        g.PostMessage(editor, c.WM_KEYDOWN, c.VK_RETURN, 1)
        wait(lambda: not g.IsWindow(dialog))
    finally:
        if block:
            release.join()
    time.sleep(.2)


start()
try:
    q(h,25)
    assert search('proteinX') == 1
    key(h,c.VK_ESCAPE)
    bookmark('original')
    before = marks.read_bytes()
    q(h,55,4)
    wait(lambda: q(h,61))
    bookmark('second', block=True)
    assert [v['name'] for v in json.loads(marks.read_bytes())] == ['second','original']
    assert marks.with_suffix('.bak').read_bytes() == before
    print('PASS temporary sharing violation preserves original bookmark and backup')
    q(h,103,62300)
    wait(lambda: q(h,61) and q(h,1)==6)
    time.sleep(1)
finally:
    close()

assert 6 <= json.loads(position.read_bytes())['position'] < 7
start()
try:
    assert q(h,1) == 6
finally:
    close()

old = book.stat()
raw = book.read_bytes()
needle = b'proteinX'.hex().encode()
assert needle in raw
book.write_bytes(raw.replace(needle, b'proteinY'.hex().encode()))
os.utime(book, ns=(old.st_atime_ns, old.st_mtime_ns))
now = book.stat()
assert (old.st_size, old.st_ino, old.st_mtime_ns) == (now.st_size, now.st_ino, now.st_mtime_ns)
replacement = hashlib.sha256(book.read_bytes()).hexdigest()
assert replacement != original
start()
try:
    assert q(h,1) == 0
    q(h,25)
    assert search('proteinX') == 0 and search('proteinY') == 1
    key(h,c.VK_ESCAPE)
    q(h,43)
    time.sleep(.2)
    assert q(h,49) == 0
    assert replacement in next(profile.glob('meta-*.json')).read_text('utf8')
    assert len(json.loads(marks.read_bytes())) == 2
    print('PASS same size, file ID and mtime retain separate progress, search and bookmarks')
finally:
    close()
