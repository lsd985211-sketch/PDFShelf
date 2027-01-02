package cn.pdfshelf.reader;

import java.text.Normalizer;
import java.util.*;

final class Search {
    static final class Hit {
        int page, start, end, offset;
        String snippet;
        ArrayList<int[]> spans=new ArrayList<>();
        Hit(int pg,int a,int b,String s){page=pg; start=a; end=b; snippet=s;}
    }
    static final class Text {
        String key;
        int[] from,to;
        Text(String raw) {
            StringBuilder out=new StringBuilder();
            int[] a=new int[raw.length()+4], b=new int[a.length];
            boolean power=false;
            for(int i=0;i<raw.length();) {
                int c=raw.codePointAt(i), j=i+Character.charCount(c);
                // ASCII and unified ideographs have no compatibility expansion.
                if(c<128||(c>=0x4e00&&c<=0x9fff)){
                    power=false;
                    if(!Character.isWhitespace(c)){
                        int n=out.length();
                        if(n>=a.length){a=Arrays.copyOf(a,n*2);b=Arrays.copyOf(b,n*2);}
                        a[n]=i;b[n]=j;out.append((char)Character.toLowerCase(c));
                    }
                    i=j;continue;
                }
                boolean exp="⁰¹²³⁴⁵⁶⁷⁸⁹⁺⁻".indexOf(c)>=0;
                String t=Normalizer.normalize(raw.substring(i,j),Normalizer.Form.NFKC);
                if(exp&&!power)t="^"+t;
                power=exp;
                for(int k=0;k<t.length();k++){
                    char ch=t.charAt(k);
                    if(Character.isWhitespace(ch)||Character.isSpaceChar(ch)||ch=='\u00ad') continue;
                    int n=out.length();
                    if(n>=a.length){a=Arrays.copyOf(a,n*2);b=Arrays.copyOf(b,n*2);}
                    a[n]=i;b[n]=j;
                    out.append(ch=='−'?'-':Character.toLowerCase(ch));
                }
                i=j;
            }
            key=out.toString();from=a;to=b;
        }
    }
    static boolean multiple(String query){
        return query.trim().split("[\\s　]+").length>1;
    }
    static boolean stop(String s,int i){
        char c=s.charAt(i);
        return "。！？!?；;".indexOf(c)>=0||(c=='.'&&(i+1==s.length()||!Character.isDigit(s.charAt(i+1))));
    }
    static Set<String> terms(String query){
        Set<String> terms=new LinkedHashSet<>();
        for(String s:query.trim().split("[\\s　]+")){
            String t=new Text(s).key;if(!t.isEmpty())terms.add(t);
        }
        return terms;
    }
    static boolean candidate(String folded,Set<String> terms,int scope){
        for(String term:terms){
            if(folded.contains(term)){if(scope==0)return true;}
            else if(scope!=0)return false;
        }
        return scope!=0&&!terms.isEmpty();
    }
    static List<Hit> find(String raw,String query,int scope,int page){
        return find(raw,new Text(raw),terms(query),scope,page);
    }
    static List<Hit> find(String raw,Text x,Set<String> terms,int scope,int page){
        List<Hit> result=new ArrayList<>();
        if(terms.isEmpty())return result;
        if(terms.size()==1)scope=0;
        int left=0,n=x.key.length();
        for(int end=1;end<=n;end++){
            if(end!=n && (scope!=1 || ("。！？!?；;".indexOf(x.key.charAt(end-1))<0 &&
                !(x.key.charAt(end-1)=='.' && !Character.isDigit(x.key.charAt(end))))))continue;
            ArrayList<int[]> spans=new ArrayList<>();
            boolean all=true;
            for(String t:terms){
                int i=left;
                boolean found=false;
                while(i<end){
                    i=x.key.indexOf(t,i);
                    if(i<0||i+t.length()>end)break;
                    found=true;
                    if(spans.size()<4000)spans.add(new int[]{x.from[i],x.to[i+t.length()-1]});
                    i+=t.length();
                }
                if(!found){all=false;if(scope!=0)break;}
            }
            if((scope==0||all)&&!spans.isEmpty()){
                Collections.sort(spans,(a,b)->Integer.compare(a[0],b[0]));
                for(int[] r:spans){
                    int lo=r[0],hi=r[1];
                    while(lo>0&&r[0]-lo<120&&!stop(raw,lo-1))lo--;
                    while(hi<raw.length()&&hi-r[1]<160&&!stop(raw,hi-1))hi++;
                    if(lo>0&&Character.isLowSurrogate(raw.charAt(lo)))lo--;
                    if(hi<raw.length()&&Character.isLowSurrogate(raw.charAt(hi)))hi++;
                    String prefix=lo>0&&!stop(raw,lo-1)?"…":"";
                    Hit h=new Hit(page,r[0],r[1],prefix+raw.substring(lo,hi).replace('\n',' ')+(hi<raw.length()&&!stop(raw,hi-1)?"…":""));
                    h.offset=lo-prefix.length();
                    if(scope!=0){h.spans=spans;result.add(h);break;}
                    h.spans.add(r);result.add(h);
                }
            }
            left=end;
        }
        return result;
    }
}
