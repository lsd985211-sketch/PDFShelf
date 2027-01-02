"""Run with the 417-page reading benchmark or a similar book after -TestBuild."""
from desktop_harness import *
p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
def val(i):return q(h,i)
def sharp():
    wait(lambda:val(61) and val(159)==val(12),'sharp destination')
try:
    wait(lambda:val(14))
    assert val(10)>40
    q(h,55,30)
    sharp()
    _,_,w,ht=g.GetClientRect(h)
    travel=ht-round(40*ctypes.windll.user32.GetDpiForSystem()/96)
    def pointer(msg,y):
        send(h,msg,int(msg!=514),xy(w-6,y))
    anchor=val(12)
    a=round(val(69)*travel/1000000)+(ht-travel)//2
    pointer(513,a)
    pointer(512,a+2)
    pointer(514,a)
    sharp()
    print('round trip error in document pixels',val(12)-anchor,flush=True)
    assert val(12)==anchor
    pointer(513,a)
    time.sleep(.25)
    for sign in [1,-1]:
        start=val(12)
        positions=[]
        for j in range(1,15):
            pointer(512,a+sign*j)
            end=time.perf_counter()+.08
            while time.perf_counter()<end:
                top=val(159)
                if not positions or positions[-1]!=top:positions.append(top)
                time.sleep(.003)
        sharp()
        assert val(62) and (val(12)-start)*sign>0
        assert all((b-t)*sign>=0 for t,b in zip(positions,positions[1:]))
        print('direction',sign,'positions for 14 mouse moves',len(positions),flush=True)
        if val(64)<=2048 and abs(val(12)-start)/14<=ht*1.25 and (ht+abs(val(12)-start)/14)*val(64)<=4500000:
            assert len(positions)>14
        a+=sign*14
    assert val(12)==anchor
    for y in (ht//3,ht//2,ht-30,ht//4,a+30):pointer(512,y)
    pointer(514,a)
    sharp()
    time.sleep(.3)
    assert val(12)==val(159)==anchor and not val(62)
    print('PASS pause, reversal, release without a final mouse move')
finally:
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
