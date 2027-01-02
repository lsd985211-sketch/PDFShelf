"""Test PDF layout with no cache, synthetic index with cases, or a supplied textbook index."""
import sys,tempfile,hashlib,json
from pathlib import Path
import pymupdf as fitz
lab=tempfile.TemporaryDirectory(prefix='PageGroups-')
fixture=Path(lab.name)/'fixture.pdf'
cached=Path(sys.argv[2]) if len(sys.argv)>2 else None
samples=[
    '第十二章 \n图像信号\n信号来自这里。这里有分化。',
    'Chapter IX\nSignals\nA complete paragraph begins here. Another signal.',
    '第十章 信号传递\n325\n正文中的信号来自此处。',
    '图2-1 信号关系\n信号数据\n另一栏\n值',
    '第二节 | 信号来源\n'+'其他信息'*60+'。',
    '第一节 | 信号甲\n第二节 | 信号乙\n第三节 | 信号丙',
    '第一节 | 信号\n\n正文不能强行合并信号。',
    '长句'+('测试文字'*300)+'罕见项。短句中有普通项。',
    '甲乙丙丁戊己庚辛壬癸。'+'命中范围。'*162+'尾项。',
    '章节完整性。第一页。', '章节完整性。第二页。',
    '第1章\n肌肉分类\n正文说明此处有长达10.25mm的肌纤维。',
    '信号测试。'*2+'（一） 技术示例。序号 3.14 不应拆开。',
    '第十章\n信号学习\n本节第一条。'
]
if cached and str(cached)=='cases': cached=samples
with fitz.open() as d:
    for i in range(len(samples) if cached is samples else (417 if cached else 1)):
        d.new_page(width=600,height=800)
    d.save(fixture)
out=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else None
sys.argv[1:]=[str(fixture)]
from desktop_harness import *
import win32ui,json
from PIL import Image
def val(i,x=0):return q(h,i,x)
def px(x):return val(144,x)
def click(pt):
    send(h,513,1,pt);send(h,514,0,pt);time.sleep(.12)
def coords(z):return z&65535,(z>>16)&65535
def shot(name):
    dc=g.GetDC(h);s=win32ui.CreateDCFromHandle(dc);m=s.CreateCompatibleDC()
    _,_,w,v=g.GetClientRect(h)
    b=win32ui.CreateBitmap();b.CreateCompatibleBitmap(s,w,v);old=m.SelectObject(b)
    try:
        assert ctypes.windll.user32.PrintWindow(h,m.GetSafeHdc(),3)
        im=Image.frombuffer('RGB',(w,v),b.GetBitmapBits(True),'raw','BGRX',0,1)
        card=im.crop((0,barbottom,panelright+10,v))
        if out:card.save(out/(name+'.png'))
        assert dict((color,count) for count,color in card.getcolors(1<<20)).get((255,217,118),0)>250
    finally:m.SelectObject(old);g.DeleteObject(b.GetHandle());m.DeleteDC();g.ReleaseDC(h,dc)
def enter(i,text):
    ctrl=g.GetDlgItem(h,i)
    assert ctrl
    g.SendMessage(ctrl,12,0,text)
    time.sleep(.08)
def find(text,n):
    enter(203,text)
    wait(lambda:not val(24),'scan')
    assert val(5)==n,(text,val(5),n)
def scope(mode):
    click(xy(val(142)-px([254,175,96][mode]),val(33)+px(32)))
    wait(lambda:val(165)==mode and not val(24),'scope')

if not cached:
    from pymupdf import open as open_doc
    with open_doc() as d:
        pg=d.new_page(width=650,height=800)
        for y,text,size in [(80,'一、 信号分化的两个阶段',16),(103,'信号刺激诱导分化过程中多种不同肌细胞群的表达水平发生改变。',14),
                (260,'第一节 | 新的分化研究',18),(318,'开头的说明文字提供了一个简短的示例。',14),
                (370,'单能是此处的另一个关键词。',14)]:
            pg.insert_text((50,y),text,fontname='china-s',fontsize=size)
        d.save(fixture.with_name('layout.pdf'))
    book=fixture.with_name('layout.pdf')
