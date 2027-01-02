"""Hover, then click Notes or Navigation without moving the toolbar.

Run after -TestBuild. An optional JSON path records click positions for a
second run with an additional argument giving the release executable.
"""
from pathlib import Path
import json
import sys
import tempfile
import time
import pymupdf

fixture = tempfile.TemporaryDirectory()
sample = Path(fixture.name)/'toolbar.pdf'
with pymupdf.open() as doc:
    for i in range(24):
        page = doc.new_page(width=600, height=800)
        page.insert_text((50,75), 'Toolbar layout')
        page.insert_text((290,775), str(i+1))
    doc.save(sample)
sys.argv.insert(1, str(sample))
import desktop_harness as lab
from desktop_harness import book, c, g, key, q, run, send, wait, window, xy
record = Path(sys.argv[2]) if len(sys.argv)>2 else None
release = len(sys.argv)>3
if release:
    lab.exe = Path(sys.argv[3]).resolve(strict=True)
positions = json.loads(record.read_text()) if release else []
proc = run('--pdf',book)
h = wait(lambda:window('PDFShelf.Reader'))


def coords(z):
    return (z&65535, (z>>16)&65535)


def geometry():
    entries = []
    for cid in (201,202):
        field = g.GetDlgItem(h,cid)
        if field and g.IsWindowVisible(field):
            l,t,r,b = g.GetWindowRect(field)
            entries.append((*g.ScreenToClient(h,(l,t)),r-l,b-t))
    if not release:
        entries.extend(coords(q(h,67,i)) for i in (1,2,6,7,11))
    return entries


def trial(index,mode,button):
    mid = g.GetClientRect(h)[2]//2
    if release:
        # A private desktop has no pointer. Deliver the pending TM_TOP_EDGE
        # before the synthetic mouse leave. The test build uses real timers.
        for _ in range(8):
            g.PostMessage(h,c.WM_MOUSEMOVE,0,xy(mid,0))
            g.PostMessage(h,c.WM_TIMER,111,0)
            time.sleep(.015)
            if g.IsWindowVisible(g.GetDlgItem(h,201)):
                break
    else:
        q(h,145,xy(0,c.HTCLIENT))
        send(h,c.WM_MOUSEMOVE,0,xy(mid,0))
    wait(lambda:g.IsWindowVisible(g.GetDlgItem(h,201)), 'toolbar reveal')
    time.sleep(.14)
    if not release:
        assert q(h,4) and not q(h,148)
        positions.append(q(h,67,button))
    pt = positions[index]
    send(h,c.WM_MOUSEMOVE,0,pt)
    before = geometry()
    old = q(h,12) if not release else None
    send(h,c.WM_LBUTTONDOWN,1,pt)
    first = geometry()
    send(h,c.WM_LBUTTONUP,0,pt)
    panel_id = 304 if button==2 else 301
    wait(lambda:g.GetDlgItem(h,panel_id),'panel opened')
    time.sleep(.13)
    after = geometry()
    print(mode,button,'page fields before / down / after',before[:2],first[:2],after[:2],flush=True)
    assert before and first==before==after, (before,first,after)
    if not release:
        assert q(h,148) and q(h,2)==(4 if button==2 else 1)
        assert q(h,12)==old
        assert coords(q(h,90,5))[1] > max(t+height for _,t,_,height in before[:-5])
    key(h,c.VK_ESCAPE)
    assert geometry()==before
    if not release and button==2:
        # Returning from search already uses the inset, pinned toolbar.
        # Opening Notes from there must not shift it back to the edge.
        for probe,action in ((67,9),(68,31)):
            pt = q(h,probe,action)
            assert pt
            send(h,c.WM_LBUTTONDOWN,1,pt)
            send(h,c.WM_LBUTTONUP,0,pt)
        assert q(h,157) and q(h,148) and not q(h,3)
        pinned = geometry()
        pt = q(h,67,2)
        send(h,c.WM_LBUTTONDOWN,1,pt)
        send(h,c.WM_LBUTTONUP,0,pt)
        assert q(h,2)==4 and geometry()==pinned and q(h,12)==old
        key(h,c.VK_ESCAPE)
    key(h,c.VK_ESCAPE)
    wait(lambda:not g.IsWindowVisible(g.GetDlgItem(h,201)),'toolbar hidden')
    if not release and q(h,157):
        key(h,c.VK_ESCAPE)
        wait(lambda:not q(h,157) and not q(h,4),'search closed')


try:
    if release:
        time.sleep(.8)
    else:
        wait(lambda:q(h,14) and q(h,61))
        time.sleep(.4)
    for i,mode in enumerate(('fullscreen','maximized','narrow')):
        if i==1:
            key(h,c.VK_SPACE)
            time.sleep(.4)
        if i==2:
            g.ShowWindow(h,c.SW_RESTORE)
            g.MoveWindow(h,80,80,860,650,True)
            time.sleep(.4)
        for j,button in enumerate((2,1)):
            trial(2*i+j,mode,button)
    if record and not release:
        record.write_text(json.dumps(positions))
    print('PASS pinned panels: stable buttons, page fields and reading position')
finally:
    g.PostMessage(h,c.WM_CLOSE,0,0)
    assert proc.wait(10)==0
