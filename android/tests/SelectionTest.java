package cn.pdfshelf.reader;
import java.util.Arrays;
class SelectionTest {
    static void check(int[] actual, int... expected) {
        if(!Arrays.equals(actual,expected))throw new AssertionError(Arrays.toString(actual));
    }
    public static void main(String[] args) {
        check(Selection.slice(1,100,1,30,1,9),9,31);
        check(Selection.slice(1,100,1,30,2,9),30,100);
        check(Selection.slice(2,100,1,30,2,9),0,10);
        check(Selection.slice(2,100,2,9,1,30),0,10);
        check(Selection.slice(1,100,2,9,1,30),30,100);
        check(Selection.slice(2,100,3,9,1,30),0,100);
        check(Selection.slice(1,10,1,9,1,9),9,10);
        if(Selection.slice(2,0,1,9,2,3)!=null||Selection.slice(3,100,1,9,2,3)!=null)throw new AssertionError();
        if(Selection.inside(.33f,.015f,0,.27f)||!Selection.inside(.27f,.015f,0,.27f)
             ||Selection.inside(.52f,.02f,.81f,1)||!Selection.inside(.89f,.02f,.81f,1))throw new AssertionError();
        if(Selection.areaDelta(30,-80,600,50,500)!=20 ||
           Selection.areaDelta(-60,30,600,50,500)!=-20 ||
           Selection.areaDelta(50,110,200,50,500)!=0 ||
           Selection.areaDelta(-50,110,200,50,500)!=0)throw new AssertionError();
        String[] rows={"上方是正文需要完整保留这一段文字","图 2-3 结构图","箭头表示方向","下方的正文同样需要保留这一段文字","图 2-3 所示为正文"};
        StringBuilder raw=new StringBuilder();
        java.util.List<float[]> lines=new java.util.ArrayList<>();
        for(int i=0;i<rows.length;i++){
            int a=raw.length();raw.append(rows[i]);
            lines.add(new float[]{a,raw.length(),.21f,.1f+.025f*i,.5f,i==0||i==3?.025f:.018f});
            raw.append('\n');
        }
        java.util.List<int[]> groups=Selection.captions(raw.toString(),lines);
        int a=raw.indexOf("图"),b=raw.indexOf("下");
        if(groups.size()!=1||groups.get(0)[0]!=a||groups.get(0)[1]!=b)throw new AssertionError();
        for(boolean reverse:new boolean[]{false,true}){
            int[] range=Selection.slice(0,raw.length(),0,reverse?b+1:0,0,reverse?0:b+1);
            if(Selection.excluded(groups,range[0],range[1],true,true).cardinality()!=b-a)throw new AssertionError();
        }
        if(!Selection.excluded(groups,a+1,b+2,true,true).isEmpty()||
           !Selection.excluded(groups,0,b-1,true,true).isEmpty()||
           Selection.excluded(groups,a,b,false,false).isEmpty())throw new AssertionError();
        for(String t:new String[]{"图1－2显示","图 11.23 中的","图1—2表明","图 4-53 可见","如图2-3","图像"})if(Selection.FIGURE.matcher(t).find())throw new AssertionError(t);
        for(boolean shelf:new boolean[]{false,true})for(boolean book:new boolean[]{false,true}){
            if(ReadingRules.eye(shelf,false,book)!=shelf||ReadingRules.eye(shelf,true,book)!=book)throw new AssertionError();
        }
        if(!ReadingRules.visibleNote(10,80,20,95,100,100)||
            ReadingRules.visibleNote(10,95,20,98,100,100)||ReadingRules.visibleNote(10,0,20,3,100,100)||
            ReadingRules.visibleNote(100,10,150,20,100,100)||ReadingRules.visibleNote(-25,15,-5,30,100,100))
            throw new AssertionError("offscreen note");
        System.out.println("28 selection, 8 display and 5 note visibility checks passed");
    }
}