if cached:
    profile=Path(temp.name)/'CellBookViewer'
    profile.mkdir(exist_ok=True)
    digest=hashlib.sha256(fixture.read_bytes()).hexdigest()
    (profile/('find-v3-'+digest+'.json')).write_bytes(json.dumps(samples,ensure_ascii=False).encode() if cached is samples else cached.read_bytes())


p=run('--pdf',book)
h=wait(lambda:window('PDFShelf.Reader'))
try:
    wait(lambda:val(14) and val(9) and val(61),'ready')
    val(25)
    enter(203,'长句 罕见项' if cached is samples else '肌细胞 分化 单能')
    wait(lambda:not val(24),'scan')
    key(g.GetDlgItem(h,203),c.VK_RETURN)
    click(val(68,20))
    scope(2)
    time.sleep(.4)
    barbottom=val(33)
    panelright=val(142)
    def info(i):return tuple(val(field,i) for field in (176,177,178,181,182,183,184))
    print('groups, context, title lines, prefix, isolated, clipped', [info(i) for i in range(min(val(5),14))],flush=True)
    if cached is samples:
        assert val(5)==1
        click(val(188,1))
        assert val(128)>0
        shot('long')
        find('甲 乙 丙 丁 戊 己 庚 辛 壬 癸 命中 尾项',164)
        time.sleep(.15)
        assert val(188,11) and val(188,0)>>16<val(188,11)>>16
        shot('many')
        click(val(188,11))
        assert val(139)==163 and val(140)==160
        key(h,c.VK_HOME)
        key(h,c.VK_UP)
        assert val(139)==159 and val(140)==0
        find('第一节 信号',5)
        time.sleep(.12)
        assert val(177,0)==1 and val(177,1)==2 and val(177,3)==4
        find('第二节 信号',4)
        time.sleep(.12)
        assert val(184,0)==1
        find('信号 325',3)
        assert val(183,0)
        find('信号 关系',2)
        assert val(183,0)
        enter(203,'Signals')
        wait(lambda:val(5)==1)
        assert val(182,0)==10 and val(181,0)
        enter(203,'肌肉分类')
        wait(lambda:val(5)==1 and val(182,0)==3)
        assert val(178,0)
        print('PASS long, wrapping, 160+, breaks, running title, caption, English, Chinese')
    elif cached:
        shot('chapter')
        assert val(5)==38
        assert info(0)[:2]==(1,2) and val(182,0)==4
        assert info(5)[:2]==(6,7) and val(181,5)==1
        assert val(183,12)==1
        click(val(188,2))
        assert val(139)==11
        shot('rare')
        key(h,c.VK_HOME)
        for i in range(1,38):
            key(h,c.VK_DOWN)
            assert val(139)==i
            avail=val(133)-(val(132)>>16)
            a,b=val(185,i),val(186,i)
            assert (a>=0 and b<=avail) or b-a>avail,(i,a,b,avail)
            if i==5:shot('section')
            if i==12:shot('running')
        key(h,c.VK_HOME)
        click(val(188,0))
        assert val(139)==1
        click(xy(px(68),val(180,0)))
        wait(lambda:val(6)==0)
        click(val(68,20))
        assert val(139)==0
        key(h,c.VK_ESCAPE)
        if val(157):key(h,c.VK_ESCAPE)
        val(25)
        enter(203,'分化')
        wait(lambda:not val(24) and val(5)>160)
        click(val(68,20))
        assert val(139)==0
        print('PASS all ranks, heading, section, term links, re-open, single term')
    else:
        shot('layout')
        assert val(181,0)>0
        assert val(178,1) and val(181,1)
        assert val(169,0)>=2
        print('PASS physical heading, context, geometry')
finally:
    if val(2):key(h,27)
    if val(157):key(h,27)
    g.PostMessage(h,16,0,0)
    assert p.wait(8)==0
