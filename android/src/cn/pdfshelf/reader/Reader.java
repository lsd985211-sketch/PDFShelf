package cn.pdfshelf.reader;

import android.view.*;
import android.graphics.*;
import android.widget.OverScroller;
import android.os.SystemClock;
import android.util.LruCache;
import com.artifex.mupdf.fitz.Document;
import java.util.*;
import org.json.*;
import static cn.pdfshelf.reader.Library.*;
import static cn.pdfshelf.reader.Engine.*;

final class Reader extends View {
    final PageNumbers numbers;
    final boolean economical;
    PreviewWorker preview;
    boolean canCopy;
    // Raw page crops only. Do not keep native document handles or tinted pixels.
    final LruCache<String,Bitmap> figures=new LruCache<String,Bitmap>(
            (int)Math.min(28L<<20,Runtime.getRuntime().maxMemory()/10)){
        protected int sizeOf(String key,Bitmap b){return b.getAllocationByteCount();}
    };
    final Main host;final Document doc;final int count;
    final LruCache<Integer,Frame> frames=new LruCache<Integer,Frame>((int)Math.min(44L<<20,Math.max(8L<<20,Runtime.getRuntime().maxMemory()/5))){
        protected int sizeOf(Integer key,Frame frame){return frame.image.getAllocationByteCount()+262144;}
    };
    final HashMap<Integer,Float> heights=new HashMap<>();
    final Set<Integer> waiting=new HashSet<>(),failed=new HashSet<>();
    final ScaleGestureDetector pinch;final GestureDetector touch;final OverScroller fling;
    final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG);
    final int gap,slop;
    volatile boolean closed;
    volatile int pg;
    int drawnPage=-1;
    final boolean traceMotion=android.util.Log.isLoggable("ShelfMotion",android.util.Log.DEBUG);
    long landingTime,downTime,firstInput;
    int lastShown;
    float lastFraction;
    void tracePreview(Strip visible){
        if(!traceMotion||!scrubbing||settled||firstInput==0||strip==null)return;
        if(visible.first==lastShown&&visible.fraction==lastFraction)return;
        lastShown=visible.first;lastFraction=visible.fraction;
        long now=SystemClock.uptimeMillis();
        if(now-downTime<800)android.util.Log.d("ShelfMotion","drawFromDown="+(now-downTime)+" fromMove="+(now-firstInput));
    }
    float fraction, zoom=1,pan;
    int previousX,previousY,direction=1,pagesSinceTrim;
    android.animation.ValueAnimator zoomAnimation;
    boolean stopping;
    final RectF destination=new RectF();
    int mode=0,selectPage=-1,endPage=-1;
    float sx,sy,ex,ey;
    boolean dragging=false,scaled;
    Search.Hit hit;
    final ArrayList<JSONObject> notes=new ArrayList<>();
    Reader(Main m,Document d,int pages){
        super(m);host=m;numbers=new PageNumbers(pages);
        economical=m.getSystemService(android.app.ActivityManager.class).isLowRamDevice()||
                   Runtime.getRuntime().maxMemory()<(192L<<20)||!android.os.Process.is64Bit();
        if(economical)figures.resize(Math.min(figures.maxSize(),7<<20));
        if(economical)frames.resize(Math.min(frames.maxSize(),22<<20));
        else if(Runtime.getRuntime().maxMemory()<=(192L<<20))frames.resize(Math.min(frames.maxSize(),32<<20));
        loadNumbers();save=this::saveWhenIdle;doc=d;count=pages;gap=m.dp(8);slop=ViewConfiguration.get(m).getScaledTouchSlop();
        setFocusableInTouchMode(true);

        setContentDescription("PDF 正文，点插图查看，双指缩放，长按拖动选择文字");
        fling=new OverScroller(m);
        pinch=new ScaleGestureDetector(m,new ScaleGestureDetector.SimpleOnScaleGestureListener(){
            float lastX,lastY;
            public boolean onScaleBegin(ScaleGestureDetector s){
                scaled=true;dragging=false;lastX=s.getFocusX();lastY=s.getFocusY();return true;
            }
            public boolean onScale(ScaleGestureDetector s){
                float fx=s.getFocusX(),fy=s.getFocusY();
                transform(zoom*s.getScaleFactor(),lastX,lastY,fx,fy);lastX=fx;lastY=fy;return true;
            }
        });
        pinch.setQuickScaleEnabled(false);
        touch=new GestureDetector(m,new GestureDetector.SimpleOnGestureListener(){
            public boolean onDown(MotionEvent e){return true;}
            public void onLongPress(MotionEvent e){if(pressed&&!scaled&&!closed&&mode==0&&hasWindowFocus())begin(e);}
            public boolean onScroll(MotionEvent e,MotionEvent now,float x,float y){
                if(pressed&&!dragging&&!scaled&&mode==0){pan+=x;move(y);}return true;
            }
            public boolean onFling(MotionEvent a,MotionEvent b,float x,float y){
                if(!pressed||scaled||dragging||mode!=0)return false;
                if(zoom<=1.01f&&Math.abs(x)>1.6f*Math.abs(y)&&Math.abs(x)>600){
                    go(pg+(x<0?1:-1));return true;
                }
                previousX=previousY=0;
                int vx=zoom>1.01f?(int)-x:0;
                fling.fling(0,0,vx,(int)-y,(int)-pan,(int)Math.max(0,width()-getWidth()-pan),-200000,200000);
                postInvalidateOnAnimation();return true;
            }
            public boolean onDoubleTap(MotionEvent e){
                if(mode==0&&!closed&&!scaled){
                    final float fx=e.getX(),fy=e.getY();
                    zoomAnimation=android.animation.ValueAnimator.ofFloat(zoom,zoom>1.05f?1:2.2f);
                    zoomAnimation.setDuration(165);
                    zoomAnimation.setInterpolator(new android.view.animation.DecelerateInterpolator());
                    zoomAnimation.addUpdateListener(a->zoomAt((Float)a.getAnimatedValue(),fx,fy));
                    zoomAnimation.start();
                }
                return true;
            }
            long handled=-1;
            boolean canTap(){
                return !scaled&&!stopping&&!dragging&&!scrubbing&&mode==0&&!closed&&hasWindowFocus();
            }
            public boolean onSingleTapUp(MotionEvent e){
                // A figure opens its own zoom surface. No double-tap timeout here.
                if(canTap()&&tap(e,true))handled=e.getDownTime();
                return true;
            }
            public boolean onSingleTapConfirmed(MotionEvent e){
                if(handled!=e.getDownTime()&&canTap())tap(e,false);
                return true;
            }
        });
    }
    static final class Detail {
        final int page,x,y;final float width;final Bitmap bitmap;
        Detail(int n,float scale,int left,int top,Bitmap b){page=n;width=scale;x=left;y=top;bitmap=b;}
    }
    final ArrayList<Detail> details=new ArrayList<>();
    volatile int revision;
    int requested=-1;
    final Runnable refine=this::refineView;
    void refineView(){
        if(closed||scrubbing&&!settled||pinch.isInProgress()||!fling.isFinished()||getWidth()==0||getHeight()==0)return;
        int token=revision;
        if(requested==token)return;
        final float w=width();
        int pixels=0;boolean waitingForPage=false;
        for(int i=firstVisible();i<Math.min(pg+2,count);i++){
            final int n=i;
            float top=top(n);
            if(top>=getHeight())break;
            Frame f=frames.get(n);if(f==null){waitingForPage=true;continue;}
            if(f.image.getWidth()>=w*.96f)continue;
            int left=(int)pan,y=Math.max(0,(int)-top);
            int dx=Math.min(getWidth()+1,(int)Math.ceil(w)-left);
            int dy=Math.min((int)Math.ceil(h(n))-y,(int)Math.ceil(getHeight()-top)-y);
            if(dx<=0||dy<=0||dx>4096||dy>4096||pixels+dx*dy>(economical?2800000:4100000))continue;
            boolean covered=false;
            for(Detail d:details)if(d.width==w&&d.page==n&&d.x<=left&&d.y<=y&&
                    d.x+d.bitmap.getWidth()>=left+dx&&d.y+d.bitmap.getHeight()>=y+dy)covered=true;
            pixels+=dx*dy;
            if(covered)continue;
            host.worker.execute(()->{
                if(closed||revision!=token)return;
                try{
                    Bitmap bm=Engine.viewport(doc,n,w,left,y,dx,dy);
                    if(revision==token)bm.prepareToDraw();
                    host.ui.post(()->{
                        if(closed||revision!=token){bm.recycle();return;}
                        details.removeIf(old->old.page==n);
                        details.add(new Detail(n,w,left,y,bm));invalidate();
                    });
                }catch(RuntimeException|OutOfMemoryError ignored){}
            });
        }
        if(!waitingForPage)requested=token;
    }
    void detailLater(){
        revision++;removeCallbacks(refine);
        // Keep a matching patch under the finger until its replacement arrives.
        for(int i=details.size()-1;i>=0;i--){
            Detail d=details.get(i);
            if(closed||d.page<pg-1||d.page>pg+1||d.width!=width())details.remove(i);
        }
        if(!closed&&!pinch.isInProgress()&&fling.isFinished())postDelayed(refine,90);
    }
    void releaseMemory(){
        sweep++;
        strip=null;recent.evictAll();visibleStrip=null;Arrays.fill(intermediate.pages,null);
        removeCallbacks(warmStart);if(preview!=null){preview.close();preview=null;}
        figures.evictAll();frames.trimToSize(frames.maxSize()/3);
        revision++;details.clear();removeCallbacks(refine);
    }
    String numberKey(){return host.key+".pageOffsetV3";}
    boolean sampling,scanned,customLabels;
    void loadNumbers(){
        String k=numberKey();
        numbers.manual=host.prefs.contains(k+".manual");
        numbers.offset=host.prefs.getInt(k+(numbers.manual?".manual":""),PageNumbers.UNKNOWN);
        customLabels=host.prefs.getBoolean(k+".labels",false);
        scanned=host.prefs.contains(k);
    }
    void setPrinted(int printed){
        android.content.SharedPreferences.Editor e=host.prefs.edit();
        if(printed>0)e.putInt(numberKey()+".manual",pg+1-printed);
        else e.remove(numberKey()+".manual");
        e.apply();loadNumbers();host.updatePageNumber();
    }
    void startNumbers(){
        if(closed||sampling||scanned)return;
        sampling=true;
        sample(0,new HashMap<>(),new HashMap<>(),false);
    }
    void sample(int step,Map<Integer,Integer> margins,Map<Integer,Integer> labels,boolean nonstandard){
        if(closed)return;
        int limit=Math.min(9,count);
        if(step>=limit){
            int offset=PageNumbers.consensus(margins),fallback=PageNumbers.consensus(labels);
            if(nonstandard&&fallback!=PageNumbers.UNKNOWN&&fallback!=0)offset=fallback;
            else if(offset==PageNumbers.UNKNOWN&&nonstandard)offset=fallback;
            host.prefs.edit().putInt(numberKey(),offset).putBoolean(numberKey()+".labels",nonstandard).apply();
            sampling=false;loadNumbers();host.updatePageNumber();
            if(host.jumpDialog!=null)host.jumpDialog.detected();
            return;
        }
        int index=Math.min(count-1,(int)(((long)(step*2+1)*count)/(limit*2)));
        host.worker.execute(()->{
            if(closed)return;
            boolean different=nonstandard;
            // Front matter can be the only place with non-numeric PDF labels.
            if(step==0&&index!=0)try{
                com.artifex.mupdf.fitz.Page first=doc.loadPage(0);
                try{
                    String label=first.getLabel();
                    different=label!=null&&!label.isEmpty()&&!label.equals("1");
                }finally{first.destroy();}
            }catch(RuntimeException|OutOfMemoryError ignored){}
            try{
                com.artifex.mupdf.fitz.Page page=doc.loadPage(index);
                try{
                    String label=page.getLabel();
                    if(label!=null&&!label.isEmpty()&&!label.equals(""+(index+1)))different=true;
                    labels.put(index+1,PageNumbers.parse(label));
                    margins.put(index+1,Engine.printedNumber(page));
                }finally{page.destroy();}
            }catch(RuntimeException|OutOfMemoryError ignored){}
            boolean custom=different;
            host.ui.post(()->sample(step+1,margins,labels,custom));
        });
    }
    void halt(){
        fling.forceFinished(true);
        if(zoomAnimation!=null&&zoomAnimation.isRunning())zoomAnimation.cancel();
    }
    void stop(){host.stopPaging();interruptGesture();closed=true;releaseMemory();halt();detailLater();fling.forceFinished(true);frames.evictAll();removeCallbacks(save);}
    final Runnable save;
    void saveWhenIdle(){
            if(closed)return;
            host.save();
            if(pagesSinceTrim>=6&&fling.isFinished()&&!pinch.isInProgress()){
                pagesSinceTrim=0;
                host.worker.execute(()->{if(!closed)com.artifex.mupdf.fitz.Context.shrinkStore(economical?40:60);});
            }
        }

    void changed(){
        pan=Math.max(0,Math.min(pan,getWidth()*(zoom-1)));
        detailLater();invalidate();if(host.lastPage!=pg)host.status();
        removeCallbacks(save);postDelayed(save,450);
        removeCallbacks(warmStart);
        if(preview!=null)postDelayed(warmStart,host.heldStop==null?210:460);
    }
    void zoomAt(float z,float x,float y){
        transform(z,x,y,x,y);
    }
    void transform(float z,float x,float y,float newX,float newY){
        float old=zoom;
        int gaps=at(y)-pg;
        zoom=Math.max(1,Math.min(5,z));
        float factor=zoom/old;
        pan=(pan+x)*factor-newX;
        move((y-anchor()-gap*gaps)*(factor-1)+y-newY);
    }
    float width(){return Math.max(1,getWidth()*zoom);}
    float h(int i){return width()*(heights.containsKey(i)?heights.get(i):1.4142f);}
    double pos(){return pg+Math.min(.99999f,fraction);}
    JSONObject state(){return obj("pos",pos(),"zoom",zoom,"pan",pan/width());}
    // Restore before the very first draw, so resuming a book does not queue its cover.
    float pendingPan=-1;
    final long opened=android.os.SystemClock.uptimeMillis();
    boolean firstPaint=true,metadataStarted,outlineReady;
    void initial(JSONObject v){
        if(v==null)return;
        double value=Math.max(0,Math.min(count-.00001,v.optDouble("pos",0)));
        pg=(int)value;fraction=(float)(value-pg);
        zoom=Math.max(1,Math.min(5,(float)v.optDouble("zoom",1)));
        pendingPan=(float)v.optDouble("pan",0);
    }
    void restore(JSONObject v){
        if(v==null)return;
        zoom=Math.max(1,Math.min(5,(float)v.optDouble("zoom",1)));
        float x=(float)v.optDouble("pan",0);
        go(v.optDouble("pos",0));pan=width()*x;changed();
    }
    // Wait on the current paint AND the destination, so a repeat cannot
    // normally turn a readable page into a loading placeholder.
    boolean canRepeat(int step){
        int dest=pg+step;
        if(dest<0||dest>=count)return true;
        if(drawnPage!=pg)return false;
        if(frames.get(dest)!=null||failed.contains(dest))return true;
        request(dest);
        return false;
    }
    void go(double p){
        landingTime=0;strip=null;chapter=null;awaitHit=false;halt();p=Math.max(0,Math.min(count-.00001,p));
        if((int)p!=pg)direction=(int)p>pg?1:-1;
        drawnPage=-1;
        pg=(int)p;fraction=(float)(p-pg);pan=0;
        if(frames.get(pg)==null&&recent.get(pg)!=null){
            Strip cached=new Strip();cached.first=pg;cached.fraction=fraction;
            float bottom=visibleTop();
            for(int i=0;i<3&&pg+i<count;i++){
                Tile tile=recent.get(pg+i);
                Frame full=frames.get(pg+i);
                if(full!=null)tile=new Tile(full.image,Integer.MAX_VALUE,full.ratio);
                if(tile==null)break;
                cached.pages[i]=tile;
                bottom+=width()*tile.ratio*(i==0?1-fraction:1)+gap;
                if(bottom>=visibleBottom()||pg+i+1==count){strip=cached;break;}
            }
        }
        changed();
    }
    void move(float dy){
        strip=null;chapter=null;awaitHit=false;float off=fraction*h(pg)+dy;
        if(Math.abs(dy)>.5f)direction=dy>0?1:-1;
        // Include the inter-page gap in travel, so slow drags never skip pixels.
        while(off>=h(pg)+gap&&pg<count-1){off-=h(pg)+gap;pg++;}
        while(off<0&&pg>0){pg--;off+=h(pg)+gap;}
        fraction=Math.max(0,off/h(pg));
        if(pg==count-1)fraction=Math.min(fraction,Math.max(0,1-Math.max(1,getHeight()-anchor()-host.footer.getHeight())/h(pg)));
        changed();
    }
    public void computeScroll(){
        if(!closed&&fling.computeScrollOffset()){
            int dx=fling.getCurrX()-previousX,dy=fling.getCurrY()-previousY;
            previousX+=dx;previousY+=dy;
            if(dx!=0||dy!=0){pan+=dx;move(dy);}
            if(fling.isFinished())detailLater();else postInvalidateOnAnimation();
        }
    }
    protected void onSizeChanged(int w,int h,int oldW,int oldH){
        detailLater();
        if(pendingPan>=0&&w>0){pan=pendingPan*width();pendingPan=-1;}
        else if(oldW>0)pan*=w/(float)oldW;
        pan=Math.max(0,Math.min(pan,w*(zoom-1)));
    }
    void request(int n){
        if(scrubbing&&!settled||n<0||n>=count||waiting.contains(n)||failed.contains(n)||closed)return;
        int target=Math.max(economical?560:720,Math.min(economical?1440:2200,getWidth()));
        // Leave room for three full-width textbook pages plus the visible patch.
        int budget=Math.min(3300000,Math.max(300000,(frames.maxSize()/(economical?4:3)-300000)/4));
        Frame have=frames.get(n);
        if(have!=null&&(have.renderTarget>=target||have.image.getWidth()+100>=target||have.image.getByteCount()>=budget*3.8||have.image.getHeight()>=4080))return;
        boolean first=firstPaint&&n==pg;
        waiting.add(n);
        host.worker.execute(()->{
            if(closed||scrubbing&&!settled||n<pg-1||n>pg+7){
                host.ui.post(()->{waiting.remove(n);if(!closed&&n>=pg-1&&n<=pg+7)invalidate();});return;
            }
            try{
                Frame f=new Frame(doc,n,target,budget,first);
                if(!closed&&n>=pg&&n<=pg+1)f.image.prepareToDraw();
                host.ui.post(()->{
                    waiting.remove(n);if(closed)return;
                    if(frames.get(n)==null)pagesSinceTrim++;
                    heights.put(n,Math.max(.025f,Math.min(50f,f.ratio)));frames.put(n,f);
                    if(!first&&chapter!=null&&n==pg)focusChapter();
                    if(!first&&hit!=null&&hit.page==n&&awaitHit){focusHit();}
                    if(dragging&&pendingLayer==n)updateEndpoint();
                    if(n>=pg-1&&n<=pg+1&&requested!=revision&&fling.isFinished()&&!pinch.isInProgress()){
                        removeCallbacks(refine);postDelayed(refine,90);
                    }
                    host.status();invalidate();
                });
                // Display pixels before walking characters, links and image blocks.
                if(first&&!closed){
                    com.artifex.mupdf.fitz.Page page=doc.loadPage(n);
                    try{
                        Layer layer=new Layer(page,doc);
                        host.ui.post(()->{
                            if(closed||frames.get(n)!=f)return;
                            f.layer=layer;
                            if(chapter!=null&&pg==n)focusChapter();
                            if(hit!=null&&hit.page==n&&awaitHit)focusHit();
                            if(dragging&&pendingLayer==n)updateEndpoint();
                            invalidate();
                        });
                    }catch(RuntimeException|OutOfMemoryError ignored){}finally{page.destroy();}
                }
            }catch(RuntimeException|OutOfMemoryError e){
                host.ui.post(()->{waiting.remove(n);failed.add(n);if(!closed)invalidate();});
            }
        });
    }
    Engine.Chapter chapter;
    void focusChapter(){
        if(chapter==null||chapter.page!=pg)return;
        Frame frame=frames.get(pg);if(frame==null)return;
        String key=chapter.title.replaceAll("[\\s　]+","");
        chapter=null;
        if(frame.layer==null||key.length()<2)return;
        List<Search.Hit> matches=Search.find(frame.layer.raw,key,0,pg);
        if(matches.isEmpty())return;
        RectF target=frame.layer.boxes.get(matches.get(0).start);
        if(target!=null)go(pg+Math.max(0,target.top-Math.min(.04f,.12f*Math.max(0,visibleBottom()-visibleTop())/h(pg))));
    }
    boolean awaitHit;
    void focusHit(){
        if(hit==null)return;
        Frame f=frames.get(hit.page);
        if(f==null||f.layer==null){awaitHit=true;return;}
        awaitHit=false;
        if(f.layer==null||hit.start>=f.layer.boxes.size())return;
        RectF b=f.layer.boxes.get(hit.start);
        if(b!=null){go(hit.page+Math.max(0,b.top-Math.min(.14f,.20f*Math.max(0,visibleBottom()-visibleTop())/h(hit.page))));pan=b.left*width()-host.dp(24);changed();}
    }
    final ColorMatrixColorFilter tint=new ColorMatrixColorFilter(new float[]{
        .875f,0,0,0,0, 0,.937f,0,0,0, 0,0,.859f,0,0, 0,0,0,1,0});
    final Path pictureMask=new Path();
    void drawPixels(Canvas c,int n,RectF dest,Frame f){
        if(f.image.getWidth()==dest.width()&&Math.abs(f.image.getHeight()-dest.height())<1.01f)
            c.drawBitmap(f.image,Math.round(dest.left),Math.round(dest.top),pen);
        else c.drawBitmap(f.image,null,dest,pen);
        for(Detail patch:details)if(patch.page==n&&patch.width==width())
            c.drawBitmap(patch.bitmap,Math.round(dest.left)+patch.x,Math.round(dest.top)+patch.y,pen);
    }
    protected void onDraw(Canvas c){
        if(strip!=null){
            if(scrubbing&&!settled){drawStrip(c);return;}
            if(frames.get(pg)==null&&!failed.contains(pg)){
                request(pg);drawStrip(c);return;
            }
            if(strip.first==pg){
                float end=top(pg);
                boolean ready=true;
                for(int k=0;k<3&&pg+k<count&&end<visibleBottom();k++){
                    int p=pg+k;
                    if(frames.get(p)==null&&!failed.contains(p)){request(p);ready=false;}
                    end+=h(p)+gap;
                }
                if(!ready){drawStrip(c);return;}
            }
            strip=null;
        }
        int background=host.eye?0xffc8dec7:0xffdedfda;
        // Draw gaps only. Base pages are opaque and fill the entire width.
        pen.setStyle(Paint.Style.FILL);
        int first=firstVisible();
        float top=top(first);
        if(top>0){pen.setColor(background);c.drawRect(0,0,getWidth(),top,pen);}
        for(int n=first;n<count&&n<pg+8&&top<getHeight();n++){
            // Do not accumulate floating point error by subtracting the previous
            // page and adding it back when the top overlay is hidden.
            if(n==pg)top=top(pg);
            float high=h(n);RectF dest=destination;dest.set(-pan,top,width()-pan,top+high);
            request(n);Frame f=frames.get(n);
            pen.setStyle(Paint.Style.FILL);
            if(f==null){
                pen.setColor(host.eye?0xffdfefdb:0xfff9f9f7);c.drawRect(dest,pen);
                pen.setColor(0xff80908b);pen.setTextSize(host.dp(15));c.drawText(failed.contains(n)?"此页无法显示":"正在绘制第 "+(n+1)+" 页",host.dp(22),Math.max(0,top)+host.dp(45),pen);
            }else{
                if(n==pg){
                    drawnPage=n;
                    if(traceMotion&&landingTime!=0){
                        android.util.Log.d("ShelfMotion","pageDrawMs="+(SystemClock.uptimeMillis()-landingTime));
                        landingTime=0;
                    }
                }
                if(firstPaint&&n==pg){
                    firstPaint=false;
                    if(count>1&&!economical&&!closed&&preview==null)preview=new PreviewWorker(host.library.pdf(host.key),host.password);
                    post(()->host.afterPaint(this));removeCallbacks(warmStart);postDelayed(warmStart,100);
                    android.util.Log.i("ShelfPerf","firstPageDrawMs="+(android.os.SystemClock.uptimeMillis()-opened));
                }
                pen.setColor(Color.WHITE);pen.setColorFilter(host.eye?tint:null);
                drawPixels(c,n,dest,f);
                pen.setColorFilter(null);
                // Preserve the native colours of histology images, including the zoom overlay.
                if(host.eye&&f.layer!=null&&!f.layer.pictures.isEmpty()){
                    pictureMask.rewind();
                    for(RectF r:f.layer.pictures){
                        float y=dest.top+r.top*dest.height(),bottom=dest.top+r.bottom*dest.height();
                        if(y>=getHeight()||bottom<=0)continue;
                        pictureMask.addRect(dest.left+r.left*dest.width(),y,dest.left+r.right*dest.width(),bottom,Path.Direction.CW);
                    }
                    if(!pictureMask.isEmpty()){
                        int save=c.save();c.clipPath(pictureMask);drawPixels(c,n,dest,f);c.restoreToCount(save);
                    }
                }
                for(JSONObject note:notes){
                    JSONArray parts=note.optJSONArray("parts");if(parts==null)continue;
                    for(int j=0;j<parts.length();j++){
                        JSONObject p=parts.optJSONObject(j);if(p.optInt("page")==n)
                        paintBoxes(c,dest,p.optJSONArray("boxes"),note.optString("kind"),color(note.optString("color")),note.optBoolean("filled"));
                    }
                }
                List<Search.Hit> matches=host.hitsByPage.get(n);
                if(matches!=null&&f.layer!=null){
                    if(f.matches!=matches){
                        f.matches=matches;f.hilites=new ArrayList<>();
                        for(Search.Hit match:matches){
                            JSONArray boxes=new JSONArray();
                            for(int[] range:match.spans){
                                JSONArray run=f.layer.select(range[0],range[1],false,null);
                                for(int j=0;j<run.length();j++)boxes.put(run.opt(j));
                            }
                            f.hilites.add(boxes);
                        }
                    }
                    for(int j=0;j<matches.size();j++)
                        paintBoxes(c,dest,f.hilites.get(j),"highlight",matches.get(j)==hit?0xffff7800:0xffffdc35,false);
                }else{f.matches=null;f.hilites=null;}
                if(dragging&&n>=Math.min(selectPage,endPage)&&n<=Math.max(selectPage,endPage))paintBoxes(c,dest,selection(n,null),mode==2?"area":"highlight",0xff38a2ff,true);
            }
            top+=high;pen.setColor(background);pen.setStyle(Paint.Style.FILL);
            c.drawRect(0,top,getWidth(),top+gap,pen);top+=gap;
        }
        if(top<getHeight()){pen.setColor(background);c.drawRect(0,top,getWidth(),getHeight(),pen);}
        drawRail(c);
        if(dragging){
            drawPin(c,selectPage,startIndex,true);drawPin(c,endPage,endIndex,false);
        }
        if(!closed&&!pinch.isInProgress()&&waiting.isEmpty()&&getHeight()>0){
            // At most one adjacent page, behind queued visible work. Never churn the LRU at rest.
            if(direction<0&&fraction*h(pg)<getHeight()*.85f)request(pg-1);
            else if(direction>0)request(pg+1);
        }
    }
    // Latest position wins. Never enqueue an input history on either worker.
    boolean assistBusy;
    long lastAdvance;
    int shownMotion=-1;
    double painted,spanFrom;
    long lastPaint,spanStart;
    Strip visibleStrip;
    final Strip intermediate=new Strip();
    volatile boolean scrubbing,settled;
    boolean scrubMoved,previewBusy;
    volatile int sweep;
    volatile int motion;
    final LruCache<Integer,Tile> recent=new LruCache<Integer,Tile>(6<<20){
        protected int sizeOf(Integer key,Tile tile){return tile.image.getAllocationByteCount();}
    };
    // Prepare only a small neighbourhood while the reader is idle. Never
    // scan a whole book. Warm pages are in RAM and are discarded on trim.
    final Runnable warmStart=()->warm(0,pg,revision);
    boolean warming;
    void warm(int step,int center,int token){
        PreviewWorker engine=preview;
        if(closed||warming||scrubbing||pressed||host.heldStop!=null||center!=pg||revision!=token||step>=10||
           engine==null||!engine.ready||!isShown()||!hasWindowFocus())return;
        int page=center+(step%2==0?1:-1)*(1+step/2);
        if(page<0||page>=count||frames.get(page)!=null||recent.get(page)!=null){
            warm(step+1,center,token);return;
        }
        warming=true;
        int size=Math.min(248,Math.max(192,Math.round(getWidth()*.48f)));
        engine.executor.execute(()->{
            long t=SystemClock.uptimeMillis();
            Tile tile=closed||scrubbing||revision!=token?null:engine.render(page,size,120000);
            long cost=SystemClock.uptimeMillis()-t;
            host.ui.post(()->{
                warming=false;
                if(closed)return;
                if(engine!=preview){if(scrubbing&&!settled)loadPreview();return;}
                if(tile==null){if(scrubbing&&!settled)loadPreview();return;}
                if(recent.get(page)==null)recent.put(page,tile);
                if(scrubbing&&!settled)loadPreview();
                if(cost<60)warm(step+1,center,token);
            });
        });
    }
    float grabY,downY,thumbY,initialY;
    volatile Rail rail;
    JSONObject scrubStart;
    int targetPage=-1;
    static final class Tile {
        final Bitmap image;
        final int target;
        final float ratio;
        static Tile render(com.artifex.mupdf.fitz.Page p,int target,int budget){
            com.artifex.mupdf.fitz.Rect b=p.getBounds();
            Bitmap image=Engine.render(p,target,budget);
            image.prepareToDraw();
            return new Tile(image,target,(b.y1-b.y0)/(b.x1-b.x0));
        }
        Tile(Bitmap image,int target,float ratio){this.image=image;this.target=target;this.ratio=ratio;}
    }
    static final class Strip {
        int first;float fraction;
        final Tile[] pages=new Tile[3];
    }
    Strip strip;
    final Runnable settleTask=()->land(false);
    void startSeek(MotionEvent e){
        downTime=e.getEventTime();firstInput=0;lastShown=-1;lastAdvance=downTime;shownMotion=-1;
        if(preview==null&&!economical)preview=new PreviewWorker(host.library.pdf(host.key),host.password);
        if(traceMotion)android.util.Log.d("ShelfMotion","down");
        initialY=thumbY=handleY();downY=e.getY();
        boolean grabbed=Math.abs(downY-initialY)<=host.dp(30);
        grabY=grabbed?downY-initialY:0;
        scrubbing=true;scrubMoved=!grabbed;settled=false;scaled=true;
        scrubStart=state();targetPage=pg;strip=null;
        rail=new Rail(count,width(),heights,gap,visibleBottom()-visibleTop(),pg,fraction,downTime);
        removeCallbacks(save);removeCallbacks(refine);revision++;
        painted=rail.initial;lastPaint=downTime;spanStart=0;
        visibleStrip=cachedStrip(rail,painted,new Strip());
        if(!grabbed)seek(downY,e.getEventTime());
        invalidate();
    }
    // Reposition cached pixels immediately, even while a slower page is decoding.
    // Only the UI thread owns the cache. Complete only one viewport before checking the latest input.
    void loadPreview(){
        if(closed||!scrubbing||settled||rail==null)return;
        Rail active=rail;
        int n=targetPage;
        int target=active.target(width(),economical,SystemClock.uptimeMillis());
        Strip next=new Strip();next.first=n;next.fraction=active.fraction(n);
        float bottom=visibleTop();
        int missing=-1,upgrade=-1,needed=0;
        for(int i=0;i<3&&n+i<count&&bottom<visibleBottom();i++){
            int index=n+i;needed=i+1;
            Frame f=frames.get(index);
            Tile tile=f==null?recent.get(index):new Tile(f.image,Integer.MAX_VALUE,f.ratio);
            if(strip!=null&&index>=strip.first&&index-strip.first<3){
                Tile old=strip.pages[index-strip.first];
                if(old!=null&&(tile==null||old.target>tile.target))tile=old;
            }
            next.pages[i]=tile;
            if(tile==null&&missing<0)missing=i;
            if(tile!=null&&tile.target<target&&upgrade<0)upgrade=i;
            float height=tile==null?(float)active.height(index):width()*tile.ratio;
            bottom+=height*(i==0?1-next.fraction:1)+gap;
        }
        if(missing<0){strip=next;shownMotion=motion;lastAdvance=SystemClock.uptimeMillis();postInvalidateOnAnimation();}
        if(missing<0&&upgrade<0)return;
        PreviewWorker engine=preview;
        boolean dedicated=engine!=null&&engine.ready;
        long now=SystemClock.uptimeMillis();
        boolean assist=dedicated&&!assistBusy&&missing>=0&&(warming||previewBusy&&now-lastAdvance>=42)
                       &&Runtime.getRuntime().availableProcessors()>=4;
        if((previewBusy||warming)&&!assist)return;
        final boolean independent=dedicated&&!assist;
        if(!independent&&assistBusy)return;
        final int seq=sweep,move=motion,total=needed;
        final boolean fill=missing>=0;
        final Tile[] batch=next.pages.clone();
        if(independent)previewBusy=true;else assistBusy=true;
        (independent?engine.executor:host.worker).execute(()->{
            long start=SystemClock.uptimeMillis();
            for(int i=0;i<total&&rail==active&&!closed&&!settled&&sweep==seq;i++){
                if(batch[i]!=null&&(fill||batch[i].target>=target))continue;
                if(assist&&i==0&&motion!=move)break;
                if(independent){
                    batch[i]=engine.render(n+i,target,economical?380000:900000);
                    if(batch[i]==null)break;
                    continue;
                }
                try{
                    com.artifex.mupdf.fitz.Page p=doc.loadPage(n+i);
                    try{
                        batch[i]=Tile.render(p,target,economical?380000:900000);
                    }finally{p.destroy();}
                }catch(RuntimeException|OutOfMemoryError ignored){break;}
            }
            long cost=SystemClock.uptimeMillis()-start;
            host.ui.post(()->{
                if(independent)previewBusy=false;else assistBusy=false;
                if(closed||!scrubbing||settled)return;
                if(rail!=active||seq!=sweep||move<shownMotion){loadPreview();return;}
                active.decoded(SystemClock.uptimeMillis(),cost);
                Strip ready=new Strip();ready.first=n;ready.fraction=next.fraction;
                for(int i=0;i<total;i++){
                    if(batch[i]==null||(!fill&&batch[i].target<target)){
                        if(move!=motion)loadPreview();
                        return;
                    }
                    if(batch[i]!=next.pages[i]){
                        Tile previous=recent.get(n+i);
                        if(previous==null||previous.target<batch[i].target)recent.put(n+i,batch[i]);
                    }
                    ready.pages[i]=batch[i];
                }
                // A slow result from the same sweep can still advance the picture.
                if(n==targetPage&&move==motion){
                    ready.fraction=active.fraction(n);
                    strip=ready;shownMotion=move;lastAdvance=SystemClock.uptimeMillis();postInvalidateOnAnimation();
                }else if((active.edges[n]+ready.fraction*active.height(n)-painted)*active.direction>0&&
                         (strip==null||(n-strip.first)*active.direction>0)&&
                         (targetPage-n)*active.direction>0){
                    strip=ready;shownMotion=move;lastAdvance=SystemClock.uptimeMillis();postInvalidateOnAnimation();
                }
                if(traceMotion)android.util.Log.d("ShelfMotion","previewWidth="+target+" decodeMs="+cost+" independent="+independent);
                loadPreview();
            });
        });
    }
    // Interpolate in document coordinates, never by stretching a screenshot.
    // A missing page terminates the span, so we cannot invent document pixels.
    Strip cachedStrip(Rail active,double at,Strip result){
        int first=active.pageAt(at);
        float frac=(float)((at-active.edges[first])/active.height(first));
        float bottom=visibleTop();
        int k=0;
        for(;k<3&&first+k<count&&bottom<visibleBottom();k++){
            int n=first+k;
            Tile tile=recent.get(n);
            Frame frame=frames.get(n);
            if(frame!=null)tile=new Tile(frame.image,Integer.MAX_VALUE,frame.ratio);
            if(tile==null)return null;
            result.pages[k]=tile;
            bottom+=width()*tile.ratio*(k==0?1-frac:1)+gap;
        }
        if(bottom<visibleBottom()&&first+k<count)return null;
        while(k<3)result.pages[k++]=null;
        result.first=first;result.fraction=frac;
        return result;
    }
    double roomForScroll(double start){
        int page=rail.pageAt(start);
        int step=rail.direction;
        if(step==0)return 0;
        double end=start;
        for(int i=0;i<4&&page>=0&&page<count;i++,page+=step){
            if(frames.get(page)==null&&recent.get(page)==null)break;
            end=rail.edges[step>0?page+1:page];
        }
        return Math.max(0,step>0?end-start-gap-rail.viewport:start-end);
    }
    Strip displayStrip(){
        if(!scrubbing||settled)return strip;
        long now=SystemClock.uptimeMillis();
        double ready=rail.edges[strip.first]+strip.fraction*rail.height(strip.first);
        boolean exact=strip.first==targetPage&&Math.abs(ready-rail.offset)<.02;
        double at=ready;
        double previous=painted;
        if(exact&&spanStart>0){
            double f=Math.min(1,(now-spanStart+8.)/Math.max(1,rail.spanMs));
            at=spanFrom+(rail.offset-spanFrom)*f;
        }else if(!exact){
            // While a complex page is decoding, scroll over actual neighbouring
            // cached pages in the requested direction, stopping at the target.
            double start=(ready-painted)*rail.direction>0?ready:painted;
            if((rail.offset-start)*rail.direction>0)
                at=Rail.advance(start,rail.offset,now-lastPaint,rail.viewport,roomForScroll(start));
        }
        lastPaint=now;
        if(Math.abs(at-ready)>.01){
            Strip data=cachedStrip(rail,at,intermediate);
            if(data!=null){
                painted=at;
                if(Math.abs(at-rail.offset)>.01&&Math.abs(at-previous)>.01)postInvalidateOnAnimation();
                if(visibleStrip==null||visibleStrip==strip)visibleStrip=new Strip();
                visibleStrip.first=data.first;visibleStrip.fraction=data.fraction;
                System.arraycopy(data.pages,0,visibleStrip.pages,0,3);
                return visibleStrip;
            }
            if(!exact&&visibleStrip!=null&&(ready-painted)*rail.direction<=0)return visibleStrip;
        }
        painted=ready;visibleStrip=strip;
        return strip;
    }
    void drawStrip(Canvas c){
        Strip current=displayStrip();
        tracePreview(current);
        c.drawColor(host.eye?0xffc8dec7:0xffdedfda);
        pen.setColor(Color.WHITE);pen.setStyle(Paint.Style.FILL);pen.setColorFilter(host.eye?tint:null);
        float top=anchor();
        for(int i=0;i<current.pages.length;i++){
            Tile tile=current.pages[i];if(tile==null)break;
            Bitmap page=tile.image;float height=width()*tile.ratio;
            if(i==0)top-=current.fraction*height;
            railBox.set(-pan,top,width()-pan,top+height);c.drawBitmap(page,null,railBox,pen);
            top+=height+gap;
        }
        pen.setColorFilter(null);drawRail(c);
    }
    int railStart(){return visibleTop()+host.dp(32);}
    int railEnd(){return visibleBottom()-host.dp(32);}
    boolean railVisible(){return host.bars&&count>1&&mode==0&&!dragging&&railEnd()>railStart()+host.dp(16);}
    float handleY(){
        return scrubbing?thumbY:railStart()+(railEnd()-railStart())*Math.min(1,(float)pos()/(count-1));
    }
    final RectF railBox=new RectF();
    void drawRail(Canvas c){
        if(!railVisible())return;
        float x=getWidth()-host.dp(10),y=handleY(),half=host.dp(24);
        int w=host.dp(scrubbing?10:7);
        pen.setStyle(Paint.Style.FILL);pen.setColor(scrubbing?0x66487870:0x2677807b);
        c.drawRect(x-1,railStart(),x+1,railEnd(),pen);
        pen.setColor(scrubbing?Main.TEAL:0xca256e65);
        railBox.set(x-w,y-half,x+w,y+half);c.drawRoundRect(railBox,w,w,pen);
        pen.setColor(Color.WHITE);pen.setStrokeWidth(host.dp(1));
        for(int j=-1;j<=1;j++)c.drawLine(x-w*.55f,y+j*host.dp(4),x+w*.55f,y+j*host.dp(4),pen);
        if(!scrubbing||targetPage<0)return;
        int pdf=targetPage+1,print=numbers.printed(pdf);
        String label="PDF "+pdf+" / "+count+(print>0&&print!=pdf?"  ·  书上 "+print:"");
        pen.setTextSize(host.dp(14));float size=pen.measureText(label);
        int pad=host.dp(10),halfHeight=host.dp(19);
        float right=x-host.dp(42),mid=Math.min(visibleBottom()-halfHeight,Math.max(visibleTop()+halfHeight,y-host.dp(40)));
        railBox.set(right-size-2*pad,mid-halfHeight,right,mid+halfHeight);
        pen.setColor(0xef143836);c.drawRoundRect(railBox,pad,pad,pen);
        pen.setColor(Color.WHITE);c.drawText(label,right-size-pad,mid+host.dp(5),pen);
    }
    void seek(float y,long eventTime){
        float next=Math.max(railStart(),Math.min(railEnd(),y-grabY));
        if(next==thumbY)return;
        if(firstInput==0)firstInput=eventTime;
        thumbY=next;
        // Piecewise mapping retains the initial subpixel offset on a reversal.
        double base=rail.initial/Math.max(1,rail.limit);
        double f=next==initialY?base:next<initialY?
            base*(next-railStart())/Math.max(.0001,initialY-railStart()):
            base+(1-base)*(next-initialY)/Math.max(.0001,railEnd()-initialY);
        int oldDirection=rail.direction;
        rail.move(f,eventTime);
        if(settled||rail.direction!=oldDirection){
            sweep++;
            if(settled){
                painted=rail.edges[pg]+fraction*rail.height(pg);
                visibleStrip=cachedStrip(rail,painted,new Strip());
                lastPaint=eventTime;
            }
            strip=visibleStrip;
        }
        spanStart=rail.spanMs>0&&Math.abs(rail.offset-painted)<=rail.viewport*1.6?eventTime:0;
        spanFrom=painted;
        if(settled){revision++;removeCallbacks(refine);}
        motion++;
        targetPage=rail.page();settled=false;
        removeCallbacks(settleTask);postDelayed(settleTask,rail.pauseMs());
        loadPreview();postInvalidateOnAnimation();
    }
    void land(boolean release){
        if(!scrubbing||closed)return;
        if(traceMotion&&!settled)landingTime=rail.time;
        if(!settled&&strip!=null&&strip.first!=targetPage&&visibleStrip!=null)strip=visibleStrip;
        if(strip!=null&&strip.first==targetPage)strip.fraction=rail.fraction(targetPage);
        settled=true;sweep++;chapter=null;awaitHit=false;
        pg=targetPage;fraction=rail.fraction(pg);
        if(rail.direction!=0)direction=rail.direction;
        if(release&&host.origin==null&&Math.abs(rail.offset-rail.initial)>(visibleBottom()-visibleTop())*.85){
            host.back.push(scrubStart);if(host.back.size()>80)host.back.removeLast();host.forward.clear();
        }
        changed();
        if(!release)removeCallbacks(save);
    }
    void stopSeek(boolean cancel){
        if(!scrubbing)return;
        removeCallbacks(settleTask);
        scrubbing=false;targetPage=-1;rail=null;visibleStrip=null;Arrays.fill(intermediate.pages,null);if(economical)recent.evictAll();
        if(cancel&&scrubMoved&&!closed)restore(scrubStart);
        if(cancel||!scrubMoved)strip=null;
        if(!scrubMoved&&!closed)changed();
        scrubStart=null;invalidate();
    }
    void paintBoxes(Canvas c,RectF d,JSONArray boxes,String kind,int rgb,boolean fill){
        if(boxes==null)return;
        for(int i=0;i<boxes.length();i++){
            RectF b=box(boxes.optJSONArray(i));
            RectF r=new RectF(d.left+b.left*d.width(),d.top+b.top*d.height(),d.left+b.right*d.width(),d.top+b.bottom*d.height());
            pen.setColor(rgb);pen.setStyle(Paint.Style.FILL);pen.setStrokeWidth(host.dp(2));
            if(kind.equals("line"))c.drawLine(r.left,r.bottom,r.right,r.bottom,pen);
            else {
                if(kind.equals("area")){pen.setStyle(Paint.Style.STROKE);c.drawRect(r,pen);if(!fill)continue;}
                pen.setStyle(Paint.Style.FILL);pen.setAlpha(105);c.drawRect(r,pen);
            }
        }
    }
    // The saved position is always measured at the same reading line. Hiding
    // controls reveals neighbouring content without changing a page transform.
    int anchor(){return host.header.getHeight();}
    int visibleTop(){return host.bars?anchor():0;}
    int visibleBottom(){return getHeight()-(host.bars?host.footer.getHeight():0);}
    int firstVisible(){return !host.bars&&pg>0&&top(pg)>gap?pg-1:pg;}
    float top(int n){
        float y=anchor()-fraction*h(pg);
        for(int k=pg;k<n;k++)y+=h(k)+gap;
        for(int k=pg-1;k>=n;k--)y-=h(k)+gap;
        return y;
    }
    int at(float y){
        int n=firstVisible();float t=top(n);
        while(n<count-1&&t+h(n)+gap*.5f<y){t+=h(n)+gap;n++;}
        return n;
    }
    boolean tap(MotionEvent event,boolean figureOnly){
        float x=event.getX(),y=event.getY();
        int n=at(y);float rx=(pan+x)/width(),ry=(y-top(n))/h(n);
        Frame f=frames.get(n);
        int index=f==null||f.layer==null?-1:Figure.hit(f.layer.figures,rx,ry);
        if(figureOnly&&index<0)return false;
        ArrayList<JSONObject> hits=new ArrayList<>();
        for(JSONObject note:notes){
            JSONArray parts=note.optJSONArray("parts");if(parts==null)continue;
            for(int j=0;j<parts.length();j++){
                JSONObject p=parts.optJSONObject(j);if(p.optInt("page")!=n)continue;
                JSONArray boxes=p.optJSONArray("boxes");
                for(int k=0;k<boxes.length();k++){
                    RectF r=box(boxes.optJSONArray(k));r.inset(-host.dp(5)/width(),-host.dp(6)/h(n));
                    if(r.contains(rx,ry)){hits.add(note);break;}
                }
            }
        }
        if(!hits.isEmpty()){
            if(!figureOnly)host.openNotes(hits);
            return !figureOnly;
        }
        if(f==null&&waiting.contains(n))return false;
        if(f!=null&&f.layer!=null)for(RectF r:f.layer.links.keySet())if(r.contains(rx,ry)){
            if(!figureOnly)host.jump(f.layer.links.get(r));
            return !figureOnly;
        }
        if(index>=0){
            host.viewPicture(n,f.layer.figures,index,null,null,event.getEventTime());return true;
        }
        if(zoom<=1.01f&&x<getWidth()*.16f&&pg>0)go(pg-1);
        else if(zoom<=1.01f&&x>getWidth()*.84f&&pg<count-1)go(pg+1);
        else host.toggleBars();
        return true;
    }
    boolean pressed,edgePosted,limitShown;
    float fingerX,fingerY;
    int startIndex,endIndex,pendingLayer=-1;
    long edgeTime;
    final Selection.Edge vertical=new Selection.Edge(),horizontal=new Selection.Edge();
    final Runnable edgeStep=this::scrollSelection;
    // Hold only text geometry. A long drag must survive eviction of the start bitmap.
    final HashMap<Integer,Layer> layers=new HashMap<>();
    static final class Preview {
        int from,to;boolean crossing;JSONArray boxes;
    }
    final HashMap<Integer,Preview> previews=new HashMap<>();

    JSONObject pendingSelection;
    PointF pin(int page,int index,boolean start){
        if(page<firstVisible()||page>=pg+8)return null;
        if(mode==2)return new PointF((start?sx:ex)*width()-pan,top(page)+(start?sy:ey)*h(page));
        Layer layer=layers.get(page);
        if(layer==null||index<0)return null;
        RectF r=layer.boxes.get(index);
        if(r==null)return null;
        boolean left=start==(selectPage<endPage||(selectPage==endPage&&startIndex<=endIndex));
        float x=(left?r.left:r.right)*width()-pan,y=top(page)+(left?r.top:r.bottom)*h(page);
        return new PointF(x,y+(left?-1:1)*host.dp(3));
    }
    void drawPin(Canvas c,int page,int index,boolean start){
        PointF p=pin(page,index,start);
        if(p==null)return;
        pen.setStyle(Paint.Style.FILL);pen.setColor(0xff1479bb);
        c.drawCircle(p.x,p.y,host.dp(pendingSelection==null?4:7),pen);
    }
    double distance(PointF p,MotionEvent e){
        return p==null?Double.MAX_VALUE:Math.hypot(p.x-e.getX(),p.y-e.getY());
    }
    void adjustSelection(MotionEvent e){
        double a=distance(pin(selectPage,startIndex,true),e),b=distance(pin(endPage,endIndex,false),e);
        if(Math.min(a,b)>host.dp(24)){interruptGesture();host.status();return;}
        if(a<b){
            int page=selectPage;selectPage=endPage;endPage=page;
            int index=startIndex;startIndex=endIndex;endIndex=index;
            float x=sx,y=sy;sx=ex;sy=ey;ex=x;ey=y;
        }
        pendingSelection=null;limitShown=false;
        vertical.reset(e.getY());horizontal.reset(e.getX());
        getParent().requestDisallowInterceptTouchEvent(true);
        host.status();invalidate();
    }
    void begin(MotionEvent e){
        fingerX=e.getX();fingerY=e.getY();
        selectPage=at(fingerY);Frame f=frames.get(selectPage);
        if(f==null||fingerY<top(selectPage)||fingerY>top(selectPage)+h(selectPage))return;
        sx=ex=clamp((pan+fingerX)/width());sy=ey=clamp((fingerY-top(selectPage))/h(selectPage));
        if(mode!=2){
            if(f.layer==null||(startIndex=f.layer.nearest(sx,sy))<0){
                host.toast("本页没有可选文字，请用框选");return;
            }
            endIndex=startIndex;layers.put(selectPage,f.layer);
        }
        endPage=selectPage;dragging=true;limitShown=false;
        vertical.reset(fingerY);horizontal.reset(fingerX);
        getParent().requestDisallowInterceptTouchEvent(true);
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);invalidate();
    }
    void track(MotionEvent e){
        fingerX=e.getX();fingerY=e.getY();
        updateEndpoint();
        if(limitShown){stopEdge();return;}
        long now=SystemClock.uptimeMillis();
        float density=getResources().getDisplayMetrics().density;
        vertical.track(fingerY,visibleTop(),visibleBottom(),density,slop,now);
        horizontal.track(fingerX,0,getWidth(),density,slop,now);
        if(vertical.velocity==0&&(zoom<=1||horizontal.velocity==0)){stopEdge();return;}
        if(!edgePosted){edgeTime=now;edgePosted=true;postOnAnimation(edgeStep);}
    }
    void stopEdge(){removeCallbacks(edgeStep);edgePosted=false;}
    void scrollSelection(){
        edgePosted=false;
        if(!dragging||!pressed||scaled||closed||!hasWindowFocus())return;
        long now=SystemClock.uptimeMillis(),dt=now-edgeTime;edgeTime=now;
        float dy=vertical.delta(now,dt),dx=zoom>1?horizontal.delta(now,dt):0;
        boolean verticalReady=vertical.velocity==0||dy!=0;
        if(pendingLayer>=0){
            if(failed.contains(pendingLayer))return;
            updateEndpoint();
            if(limitShown)return;
        }
        if(pendingLayer<0&&(dx!=0||dy!=0)){
            int before=pg;float oldPan=pan,oldFraction=fraction;
            if(mode==2)dy=Selection.areaDelta(dy,top(selectPage),h(selectPage),visibleTop(),visibleBottom());
            pan+=dx;move(dy);updateEndpoint();
            if(pg==before&&pan==oldPan&&fraction==oldFraction&&
               verticalReady&&(zoom<=1||horizontal.velocity==0||dx!=0))return;
        }
        if(dragging&&!limitShown){edgePosted=true;postOnAnimation(edgeStep);}
    }
    void updateEndpoint(){
        float x=Math.max(0,Math.min(getWidth(),fingerX));
        float y=Math.max(visibleTop(),Math.min(visibleBottom()-1,fingerY));
        int n=mode==2?selectPage:at(y);
        float rx=clamp((pan+x)/width()),ry=clamp((y-top(n))/h(n));
        pendingLayer=-1;
        if(mode!=2){
            if(Math.abs(n-selectPage)>=16){
                if(!limitShown)host.toast("一次最多选 16 页，请松手后分段摘录");
                limitShown=true;return;
            }
            // Do not skip a still-loading intermediate page or lose an existing selection.
            for(int i=Math.min(endPage,n);i<=Math.max(endPage,n);i++){
                if(layers.containsKey(i))continue;
                Frame f=frames.get(i);
                if(f==null){pendingLayer=i;request(i);return;}
                if(f.layer==null||f.layer.raw.trim().isEmpty()){
                    if(!limitShown)host.toast("遇到无文字页，请分段摘录");
                    limitShown=true;return;
                }
                layers.put(i,f.layer);
            }
            limitShown=false;
            int index=layers.get(n).nearest(rx,ry);
            if(index<0)return;
            endIndex=index;
        }
        endPage=n;ex=rx;ey=ry;invalidate();
    }
    JSONArray selection(int page,StringBuilder quote){
        if(mode==2)return new JSONArray().put(pack(new RectF(Math.min(sx,ex),Math.min(sy,ey),Math.max(sx,ex),Math.max(sy,ey))));
        Layer layer=layers.get(page);if(layer==null)return new JSONArray();
        int[] range=Selection.slice(page,layer.raw.length(),selectPage,startIndex,endPage,endIndex);
        if(range==null)return new JSONArray();
        boolean crossing=selectPage!=endPage;
        Preview preview=previews.get(page);
        if(quote==null&&preview!=null&&preview.from==range[0]&&preview.to==range[1]&&preview.crossing==crossing)return preview.boxes;
        float low=-1,high=2;
        if(crossing){
            low=0;high=1;
            if(page==Math.min(selectPage,endPage))low=layer.boxes.get(range[0]).centerY();
            if(page==Math.max(selectPage,endPage))high=layer.boxes.get(range[1]-1).centerY();
        }
        BitSet skip=Selection.excluded(layer.captions,range[0],range[1],
            page==Math.min(selectPage,endPage),page==Math.max(selectPage,endPage));
        JSONArray boxes=layer.select(range[0],range[1],host.skipTables,quote,low,high,skip);
        if(quote==null){
            Preview p=new Preview();p.from=range[0];p.to=range[1];p.crossing=crossing;p.boxes=boxes;previews.put(page,p);
        }
        return boxes;
    }
    void clearSelection(){
        stopEdge();dragging=false;pendingSelection=null;pendingLayer=-1;layers.clear();previews.clear();
        if(getParent()!=null)getParent().requestDisallowInterceptTouchEvent(false);
        invalidate();
    }
    void interruptGesture(){
        halt();pressed=false;scaled=true;mode=0;stopSeek(true);clearSelection();
    }
    public void onWindowFocusChanged(boolean focus){
        super.onWindowFocusChanged(focus);
        if(!focus&&(pressed||dragging)){interruptGesture();host.status();}
    }
    void finishSelection(){
        stopEdge();StringBuilder quote=new StringBuilder();JSONArray parts=new JSONArray();
        boolean area=mode==2;
        try{
            if(pendingLayer>=0)host.toast("页面尚未就绪，已保留选中的部分");
            if(area&&(Math.abs(ex-sx)<.006f||Math.abs(ey-sy)<.006f))return;
            for(int page=Math.min(selectPage,endPage);page<=Math.max(selectPage,endPage);page++){
                StringBuilder text=new StringBuilder();JSONArray boxes=selection(page,text);
                if(boxes.length()==0)continue;
                if(quote.length()>0)quote.append('\n');
                quote.append(text.toString().trim());
                parts.put(obj("page",page,"boxes",boxes));
            }
            if(parts.length()==0||(!area&&quote.toString().trim().isEmpty()))return;
            pendingLayer=-1;
            if(!area)mode=1;
            pendingSelection=obj("id",uid(),"kind",area?"area":"highlight","quote",quote.toString().trim(),"color","gold","parts",parts);
            getParent().requestDisallowInterceptTouchEvent(false);
            host.offerSelection(pendingSelection,area);
        }finally{
            if(pendingSelection==null){clearSelection();mode=0;}
            host.status();invalidate();
        }
    }
    public boolean onTouchEvent(MotionEvent e){
        if(closed)return false;
        int action=e.getActionMasked();
        if(action==MotionEvent.ACTION_DOWN){
            host.stopPaging();pressed=true;stopping=!fling.isFinished()&&fling.getCurrVelocity()>host.dp(70);
            scaled=false;halt();
            if(mode==0&&railVisible()&&(e.getX()>=getWidth()-host.dp(17)||
                    e.getX()>=getWidth()-host.dp(34)&&Math.abs(e.getY()-handleY())<=host.dp(30))){
                startSeek(e);return true;
            }
            if(pendingSelection!=null){adjustSelection(e);return true;}
            if(mode!=0)begin(e);
        }
        if(scrubbing){
            if(action==MotionEvent.ACTION_CANCEL||action==MotionEvent.ACTION_POINTER_DOWN||!railVisible()){
                interruptGesture();return true;
            }
            // Touch slop for a whole page pan is too large on a 300-page rail.
            if(Math.abs(e.getY()-downY)>Math.min(slop,host.dp(2)))scrubMoved=true;
            if(scrubMoved)seek(e.getY(),e.getEventTime());
            if(action==MotionEvent.ACTION_UP){
                pressed=false;
                if(scrubMoved)land(true);
                stopSeek(false);
                if(!scrubMoved)host.pageJump();
            }
            return true;
        }
        if(!pressed&&action!=MotionEvent.ACTION_DOWN)return true;
        if(action==MotionEvent.ACTION_POINTER_DOWN){
            halt();scaled=true;clearSelection();mode=0;host.status();
        }
        pinch.onTouchEvent(e);
        if(mode==0)touch.onTouchEvent(e);
        if(action==MotionEvent.ACTION_CANCEL){interruptGesture();host.status();return true;}
        if(dragging&&action==MotionEvent.ACTION_MOVE)track(e);
        if(action==MotionEvent.ACTION_UP){
            pressed=false;
            if(scaled||stopping)detailLater();
            if(dragging){fingerX=e.getX();fingerY=e.getY();updateEndpoint();finishSelection();}
        }
        return true;
    }
}
