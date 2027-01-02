package cn.pdfshelf.reader;

import android.content.*;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import java.io.*;
import java.util.UUID;

/** Only the latest explicitly copied PNG is exposed, via a temporary read grant. */
public final class ImageClip extends ContentProvider {
    static final String AUTH="cn.pdfshelf.reader.clip";
    static File next(Context c){
        return new File(c.getCacheDir(),"clip-"+UUID.randomUUID()+".png");
    }
    static void clean(Context c,File keep){
        File[] entries=c.getCacheDir().listFiles();
        if(entries!=null)for(File f:entries)if(f.getName().matches("clip-[a-f0-9-]{36}\\.png")
            && !f.equals(keep)&&(keep!=null||System.currentTimeMillis()-f.lastModified()>3600000L))f.delete();
    }
    static void publish(Context c,File f){
        Uri uri=new Uri.Builder().scheme("content").authority(AUTH).appendPath(f.getName()).build();
        ClipData data=ClipData.newUri(c.getContentResolver(),"PDF 书架图片",uri);
        android.os.PersistableBundle extras=new android.os.PersistableBundle();
        extras.putBoolean("android.content.extra.IS_SENSITIVE",true);
        data.getDescription().setExtras(extras);
        c.getSystemService(ClipboardManager.class).setPrimaryClip(data);
    }
    private File resolve(Uri uri){
        String name=uri.getLastPathSegment();
        if(!AUTH.equals(uri.getAuthority())||uri.getPathSegments().size()!=1||name==null||
            !name.matches("clip-[a-f0-9-]{36}\\.png"))return null;
        File f=new File(getContext().getCacheDir(),name);
        return f.isFile()&&System.currentTimeMillis()-f.lastModified()<3600000L?f:null;
    }
    public boolean onCreate(){return true;}
    public String getType(Uri u){return resolve(u)==null?null:"image/png";}
    public ParcelFileDescriptor openFile(Uri u,String mode)throws FileNotFoundException{
        File f=resolve(u);
        if(!"r".equals(mode)||f==null)throw new FileNotFoundException();
        return ParcelFileDescriptor.open(f,ParcelFileDescriptor.MODE_READ_ONLY);
    }
    public MatrixCursor query(Uri u,String[] columns,String selection,String[] args,String order){
        File f=resolve(u);if(f==null)return null;
        if(columns==null)columns=new String[]{OpenableColumns.DISPLAY_NAME,OpenableColumns.SIZE};
        MatrixCursor cursor=new MatrixCursor(columns);
        MatrixCursor.RowBuilder row=cursor.newRow();
        for(String col:columns)row.add(OpenableColumns.DISPLAY_NAME.equals(col)?"插图.png":
            OpenableColumns.SIZE.equals(col)?Long.valueOf(f.length()):null);
        return cursor;
    }
    public Uri insert(Uri u,ContentValues v){throw new UnsupportedOperationException();}
    public int update(Uri u,ContentValues v,String s,String[] args){throw new UnsupportedOperationException();}
    public int delete(Uri u,String s,String[] args){throw new UnsupportedOperationException();}
}
