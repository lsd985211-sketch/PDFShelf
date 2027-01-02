package cn.pdfshelf.reader;

import android.app.Dialog;
import android.content.Intent;
import android.graphics.*;
import android.net.Uri;
import android.view.*;
import android.widget.*;
import android.text.TextUtils;
import java.io.*;
import java.util.List;
import static cn.pdfshelf.reader.Main.*;

final class PictureDialog extends Dialog {
    static final int SAVE_IMAGE=16;
    final Main h;
    final Reader reader;
    final int page;
    final List<Figure> figures;
    final File attachment;
    final Runnable remove;
    final Stage stage;
    final TextView label,prev,next,copy,save,ratio;
    int index;
    volatile int generation;
    boolean allowed,writing;

    PictureDialog(Main host,int n,List<Figure> list,int start,File file,Runnable removePhoto){
        super(host,android.R.style.Theme_Material_NoActionBar);
        h=host;reader=h.reader;page=n;figures=list;attachment=file;remove=removePhoto;
        LinearLayout root=h.col();root.setBackgroundColor(0xff101716);
        LinearLayout head=h.row(),foot=h.row();
        head.setBackgroundColor(0xff192423);foot.setBackgroundColor(0xff192423);
        head.addView(button("关闭",v->dismiss()));
        label=h.bold("",14,WHITE);label.setGravity(Gravity.CENTER);label.setMaxLines(2);
        label.setEllipsize(TextUtils.TruncateAt.END);h.flex(head,label);
        if(remove!=null)head.addView(button("移除",v->h.confirm("移除配图？","保存批注后生效。",()->{dismiss();remove.run();})));
        copy=button("复制",v->write(null));head.addView(copy);
        save=button("另存",v->chooseFile());head.addView(save);
        root.addView(head,MATCH,WRAP);
        stage=new Stage();h.flex(root,stage);
        prev=button("‹",v->load(index-1));prev.setContentDescription("上一张");
        next=button("›",v->load(index+1));next.setContentDescription("下一张");
        if(count()>1)h.flex(foot,prev);
        TextView minus=button("−",v->stage.step(.75f));minus.setContentDescription("缩小");h.flex(foot,minus);
        ratio=button("100%",v->stage.actual());ratio.setTextSize(12);ratio.setContentDescription("按图片像素一比一显示");h.flex(foot,ratio);
        TextView plus=button("＋",v->stage.step(1.333333f));plus.setContentDescription("放大");h.flex(foot,plus);
        h.flex(foot,button("适屏",v->stage.fit()));
        h.flex(foot,button("旋转",v->stage.rotate()));
        if(count()>1)h.flex(foot,next);
        HorizontalScrollView strip=new HorizontalScrollView(h);strip.setFillViewport(true);strip.addView(foot);
        root.addView(strip,MATCH,WRAP);
        setContentView(root);
        if(android.os.Build.VERSION.SDK_INT>=30){
            getWindow().setDecorFitsSystemWindows(false);
            root.setOnApplyWindowInsetsListener((v,insets)->{
                Insets b=insets.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout());
                v.setPadding(b.left,b.top,b.right,b.bottom);return insets;
            });
        }
        setOnDismissListener(d->{generation++;stage.bitmap=null;if(h.picture==this)h.picture=null;});
        index=start;
    }
    TextView button(String title,View.OnClickListener action){
        TextView v=h.btn(title,action);v.setTextColor(0xffa6e8d8);h.pad(v,4,0);
        if("‹›−＋".contains(title))v.setTextSize(23);
        return v;
    }
    int count(){return figures==null?1:figures.size();}
    void enable(View view,boolean on){view.setEnabled(on);view.setAlpha(on?1f:.34f);}
    void controls(){
        enable(prev,index>0);enable(next,index+1<count());
        boolean ready=stage.bitmap!=null&&allowed&&!writing;
        enable(copy,ready);enable(save,ready);
        copy.setVisibility(allowed?View.VISIBLE:View.GONE);
        save.setVisibility(allowed?View.VISIBLE:View.GONE);
    }
    public void show(){super.show();getWindow().setLayout(MATCH,MATCH);load(index);}
    void load(int i){
        if(i<0||i>=count()||reader.closed||!isShowing())return;
        int token=++generation;index=i;
        label.setText(attachment!=null?"笔记配图":"第 "+(page+1)+" 页"+(count()>1?"  ·  "+(i+1)+" / "+count():"  ·  插图"));
        stage.bitmap=null;stage.turns=0;stage.message="正在载入…";stage.invalidate();ratio.setText("—");controls();
        h.worker.execute(()->{
            if(token!=generation||reader.closed)return;
            try{
                boolean permitted=attachment!=null||reader.doc.hasPermission(com.artifex.mupdf.fitz.Document.PERMISSION_COPY);
                Bitmap b=attachment!=null?Engine.decode(attachment,reader.economical?1440:2048):
                    Engine.figure(reader.doc,page,figures.get(i),reader.economical);
                if(b==null)throw new IOException();
                if(token==generation)b.prepareToDraw();
                h.ui.post(()->{
                    if(token!=generation||reader.closed||!isShowing()){b.recycle();return;}
                    allowed=permitted;stage.bitmap=b;stage.fit();controls();
                });
            }catch(Exception|OutOfMemoryError ex){
                h.ui.post(()->{if(token==generation){stage.message="无法载入，点按重试";stage.invalidate();}});
            }
        });
    }
    void chooseFile(){
        if(!allowed||writing||stage.bitmap==null)return;
        try{
            h.startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("image/png")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE,
                attachment!=null?"配图.png":"插图-第"+(page+1)+"页-"+(index+1)+".png"),SAVE_IMAGE);
        }catch(Exception e){h.error(e);}
    }
    void write(Uri uri){
        if(writing||stage.bitmap==null||!allowed||reader.closed)return;
        Bitmap source=stage.bitmap;int turns=stage.turns;
        writing=true;controls();
        h.worker.execute(()->{
            File clip=uri==null?ImageClip.next(h):null;
            Bitmap out=source;
            try{
                if(turns!=0){
                    Matrix rotation=new Matrix();rotation.setRotate(turns*90);
                    out=Bitmap.createBitmap(source,0,0,source.getWidth(),source.getHeight(),rotation,true);
                }
                try(OutputStream stream=uri==null?new FileOutputStream(clip):h.getContentResolver().openOutputStream(uri,"wt")){
                    if(stream==null||!out.compress(Bitmap.CompressFormat.PNG,100,stream))throw new IOException("无法写入图片");
                }
                if(clip!=null){
                    if(h.isDestroyed()){clip.delete();return;}
                    ImageClip.publish(h,clip);ImageClip.clean(h,clip);
                }
                h.ui.post(()->{if(uri!=null||android.os.Build.VERSION.SDK_INT<33)h.toast(uri==null?"已复制图片":"已保存 PNG 图片");});
            }catch(Exception|OutOfMemoryError ex){if(clip!=null)clip.delete();h.ui.post(()->h.error(ex));}
            finally{if(out!=source)out.recycle();h.ui.post(()->{writing=false;if(isShowing())controls();});}
        });
    }
    public boolean onKeyDown(int code,KeyEvent e){
        switch(code){
            case KeyEvent.KEYCODE_ESCAPE:dismiss();return true;
            case KeyEvent.KEYCODE_DPAD_LEFT:load(index-1);return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT:load(index+1);return true;
            default:return super.onKeyDown(code,e);
        }
    }
    final class Stage extends View {
        Bitmap bitmap;
        int turns;
        float scale=1,x,y,min=1,lastX,lastY;
        boolean multi;
        String message="";
        final Paint paint=new Paint(Paint.FILTER_BITMAP_FLAG|Paint.ANTI_ALIAS_FLAG);
        final GestureDetector touch;
        final ScaleGestureDetector pinch;
        Stage(){
            super(h);setContentDescription("图片。双击或双指缩放，放大后拖动，适屏时左右滑动切图。");
            paint.setColor(WHITE);paint.setTextSize(h.dp(15));paint.setTextAlign(Paint.Align.CENTER);
            pinch=new ScaleGestureDetector(h,new ScaleGestureDetector.SimpleOnScaleGestureListener(){
                public boolean onScaleBegin(ScaleGestureDetector d){lastX=d.getFocusX();lastY=d.getFocusY();return true;}
                public boolean onScale(ScaleGestureDetector d){
                    float fx=d.getFocusX(),fy=d.getFocusY();
                    x+=fx-lastX;y+=fy-lastY;lastX=fx;lastY=fy;
                    zoom(scale*d.getScaleFactor(),fx,fy);return true;
                }
            });
            pinch.setQuickScaleEnabled(false);
            touch=new GestureDetector(h,new GestureDetector.SimpleOnGestureListener(){
                public boolean onDown(MotionEvent e){return true;}
                public boolean onSingleTapConfirmed(MotionEvent e){
                    if(bitmap==null&&message.startsWith("无法"))load(index);return true;
                }
                public boolean onDoubleTap(MotionEvent e){
                    if(scale>min*1.02f)fit();else zoom(min*2.5f,e.getX(),e.getY());return true;
                }
                public boolean onScroll(MotionEvent a,MotionEvent b,float dx,float dy){
                    if(!multi&&bitmap!=null){x-=dx;y-=dy;clamp();}return true;
                }
                public boolean onFling(MotionEvent a,MotionEvent b,float vx,float vy){
                    if(!multi&&a!=null&&scale<=min*1.02f&&Math.abs(vx)>2*Math.abs(vy)&&
                        Math.abs(b.getX()-a.getX())>h.dp(44))load(index+(vx<0?1:-1));
                    return true;
                }
            });
            touch.setIsLongpressEnabled(false);
        }
        int w(){return turns%2==0?bitmap.getWidth():bitmap.getHeight();}
        int height(){return turns%2==0?bitmap.getHeight():bitmap.getWidth();}
        void rotate(){if(bitmap!=null){turns=(turns+1)%4;fit();}}
        void fit(){
            if(bitmap==null||getWidth()==0||getHeight()==0)return;
            min=Math.min((float)getWidth()/w(),(float)getHeight()/height());scale=min;x=y=0;clamp();
        }
        void actual(){if(bitmap!=null){scale=1;x=y=0;clamp();}}
        void step(float by){zoom(scale*by,getWidth()/2f,getHeight()/2f);}
        void zoom(float value,float fx,float fy){
            if(bitmap==null)return;
            float next=Math.max(Math.min(1,min),Math.min(Math.max(4,min*8),value));
            x+=(fx-getWidth()/2f-x)*(1-next/scale);y+=(fy-getHeight()/2f-y)*(1-next/scale);
            scale=next;clamp();
        }
        int lastPercent=-1;
        void clamp(){
            float dx=Math.max(0,(w()*scale-getWidth())/2),dy=Math.max(0,(height()*scale-getHeight())/2);
            x=Math.max(-dx,Math.min(dx,x));y=Math.max(-dy,Math.min(dy,y));
            int pct=Math.round(100*scale);
            if(lastPercent!=pct||ratio.getText().length()<2){ratio.setText(pct+"%");lastPercent=pct;}
            invalidate();
        }
        protected void onSizeChanged(int w,int h,int oldW,int oldH){fit();}
        protected void onDraw(Canvas c){
            if(bitmap==null){c.drawText(message,getWidth()/2f,getHeight()/2f,paint);return;}
            int s=c.save();c.translate(getWidth()/2f+x,getHeight()/2f+y);c.rotate(turns*90);
            c.scale(scale,scale);c.drawBitmap(bitmap,-bitmap.getWidth()/2f,-bitmap.getHeight()/2f,paint);c.restoreToCount(s);
        }
        public boolean onTouchEvent(MotionEvent e){
            if(e.getActionMasked()==MotionEvent.ACTION_DOWN)multi=false;
            if(e.getPointerCount()>1)multi=true;
            pinch.onTouchEvent(e);touch.onTouchEvent(e);return true;
        }
        public boolean onGenericMotionEvent(MotionEvent e){
            if(e.getActionMasked()!=MotionEvent.ACTION_SCROLL)return super.onGenericMotionEvent(e);
            zoom(scale*(float)Math.pow(1.18,e.getAxisValue(MotionEvent.AXIS_VSCROLL)),e.getX(),e.getY());return true;
        }
    }
}
