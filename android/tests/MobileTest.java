package cn.pdfshelf.reader;
import java.util.*;
class MobileTest {
    static int checked;
    static void verify(boolean b){if(!b)throw new AssertionError("failure at "+(checked+1));checked++;}
    public static void main(String[] args){
        Selection.Edge e=new Selection.Edge();
        e.reset(760);e.track(760,142,770,1,8,0);
        verify(e.velocity==0);
        e.track(765,142,770,1,8,10);verify(e.velocity==0);
        e.reset(440);e.track(730,142,770,1,8,100);
        verify(e.velocity>0&&e.delta(190,16)==0);
        float slow=e.delta(400,16);
        e.track(790,142,770,1,8,410);verify(e.delta(410,16)>slow);
        verify(e.delta(410,1000)==e.delta(410,32));
        e.track(370,142,770,1,8,420);verify(e.delta(900,16)==0);
        e.track(140,142,770,1,8,950);verify(e.delta(1000,16)==0&&e.delta(1250,16)<0);
        e.track(450,142,770,1,8,1300);verify(e.velocity==0);
        int[] levels={0,0,1,2,1,0,1,2,3};
        ChapterTree tree=new ChapterTree(levels,null,3);
        verify(tree.visible.equals(Arrays.asList(0,1,2,3,4,5))&&tree.position(8)==5);
        tree.folded.or(tree.branch);tree.rebuild();verify(tree.visible.equals(Arrays.asList(0,1,5)));
        tree.reveal(8);tree.rebuild();verify(tree.visible.get(tree.position(8))==8&&tree.position(4)==1);
        tree=new ChapterTree(levels,tree.save(),2);verify(tree.position(4)==1&&tree.visible.get(tree.position(7))==7);
        tree.folded.clear();tree.rebuild();verify(tree.visible.size()==9);
        tree=new ChapterTree(levels,tree.save(),2);verify(tree.visible.size()==9);
        verify(new ChapterTree(new int[0],null,-1).position(-1)==-1);
        Map<Integer,Float> h=new HashMap<>();h.put(0,1f);h.put(1,2f);h.put(2,3f);
        Rail rail=new Rail(3,100,h,8,80,1,.5f,50);
        double f=rail.ratio();verify(rail.page()==1&&rail.fraction(1)==.5f);
        verify(rail.limit==536);rail.move(-1,100);verify(rail.page()==0&&rail.offset==0);
        rail.move(2,200);verify(rail.page()==2&&rail.offset==536);
        rail.move(f,300);verify(rail.page()==1&&Math.abs(rail.fraction(1)-.5)<1e-6);
        rail=new Rail(319,432,h,9,628,216,0,0);
        rail.move(.1,16);verify(rail.tier==4&&rail.direction<0);
        rail.move(.101,100);verify(rail.tier==0&&rail.direction>0);
        System.out.println(checked+" motion, chapter and rail checks passed");
    }
}
