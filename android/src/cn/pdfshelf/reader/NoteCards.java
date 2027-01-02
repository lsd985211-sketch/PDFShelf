package cn.pdfshelf.reader;

import android.graphics.Bitmap;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.view.*;
import android.widget.*;
import org.json.*;
import java.io.File;
import java.util.*;
import static cn.pdfshelf.reader.ReadingRules.*;
import static cn.pdfshelf.reader.Main.*;

// One overlay per reader, independent of the editing dialog. It never takes
// window focus or changes the layout/scroll position of the document.
final class NoteCards {
    final Reader r;
    final Main h;
    final Set<String> seen=new HashSet<>();
    final Map<Integer,List<Part>> pages=new HashMap<>();
    FrameLayout stage;
    LinearLayout card;
    boolean automatic;
    String current;
    final Runnable scan=this::scan;
    final Runnable expire=()->{if(automatic){close();scan();}};

    NoteCards(Reader reader){r=reader;h=r.host;}
    static class Part {
        JSONObject item;
        JSONArray boxes;
        boolean memo,area;
        Part(JSONObject note,JSONArray rects){
            item=note;boxes=rects;
            JSONArray photos=note.optJSONArray("photos");
            memo=!note.optString("note").trim().isEmpty()||photos!=null&&photos.length()>0;
            area="area".equals(note.optString("kind"));
        }
    }
    void rebuild(){
        close();pages.clear();
        for(JSONObject note:r.notes){
            JSONArray parts=note.optJSONArray("parts");
            if(parts==null)continue;
            for(int i=0;i<parts.length();i++){
                JSONObject p=parts.optJSONObject(i);
                pages.computeIfAbsent(p.optInt("page"),k->new ArrayList<>()).add(new Part(note,p.optJSONArray("boxes")));
            }
        }
        schedule(NOTE_OPEN_MS);
    }
    boolean enabled(){return h.prefs.getBoolean("autoPopup",true);}
    void toggle(){
        boolean active=!enabled();
        h.prefs.edit().putBoolean("autoPopup",active).apply();close();
        if(active){seen.clear();schedule(NOTE_NEXT_MS);}
        h.toast(active?"已开启首次读到时弹出批注":"已关闭自动弹出，仍可点按查看");
    }
    void close(){
        h.ui.removeCallbacks(scan);h.ui.removeCallbacks(expire);
        if(card!=null)stage.removeView(card);
        card=null;current=null;automatic=false;
    }
    void schedule(int delay){
        if(pages.isEmpty())return;
        h.ui.removeCallbacks(scan);
        if(!r.closed&&card==null&&enabled())h.ui.postDelayed(scan,delay);
    }
    void moved(){
        if(card!=null)close();
        schedule(NOTE_OPEN_MS);
    }
    void dismiss(){close();schedule(NOTE_NEXT_MS);}
    boolean visible(RectF b,int page){
        float y=r.top(page)-r.visibleTop(),height=r.h(page);
        return visibleNote(b.left*r.width()-r.pan,y+b.top*height,b.right*r.width()-r.pan,y+b.bottom*height,
            r.getWidth(),r.visibleBottom()-r.visibleTop());
    }
    void scan(){
        if(card!=null||stage==null||h.reader!=r||r.closed||!enabled()||!r.isShown()||
           !r.hasWindowFocus()||!h.resumed||r.mode!=0||r.dragging||r.scrubbing||
           h.origin!=null||h.picture!=null||h.jumpDialog!=null||h.busy)return;
        if(r.firstPaint)return;
        if(r.pressed||!r.fling.isFinished()||r.pinch.isInProgress()||h.heldStop!=null){
            schedule(NOTE_SETTLE_MS);return;
        }
        for(int n=r.firstVisible();n<r.count&&r.top(n)<r.visibleBottom();n++){
            List<Part> list=pages.get(n);
            if(list==null||r.frames.get(n)==null)continue;
            // Oldest first, in page order. One card at a time on a narrow display.
            for(int i=list.size()-1;i>=0;i--){
                Part p=list.get(i);
                if(!p.memo||seen.contains(p.item.optString("id")))continue;
                for(int j=0;j<p.boxes.length();j++)if(visible(Engine.box(p.boxes.optJSONArray(j)),n)){
                    show(Collections.singletonList(p.item),0,true);return;
                }
            }
        }
    }
    static class Hit {
        Part part;float size;boolean near;
        Hit(Part p,float area,boolean edge){part=p;size=area;near=edge;}
    }
    boolean tap(int page,float x,float y){
        List<Part> list=pages.get(page);
        if(list==null)return false;
        ArrayList<Hit> hits=new ArrayList<>();
        for(int i=list.size()-1;i>=0;i--){
            Part p=list.get(i);
            float exact=2,near=2;
            for(int j=0;j<p.boxes.length();j++){
                RectF b=Engine.box(p.boxes.optJSONArray(j));
                float size=b.width()*b.height();
                if(b.contains(x,y))exact=Math.min(exact,size);
                else{
                    b.inset(-h.dp(5)/r.width(),-h.dp(6)/r.h(page));
                    if(b.contains(x,y))near=Math.min(near,size);
                }
            }
            if(exact<=1||near<=1)hits.add(new Hit(p,exact<=1?exact:near,exact>1));
        }
        if(hits.isEmpty())return false;
        // Exact hits precede touch padding. Windows breaks ties by type,
        // fragment area, presence of a memo, then reverse paint order.
        hits.sort(Comparator.comparing((Hit a)->a.near).thenComparing(a->a.part.area)
            .thenComparingDouble(a->a.size).thenComparing(a->!a.part.memo));
        ArrayList<JSONObject> items=new ArrayList<>();
        for(Hit a:hits)if(!items.contains(a.part.item))items.add(a.part.item);
        show(items,0,false);return true;
    }
    void show(List<JSONObject> items,int index,boolean auto){
        if(r.closed||h.reader!=r||stage==null||!r.isAttachedToWindow())return;
        int gap=h.dp(8),start=r.visibleTop()+gap,end=r.visibleBottom()-gap;
        int width=Math.min(r.getWidth()-2*gap,h.dp(auto?330:412));
        if(width<=0||end<=start)return;
        close();
        JSONObject item=items.get(index);
        automatic=auto;current=item.optString("id");seen.add(current);
        JSONArray photos=item.optJSONArray("photos");
        boolean pictures=photos!=null&&photos.length()>0;
        boolean area="area".equals(item.optString("kind"));
        LinearLayout box=new LinearLayout(h){
            @Override public boolean dispatchTouchEvent(MotionEvent e){
                if(e.getActionMasked()==MotionEvent.ACTION_DOWN)pin();
                return super.dispatchTouchEvent(e);
            }
        };
        box.setOrientation(LinearLayout.VERTICAL);card=box;
        GradientDrawable bg=h.bg(h.surface(),14);bg.setStroke(h.dp(1),h.eye?0xff95bc9b:0xffb1cac2);
        box.setBackground(bg);box.setElevation(h.dp(6));h.pad(box,9,4);box.setClickable(true);
        LinearLayout header=h.row();box.addView(header,MATCH,WRAP);
        String label=(item.optBoolean("star")?"★ ":"")+(area?"区域批注":"批注");
        TextView title=h.bold(label,14,TEAL);h.pad(title,5,0);title.setSingleLine();h.flex(header,title);
        if(items.size()>1){
            TextView cycle=h.btn((index+1)+"/"+items.size()+" ›",v->show(items,(index+1)%items.size(),false));
            cycle.setContentDescription("查看下一条重叠批注");header.addView(cycle);
        }
        if(area)header.addView(h.btn("看图",v->h.showArea(item)));
        header.addView(h.btn("编辑",v->{close();h.edit(item);}));
        TextView close=h.btn("关闭",v->dismiss());header.addView(close);
        ScrollView scroll=new ScrollView(h);
        LinearLayout contents=h.col();h.pad(contents,6,5);
        String note=item.optString("note").trim();
        if(note.isEmpty()&&!pictures)note=item.optString("quote").trim();
        if(note.isEmpty()&&!pictures)note=area?"区域标记":"已标记原文";
        if(!note.isEmpty()){
            TextView body=h.text(note,16,INK);body.setTextIsSelectable(true);
            contents.addView(body,MATCH,WRAP);
        }
        if(pictures){
            HorizontalScrollView strip=new HorizontalScrollView(h);LinearLayout row=h.row();
            strip.addView(row);contents.addView(strip,MATCH,WRAP);
            for(int i=0;i<photos.length();i++){
                String name=photos.optString(i);if(!name.matches("[0-9a-f]{64}"))continue;
                File file=h.library.photo(name);
                ImageView image=new ImageView(h);image.setContentDescription("查看配图 "+(i+1));
                image.setScaleType(ImageView.ScaleType.FIT_CENTER);h.pad(image,3,3);
                row.addView(image,photos.length()==1?width-h.dp(30):h.dp(135),h.dp(112));
                image.setOnClickListener(v->h.viewPicture(-1,null,0,file,null));
                h.coverLoader.execute(()->{
                    try{
                        Bitmap b=Engine.decode(file,512);
                        h.ui.post(()->{if(card==box)image.setImageBitmap(b);});
                    }catch(RuntimeException|OutOfMemoryError ignored){}
                });
            }
        }
        scroll.addView(contents,MATCH,WRAP);
        box.addView(scroll,new LinearLayout.LayoutParams(MATCH,WRAP,1));
        // Touching any part, including a scrollable image strip, pins the
        // automatic card until it is dismissed or the document moves.
        float top=end,bottom=start;
        for(int n=r.firstVisible();n<r.count&&r.top(n)<end;n++){
            List<Part> list=pages.get(n);if(list==null)continue;
            for(Part p:list)if(current.equals(p.item.optString("id"))){
                for(int i=0;i<p.boxes.length();i++){
                    RectF b=Engine.box(p.boxes.optJSONArray(i));
                    if(!visible(b,n))continue;
                    top=Math.min(top,r.top(n)+b.top*r.h(n));
                    bottom=Math.max(bottom,r.top(n)+b.bottom*r.h(n));
                }
            }
        }
        int above=(int)top-start-gap,below=end-(int)bottom-gap,room=Math.max(above,below);
        int limit=Math.min(end-start,auto?h.dp(280):Math.max(h.dp(140),(end-start)*3/4));
        if(room>=h.dp(145))limit=Math.min(limit,room);
        box.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(limit,View.MeasureSpec.AT_MOST));
        int height=box.getMeasuredHeight();
        FrameLayout.LayoutParams lp=new FrameLayout.LayoutParams(width,height,Gravity.TOP|Gravity.LEFT);
        lp.leftMargin=r.getLeft()+(r.getWidth()-width)/2;
        lp.topMargin=Math.max(start,Math.min(end-height,below>=above?(int)bottom+gap:(int)top-gap-height));
        stage.addView(box,lp);
        if(auto)h.ui.postDelayed(expire,NOTE_DURATION_MS);
    }
    void pin(){
        automatic=false;
        h.ui.removeCallbacks(expire);
    }
}
