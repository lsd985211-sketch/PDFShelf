package cn.pdfshelf.reader;

import java.util.*;

// Stable chapter IDs are outline indices, never positions in the filtered list.
final class ChapterTree {
    final int[] parent,row;
    final BitSet branch=new BitSet(),folded=new BitSet();
    final ArrayList<Integer> visible=new ArrayList<>();
    ChapterTree(int[] levels,String saved,int current){
        parent=new int[levels.length];row=new int[levels.length];
        for(int i=0;i<levels.length;i++){
            int p=i-1;
            while(p>=0&&levels[p]>=levels[i])p=parent[p];
            parent[i]=p;
            if(p>=0)branch.set(p);
        }
        if(saved==null){folded.or(branch);reveal(current);}
        else for(String s:saved.split(",")){
            try{int i=Integer.parseInt(s);if(i>=0&&i<levels.length&&branch.get(i))folded.set(i);}
            catch(NumberFormatException ignored){}
        }
        rebuild();
    }
    void rebuild(){
        visible.clear();
        for(int i=0;i<parent.length;i++){
            int p=parent[i];
            if(p>=0&&(row[p]<0||folded.get(p)))row[i]=-1;
            else{row[i]=visible.size();visible.add(i);}
        }
    }
    int position(int i){
        while(i>=0&&row[i]<0)i=parent[i];
        return i<0?-1:row[i];
    }
    void reveal(int i){
        if(i>=0)for(int p=parent[i];p>=0;p=parent[p])folded.clear(p);
    }
    String save(){
        StringBuilder s=new StringBuilder();
        for(int i=folded.nextSetBit(0);i>=0;i=folded.nextSetBit(i+1))s.append(i).append(',');
        return s.toString();
    }
}
