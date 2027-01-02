from pathlib import Path
from playwright.sync_api import sync_playwright
import sys
root=Path(__file__).resolve().parents[1]
file=Path(sys.argv[1]) if len(sys.argv)>1 else root/'preview.html'
out=root.parent/'checks';out.mkdir(exist_ok=True)
with sync_playwright() as pw:
    browser=pw.chromium.launch(channel="chrome",headless=True)
    for w,h in [(1220,920),(390,844),(320,640),(768,1024),(844,390)]:
        errors=[]
        t=browser.new_page(viewport={"width":w,"height":h})
        t.set_default_timeout(2300)
        t.on('pageerror',lambda e:errors.append(str(e)))
        t.goto(file.resolve().as_uri(),wait_until="networkidle")
        def click(s):t.get_by_role('button',name=s,exact=True).first.click()
        def shot(s):t.locator('#device').screenshot(path=out/f'{w}-{s}.png',animations="disabled")
        def validate():
            assert not errors,errors
            assert not t.eval_on_selector_all('.bar,.tools,.strip,.foot,.cap,.shelf,.modal,.panelHint','els=>els.filter(el=>el.scrollWidth>el.clientWidth+1).map(el=>el.className)'),"overflow"
        try:
            validate()
            if w==1220:
                click('手机');t.wait_for_timeout(320);assert t.locator('.phone').count()
                click('平板');t.wait_for_timeout(320)
            shot('start')
            click('下一页');t.eval_on_selector('#wrap','e=>e.scrollTop=85')
            orig=t.eval_on_selector('#wrap','e=>e.scrollTop')
            click('搜索');click('查找');validate()
            assert t.locator('aside .item').count()>=1
            if w in [1220,390]:shot('search')
            t.locator('aside .item').first.click()
            assert t.locator('#wrap .found').count()>=2
            click('返回原位')
            assert t.evaluate('pg===1') and abs(t.eval_on_selector('#wrap','e=>e.scrollTop')-orig)<2
            click('上一页');click('选字');validate()
            para=t.locator('#wrap article p').first;para.scroll_into_view_if_needed();b=para.bounding_box()
            def drag(x,y,dx,dy):
                t.mouse.move(x,y);t.mouse.down();t.mouse.move(x+dx,y+dy,steps=8);t.mouse.up()
            drag(b['x']+3,b['y']+9,min(b['width']-5,148),0)
            t.locator('#note').fill('复习甲');click('薄荷');click('保存')
            assert t.evaluate("notes.length===2&&notes[1].q.length>1")
            click('框选');f=t.locator('#wrap figure svg');f.scroll_into_view_if_needed();b=f.bounding_box()
            drag(b['x']+b['width']*.25,b['y']+b['height']*.23,b['width']*.25,b['height']*.5)
            t.locator('#note').fill('插图');click('保存');assert t.locator('#wrap .region').count()==1
            if w in [1220,390]:shot('annot')
            t.locator('#wrap .region').click();click('删除');assert t.locator('#wrap .region').count()==0
            click('更多');click('撤销');assert t.locator('#wrap .region').count()==1
            click('＋书签');click('已收藏')
            click('缩略图');t.locator('aside .item').nth(2).click();assert t.evaluate('pg===2')
            click('搜索');t.locator('#query').fill('10^3');assert not t.locator('#mode').is_visible()
            click('查找');t.locator('aside .item').last.click();assert t.evaluate('pg===4')
            click('从这里读');click('书架');validate()
            if w in [1220,390]:shot('shelf')
            t.locator('#sample').click();assert t.evaluate('pg===4')
            validate();print(w,h,'passed')
        except Exception as e:
            print(w,h,errors,t.evaluate('Array.from(document.querySelectorAll(".bar,.tools,.strip,.foot,.cap,.shelf,.modal,.panelHint")).map(e=>[e.className,e.scrollWidth,e.clientWidth])'))
            shot('failure');raise
        finally:t.close()
    browser.close()
