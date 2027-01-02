package cn.pdfshelf.reader;

import java.util.*;
import java.util.regex.Pattern;

// Converts the two inclusive touch endpoints to half-open intervals in document order.
final class Selection {
    // Mirrors Windows build_lines. The same ranges filter the live highlight
    // and copied quote, never search hits or the underlying PDF text.
    static final Pattern FIGURE=Pattern.compile(
        "^[\\s　]*图[\\s　]*[0-9０-９]+[\\s　]*[-－–—.．][\\s　]*[0-9０-９]++"+
        "(?![\\s　]*(?:"+ReadingRules.REFERENCES+"))");
    // Each line contains start, end, left, centre Y, width, height.
    static List<int[]> captions(String raw,List<float[]> lines){
        TreeMap<Integer,Integer> weights=new TreeMap<>();
        for(float[] l:lines){
            int n=(int)(l[1]-l[0]);
            if(ReadingRules.bodyLine(n))weights.merge(Math.round(l[5]*10000),n,Integer::sum);
        }
        int best=0;float body=0;
        for(Map.Entry<Integer,Integer> pair:weights.entrySet())if(pair.getValue()>best){
            best=pair.getValue();body=pair.getKey()/10000f;
        }
        List<int[]> groups=new ArrayList<>();
        float[] last=null;
        for(float[] l:lines){
            int start=(int)l[0],end=(int)l[1];
            boolean label=ReadingRules.caption(l[5],body,l[2],end-start)&&FIGURE.matcher(raw).region(start,end).lookingAt();
            if(label)groups.add(new int[]{start,end+1});
            else if(last!=null&&ReadingRules.continuation(l[5],body,l[3]-last[3],last[5],l[2]-last[2])
                &&start==groups.get(groups.size()-1)[1])
                groups.get(groups.size()-1)[1]=end+1;
            else{last=null;continue;}
            last=l;
        }
        return groups;
    }
    static BitSet excluded(List<int[]> captions,int from,int to,boolean first,boolean last){
        BitSet skip=new BitSet();
        for(int[] g:captions){
            if(g[1]<=from||g[0]>=to)continue;
            if(ReadingRules.skipCaption(first&&from>=g[0],last&&to<=g[1]))skip.set(g[0],g[1]);
        }
        return skip;
    }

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
    // A crop belongs to one PDF page. Pan until the corresponding page edge
    // is visible without letting a held finger scroll into the adjoining page.
    static float areaDelta(float dy,float top,float height,float low,float high){
        return dy>0?Math.min(dy,Math.max(0,top+height-high)):
                    Math.max(dy,Math.min(0,top-low));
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