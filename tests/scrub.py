"""Windows only. Run after build/build.ps1 -TestBuild:
python tests/scrub.py path/to/book.pdf
Uses pywin32 and psutil. Runs on a private desktop with a fresh temporary
profile. Reports new page paints, not repaints of the moving scrollbar.
The 1920x1080, 125% benchmark uses 1030 pixels of thumb travel.
"""
from desktop_harness import *
ctypes.windll.winmm.timeBeginPeriod(1)
p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
pc=time.perf_counter
proc=psutil.Process(p.pid)
def cpu():return sum(proc.cpu_times()[:2])
try:
 wait(lambda:q(h,14),'open')
 _,_,W,H=g.GetClientRect(h);X=W-6
 assert q(h,10)>1
 travel=H-max(round(40*ctypes.windll.user32.GetDpiForSystem()/96),1)
 print(W,H,q(h,64),g.GetWindowText(h),flush=True)
 for interval,step,n in [(.008,4,205),(.016,1,150),(.008,7,120),(.033,1,88)]:
    n=min(n,(travel-70)//step)
    y0=H-travel
    y0=y0//2+67
    send(h,513,1,xy(X,y0));time.sleep(.75)
    assert q(h,62) and q(h,61)
    frames=[];last=q(h,60);peak=rss=proc.memory_info().rss;base=cpu();start=pc();i=0;pending=[]
    while i<n:
        i=max(i+1,min(n,int((pc()-start)/interval)+1))
        y=y0+i*step
        send(h,512,1,xy(X,y))
        peak=max(peak,proc.memory_info().rss);pending.append(q(h,63))
        while True:
            f=q(h,60)
            if f!=last:frames.append((pc(),q(h,69)/1000000,q(h,65)));last=f
            left=start+i*interval-pc()
            if left<.0006:break
            time.sleep(min(.001,left))
    end=pc();cpuSec=cpu()-base
    send(h,514,0,xy(X,y))
    while pc()-end<2 and not q(h,61):time.sleep(.001)
    sharp=pc()-end
    lag=[1000*(t-start-((y*travel-67)/step-1)*interval) for t,y,width in frames]
    ticks=[start]+[x[0] for x in frames]+[end]
    print(interval,step,'fps',round(len(frames)/(end-start),1),'gap',round(1000*max(y-x for x,y in zip(ticks,ticks[1:]))),'lag',round(median(lag or [0]),1),'width',median([f[2] for f in frames] or [0]),'cpu ms per frame',round(cpuSec*1000/max(len(frames),1),1),'rss',round(peak/2**20),'delta',round((peak-rss)/2**20),'sharp',round(sharp*1000),'pending',max(pending),'end',q(h,1),flush=True)
    assert q(h,61) and not q(h,62), "failed to settle"
    assert frames and q(h,74), "preview path inactive"
    time.sleep(.55)
 send(h,513,1,xy(X,100))
 for y in (300,400,600,500,200):send(h,512,1,xy(X,y))
 send(h,514,0,xy(X,185))
 wait(lambda:q(h,61) and not q(h,62),'reverse release')
 dest=q(h,12);time.sleep(.3);assert q(h,12)==dest
 send(h,513,1,xy(X,320));send(h,512,1,xy(X,355))
 send(h,c.WM_CANCELMODE)
 wait(lambda:q(h,61) and not q(h,62),'lost capture')
finally:
 g.PostMessage(h,16,0,0);assert p.wait(8)==0;ctypes.windll.winmm.timeEndPeriod(1)
