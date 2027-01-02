package cn.pdfshelf.reader;

import java.util.*;
import java.text.Normalizer;

final class PageNumbers {
    static final int UNKNOWN=Integer.MIN_VALUE;
    final int count;
    int offset=UNKNOWN;
    boolean manual;
    PageNumbers(int count){this.count=count;}
    static int parse(String text){
        if(text==null)return -1;
        String s=Normalizer.normalize(text.trim(),Normalizer.Form.NFKC);
        if(s.length()<1||s.length()>7)return -1;
        int n=0;
        for(int i=0;i<s.length();i++){
            int d=Character.digit(s.charAt(i),10);if(d<0)return -1;
            n=n*10+d;
        }
        return n>0?n:-1;
    }
    static int marginNumber(String s){
        return parse(s.replaceAll("^[\\s　—–•·\\-第]+|[\\s　—–•·\\-页]+$",""));
    }
    static int consensus(Map<Integer,Integer> samples){
        Map<Integer,Integer> votes=new HashMap<>();
        int best=UNKNOWN,score=0,total=0;
        for(Map.Entry<Integer,Integer> e:samples.entrySet()){
            if(e.getValue()<=0)continue;
            int diff=e.getKey()-e.getValue();
            int n=votes.getOrDefault(diff,0)+1;votes.put(diff,n);total++;
            if(n>score){score=n;best=diff;}
        }
        return score>=3&&score*4>=3*total?best:UNKNOWN;
    }
    int toPdf(String input){
        if(offset==UNKNOWN)return -1;
        int num=parse(input);if(num<1)return -1;
        long pdf=(long)num+offset;
        return pdf<1||pdf>count?-1:(int)pdf;
    }
    int printed(int pdf){
        return offset==UNKNOWN||pdf<1||pdf>count||pdf<=offset?-1:pdf-offset;
    }
    String range(){
        return offset==UNKNOWN?"":Math.max(1,1-offset)+" – "+(count-offset);
    }
}