package cn.pdfshelf.reader;
import java.util.*;
public final class MotionTest {
    static int tests;
    static void check(boolean ok){if(!ok)throw new AssertionError("motion case "+(tests+1));tests++;}
    static Rail rail(){
        Map<Integer,Float> h=new HashMap<>();h.put(0,1f);
        return new Rail(1000,1000,h,0,1000,0,0,0);
    }
    static void slide(Rail r,double rate,int dt){
        r.move((r.offset+rate*dt)/r.limit,r.time+dt);
    }
    public static void main(String[] args){
        Paging clock=new Paging();
        clock.turned(1,100,true);
        check(clock.waitMs(519,true)==1);
        check(clock.waitMs(520,true)==0);
        clock.turned(1,520,false);
        check(clock.waitMs(769,true)==1);
        check(clock.waitMs(770,false)==32);
        check(clock.waitMs(770,true)==0);
        check(clock.waitMs(1269,false)==1);
        check(clock.waitMs(1270,false)==0);
        clock.turned(1,1300,false);
        check(clock.waitMs(1300,true)==250);
        int turns=1;
        clock.turned(1,0,true);
        for(int i=1;i<1100;i++)if(clock.waitMs(i,true)==0){turns++;clock.turned(1,i,false);}
        check(turns==4);
        Rail r=rail();
        int[] rates={10,27,50,90,165};
        int width=433;
        for(int i=0;i<5;i++){
            for(int k=0;k<15;k++)slide(r,rates[i],10);
            check(r.tier==i);
            int w=r.target(432,false,r.time);
            check(w<width&&w>=192);
            check(r.pauseMs()==(i==0?108:78));
            width=w;
        }
        for(int i=3;i>=0;i--){
            double middle=(Rail.FASTER[i]+Rail.SLOWER[i])*.5;
            for(int k=0;k<15;k++)slide(r,middle,10);
            check(r.tier==i+1);
            for(int k=0;k<15;k++)slide(r,rates[i],10);
            check(r.tier==i);
            for(int k=0;k<15;k++)slide(r,middle,10);
            check(r.tier==i);
        }
        r.move(.8,r.time+12);check(r.speed==200);
        slide(r,3,90);check(r.tier==0);
        slide(r,-25,10);check(r.direction==-1&&r.tier==1);
        r.decoded(2000,23);check(r.level(2001)==1);
        r.decoded(2110,25);check(r.level(2111)==2);
        check(r.level(2660)==1);
        r.decoded(3000,51);check(r.level(3001)==2);
        slide(r,-1,100);check(r.level(3010)==0);
        check(r.target(3000,true,3800)<=720&&r.target(3000,false,3800)<=1250);
        Rail a=rail(),b=rail();
        slide(a,8,16);slide(b,8,16);
        for(int i=0;i<4;i++)slide(a,40,16);
        for(int i=0;i<8;i++)slide(b,40,8);
        check(Math.abs(a.speed-b.speed)<1e-5&&a.tier==b.tier);
        Rail zoom=new Rail(30,4000,Collections.singletonMap(0,2f),0,500,0,0,0);
        zoom.move(.002,10);check(zoom.speed>=30);
        check(Rail.advance(0,1000,16,500,0)==0);
        check(Rail.advance(0,1000,16,500,2000)==72);
        check(Rail.advance(40,38,16,500,2000)==38);
        check(Rail.advance(40,100,16,500,3)<=43);
        check(Rail.advance(40,10,16,500,3)>=37);
        check(Rail.advance(0,1000,200,500,2000)==144);
        Rail fine=rail();
        slide(fine,4,35);check(fine.spanMs==29&&fine.pauseMs()==108);
        slide(fine,5,100);check(fine.spanMs==50);
        slide(fine,100,40);check(fine.spanMs==0&&fine.pauseMs()==78);
        System.out.println(tests+" timing and adaptive preview checks passed");
    }
}

