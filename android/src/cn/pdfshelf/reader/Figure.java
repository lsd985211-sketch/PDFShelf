package cn.pdfshelf.reader;

import java.util.*;

/** Normalized PDF coordinates. No page, bitmap or native handle is retained. */
final class Figure {
    final float l,t,r,b;
    final long pixels;
    Figure(float left,float top,float right,float bottom,long sourcePixels){
        l=left;t=top;r=right;b=bottom;pixels=sourcePixels;
    }
    float w(){return r-l;}
    float h(){return b-t;}
    float area(){return w()*h();}
    boolean usable(){return w()>=.04f&&h()>=.025f&&area()>=.003f;}
    boolean coversPage(){return area()>=.78f||w()>.93f&&h()>.72f;}
    static int hit(List<Figure> list,float x,float y){
        int found=-1;
        for(int i=0;i<list.size();i++){
            Figure f=list.get(i);
            if(f.coversPage()||!f.usable()||x<f.l||y<f.t||x>f.r||y>f.b)continue;
            if(found<0||f.area()<list.get(found).area())found=i;
        }
        return found;
    }
    static List<Figure> group(List<Figure> raw){
        ArrayList<Figure> result=new ArrayList<>();
        int tiny=0;
        float left=1,top=1,right=0,bottom=0;
        for(Figure f:raw){
            if(!f.usable()){
                if(f.w()<.04f&&f.h()<.04f)tiny++;
            }else{
                if(result.size()>=128)continue;
                boolean duplicate=false;
                for(Figure a:result)if(Math.abs(f.l-a.l)+Math.abs(f.r-a.r)+
                    Math.abs(f.t-a.t)+Math.abs(f.b-a.b)<.004f){duplicate=true;break;}
                if(!duplicate)result.add(f);
            }
            left=Math.min(left,f.l);top=Math.min(top,f.t);
            right=Math.max(right,f.r);bottom=Math.max(bottom,f.b);
        }
        // A narrow band of many tiny image fragments can form one diagram.
        if(tiny>=16&&result.size()<=3&&right-left>.25f&&bottom-top<.36f&&bottom-top>.06f){
            result.clear();
            result.add(new Figure(Math.max(0,left-.025f),Math.max(0,top-.04f),
                Math.min(1,right+.025f),Math.min(1,bottom+.04f),0));
        }
        result.sort(Comparator.comparingDouble((Figure a)->a.t).thenComparingDouble(a->a.l));
        return result;
    }
    int[] dimensions(float pageRatio,boolean small){
        double aspect=h()*pageRatio/w();
        if(!(aspect>0&&aspect<10000))throw new IllegalArgumentException("图像尺寸异常");
        double desired=Math.max(pixels,(small?1280d*1280:1800d*1800)*Math.min(aspect,1/aspect));
        double width=Math.min((small?2048:3840)/Math.max(1,aspect),
            Math.sqrt(Math.min(small?1900000:4200000,desired)/aspect));
        return new int[]{Math.max(1,(int)width),Math.max(1,(int)(width*aspect))};
    }
}
