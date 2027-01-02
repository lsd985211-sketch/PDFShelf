package cn.pdfshelf.reader;
class SearchTest {
 static void check(boolean x){ if(!x)throw new AssertionError(); }
 public static void main(String[] args){
  String s="细 胞膜与蛋白质。细胞膜。蛋白质。\n10³ 103 10⁻²";
  check(Search.find(s,"细胞膜 蛋白质",0,0).size()==4);
  check(Search.find(s,"细胞膜 蛋白质",1,0).size()==1);
  check(Search.find(s,"细胞膜 蛋白质",2,0).get(0).spans.size()==4);
  check(Search.find(s,"10^3",0,0).size()==1);
  check(Search.find(s,"103",0,0).size()==1);
  check(Search.find(s,"10^-2",0,0).size()==1);
  check(Search.find("Ａbc−x","abc-x",0,0).size()==1);
  check(Search.find("前言😀。细胞\n膜","细胞膜",0,0).get(0).start==5);
  check(Search.find("甲。乙。","甲 乙",1,0).isEmpty());
  check(Search.find("甲。乙。","甲 乙",2,0).size()==1);
  check(Search.find("a","",0,0).isEmpty());
  check(!Search.multiple(" 细胞膜 ") && Search.multiple("细胞膜　蛋白质"));
  check(Search.find("甲。乙乙。","乙",1,0).size()==2);
  Search.Hit h=Search.find("前句。关键词在这里！第三句","关键词",0,0).get(0);
  check(h.snippet.equals("关键词在这里！") && h.start-h.offset==0);
  check(Search.find("蛋白质与细胞膜。","细胞膜 蛋白质",1,0).get(0).spans.size()==2);
  for(int mode=0;mode<3;mode++)for(String q:new String[]{"细胞膜 蛋白质","10^-2","无此词","103","细胞膜 无此词"}){
   Search.Text text=new Search.Text(s);
   boolean actual=!Search.find(s,q,mode,0).isEmpty();
   check(!actual||Search.candidate(text.key,Search.terms(q),mode));
  }
  check(new Search.Text("Aa 汉 字 Ｂ ㍿⁻²").key.equals("aa汉字b株式会社^-2"));
  System.out.println("31 search checks passed");
 }
}
