"""Private desktop. Hold and reverse arrow keys in the 417-page thumbnail fixture."""
from desktop_harness import *
import desktop_harness as lab
if len(sys.argv)>2:lab.exe=exe.with_name(sys.argv[2])
p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
def sharp():
    wait(lambda:q(h,61) and q(h,159)==q(h,12),'sharp destination')
def hold(vk,step):
    page=vk in (c.VK_LEFT,c.VK_RIGHT)
    probe=1 if page else 12
    start=time.monotonic()
    before=q(h,probe)
    send(h,256,vk,1)
    last=q(h,probe)
    assert (last-before)*step>0
    stride=last-before
    changes=[0.]
    tops=[]
    while time.monotonic()-start<1.35:
        time.sleep(.024)
        send(h,256,vk,0x40000003)
        value=q(h,probe)
        if value!=last:
            assert value-last==stride
            changes.append(time.monotonic()-start)
            last=value
        tops.append(q(h,159))
    send(h,257,vk,0xc0000001)
    sharp()
    time.sleep(.3)
    assert q(h,probe)==last and q(h,159)==q(h,12)
    assert 4<=len(changes)<=5 and changes[1]>=.40,changes
    assert min(b-a for a,b in zip(changes,changes[1:]))>=.23,changes
    assert tops==sorted(tops,reverse=step<0) and len(set(tops))>=3,tops
    print('held',vk,'steps at ms',[round(t*1000) for t in changes],flush=True)
try:
    wait(lambda:q(h,14))
    q(h,55,40);sharp()
    key(h,c.VK_RIGHT);sharp();assert q(h,1)==41
    key(h,c.VK_LEFT);sharp();assert q(h,1)==40
    for vk,step in [(c.VK_RIGHT,1),(c.VK_LEFT,-1),(c.VK_NEXT,1),(c.VK_PRIOR,-1)]:
        hold(vk,step)
    q(h,55,40);sharp()
    for vk,step in [(c.VK_RIGHT,1)]*9+[(c.VK_LEFT,-1)]*3:
        before=q(h,1)
        send(h,256,vk,1);send(h,257,vk,0xc0000001)
        assert q(h,1)==before+step
    sharp()
    assert q(h,1)==46
    send(h,256,c.VK_RIGHT,1);send(h,256,c.VK_LEFT,1)
    assert q(h,1)==46
    send(h,c.WM_KILLFOCUS)
    time.sleep(.48)
    send(h,256,c.VK_LEFT,0x40000001)
    assert q(h,1)==46
    sharp()
    old=q(h,12)
    q(h,47);wait(lambda:q(h,95,46))
    for _ in range(5):send(h,c.WM_KEYDOWN,c.VK_RIGHT,(1<<30)|1)
    assert q(h,83)==51 and q(h,12)==old
    for _ in range(3):send(h,c.WM_KEYDOWN,c.VK_LEFT,(1<<30)|1)
    assert q(h,83)==48 and q(h,12)==old
    key(h,27);key(h,c.VK_F6)
    ed=g.GetDlgItem(h,201)
    q(h,127);send(ed,c.EM_SETSEL,1,1)
    key(ed,c.VK_LEFT);assert send(ed,c.EM_GETSEL)==0
    key(ed,c.VK_RIGHT);assert send(ed,c.EM_GETSEL)==xy(1,1)
    assert q(h,12)==old
    key(h,c.VK_ESCAPE)
    for page,vk in [(0,c.VK_LEFT),(416,c.VK_RIGHT)]:
        q(h,55,page);sharp()
        for _ in range(6):send(h,256,vk,(1<<30)|1)
        assert q(h,1)==page
    print('PASS key repeat, reversal, destination, panel, caret, boundaries')
finally:
    g.PostMessage(h,16,0,0);assert p.wait(10)==0
