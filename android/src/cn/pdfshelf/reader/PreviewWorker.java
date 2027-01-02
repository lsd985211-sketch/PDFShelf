package cn.pdfshelf.reader;

import java.io.File;
import java.util.concurrent.*;
import com.artifex.mupdf.fitz.Document;
import com.artifex.mupdf.fitz.Page;

// Own a separate document. Only this executor accesses it, never the UI,
// text extraction, annotation or full-resolution workers.
final class PreviewWorker {
    final ExecutorService executor=Executors.newSingleThreadExecutor(r->new Thread(r,"ShelfPreview"));
    private Document document;
    volatile boolean ready,disabled;
    PreviewWorker(File file,String password){
        executor.execute(()->{
            try{
                if(disabled)return;
                document=Engine.open(file,password);
                ready=!disabled;
            }catch(Exception|OutOfMemoryError|LinkageError e){disabled=true;}
        });
    }
    Reader.Tile render(int index,int target,int budget){
        if(!ready)return null;
        try{
            Page page=document.loadPage(index);
            try{return Reader.Tile.render(page,target,budget);}
            finally{page.destroy();}
        }catch(RuntimeException|OutOfMemoryError|LinkageError ignored){return null;}
    }
    android.graphics.Bitmap figure(int page,Figure item,boolean small){
        return ready&&!disabled?Engine.figure(document,page,item,small):null;
    }
    void close(){
        disabled=true;ready=false;
        executor.execute(()->{if(document!=null)document.destroy();document=null;});
        executor.shutdown();
    }
}
