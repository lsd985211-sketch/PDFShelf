"""Windows private desktop and temporary profile shared by reader tests."""
import os,sys,time,ctypes,subprocess as sp,tempfile,psutil
from pathlib import Path
import win32service as ws, win32con as c, win32gui as g,win32process as wp
from statistics import median
root=Path(__file__).resolve().parents[1]
exe=root/'build/test/PdfShelf.exe'
book=Path(sys.argv[1]).resolve(strict=True)
assert book.suffix.lower()=='.pdf' and exe.exists()
temp=tempfile.TemporaryDirectory(prefix='ShelfTest-')
env=dict(os.environ,LOCALAPPDATA=temp.name)
dname='PDFShelfLab'+str(os.getpid())
desk=ws.CreateDesktop(dname,0,c.GENERIC_ALL,None)

ctypes.windll.user32.SetProcessDPIAware()
from ctypes import wintypes as wt
class Startup(ctypes.Structure):
 _fields_=[("cb",wt.DWORD),("reserved",wt.LPWSTR),("desktop",wt.LPWSTR),("title",wt.LPWSTR),("geometry",wt.DWORD*7),("flags",wt.DWORD),("show",wt.WORD),("reservedSize",wt.WORD),("hw",wt.HANDLE*4)]
class Proc(ctypes.Structure):
 _fields_=[("ph",wt.HANDLE),("th",wt.HANDLE),("pid",wt.DWORD),("tid",wt.DWORD)]
 def wait(self,t):
    assert ctypes.windll.kernel32.WaitForSingleObject(self.ph,1000*t)==0
    ec=wt.DWORD();ctypes.windll.kernel32.GetExitCodeProcess(self.ph,ctypes.byref(ec));return ec.value
def run(*args,show=None):
 si=Startup();si.cb=ctypes.sizeof(si);si.desktop=dname
 if show is not None:si.flags=1;si.show=show  # STARTF_USESHOWWINDOW, as supplied by a shell link
 envblock=ctypes.create_unicode_buffer(chr(0).join(k+"="+v for k,v in sorted(env.items()))+chr(0))
 pi=Proc();cmd=ctypes.create_unicode_buffer(sp.list2cmdline([exe,*args]))
 if not ctypes.windll.kernel32.CreateProcessW(str(exe),cmd,None,None,False,1024,envblock,str(exe.parent),ctypes.byref(si),ctypes.byref(pi)):raise ctypes.WinError()
 ctypes.windll.kernel32.CloseHandle(pi.th)
 return pi
def windows():
 out=[]
 def cb(h,_):
    if g.IsWindowVisible(h):out.append((h,g.GetClassName(h),g.GetWindowText(h),wp.GetWindowThreadProcessId(h)[1]))
    return True
 ctypes.windll.user32.EnumDesktopWindows(int(desk),ctypes.WINFUNCTYPE(ctypes.c_int,ctypes.c_void_p,ctypes.c_void_p)(cb),0)
 return out
def window(name):
 return next((row[0] for row in windows() if row[1]==name),0)
def wait(fn,name='?',timeout=8):
 start=time.monotonic()
 while time.monotonic()-start<timeout:
    x=fn()
    if x:return x
    time.sleep(.035)
 raise RuntimeError((name,windows()))
def send(h,msg,w=0,l=0):
 return g.SendMessageTimeout(h,msg,w,l,c.SMTO_ABORTIFHUNG,3500)[1]
def q(h,i,l=0):return send(h,0x8000+91,i,l)
def key(h,k):send(h,256,k);time.sleep(.075)
def xy(x,y):return (x&65535)|((y&65535)<<16)
def drag(h,x,y,X,Y):
 send(h,513,1,xy(x,y))
 for i in range(1,7):send(h,512,1,xy(x+(X-x)*i//6,y+(Y-y)*i//6))
 send(h,514,0,xy(X,Y));time.sleep(.1)
def press(h,i):g.PostMessage(h,0x8000+91,i,0)
