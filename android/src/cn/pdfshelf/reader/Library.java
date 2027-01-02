package cn.pdfshelf.reader;

import android.content.*;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import android.net.Uri;
import android.provider.OpenableColumns;
import org.json.*;
import java.io.*;
import java.security.*;
import java.util.*;
import java.util.zip.*;

final class Library {
    final Context app;
    final SQLiteDatabase db;
    final File dir;
    Library(Context c){
        app=c.getApplicationContext();
        dir=app.getFilesDir();
        db=app.openOrCreateDatabase("shelf.db",0,null);
        db.execSQL("CREATE TABLE IF NOT EXISTS items(book TEXT,id TEXT,data TEXT,modified INTEGER,PRIMARY KEY(book,id))");
    }
    static JSONObject obj(Object... kv){
        JSONObject o=new JSONObject();
        try{for(int i=0;i<kv.length;i+=2)o.put((String)kv[i],kv[i+1]);}
        catch(JSONException e){throw new IllegalArgumentException(e);}
        return o;
    }
    static JSONObject parse(String text){
        try{return new JSONObject(text);}catch(JSONException e){throw new IllegalArgumentException(e);}
    }
    static JSONObject change(JSONObject o,Object... kv){
        try{for(int i=0;i<kv.length;i+=2)o.put((String)kv[i],kv[i+1]);return o;}
        catch(JSONException e){throw new IllegalArgumentException(e);}
    }
    static String uid(){return UUID.randomUUID().toString();}
    static String hex(byte[] bytes){
        StringBuilder b=new StringBuilder();
        for(byte v:bytes)b.append(Integer.toHexString((v&255)+256).substring(1));
        return b.toString();
    }
    static String digest(byte[] bytes)throws Exception{return hex(MessageDigest.getInstance("SHA-256").digest(bytes));}
    File pdf(String key){return new File(dir,key+".pdf");}
    File cover(String key){return new File(dir,key+".jpg");}
    File photo(String name){
        if(!name.matches("[a-f0-9]{64}"))throw new IllegalArgumentException("图片编号有误");
        return new File(dir,name+".img");
    }
    void put(String book,String id,JSONObject value){
        db.execSQL("INSERT OR REPLACE INTO items VALUES(?,?,?,?)",new Object[]{book,id,value.toString(),System.currentTimeMillis()});
    }
    void remove(String book,String id){db.delete("items","book=? AND id=?",new String[]{book,id});}
    JSONObject get(String book,String id){
        try(Cursor c=db.rawQuery("SELECT data FROM items WHERE book=? AND id=?",new String[]{book,id})){
            return c.moveToFirst()?parse(c.getString(0)):null;
        }
    }
    ArrayList<JSONObject> list(String key){
        ArrayList<JSONObject> result=new ArrayList<>();
        try(Cursor c=db.rawQuery("SELECT data FROM items WHERE "+(key==null?"id='book'":"book=? AND id NOT IN ('book','view')")+" ORDER BY modified DESC",key==null?null:new String[]{key})){
            while(c.moveToNext())result.add(parse(c.getString(0)));
        }
        return result;
    }
    String name(Uri u){
        try(Cursor c=app.getContentResolver().query(u,new String[]{OpenableColumns.DISPLAY_NAME},null,null,null)){
            if(c!=null&&c.moveToFirst()&&c.getString(0)!=null)return c.getString(0).replaceFirst("(?i)\\.pdf$","");
        }catch(Exception ignored){}
        return "未命名书籍";
    }
    static long copy(InputStream in,OutputStream out,long limit)throws IOException{
        return copy(in,out,limit,null);
    }
    static long copy(InputStream in,OutputStream out,long limit,java.util.function.LongConsumer progress)throws IOException{
        if(in==null||out==null)throw new IOException("文件不可用");
        byte[] b=new byte[progress==null?65536:262144];long n=0,reported=0;
        for(int k;(k=in.read(b))!=-1;){
            n+=k;if(n>limit)throw new IOException("文件超过上限或空间不足");
            out.write(b,0,k);
            if(progress!=null&&n-reported>=4L<<20){reported=n;progress.accept(n);}
        }
        return n;
    }
    static byte[] bytes(InputStream in,int limit)throws IOException{
        ByteArrayOutputStream b=new ByteArrayOutputStream();copy(in,b,limit);return b.toByteArray();
    }
    String sample()throws Exception{
        try(InputStream in=app.getAssets().open("sample.pdf")){
            return cacheStream(in,false,null);
        }
    }
    String cache(Uri uri,boolean image)throws Exception{return cache(uri,image,null);}
    String cache(Uri uri,boolean image,java.util.function.LongConsumer progress)throws Exception{
        if(!"content".equals(uri.getScheme()))throw new IOException("请选择本地文件");
        try(InputStream in=app.getContentResolver().openInputStream(uri)){return cacheStream(in,image,progress);}
    }
    private String cacheStream(InputStream in,boolean image,java.util.function.LongConsumer progress)throws Exception{
        if(!image){
            if(in==null)throw new FileNotFoundException("文件不可用");
            BufferedInputStream buffered=new BufferedInputStream(in);
            buffered.mark(1024);
            byte[] header=new byte[1024];
            int used=0;
            while(used<header.length){
                int n=buffered.read(header,used,header.length-used);
                if(n<=0)break;
                used+=n;
            }
            buffered.reset();
            if(!new String(header,0,used,"ISO-8859-1").contains("%PDF-"))
                throw new IOException("文件不包含 PDF 标头");
            in=buffered;
        }
        File f=File.createTempFile("copy",image?".img":".pdf",app.getCacheDir());
        try{
            MessageDigest d=MessageDigest.getInstance("SHA-256");
            try(DigestOutputStream out=new DigestOutputStream(new FileOutputStream(f),d)){
                copy(in,out,Math.min(image?12L<<20:Long.MAX_VALUE,dir.getUsableSpace()-(32L<<20)),progress);
            }
            String key=hex(d.digest());File target=image?photo(key):pdf(key);
            if(image){
                android.graphics.Bitmap check=Engine.decode(f,256);
                if(check==null)throw new IOException("图片格式不支持");
                check.recycle();
            }
            if(!target.exists()&&!f.renameTo(target))throw new IOException("无法存储本地副本");
            return key;
        }finally{f.delete();}
    }
    static void entry(ZipOutputStream z,String name,byte[] b)throws IOException{
        z.putNextEntry(new ZipEntry(name));z.write(b);z.closeEntry();
    }
    void backup(OutputStream out)throws Exception{
        try(ZipOutputStream z=new ZipOutputStream(out)){
            HashSet<String> used=new HashSet<>();
            JSONArray data=new JSONArray();
            try(Cursor c=db.rawQuery("SELECT book,id,data FROM items WHERE id!='book' ORDER BY modified",null)){
                while(c.moveToNext()){
                    JSONObject o=parse(c.getString(2));
                    data.put(obj("book",c.getString(0),"id",c.getString(1),"value",o));
                    JSONArray photos=o.optJSONArray("photos");
                    if(photos!=null)for(int i=0;i<photos.length();i++)used.add(photos.getString(i));
                }
            }
            byte[] payload=obj("format",1,"items",data).toString().getBytes("UTF-8");
            if(payload.length>16*1024*1024)throw new IOException("记录过大");
            entry(z,"records.json",payload);entry(z,"sha256.txt",digest(payload).getBytes("UTF-8"));
            long total=0;
            for(String p:used)try(InputStream in=new FileInputStream(photo(p))){
                z.putNextEntry(new ZipEntry("photos/"+p));total+=copy(in,z,Math.min(12L<<20,(512L<<20)-total));z.closeEntry();
            }
        }
    }
    static void validate(JSONObject v,String id)throws Exception{
        if(id.equals("view")||"mark".equals(v.optString("kind"))){
            if(v.has("parts")||!Double.isFinite(v.optDouble("pan",0))||!Double.isFinite(v.optDouble("zoom",1)))throw new IOException("阅读视图异常");
            double pos=v.getDouble("pos"); if(!(pos>=0&&pos<1000000))throw new IOException("位置异常");
        }else{
            if(!v.getString("kind").matches("area|line|highlight"))throw new IOException("类型异常");
            JSONArray parts=v.getJSONArray("parts");
            if(parts.length()<1||parts.length()>100)throw new IOException("页数异常");
            for(int i=0;i<parts.length();i++){
                JSONObject part=parts.getJSONObject(i);int pg=part.getInt("page");
                JSONArray boxes=part.getJSONArray("boxes");
                if(pg<0||pg>=1000000||boxes.length()==0||boxes.length()>5000)throw new IOException("批注范围异常");
                for(int k=0;k<boxes.length();k++){
                    JSONArray r=boxes.getJSONArray(k);
                    if(!(r.getDouble(0)>=0&&r.getDouble(1)>=0&&r.getDouble(2)<=1&&r.getDouble(3)<=1&&r.getDouble(2)>r.getDouble(0)&&r.getDouble(3)>r.getDouble(1)))throw new IOException("坐标异常");
                }
            }
        }
        if(!id.equals("view")&&(!id.equals(v.optString("id"))||!id.matches("[\\w.-]{1,100}")))throw new IOException("记录编号异常");
    }
    String restore(InputStream in)throws Exception{
        byte[] json=null;String sum=null;long total=0;
        HashMap<String,File> pics=new HashMap<>();
        try(ZipInputStream z=new ZipInputStream(in)){
            for(ZipEntry e;(e=z.getNextEntry())!=null;){
                String name=e.getName();
                if(name.equals("records.json")&&json==null)json=bytes(z,16<<20);
                else if(name.equals("sha256.txt")&&sum==null)sum=new String(bytes(z,100),"UTF-8").trim();
                else if(name.matches("photos/[a-f0-9]{64}")&&!pics.containsKey(name.substring(7))){
                    String k=name.substring(7);
                    if(pics.size()>=5000)throw new IOException("附件太多");
                    File tmp=File.createTempFile("pic",".tmp",app.getCacheDir());pics.put(k,tmp);
                    MessageDigest md=MessageDigest.getInstance("SHA-256");
                    try(DigestOutputStream out=new DigestOutputStream(new FileOutputStream(tmp),md)){
                        total+=copy(z,out,Math.min(12L<<20,(512L<<20)-total));
                    }
                    if(!hex(md.digest()).equals(k))throw new IOException("附件校验失败");
                }else throw new IOException("不是有效的阅读备份");
            }
            if(json==null||!digest(json).equals(sum))throw new IOException("备份校验失败");
            JSONObject root=parse(new String(json,"UTF-8"));
            if(root.getInt("format")!=1)throw new IOException("备份版本不兼容");
            JSONArray data=root.getJSONArray("items");int added=0;
            db.beginTransaction();
            try{
                for(int i=0;i<data.length();i++){
                    JSONObject item=data.getJSONObject(i),v=item.getJSONObject("value");
                    String key=item.getString("book"),id=item.getString("id");
                    if(!key.matches("[a-f0-9]{64}")||"book".equals(id)||v.toString().length()>250000)throw new IOException("备份内容异常");
                    validate(v,id);
                    JSONArray photos=v.optJSONArray("photos");
                    if(photos!=null)for(int j=0;j<photos.length();j++)if(!pics.containsKey(photos.getString(j)))throw new IOException("缺少附件");
                    if(get(key,id)==null){put(key,id,v);added++;}
                }
                for(String p:pics.keySet())if(!photo(p).exists()&&!pics.get(p).renameTo(photo(p)))throw new IOException("图片写入失败");
                db.setTransactionSuccessful();
            }finally{db.endTransaction();}
            return "已补入 "+added+" 条，保留已有 "+(data.length()-added)+" 条";
        }finally{for(File f:pics.values())f.delete();}
    }
}
