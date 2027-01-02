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
        System.out.println("12 selection checks passed");
    }
}