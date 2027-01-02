package cn.pdfshelf.reader;

import java.util.*;

class ReadingTest {
    static int checks;
    static void check(boolean b){checks++;if(!b)throw new AssertionError("check "+checks);}
    public static void main(String[] args){
        PageNumbers n=new PageNumbers(319);
        check(n.toPdf("187")==-1&&n.printed(160)==-1);
        check(PageNumbers.parse(" ００３ ")==3);
        for(String bad:new String[]{"0","","-1","1.2","A3","12345678","1 2"})check(PageNumbers.parse(bad)==-1);
        check(PageNumbers.marginNumber("— 第 164 页 —")==164);
        Map<Integer,Integer> m=new HashMap<>();
        m.put(160,137);m.put(170,147);check(PageNumbers.consensus(m)==PageNumbers.UNKNOWN);
        m.put(187,164);m.put(18,139);n.offset=PageNumbers.consensus(m);
        check(n.offset==23);
        check(n.printed(187)==164&&n.toPdf("187")==210);
        check(n.printed(23)==-1&&n.printed(24)==1);
        check(n.toPdf("297")==-1&&n.toPdf("296")==319);
        for(int i=24;i<=319;i++)check(n.toPdf(""+n.printed(i))==i);
        m.put(2,3);check(PageNumbers.consensus(m)==PageNumbers.UNKNOWN);
        n.offset=-8;check(n.printed(1)==9&&n.toPdf("8")==-1);
        Figure scan=new Figure(0,0,1,1,25000000);
        Figure edge=new Figure(.01f,.21f,.33f,.4f,150000);
        Figure detail=new Figure(.04f,.24f,.22f,.33f,20000);
        Figure trim=new Figure(.01f,.01f,.02f,.75f,768);
        List<Figure> items=Figure.group(Arrays.asList(scan,edge,edge,detail,trim));
        check(items.size()==3);
        check(Figure.hit(items,.1f,.3f)==2);
        check(Figure.hit(items,.025f,.25f)==1);
        check(Figure.hit(items,.335f,.3f)==-1);
        check(Figure.hit(items,.95f,.76f)==-1);
        check(Figure.hit(items,.015f,.15f)==-1);
        for(boolean small:new boolean[]{true,false})for(float ratio:new float[]{.25f,1,1.414f,5,50}){
            int[] d=scan.dimensions(ratio,small);
            check(d[0]>0&&d[1]>0&&d[0]*d[1]<=(small?1900000:4200000));
            check(Math.max(d[0],d[1])<=(small?2048:3840));
        }
        System.out.println(checks+" page and picture checks passed");
    }
}
