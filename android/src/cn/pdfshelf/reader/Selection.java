package cn.pdfshelf.reader;

// Converts the two inclusive touch endpoints to half-open intervals in document order.
final class Selection {
    // One axis per finger. Require deliberate travel towards the edge, not
    // just a long press in the first or last line. Speeds are pixels/second.
    static final class Edge {
        float min,max,velocity;
        long since;
        void reset(float finger){min=max=finger;velocity=0;since=0;}
        void track(float finger,float low,float high,float density,int slop,long now){
            min=Math.min(min,finger);max=Math.max(max,finger);
            float size=high-low,zone=Math.min(58*density,size*.18f);
            float speed=0;
            if(zone>0){
                float depth=0;
                if(finger>high-zone&&finger-min>slop)depth=1-(high-finger)/zone;
                if(finger<low+zone&&max-finger>slop)depth=-(1-(finger-low)/zone);
                if(depth!=0){
                    float s=Math.min(1,Math.abs(depth));
                    speed=Math.signum(depth)*Math.min(size*.95f,density*(28+425*s*s));
                }
            }
            if(speed*velocity<=0)since=now;
            velocity=speed;
        }
        float delta(long now,long elapsed){
            float ramp=Math.min(1,Math.max(0,(now-since-100)/180f));
            return velocity*ramp*Math.max(0,Math.min(32,elapsed))/1000f;
        }
    }
    static boolean inside(float center,float height,float start,float end){
        float tolerance=height*.45f;
        return center>=start-tolerance&&center<=end+tolerance;
    }
    static int[] slice(int page, int size, int startPage, int start, int endPage, int end) {
        if (size<=0 || page<Math.min(startPage,endPage) || page>Math.max(startPage,endPage)) return null;
        if (startPage>endPage || (startPage==endPage && start>end)) {
            return slice(page,size,endPage,end,startPage,start);
        }
        int left=page==startPage?start:0;
        int right=page==endPage?end+1:size;
        return left>=0 && right<=size && right>left ? new int[]{left,right} : null;
    }
}