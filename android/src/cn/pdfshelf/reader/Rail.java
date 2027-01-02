package cn.pdfshelf.reader;

import java.util.*;

// Keep the extent frozen throughout a drag, even as real page sizes arrive.
final class Rail {
    final double[] edges;
    final double limit,initial;
    final int gap,count,viewport;
    double offset,speed;
    int tier,direction,spanMs;
    long time,busyUntil,lastSlow=-1000;
    static final int[] SLOWER={16,32,60,105},FASTER={20,40,76,130};
    static final double[] SCALE={1,.82,.69,.57,.48};
    Rail(int pages,float width,Map<Integer,Float> ratios,int gap,int viewport,int page,float fraction,long now){
        this.gap=gap;count=pages;edges=new double[pages+1];time=now;
        this.viewport=Math.max(1,viewport);
        float typical=ratios.getOrDefault(page,1.4142f);
        for(int n=0;n<count;n++)edges[n+1]=edges[n]+width*ratios.getOrDefault(n,typical)+gap;
        limit=Math.max(edges[count-1],edges[count]-gap-this.viewport);
        offset=initial=Math.min(limit,edges[page]+fraction*height(page));
    }
    double height(int n){return edges[n+1]-edges[n]-gap;}
    int pageAt(double at){
        int p=Arrays.binarySearch(edges,at);
        return Math.min(count-1,p>=0?p:-p-2);
    }
    int page(){return pageAt(offset);}
    double position(double at){
        int n=pageAt(at);
        return n+Math.min(1,(at-edges[n])/height(n));
    }
    float fraction(int n){return (float)((offset-edges[n])/height(n));}
    double ratio(){return limit==0?0:offset/limit;}
    void move(double proportion,long now){
        double next=Math.max(0,Math.min(1,proportion))*limit;
        if(next==offset)return;
        int dir=next>offset?1:-1;
        boolean continuing=dir==direction&&now-time<150;
        double screens=Math.abs(next-offset)/viewport;
        double delta=Math.max(Math.abs(position(next)-position(offset)),screens*.40);
        double dt=Math.max(.001,Math.min(.150,(now-time)*.001));
        if(!continuing){
            if(screens>1.25)dt=Math.min(.016,dt);
            speed=delta/Math.max(.008,dt);
            tier=0;
        }else speed+=(delta/dt-speed)*(1-Math.exp(-dt/.023));
        speed=Math.min(200,speed);
        while(tier<4&&speed>FASTER[tier])tier++;
        while(tier>0&&speed<SLOWER[tier-1])tier--;
        spanMs=(tier==0&&screens<=1.6&&dt>=.023)?Math.max(24,Math.min(50,(int)Math.round(dt*820))):0;
        direction=dir;time=now;offset=next;
    }
    void decoded(long now,long costMs){
        if(costMs<=20)return;
        if(costMs>50||now-lastSlow<300)busyUntil=now+550;
        lastSlow=now;
    }
    int level(long now){return Math.min(4,tier+(now<busyUntil&&speed>6?1:0));}
    int target(float width,boolean low,long now){
        // Unlike the desktop, rasterise an entire PDF page, including offscreen rows.
        int cap=low?720:1250;
        return Math.max(1,Math.min((int)Math.ceil(width),
            Math.max(192,(int)Math.round(Math.min(cap,width)*SCALE[level(now)]))));
    }
    static double advance(double from,double to,long elapsed,int viewport,double room){
        // Ease off near the end of the buffered pages. Never run past them.
        double step=Math.min(32,Math.max(1,elapsed));
        double distance=Math.min(Math.max(0,room),step*Math.min(.009*viewport,Math.max(.00045*viewport,room/190.)));
        return from+Math.copySign(Math.min(distance,Math.abs(to-from)),to-from);
    }
    int pauseMs(){return tier==0?108:78;}
}

// One clock per input stream. A late frame never causes catch-up repeats.
final class Paging {
    static final int HOLD=420,PERIOD=250,RETRY=32,TIMEOUT=750;
    long last,due;
    int key;
    void turned(int code,long now,boolean first){
        key=code;last=now;due=now+(first?HOLD:PERIOD);
    }
    int waitMs(long now,boolean drawn){
        if(now<due)return (int)(due-now);
        return drawn||now-last>=TIMEOUT?0:(int)Math.min(RETRY,TIMEOUT-(now-last));
    }
}
