package cn.pdfshelf.reader;

import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import com.artifex.mupdf.fitz.Document;
import java.io.File;
import java.util.Arrays;
import java.util.Comparator;

// Disposable, private, per-content cache. Only accessed on the search executor.
// Commit small batches so a stopped search can resume at the first missing page.
final class PageIndex implements AutoCloseable {
    private SQLiteDatabase db;
    private int pending;
    private static File path(File dir,String book){return new File(dir,"text-v1-"+book+".db");}
    static void remove(File dir,String book){
        if(book.matches("[0-9a-f]{64}"))SQLiteDatabase.deleteDatabase(path(dir,book));
    }
    PageIndex(File dir,String book,Document doc,String password){
        try{
            if(!password.isEmpty()||doc.needsPassword()||!doc.hasPermission(Document.PERMISSION_COPY))return;
            String enc=doc.getMetaData(Document.META_ENCRYPTION);
            if(enc!=null&&!enc.isEmpty()&&!"None".equalsIgnoreCase(enc))return;
            File file=path(dir,book);
            File[] others=dir.listFiles((d,n)->n.matches("text-v1-[0-9a-f]{64}\\.db")&&!n.equals(file.getName()));
            if(others!=null){
                Arrays.sort(others,Comparator.comparingLong(File::lastModified).reversed());
                long used=file.length();
                for(File f:others)if((used+=f.length())>(128L<<20))SQLiteDatabase.deleteDatabase(f);
            }
            db=SQLiteDatabase.openOrCreateDatabase(file,null);
            db.execSQL("CREATE TABLE IF NOT EXISTS pages(n INTEGER PRIMARY KEY, raw TEXT, folded TEXT)");
            file.setLastModified(System.currentTimeMillis());
        }catch(RuntimeException unavailable){disable();}
    }
    String[] get(int page){
        if(db==null)return null;
        try(Cursor c=db.rawQuery("SELECT raw,folded FROM pages WHERE n=?",new String[]{String.valueOf(page)})){
            if(c.moveToFirst())return new String[]{c.getString(0),c.getString(1)};
        }catch(RuntimeException unusable){disable();}
        return null;
    }
    void put(int page,String raw,String folded){
        // Stay well below the Android cursor window size, even for CJK pages.
        if(db==null||raw.length()+folded.length()>300000)return;
        try{
            if(pending==0)db.beginTransaction();
            db.execSQL("INSERT OR REPLACE INTO pages VALUES(?,?,?)",new Object[]{page,raw,folded});
            if(++pending>=24)flush();
        }catch(RuntimeException full){disable();}
    }
    private void flush(){
        if(pending>0){db.setTransactionSuccessful();db.endTransaction();pending=0;}
    }
    private void disable(){
        if(db==null)return;
        try{if(db.inTransaction())db.endTransaction();}catch(RuntimeException ignored){}
        try{db.close();}catch(RuntimeException ignored){}
        db=null;
    }
    public void close(){
        if(db!=null)try{flush();}catch(RuntimeException ignored){}finally{disable();}
    }
}
