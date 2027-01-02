package cn.pdfshelf.reader;

import android.graphics.Bitmap;
import android.graphics.RectF;
import com.artifex.mupdf.fitz.*;
import com.artifex.mupdf.fitz.android.AndroidDrawDevice;
import org.json.*;
import java.io.*;
import java.util.*;
import java.util.zip.*;
import static cn.pdfshelf.reader.Library.*;

final class Engine {
    static class Chapter {
        final String title;final int page,level;
        Chapter(String s,int p,int depth){title=s;page=p;level=depth;}
    }
    static void outline(Document d,Outline[] list,List<Chapter> dest,int level){
        if(list==null||level>32)return;
        for(Outline o:list){
            int pg=-1;
            try{pg=d.pageNumberFromLocation(d.resolveLink(o));}catch(RuntimeException ignored){}
            String title=o.title==null?"":o.title.trim();
            int index=dest.size();
            if(pg>=0)dest.add(new Chapter(title.isEmpty()?"第 "+(pg+1)+" 页":title,pg,level));
            outline(d,o.down,dest,level+1);
            // Some PDFs use a non-clickable group as the parent of valid links.
            if(pg<0&&!title.isEmpty()&&dest.size()>index)
                dest.add(index,new Chapter(title,dest.get(index).page,level));
        }
    }
    static float clamp(float x){return Math.max(0,Math.min(1,x));}
    static RectF norm(Rect r,Rect b){
        float w=b.x1-b.x0,h=b.y1-b.y0;
        return new RectF(clamp((r.x0-b.x0)/w),clamp((r.y0-b.y0)/h),clamp((r.x1-b.x0)/w),clamp((r.y1-b.y0)/h));
    }
    static RectF box(JSONArray a){return new RectF((float)a.optDouble(0),(float)a.optDouble(1),(float)a.optDouble(2),(float)a.optDouble(3));}
    static JSONArray pack(RectF r){return new JSONArray(Arrays.asList(r.left,r.top,r.right,r.bottom));}
    static int color(String name){
        switch(name){case "rose":return 0xffed7492;case "mint":return 0xff36c598;case "sky":return 0xff52a6ff;default:return 0xffffc638;}
    }
    // Keep search, hit highlighting and selection on the same UTF-16 offsets.
    static class TextWalk implements StructuredTextWalker {
        final StringBuilder s=new StringBuilder();
        final Layer layer;final Rect bounds;
        final ArrayList<float[]> lines=new ArrayList<>();
        int start;RectF row=new RectF();int topNumber=-1,bottomNumber=-1;float lineY;
        TextWalk(Layer layer,Rect bounds){this.layer=layer;this.bounds=bounds;}
        public void beginTextBlock(Rect r,int flags){}
        public void endTextBlock(){}
        public void beginStruct(String a,String b,int index){}
        public void endStruct(){}
        public void onVector(Rect r,StructuredTextWalker.VectorInfo info,int color){}
        public void onImageBlock(Rect r,Matrix matrix,Image image){
            if(layer==null)return;
            RectF area=norm(r,bounds);
            if(!area.isEmpty()){
                layer.pictures.add(area);
                long px=image==null?0:(long)image.getWidth()*image.getHeight();
                layer.figures.add(new Figure(area.left,area.top,area.right,area.bottom,px));
            }
        }
        public void beginLine(Rect r,int mode,Point direction){start=s.length();row.setEmpty();
            if(layer==null&&bounds!=null)lineY=((r.y0+r.y1)*.5f-bounds.y0)/(bounds.y1-bounds.y0);}
        public void onChar(int c,Point origin,Font font,float size,Quad quad,int color,int bidi,int flags){
            if(!Character.isValidCodePoint(c)||quad==null)return;
            s.appendCodePoint(c);
            if(layer==null)return;
            RectF r=norm(quad.toRect(),bounds);row.union(r);
            layer.boxes.add(r);if(c>65535)layer.boxes.add(r);
        }
        public void endLine(){
            if(s.length()<=start)return;
            if(layer==null&&bounds!=null&&s.length()-start<=16&&(lineY<.09f||lineY>.91f)){
                int num=PageNumbers.marginNumber(s.substring(start));
                if(num>0){if(lineY>.91f)bottomNumber=num;else topNumber=num;}
            }
            if(layer!=null){
                if((row.centerY()<.06f||row.centerY()>.94f)&&row.width()<.38f)layer.margin.set(start,s.length());
                lines.add(new float[]{start,s.length(),row.left,row.centerY(),row.width(),row.height()});
                layer.boxes.add(null);
            }
            s.append('\n');
        }
    }
    static int printedNumber(Page p){
        StructuredText text=p.toStructuredText();
        try{
            TextWalk walker=new TextWalk(null,p.getBounds());text.walk(walker);
            return walker.bottomNumber>0?walker.bottomNumber:walker.topNumber;
        }finally{text.destroy();}
    }
    static String searchText(Page p){
        // Do not retain embedded images while scanning the book.
        StructuredText text=p.toStructuredText();
        try{
            TextWalk walker=new TextWalk(null,null);text.walk(walker);return walker.s.toString();
        }finally{text.destroy();}
    }
    static Bitmap viewport(Document d,int n,float width,int x,int y,int w,int h){
        Page p=d.loadPage(n);
        try{
            Rect b=p.getBounds();float scale=width/(b.x1-b.x0);
            Bitmap bm=Bitmap.createBitmap(w,h,Bitmap.Config.ARGB_8888);
            AndroidDrawDevice dev=new AndroidDrawDevice(bm);
            try{
                p.run(dev,new Matrix(scale,0,0,scale,-b.x0*scale-x,-b.y0*scale-y),null);dev.close();
            }finally{dev.destroy();}
            return bm;
        }finally{p.destroy();}
    }
    static Bitmap figure(Document doc,int page,Figure f,boolean small){
        Page p=doc.loadPage(page);
        try{
            Rect b=p.getBounds();float w=b.x1-b.x0,h=b.y1-b.y0;
            int[] size=f.dimensions(h/w,small);
            int dx=size[0],dy=size[1];
            float scaleX=dx/(w*f.w()),scaleY=dy/(h*f.h());
            Bitmap img=Bitmap.createBitmap(dx,dy,Bitmap.Config.ARGB_8888);
            img.eraseColor(android.graphics.Color.WHITE);
            AndroidDrawDevice dev=new AndroidDrawDevice(img);
            try{
                Matrix transform=new Matrix(scaleX,0,0,scaleY,-(b.x0+w*f.l)*scaleX,-(b.y0+h*f.t)*scaleY);
                // Replay only operations intersecting this image. Rendering an
                // entire textbook page at crop resolution can decode many unrelated figures.
                if(small)p.run(dev,transform,null);
                else{
                    DisplayList list=p.toDisplayList();
                    try{list.run(dev,transform,new Rect(0,0,dx,dy),null);}
                    finally{list.destroy();}
                }
                dev.close();
            }finally{dev.destroy();}
            return img;
        }finally{p.destroy();}
    }
    static class Layer {
        List<Figure> figures=new ArrayList<>();
        String raw="";
        ArrayList<RectF> boxes=new ArrayList<>(),pictures=new ArrayList<>();
        HashMap<RectF,Integer> links=new HashMap<>();
        List<int[]> captions=Collections.emptyList();
        BitSet table=new BitSet(),margin=new BitSet();
        Layer(Page p,Document doc){
            Rect b=p.getBounds();
            StructuredText text=p.toStructuredText("preserve-images");
            try{
                TextWalk walker=new TextWalk(this,b);text.walk(walker);
                raw=walker.s.toString();figures=Figure.group(figures);
                ArrayList<float[]> lines=walker.lines;
                captions=Selection.captions(raw,lines);
                // Consecutive short cells in aligned columns. Ordinary two-column text stays selectable.
                if(doc!=null&&lines.size()<1200)for(float[] a:lines)if(a[4]<.29f){
                    int peers=0,aligned=0;
                    for(float[] l:lines)if(l[4]<.29f){
                        if(Math.abs(a[3]-l[3])<a[5]*.46f)peers++;
                        else if(Math.abs(a[2]-l[2])<.015f&&Math.abs(a[3]-l[3])<a[5]*4)aligned++;
                    }
                    if(peers>=3&&aligned>=1)table.set((int)a[0],(int)a[1]);
                }
            }finally{text.destroy();}
            if(doc!=null)try{
                Link[] all=p.getLinks();
                if(all!=null)for(Link link:all)try{
                    if(!link.isExternal())links.put(norm(link.getBounds(),b),doc.pageNumberFromLocation(doc.resolveLink(link)));
                }finally{link.destroy();}
            }catch(RuntimeException ignored){}
        }
        int nearest(float x,float y){
            float best=Float.MAX_VALUE;int index=-1;
            for(int i=0;i<boxes.size();i++){
                RectF r=boxes.get(i);if(r==null)continue;
                float d=Math.abs(x-r.centerX())+Math.abs(y-r.centerY())*3;
                if(d<best){index=i;best=d;}
            }
            return index;
        }
        JSONArray select(int from,int to,boolean skip,StringBuilder quote){
            return select(from,to,skip,quote,-1,2,null);
        }
        JSONArray select(int from,int to,boolean skip,StringBuilder quote,float low,float high,BitSet excluded){
            JSONArray out=new JSONArray();RectF last=null;
            boolean crossing=low>=0||high<=1;
            if(from>0&&from<raw.length()&&Character.isLowSurrogate(raw.charAt(from)))from--;
            if(to<raw.length()&&Character.isLowSurrogate(raw.charAt(to)))to++;
            skip=skip&&!table.get(from)&&!table.get(Math.max(0,to-1));
            for(int i=from;i<Math.min(boxes.size(),to);i++){
                if((excluded!=null&&excluded.get(i))||(skip&&table.get(i)))continue;
                RectF r=boxes.get(i);
                if(crossing){
                    if(margin.get(i))continue;
                    if(r!=null&&!Selection.inside(r.centerY(),r.height(),low,high))continue;
                    if(r==null&&quote!=null&&(quote.length()==0||quote.charAt(quote.length()-1)=='\n'))continue;
                }
                if(quote!=null)quote.append(raw.charAt(i));
                if(r==null||r.isEmpty())continue;
                if(last!=null&&Math.abs(last.centerY()-r.centerY())<r.height()*.5f&&r.left-last.right<.025f&&r.left>=last.left-.01f)
                    last.union(r);
                else {if(last!=null)out.put(pack(last));last=new RectF(r);}
            }
            if(last!=null)out.put(pack(last));return out;
        }
    }
    static Bitmap render(Page p,int width,int budget){
        Rect b=p.getBounds();float w=b.x1-b.x0,h=b.y1-b.y0;
        if(!(w>0&&h>0))throw new IllegalArgumentException("页面尺寸异常");
        float scale=Math.min(Math.min(width/w,4090f/Math.max(w,h)),(float)Math.sqrt(budget/(w*h)));
        return AndroidDrawDevice.drawPage(p,new Matrix(scale));
    }
    static Bitmap thumbnail(Document d,int n){
        Page p=d.loadPage(n);
        try{return render(p,320,180000);}finally{p.destroy();}
    }
    static class Frame {
        List<Search.Hit> matches;
        ArrayList<JSONArray> hilites;
        Bitmap image; Layer layer; String label; float ratio;final int renderTarget;
        Frame(Document d,int index,int width,int budget,boolean deferLayer){
            renderTarget=width;
            Page p=d.loadPage(index);
            try{
                Rect b=p.getBounds();ratio=(b.y1-b.y0)/(b.x1-b.x0);
                image=render(p,width,budget);
                try{label=p.getLabel();}catch(RuntimeException ignored){}
                if(!deferLayer)try{layer=new Layer(p,d);}catch(RuntimeException ignored){}
            }finally{p.destroy();}
        }
    }
    static Document open(File f,String password)throws IOException{
        Document d=Document.openDocument(f.getPath());
        try{
            if(!d.isPDF())throw new IOException("请选择有效的 PDF");
            if(d.needsPassword()&&!d.authenticatePassword(password))throw new IOException("需要密码");
            if(d.countPages()<1)throw new IOException("没有可以阅读的页面");
            return d;
        }catch(Exception ex){d.destroy();throw ex;}
    }
    static void annotated(File src,String pwd,File dest,List<JSONObject> notes)throws Exception{
        Document d=open(src,pwd);
        try{
            if(!d.hasPermission(Document.PERMISSION_ANNOTATE))throw new IOException("文档不允许批注");
            PDFDocument pdf=d.asPDF();
            try{
                for(JSONObject item:notes){
                    JSONArray parts=item.optJSONArray("parts");if(parts==null)continue;
                    String kind=item.getString("kind");
                    int c=color(item.optString("color"));
                    float[] rgb={(c>>16&255)/255f,(c>>8&255)/255f,(c&255)/255f};
                    for(int j=0;j<parts.length();j++){
                        JSONObject part=parts.getJSONObject(j);
                        PDFPage page=(PDFPage)pdf.loadPage(part.getInt("page"));
                        try{
                            Rect b=page.getBounds();float w=b.x1-b.x0,h=b.y1-b.y0;
                            int type=kind.equals("area")?PDFAnnotation.TYPE_SQUARE:kind.equals("line")?PDFAnnotation.TYPE_UNDERLINE:PDFAnnotation.TYPE_HIGHLIGHT;
                            PDFAnnotation a=page.createAnnotation(type);
                            try{
                                JSONArray boxes=part.getJSONArray("boxes");
                                a.setColor(rgb);a.setContents(item.optString("note"));
                                if(type==PDFAnnotation.TYPE_HIGHLIGHT)a.setOpacity(.45f);
                                for(int k=0;k<boxes.length();k++){
                                    RectF r=box(boxes.getJSONArray(k));
                                    Rect pos=new Rect(b.x0+r.left*w,b.y0+r.top*h,b.x0+r.right*w,b.y0+r.bottom*h);
                                    if(type==PDFAnnotation.TYPE_SQUARE){
                                        a.setRect(pos);
                                        if(item.optBoolean("filled")){a.setInteriorColor(rgb);a.setOpacity(.35f);}
                                    }else a.addQuadPoint(new Quad(pos));
                                }
                                a.update();
                            }finally{a.destroy();}
                        }finally{page.destroy();}
                    }
                }
                pdf.save(dest.getPath(),"compress");
            }finally{if(pdf!=d)pdf.destroy();}
        }finally{d.destroy();}
    }
    static void markdown(Library lib,Document d,String title,List<JSONObject> all,OutputStream stream)throws Exception{
        try(ZipOutputStream zip=new ZipOutputStream(stream)){
            StringBuilder md=new StringBuilder("# "+title+"\n\n");int seq=0;
            for(JSONObject n:all){
                JSONArray parts=n.optJSONArray("parts");
                if(parts==null){md.append("## 书签 · 第 "+(1+n.optInt("pos"))+" 页\n\n"+n.optString("note")+"\n\n");continue;}
                md.append("## 第 "+(parts.getJSONObject(0).getInt("page")+1)+" 页"+(n.optBoolean("star")?" ★":"")+"\n\n");
                if(!n.optString("quote").isEmpty())md.append("> "+n.optString("quote").replace("\n","\n> ")+"\n\n");
                md.append(n.optString("note")+"\n\n");
                if("area".equals(n.optString("kind")))for(int i=0;i<parts.length();i++){
                    JSONObject part=parts.getJSONObject(i);
                    RectF r=box(part.getJSONArray("boxes").getJSONArray(0));
                    Page p=d.loadPage(part.getInt("page"));Bitmap b;
                    try{b=render(p,1900,4500000);}finally{p.destroy();}
                    int w=b.getWidth(),h=b.getHeight(),x=(int)(w*r.left),y=(int)(h*r.top);
                    Bitmap crop=Bitmap.createBitmap(b,x,y,Math.max(1,(int)(r.right*w)-x),Math.max(1,(int)(r.bottom*h)-y));
                    String file="images/"+(++seq)+".png";zip.putNextEntry(new ZipEntry(file));
                    crop.compress(Bitmap.CompressFormat.PNG,100,zip);zip.closeEntry();crop.recycle();if(!b.isRecycled())b.recycle();
                    md.append("![区域]("+file+")\n\n");
                }
                JSONArray pics=n.optJSONArray("photos");
                if(pics!=null)for(int j=0;j<pics.length();j++){
                    File f=lib.photo(pics.getString(j));
                    String file="images/"+(++seq)+".png";
                    Bitmap bitmap=decode(f);
                    if(bitmap==null)throw new IOException("无法解码配图");
                    zip.putNextEntry(new ZipEntry(file));bitmap.compress(Bitmap.CompressFormat.PNG,100,zip);zip.closeEntry();bitmap.recycle();
                    md.append("![附件]("+file+")\n\n");
                }
            }
            entry(zip,"笔记.md",md.toString().getBytes("UTF-8"));
        }
    }
    static Bitmap decode(File f){return decode(f,2048);}
    static Bitmap decode(File f,int max){
        android.graphics.BitmapFactory.Options o=new android.graphics.BitmapFactory.Options();o.inJustDecodeBounds=true;
        android.graphics.BitmapFactory.decodeFile(f.getPath(),o);o.inJustDecodeBounds=false;
        o.inSampleSize=1;while(Math.max(o.outWidth,o.outHeight)/o.inSampleSize>max)o.inSampleSize*=2;
        return android.graphics.BitmapFactory.decodeFile(f.getPath(),o);
    }
}
