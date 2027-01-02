package cn.pdfshelf.reader;

import android.app.*;
import android.os.*;
import android.content.*;
import android.content.res.Configuration;
import android.content.pm.*;
import android.graphics.*;
import android.graphics.drawable.*;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.text.*;
import android.view.*;
import android.view.inputmethod.EditorInfo;
import android.widget.*;
import android.util.LruCache;
import com.artifex.mupdf.fitz.Document;
import com.artifex.mupdf.fitz.Page;
import org.json.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.function.Consumer;
import static cn.pdfshelf.reader.Library.*;

public final class Main extends Activity {
    static final int PAPER=0xfff6f7f2,INK=0xff162f2d,MUTED=0xff607572,TEAL=0xff0c665d,MINT=0xffdfefe9,WHITE=Color.WHITE;
    static final int MATCH=-1,WRAP=-2;
    static final int IMPORT=10,BACKUP=11,RESTORE=12,PDF=13,MD=14,PHOTO=15,FOLDER=17;
    final Handler ui=new Handler(Looper.getMainLooper());
    final ExecutorService worker=Executors.newSingleThreadExecutor();
    final ExecutorService searcher=Executors.newSingleThreadExecutor();
    Library library;SharedPreferences prefs;
    LinearLayout root,header,footer,topBar,toolBar,bottomBar,searchBar,side,body,selectionBar;
    TextView indicator,returnLabel,titleText;
    GridView grid;
    ArrayList<JSONObject> books;
    String key,title,password="",filter="",category="";
    Reader reader;boolean eye,skipTables=true,bars=true,wide,busy;
    ChapterTree tree;
    ArrayList<Engine.Chapter> chapters=new ArrayList<>();
    ArrayDeque<JSONObject> back=new ArrayDeque<>(),forward=new ArrayDeque<>(),undo=new ArrayDeque<>();
    JSONObject origin;
    int previousPanel=-2;
    ListView navList;
    int navType=-1,selectedChapter=-1;
    // One document per cache. An old cancelled query cannot populate the next book.
    static class TextCache extends LruCache<Integer,String>{
        TextCache(){super(4<<20);}
        protected int sizeOf(Integer k,String s){return 48+2*s.length();}
    }
    TextCache pageText=new TextCache();
    int panel=-1,scope=0,current=-1;
    String query="";
    ArrayList<Search.Hit> results=new ArrayList<>();
    volatile int generation;
    boolean searching;
    int scannedPages;
    TextView progress;
    Runnable updateResults;
    final HashMap<Integer,List<Search.Hit>> hitsByPage=new HashMap<>();
    final LruCache<Integer,Bitmap> thumbs=new LruCache<Integer,Bitmap>((int)Math.min(10L<<20,Runtime.getRuntime().maxMemory()/24)){
        protected int sizeOf(Integer page,Bitmap image){return image.getAllocationByteCount();}
    };
    Consumer<List<Uri>> attach;
    int dp(float n){return Math.round(n*getResources().getDisplayMetrics().density);}
    void toast(String s){Toast.makeText(this,s,Toast.LENGTH_SHORT).show();}
    void error(Throwable e){toast("未完成 · "+(e.getMessage()==null?"请检查文件和可用空间":e.getMessage()));}
    LinearLayout row(){LinearLayout v=new LinearLayout(this);v.setGravity(Gravity.CENTER_VERTICAL);return v;}
    LinearLayout col(){LinearLayout v=row();v.setOrientation(LinearLayout.VERTICAL);v.setGravity(Gravity.START);return v;}
    void pad(View v,int x,int y){v.setPadding(dp(x),dp(y),dp(x),dp(y));}
    void flex(LinearLayout h,View v){h.addView(v,h.getOrientation()==0?new LinearLayout.LayoutParams(0,WRAP,1):new LinearLayout.LayoutParams(MATCH,0,1));}
    GradientDrawable bg(int c,int radius){GradientDrawable d=new GradientDrawable();d.setColor(c);d.setCornerRadius(dp(radius));return d;}
    TextView text(String s,int size,int c){
        TextView t=new TextView(this);t.setText(s);t.setTextColor(c);t.setTextSize(size);t.setGravity(Gravity.CENTER_VERTICAL);t.setLineSpacing(dp(2),1);return t;
    }
    TextView bold(String s,int size,int c){TextView t=text(s,size,c);t.setTypeface(Typeface.DEFAULT,Typeface.BOLD);return t;}
    TextView btn(String s,View.OnClickListener click){
        TextView v=bold(s,14,TEAL);v.setGravity(Gravity.CENTER);v.setMinHeight(dp(48));v.setMinWidth(dp(48));pad(v,10,5);
        v.setBackground(new RippleDrawable(android.content.res.ColorStateList.valueOf(0x30268576),null,bg(surface(),12)));v.setOnClickListener(click);return v;
    }
    TextView primary(String s,View.OnClickListener click){TextView v=btn(s,click);v.setTextColor(WHITE);v.setBackground(bg(TEAL,14));pad(v,17,6);return v;}
    EditText field(String hint,String value){
        EditText v=new EditText(this);v.setTextSize(16);v.setTextColor(INK);v.setHintTextColor(MUTED);v.setHint(hint);v.setText(value);v.setSingleLine(true);v.setMinHeight(dp(48));pad(v,14,9);v.setBackground(bg(eye?0xffcfe5cb:0xffebefea,12));return v;
    }
    void watch(EditText t,Consumer<String> update){
        t.addTextChangedListener(new TextWatcher(){
            public void beforeTextChanged(CharSequence s,int st,int c,int a){}
            public void afterTextChanged(Editable e){update.accept(e.toString());}
            public void onTextChanged(CharSequence s,int st,int b,int c){}
        });
    }
    void line(LinearLayout l){View v=new View(this);v.setBackgroundColor(0xffdfe7e2);l.addView(v,MATCH,dp(1));}
    void menu(String title,String[] labels,Consumer<Integer> on){
        alert().setTitle(title).setItems(labels,(d,i)->on.accept(i)).setNegativeButton("取消",null).show();
    }
    AlertDialog.Builder form(String name,View v){
        LinearLayout h=col();pad(h,20,14);h.addView(v,MATCH,WRAP);ScrollView sc=new ScrollView(this);sc.addView(h);
        return alert().setTitle(name).setView(sc).setNegativeButton("取消",null);
    }
    void prompt(String label,String initial,Consumer<String> fn){
        EditText t=field(label,initial);t.selectAll();form(label,t).setPositiveButton("确定",(d,i)->{String s=t.getText().toString().trim();if(!s.isEmpty())fn.accept(s);}).show();
    }
    void confirm(String label,String message,Runnable done){
        alert().setTitle(label).setMessage(message).setPositiveButton("确定",(d,i)->done.run()).setNegativeButton("取消",null).show();
    }
    public void onCreate(Bundle state){
        super.onCreate(state);worker.execute(()->ImageClip.clean(this,null));
        library=new Library(this);prefs=getSharedPreferences("reader",MODE_PRIVATE);skipTables=prefs.getBoolean("skip",true);
        root=col();root.setBackgroundColor(PAPER);setContentView(root);
        if(Build.VERSION.SDK_INT>=30){
            getWindow().setDecorFitsSystemWindows(false);
            root.setOnApplyWindowInsetsListener((v,i)->{
                android.graphics.Insets b=i.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout()|WindowInsets.Type.ime());
                v.setPadding(b.left,b.top,b.right,b.bottom);return i;
            });
        }
        shelf();
        if(state!=null&&state.getString("key")!=null)open(state.getString("key"),"");
        else if(state==null&&(getIntent().getFlags()&Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY)==0)receive(getIntent());
    }
    // A single reader owns the live progress. Do not replace a note editor,
    // a password prompt, or a transfer already in progress.
    final ArrayDeque<Runnable> incoming=new ArrayDeque<>();
    final Runnable deliver=this::deliverNext;
    boolean resumed;
    protected void onNewIntent(Intent intent){
        super.onNewIntent(intent);
        receive(intent);
    }
    protected void onPostResume(){
        super.onPostResume();resumed=true;ui.post(deliver);
    }
    void scheduleOpen(Runnable action){
        if(incoming.size()>=12){toast("还有多份文件在等待，请稍后再试");return;}
        incoming.addLast(action);ui.post(deliver);
    }
    void deliverNext(){
        ui.removeCallbacks(deliver);
        if(incoming.isEmpty()||isFinishing()||isDestroyed()||!resumed||!hasWindowFocus())return;
        if(!busy)incoming.removeFirst().run();
        if(!incoming.isEmpty())ui.postDelayed(deliver,120);
    }
    void chooseAgain(){
        alert().setTitle("请重新选择 PDF")
            .setMessage("没有收到可读取的 PDF。可以在系统文件选择器中直接选取原文件。")
            .setPositiveButton("选择 PDF",(d,i)->pick(IMPORT)).setNegativeButton("取消",null).show();
    }
    void receive(Intent intent){
        if(intent==null)return;
        String action=intent.getAction();
        try{
            if(Intent.ACTION_VIEW.equals(action)||Intent.ACTION_SEND.equals(action)||Intent.ACTION_SEND_MULTIPLE.equals(action)){
                List<Uri> files=selectedFiles(intent,true);
                if(files.isEmpty())scheduleOpen(this::chooseAgain);
                else scheduleOpen(()->importBooks(files));
            }else if(Intent.ACTION_MAIN.equals(action)){
                String k=intent.getStringExtra("book");
                if(k!=null&&k.matches("[0-9a-f]{64}"))scheduleOpen(()->open(k,""));
            }
        }catch(RuntimeException ignored){scheduleOpen(this::chooseAgain);}
        // Never replay a temporary URI on launcher re-entry.
        setIntent(new Intent(this,Main.class).setAction(Intent.ACTION_MAIN));
    }
    public void onConfigurationChanged(Configuration c){
        super.onConfigurationChanged(c);
        if(jumpDialog!=null)jumpDialog.resize();
        if(reader!=null){Reader active=reader;active.interruptGesture();JSONObject state=active.state();buildReader();active.post(()->{if(reader==active)active.restore(state);});}
        else shelf();
    }
    protected void onSaveInstanceState(Bundle s){super.onSaveInstanceState(s);if(reader!=null)s.putString("key",key);}
    public void onTrimMemory(int level){
        super.onTrimMemory(level);
        if(level>=TRIM_MEMORY_RUNNING_LOW){
            thumbs.evictAll();covers.evictAll();pageText.evictAll();
            if(reader!=null)reader.releaseMemory();
            if(reader!=null&&!worker.isShutdown())worker.execute(()->com.artifex.mupdf.fitz.Context.shrinkStore(25));
        }
    }
    protected void onPause(){resumed=false;ui.removeCallbacks(deliver);stopPaging();if(reader!=null){reader.interruptGesture();status();}save();super.onPause();}
    protected void onDestroy(){incoming.clear();ui.removeCallbacks(deliver);if(reader!=null)closeDoc();generation++;worker.execute(()->library.db.close());worker.shutdown();searcher.shutdownNow();coverLoader.shutdownNow();super.onDestroy();}
    AlertDialog.Builder alert(){
        return eye?new AlertDialog.Builder(this,R.style.EyeDialog):new AlertDialog.Builder(this);
    }
    int surface(){return eye?0xffebf6e5:WHITE;}
    int accentSurface(){return eye?0xffc1dfbe:MINT;}
    boolean defaultEye(){return prefs.getBoolean("eye",false);}
    int paper(){return eye?0xffdfefdb:PAPER;}
    void bookMode(int mode){
        SharedPreferences.Editor change=prefs.edit();
        if(mode<0)change.remove(key+".display");else change.putInt(key+".display",mode);
        change.apply();loadMode();
        // Recreate also the button drawables, side panels and search controls.
        buildReader();reader.invalidate();
    }
    void loadMode(){
        int mode=prefs.getInt(key+".display",-1);
        eye=ReadingRules.eye(defaultEye(),mode>=0,mode==1);
    }
    void systemBars(){
        Window w=getWindow();
        w.setStatusBarColor(paper());w.setNavigationBarColor(paper());
    }
    void shelf(){
        eye=defaultEye();systemBars();
        wide=getResources().getConfiguration().screenWidthDp>=720;
        root.removeAllViews();root.setBackgroundColor(paper());
        LinearLayout h=row();pad(h,wide?30:16,14);
        flex(h,bold("PDF 书架",wide?25:21,INK));
        TextView mode=btn(eye?"默认护眼 ✓":"默认普通",v->{
            int first=grid.getFirstVisiblePosition();
            int y=grid.getChildCount()==0?0:grid.getChildAt(0).getTop()-grid.getPaddingTop();
            prefs.edit().putBoolean("eye",!eye).remove("dark").apply();
            shelf();grid.setSelectionFromTop(first,y);
        });
        pad(mode,7,3);mode.setTextSize(13);mode.setBackground(bg(eye?0xffc1dfbe:WHITE,12));
        h.addView(mode);h.addView(btn("管理",v->manage()));root.addView(h,MATCH,WRAP);
        LinearLayout find=row();pad(find,wide?30:16,2);EditText f=field("搜索书名或分类",filter);flex(find,f);
        find.addView(btn(category.isEmpty()?"全部 ▾":category+" ▾",v->categories()));root.addView(find,MATCH,WRAP);
        LinearLayout cap=row();pad(cap,wide?30:16,10);indicator=bold("",14,MUTED);flex(cap,indicator);cap.addView(btn("最近阅读 ↓",v->sort()));root.addView(cap,MATCH,WRAP);
        grid=new GridView(this);grid.setNumColumns(GridView.AUTO_FIT);grid.setColumnWidth(dp(wide?160:138));grid.setStretchMode(GridView.STRETCH_COLUMN_WIDTH);
        grid.setHorizontalSpacing(dp(18));grid.setVerticalSpacing(dp(22));pad(grid,wide?30:16,2);grid.setClipToPadding(false);grid.setSelector(new ColorDrawable(Color.TRANSPARENT));
        flex(root,grid);
        grid.setOnItemClickListener((p,v,i,id)->open(books.get(i).optString("key"),""));
        grid.setOnItemLongClickListener((p,v,i,id)->{bookMenu(books.get(i));return true;});
        LinearLayout empty=col();pad(empty,32,24);empty.setGravity(Gravity.CENTER);
        ImageView icon=new ImageView(this);icon.setImageResource(R.drawable.book);empty.addView(icon,dp(78),dp(78));
        TextView t=bold("从一本 PDF 开始",22,INK);pad(t,0,14);empty.addView(t);
        TextView tip=text("在文件管理器点 PDF，选择「PDF 书架」。\n阅读和批注都保存在本机。",15,MUTED);tip.setGravity(Gravity.CENTER);empty.addView(tip);
        empty.addView(btn("打开示例书 · 微观图谱",v->sample()));
        flex(root,empty);grid.setEmptyView(empty);
        LinearLayout add=row();pad(add,16,9);add.setBackgroundColor(eye?0xffebf6e5:WHITE);
        TextView folder=btn("按文件夹添加",v->pick(FOLDER));pad(folder,8,0);folder.setTextSize(13);
        add.addView(folder);add.addView(new View(this),dp(8),1);
        TextView files=primary("打开 PDF",v->pick(IMPORT));files.setContentDescription("打开 PDF，支持多选并添加到书架");pad(files,5,0);flex(add,files);
        root.addView(add,MATCH,WRAP);
        watch(f,s->{filter=s;refresh();});refresh();
    }
    final ExecutorService coverLoader=Executors.newSingleThreadExecutor();
    final LruCache<String,Bitmap> covers=new LruCache<String,Bitmap>((int)Math.min(6L<<20,Runtime.getRuntime().maxMemory()/32)){
        protected int sizeOf(String key,Bitmap image){return image.getAllocationByteCount();}
    };
    void bindCover(ImageView view,String book){
        view.setTag(book);
        Bitmap cached=covers.get(book);
        if(cached!=null){view.setImageBitmap(cached);return;}
        view.setImageResource(R.drawable.book);
        // The grid may request the same cell repeatedly during measurement.
        // Only load attached cells and drop queued reads after a rebind.
        view.post(()->{
            if(isDestroyed()||!view.isAttachedToWindow()||!book.equals(view.getTag()))return;
            coverLoader.execute(()->{
                try{
                    Bitmap b=covers.get(book);
                    if(b==null){
                        b=BitmapFactory.decodeFile(library.cover(book).getPath());
                        if(b==null)return;
                        covers.put(book,b);
                    }
                    Bitmap image=b;
                    ui.post(()->{
                        if(!isDestroyed()&&view.isAttachedToWindow()&&book.equals(view.getTag()))view.setImageBitmap(image);
                    });
                }catch(RuntimeException|OutOfMemoryError ignored){}
            });
        });
    }
    void refresh(){
        if(reader!=null||grid==null)return;
        books=library.list(null);
        String term=filter.toLowerCase(Locale.ROOT).trim();
        books.removeIf(o->(!category.isEmpty()&&!category.equals(o.optString("group")))||!(o.optString("name")+" "+o.optString("group")).toLowerCase(Locale.ROOT).contains(term));
        if(prefs.getBoolean("abc",false))Collections.sort(books,(a,b)->a.optString("name").compareToIgnoreCase(b.optString("name")));
        indicator.setText("我的藏书   ·   "+books.size()+" 本");
        ((TextView)((LinearLayout)indicator.getParent()).getChildAt(1)).setText(prefs.getBoolean("abc",false)?"按书名 ↓":"最近阅读 ↓");
        grid.setAdapter(new BaseAdapter(){
            public int getCount(){return books.size();}
            public Object getItem(int i){return books.get(i);}
            public long getItemId(int i){return i;}
            public View getView(int i,View reuse,ViewGroup parent){
                JSONObject b=books.get(i);String k=b.optString("key");
                LinearLayout card=reuse instanceof LinearLayout?(LinearLayout)reuse:col();
                if(card.getChildCount()==0){
                    ImageView cover=new ImageView(Main.this);cover.setBackground(bg(0xffe3ebe5,8));
                    cover.setScaleType(ImageView.ScaleType.FIT_CENTER);cover.setClipToOutline(true);
                    card.addView(cover,MATCH,dp(wide?211:186));
                    TextView name=bold("",16,INK);name.setMaxLines(2);name.setEllipsize(TextUtils.TruncateAt.END);
                    name.setPadding(0,dp(8),0,dp(4));card.addView(name);
                    TextView p=text("",12,MUTED);p.setSingleLine();card.addView(p);
                    card.addView(new ProgressBar(Main.this,null,android.R.attr.progressBarStyleHorizontal),MATCH,dp(13));
                }
                bindCover((ImageView)card.getChildAt(0),k);
                ((TextView)card.getChildAt(1)).setText(b.optString("name"));
                JSONObject pos=library.get(k,"view");int all=b.optInt("pages",1);int page=pos==null?0:1+pos.optInt("pos");
                ((TextView)card.getChildAt(2)).setText((page==0?"未读":page+" / "+all+" 页")+"   "+b.optString("group"));
                ((ProgressBar)card.getChildAt(3)).setProgress(page*100/Math.max(all,1));
                return card;
            }
        });
    }
    void categories(){
        LinkedHashSet<String> tags=new LinkedHashSet<>();tags.add("全部");
        for(JSONObject b:library.list(null))if(!b.optString("group").isEmpty())tags.add(b.optString("group"));
        String[] names=tags.toArray(new String[0]);menu("按分类浏览",names,i->{category=i==0?"":names[i];shelf();});
    }
    void sort(){prefs.edit().putBoolean("abc",!prefs.getBoolean("abc",false)).apply();refresh();}
    void bookMenu(JSONObject b){
        if(busy)return;
        String k=b.optString("key");
        menu(b.optString("name"),new String[]{"重命名","设置分类","添加到主屏幕","移出书架"},i->{
            if(i==0||i==1){
                String attr=i==0?"name":"group";prompt(i==0?"书名":"分类名称",b.optString(attr),s->{library.put(k,"book",change(b,attr,s));refresh();});
            }else if(i==2){
                ShortcutManager sm=getSystemService(ShortcutManager.class);
                if(sm!=null&&sm.isRequestPinShortcutSupported()){
                    Intent it=new Intent(this,Main.class).setAction(Intent.ACTION_MAIN).putExtra("book",k);
                    sm.requestPinShortcut(new ShortcutInfo.Builder(this,k).setShortLabel(b.optString("name")).setIntent(it).setIcon(Icon.createWithResource(this,R.drawable.book)).build(),null);
                }else toast("当前桌面不支持固定快捷方式");
            }else confirm("移出书架","移除应用内的 PDF 副本，保留笔记和进度。原文件不受影响。",()->{
                library.remove(k,"book");covers.remove(k);library.pdf(k).delete();library.cover(k).delete();
                searcher.execute(()->PageIndex.remove(getCacheDir(),k));refresh();
            });
        });
    }
    void sample(){
        if(!busy&&reader==null)importBooks(Collections.singletonList(null));
    }
    void manage(){
        if(busy)return;
        menu("书架管理",new String[]{"备份全部阅读数据","导入安卓备份或已转换的电脑版备份","操作指南","版本与许可","打开示例书 · 微观图谱"},i->{
            if(i==4)sample();else if(i==0)pick(BACKUP);
            else if(i==1)confirm("补入阅读记录","只补入缺失记录，已有进度和同编号批注不覆盖。原 PDF 需要另行导入。",()->pick(RESTORE));
            else if(i==2)info("操作指南","从文件管理器打开 PDF，选择「PDF 书架」。也可点书架底部「打开 PDF」，长按文件可多选。也可在文件管理器分享 PDF 到书架，或按文件夹勾选。导入会在应用内保留副本。长按封面可改名、分类或固定到桌面。\n\n单击插图查看，点击底部页码跳转。上下滑动连续阅读，双击或双指缩放。点左右边缘翻页，点中央隐藏工具栏。长按并拖动选字，靠近上下边缘停住可跨页，移回正文即停。扫描页可用框选。批注可从相册多选图片或粘贴图片。目录点箭头收放，点标题跳转。\n\n阅读备份包含进度、书签、笔记和配图，不含原书。卸载前请先备份。");
            else try(InputStream in=getAssets().open("LICENSE.txt")){info("PDF 书架 · 1.1.0","正式版  ·  MuPDF 1.28.5\n© Artifex Software, Inc.\nAGPL-3.0-or-later，源代码随安装包提供。\n\n"+new String(bytes(in,100000),"UTF-8"));}catch(Exception e){error(e);}
        });
    }
    void info(String name,String message){alert().setTitle(name).setMessage(message).setPositiveButton("知道了",null).show();}
    // Only consume caller-granted content URIs. Never resolve raw filesystem paths.
    static List<Uri> selectedFiles(Intent it,boolean shared){
        LinkedHashSet<Uri> files=new LinkedHashSet<>();
        try{
            // A VIEW request opens exactly the requested document. Extra
            // ClipData items may carry companion grants and are not books.
            if(shared&&Intent.ACTION_VIEW.equals(it.getAction())){
                Uri u=it.getData();
                if(u==null&&it.getClipData()!=null&&it.getClipData().getItemCount()==1)
                    u=it.getClipData().getItemAt(0).getUri();
                return readableDocument(u)?Collections.singletonList(u):Collections.emptyList();
            }
            ClipData clip=it.getClipData();
            if(clip!=null)for(int i=0;i<clip.getItemCount();i++)files.add(clip.getItemAt(i).getUri());
            if(shared&&Intent.ACTION_SEND_MULTIPLE.equals(it.getAction())){
                ArrayList<Uri> list=it.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
                if(list!=null)for(Object u:list)if(u instanceof Uri)files.add((Uri)u);
            }else if(shared&&Intent.ACTION_SEND.equals(it.getAction())){
                Object u=it.getParcelableExtra(Intent.EXTRA_STREAM);
                if(u instanceof Uri)files.add((Uri)u);
            }
            if(files.isEmpty()||!shared||Intent.ACTION_VIEW.equals(it.getAction()))files.add(it.getData());
        }catch(RuntimeException ignored){}
        files.removeIf(u->u==null||!"content".equals(u.getScheme())||shared&&!readableDocument(u));
        return new ArrayList<>(files);
    }
    static boolean readableDocument(Uri uri){
        if(uri==null||!"content".equals(uri.getScheme()))return false;
        String authority=uri.getAuthority();
        return authority!=null&&!authority.isEmpty()&&!authority.contains("@")&&
               !ImageClip.AUTH.equalsIgnoreCase(authority);
    }
    void chooseFolder(Uri treeUri){
        if(busy||reader!=null)return;
        busy=true;indicator.setText("正在查找此文件夹中的 PDF…");
        worker.execute(()->{
            try{
                Uri children=DocumentsContract.buildChildDocumentsUriUsingTree(treeUri,DocumentsContract.getTreeDocumentId(treeUri));
                String[] columns={"document_id","_display_name","mime_type"};
                ArrayList<Uri> uris=new ArrayList<>();ArrayList<String> labels=new ArrayList<>();
                try(android.database.Cursor c=getContentResolver().query(children,columns,null,null,null)){
                    if(c==null)throw new IOException("无法打开这个文件夹");
                    while(c.moveToNext()){
                        String name=c.getString(1),mime=c.getString(2);
                        if(DocumentsContract.Document.MIME_TYPE_DIR.equals(mime))continue;
                        if(!"application/pdf".equals(mime)&&(name==null||!name.toLowerCase(Locale.ROOT).endsWith(".pdf")))continue;
                        uris.add(DocumentsContract.buildDocumentUriUsingTree(treeUri,c.getString(0)));
                        labels.add(name==null?"未命名 PDF":name);
                    }
                }
                ui.post(()->{
                    if(isDestroyed()||isFinishing())return;
                    busy=false;refresh();
                    int count=uris.size();
                    if(count==0){toast("此文件夹没有 PDF，请直接选择放书的子文件夹");return;}
                    boolean[] checked=new boolean[count];Arrays.fill(checked,true);
                    AlertDialog d=alert().setTitle("添加书籍 · "+count+" 本")
                        .setMultiChoiceItems(labels.toArray(new String[0]),checked,(dialog,i,on)->checked[i]=on)
                        .setPositiveButton("添加",null).setNeutralButton("全不选",null).setNegativeButton("取消",null).show();
                    Runnable update=()->{
                        int n=0;for(boolean b:checked)if(b)n++;
                        d.getButton(-1).setText("添加 ("+n+")");d.getButton(-1).setEnabled(n>0);
                        d.getButton(-3).setText(n==count?"全不选":"全选");
                    };
                    d.getListView().setOnItemClickListener((list,v,i,id)->{checked[i]=d.getListView().isItemChecked(i);update.run();});
                    d.getButton(-3).setOnClickListener(v->{
                        boolean all=d.getListView().getCheckedItemCount()!=count;
                        Arrays.fill(checked,all);
                        for(int j=0;j<count;j++)d.getListView().setItemChecked(j,all);
                        update.run();
                    });
                    d.getButton(-1).setOnClickListener(v->{
                        ArrayList<Uri> selected=new ArrayList<>();
                        for(int j=0;j<count;j++)if(checked[j])selected.add(uris.get(j));
                        d.dismiss();importBooks(selected);
                    });update.run();
                });
            }catch(Exception e){ui.post(()->{if(!isDestroyed()){busy=false;refresh();error(e);}});}
        });
    }
    void pick(int code){
        if(busy)return;
        if(code==FOLDER){
            try{startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE),FOLDER);}
            catch(ActivityNotFoundException e){pick(IMPORT);}
            return;
        }
        boolean write=code==BACKUP||code==PDF||code==MD;
        String mime=code==PHOTO?"image/*":code==IMPORT||code==PDF?"application/pdf":code==RESTORE?"*/*":"application/zip";
        Intent it=new Intent(write?Intent.ACTION_CREATE_DOCUMENT:Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(mime);
        if(code==IMPORT||code==PHOTO)it.putExtra(Intent.EXTRA_ALLOW_MULTIPLE,true);
        if(write)it.putExtra(Intent.EXTRA_TITLE,code==BACKUP?"PDF书架-阅读备份.zip":title+(code==PDF?"-批注.pdf":"-笔记.zip"));
        try{startActivityForResult(it,code);}catch(Exception e){error(e);}
    }
    protected void onActivityResult(int code,int result,Intent it){
        super.onActivityResult(code,result,it);
        if(code==PictureDialog.SAVE_IMAGE){
            if(result==RESULT_OK&&it!=null&&it.getData()!=null){
                if(picture!=null&&picture.isShowing())picture.write(it.getData());
                else toast("图片已关闭，请重新另存");
            }
            return;
        }
        if(code==PHOTO){
            Consumer<List<Uri>> add=attach;attach=null;
            if(result==RESULT_OK&&it!=null){
                if(add==null)toast("批注已关闭，请重新选择图片");else add.accept(selectedFiles(it,false));
            }
            return;
        }
        if(result!=RESULT_OK||it==null)return;
        if(code==IMPORT){importBooks(selectedFiles(it,false));return;}
        Uri uri=it.getData();
        if(uri==null)return;
        if(code==FOLDER){chooseFolder(uri);return;}
        if((code==PDF||code==MD)&&reader==null){toast("请重新打开书籍后导出");return;}
        final String k=key,name=title,pass=password;
        final Reader currentReader=reader;
        busy=true;toast("正在处理，请稍候");
        worker.execute(()->{
            File temp=null;
            try{
                String msg="已导出";
                if(code==RESTORE){
                    try(InputStream in=getContentResolver().openInputStream(uri)){msg=library.restore(in);}
                }else {
                    temp=File.createTempFile("export",code==PDF?".pdf":".zip",getCacheDir());
                    if(code==PDF)Engine.annotated(library.pdf(k),pass,temp,library.list(k));
                    else try(OutputStream out=new FileOutputStream(temp)){
                        if(code==BACKUP)library.backup(out);
                        else Engine.markdown(library,currentReader.doc,name,library.list(k),out);
                    }
                    try(InputStream in=new FileInputStream(temp);OutputStream out=getContentResolver().openOutputStream(uri,"wt")){copy(in,out,Long.MAX_VALUE);}
                }
                String done=msg;ui.post(()->{if(isDestroyed())return;busy=false;toast(done);if(reader==null)refresh();});
            }catch(Exception|OutOfMemoryError e){ui.post(()->{busy=false;error(e);});}
            finally{if(temp!=null)temp.delete();}
        });
    }
    void importBooks(List<Uri> uris){
        if(busy||uris.isEmpty())return;
        busy=true;
        if(reader==null)indicator.setText(uris.size()==1?"正在打开 PDF…":"正在添加 "+uris.size()+" 本…");
        else toast(uris.size()==1?"正在打开 PDF…":"正在添加到书架…");
        worker.execute(()->{
            int ok=0,added=0;String last="",reason="";boolean denied=false;
            int index=0;
            Document ready=null;
            for(Uri u:uris){
                int number=++index;
                if(uris.size()>1)ui.post(()->{if(!isDestroyed()&&reader==null)indicator.setText("正在添加 "+number+" / "+uris.size()+" 本…");});
                String k=null;
                try{
                    k=u==null?library.sample():library.cache(u,false,uris.size()==1?bytes->ui.post(()->{
                        if(!isDestroyed()&&reader==null&&busy)indicator.setText("正在导入 · "+(bytes>>20)+" MB");
                    }):null);
                    JSONObject b=library.get(k,"book");
                    if(b==null){
                        Document doc=Document.openDocument(library.pdf(k).getPath());
                        try{
                            if(!doc.isPDF())throw new IOException("无效的 PDF");
                            boolean locked=doc.needsPassword();
                            if(!locked){
                                if(doc.countPages()<1)throw new IOException("PDF 没有页面");
                                if(uris.size()>1)cover(k,doc);
                            }
                            library.put(k,"book",obj("key",k,"name",u==null?"微观图谱 · 细胞与结构":library.name(u),"pages",locked?0:doc.countPages()));
                            added++;
                            if(!locked&&uris.size()==1){ready=doc;doc=null;}
                        }finally{if(doc!=null)doc.destroy();}
                    }
                    last=k;ok++;
                }catch(Exception|OutOfMemoryError|LinkageError e){
                    if(k!=null&&library.get(k,"book")==null)library.pdf(k).delete();
                    denied=e instanceof SecurityException||e instanceof FileNotFoundException;
                    reason=e instanceof SecurityException?"来源未授权读取，请在书架点“打开 PDF”":String.valueOf(e.getMessage());
                }
            }
            int n=ok,fresh=added;String book=last,why=reason;boolean retry=denied;
            Document prepared=ready;
            ui.post(()->{
                if(isDestroyed()||isFinishing()){if(prepared!=null)prepared.destroy();return;}
                busy=false;
                if(reader==null){category="";filter="";if(uris.size()!=1||n!=1)refresh();}
                if(uris.size()==1){
                    if(prepared!=null&&resumed&&hasWindowFocus()){
                        openPrepared(book,"",prepared);return;
                    }
                    if(prepared!=null)prepared.destroy();
                    if(n==1)incoming.addFirst(()->open(book,""));
                    else if(retry)incoming.addFirst(this::chooseAgain);
                    else toast("未能打开 PDF · "+why);
                }else if(n!=uris.size())toast("成功 "+n+" 本，失败 "+(uris.size()-n)+" 本 · "+why);
                else toast("新增 "+fresh+" 本，已有 "+(n-fresh)+" 本");
                ui.post(deliver);
            });
        });
    }
    void cover(String k,Document doc){
        try(FileOutputStream out=new FileOutputStream(library.cover(k))){
            Bitmap b=Engine.thumbnail(doc,0);b.compress(Bitmap.CompressFormat.JPEG,88,out);b.recycle();
        }catch(Exception|OutOfMemoryError ignored){library.cover(k).delete();}
    }
    void open(String k,String pass){
        if(busy||k==null||!k.matches("[0-9a-f]{64}"))return;
        if(reader!=null&&k.equals(key)){toast("已在阅读这本书");return;}
        openPrepared(k,pass,null);
    }
    void openPrepared(String k,String pass,Document prepared){
        JSONObject b=library.get(k,"book");
        if(b==null||!library.pdf(k).isFile()){
            if(prepared!=null)prepared.destroy();
            toast("请重新导入原书");return;
        }
        busy=true;if(reader==null)indicator.setText("正在打开…");worker.execute(()->{
            try{
                Document d=prepared!=null?prepared:Engine.open(library.pdf(k),pass);
                int count;
                boolean canCopy;
                ArrayList<JSONObject> notes;
                JSONObject position;
                try{
                    count=d.countPages();
                    canCopy=d.hasPermission(Document.PERMISSION_COPY);
                    if(b.optInt("pages")!=count)library.put(k,"book",change(b,"pages",count));
                    notes=library.list(k);
                    position=library.get(k,"view");
                }catch(RuntimeException|OutOfMemoryError error){d.destroy();throw error;}
                ui.post(()->{
                    if(isDestroyed()||isFinishing()){d.destroy();return;}
                    if(reader!=null){
                        if(!resumed||!hasWindowFocus()){
                            d.destroy();busy=false;incoming.addFirst(()->open(k,pass));ui.post(deliver);return;
                        }
                        if(!saveProgress()){d.destroy();busy=false;return;}
                        closeDoc();
                    }
                    busy=false;password=pass;key=k;title=b.optString("name");loadMode();
                    chapters=new ArrayList<>();tree=new ChapterTree(new int[0],null,-1);
                    reader=new Reader(this,d,count);reader.canCopy=canCopy;reader.notes.addAll(notes);bars=true;
                    reader.initial(position);buildReader();ui.post(deliver);
                    Reader opened=reader;
                    // Fallback if the initial page is damaged or cannot be rendered.
                    opened.postDelayed(()->afterPaint(opened),1800);
                });
            }catch(Exception|LinkageError|OutOfMemoryError e){ui.post(()->{
                if(isDestroyed())return;busy=false;refresh();if("需要密码".equals(e.getMessage())){
                    EditText f=field("PDF 密码","");f.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_PASSWORD);
                    form(pass.isEmpty()?"打开加密文档":"密码不正确，请重试",f).setPositiveButton("打开",(d,i)->open(k,f.getText().toString())).show();
                }else error(e);
            });}
        });
    }

    Dialog outlineDialog;
    void afterPaint(Reader r){
        if(r!=reader||r.metadataStarted)return;
        r.metadataStarted=true;
        String book=key;
        worker.execute(()->{
            if(r.closed)return;
            ArrayList<Engine.Chapter> toc=new ArrayList<>();
            try{Engine.outline(r.doc,r.doc.loadOutline(),toc,0);}catch(RuntimeException|OutOfMemoryError ignored){}
            int[] levels=new int[toc.size()];
            for(int i=0;i<levels.length;i++)levels[i]=toc.get(i).level;
            ui.post(()->{
                if(r!=reader)return;
                chapters=toc;r.outlineReady=true;
                tree=new ChapterTree(levels,prefs.getString(book+".folds",null),chapterAt(r.pg));
                if(wide&&panel==0)fillSide();
                if(outlineDialog!=null&&outlineDialog.isShowing())
                    outlineDialog.setContentView(makePanel(0,outlineDialog));
            });
            if(!r.closed&&library.cover(book).length()==0)cover(book,r.doc);
        });
        r.postDelayed(r::startNumbers,850);
    }
    void buildReader(){
        Configuration config=getResources().getConfiguration();
        wide=config.screenWidthDp>=720&&config.screenHeightDp>=480;
        reader.interruptGesture();systemBars();
        if(reader.getParent()!=null)((ViewGroup)reader.getParent()).removeView(reader);
        root.removeAllViews();
        // Keep the document surface at a fixed size, even when the controls are hidden.
        FrameLayout stage=new FrameLayout(this);stage.setMotionEventSplittingEnabled(false);flex(root,stage);
        reader.cards.close();reader.cards.stage=stage;reader.cards.rebuild();
        body=row();stage.addView(body,MATCH,MATCH);
        header=col();footer=col();
        root.setBackgroundColor(paper());header.setBackgroundColor(paper());footer.setBackgroundColor(paper());
        header.setClickable(true);footer.setClickable(true);
        stage.addView(header,new FrameLayout.LayoutParams(MATCH,WRAP,Gravity.TOP));
        stage.addView(footer,new FrameLayout.LayoutParams(MATCH,WRAP,Gravity.BOTTOM));
        topBar=row();pad(topBar,5,1);
        topBar.addView(btn("‹ 书架",v->leave()));
        titleText=bold(title,16,INK);titleText.setSingleLine();titleText.setEllipsize(TextUtils.TruncateAt.END);flex(topBar,titleText);
        topBar.addView(btn("搜索",v->searchForm()));topBar.addView(btn("更多",v->more()));header.addView(topBar,MATCH,WRAP);
        toolBar=row();toolBar.setBackgroundColor(surface());String[] tabs={"目录","缩略图","书签","笔记","选字","框选"};
        for(int i=0;i<tabs.length;i++){
            int n=i;TextView v=btn(tabs[i],a->{if(n<4)showPanel(n);else startMode(n-3);});pad(v,1,0);flex(toolBar,v);
        }
        header.addView(toolBar,MATCH,WRAP);
        side=col();
        stage.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob)->fitSide());
        side.setBackgroundColor(surface());body.addView(side,dp(272),MATCH);
        body.addView(reader,new LinearLayout.LayoutParams(0,MATCH,1));reader.requestFocus();
        if(wide&&panel==-1)panel=0;
        if(wide&&panel>=0)fillSide();else side.setVisibility(View.GONE);
        searchBar=row();searchBar.setBackgroundColor(accentSurface());returnLabel=btn("",v->showPanel(4));returnLabel.setTextSize(13);pad(returnLabel,1,1);
        returnLabel.setOnLongClickListener(v->{jumpResult(null);return true;});
        returnLabel.setContentDescription("搜索结果列表，长按输入序号");
        flex(searchBar,returnLabel);
        searchBar.addView(btn("上一处",v->resultAt(current<0?-1:current-1)));searchBar.addView(btn("下一处",v->resultAt(current+1)));
        searchBar.addView(btn("返回原位",v->endSearch(true)));searchBar.addView(btn("从这里读",v->endSearch(false)));
        for(int i=1;i<5;i++){TextView b=(TextView)searchBar.getChildAt(i);b.setTextSize(12);pad(b,4,1);}
        progress=btn("",v->stopSearch());
        progress.setMinHeight(dp(36));progress.setTextSize(13);
        footer.addView(progress,MATCH,WRAP);
        footer.addView(searchBar,MATCH,WRAP);
        bottomBar=row();pad(bottomBar,4,1);
        TextView prevPage=pageButton("上一页",-1);
        prevPage.setTextSize(13);pad(prevPage,1,2);flex(bottomBar,prevPage);
        indicator=btn("",v->pageJump());indicator.setTextSize(13);pad(indicator,4,2);
        indicator.setBackground(bg(accentSurface(),13));indicator.setMinHeight(dp(48));
        bottomBar.addView(indicator,dp(wide?166:120),WRAP);
        TextView nextPage=pageButton("下一页",1);
        nextPage.setTextSize(13);pad(nextPage,1,2);flex(bottomBar,nextPage);
        TextView bookmark=btn("＋书签",v->addMark());bookmark.setTextSize(13);pad(bookmark,4,1);
        bottomBar.addView(bookmark);footer.addView(bottomBar,MATCH,WRAP);
        selectionBar=row();pad(selectionBar,4,1);selectionBar.setBackgroundColor(accentSurface());
        footer.addView(selectionBar,MATCH,WRAP);lastPage=-1;status();
    }
    Runnable heldStop;
    final Paging keys=new Paging();
    void stopPaging(){
        if(heldStop!=null)heldStop.run();
        keys.key=0;
    }
    public void onWindowFocusChanged(boolean focus){
        super.onWindowFocusChanged(focus);
        if(!focus)stopPaging();else ui.post(deliver);
    }
    public boolean onKeyUp(int code,KeyEvent e){
        if(keys.key==code){keys.key=0;return true;}
        return super.onKeyUp(code,e);
    }
    TextView pageButton(String name,int step){
        Reader r=reader;
        Runnable turn=()->{
            if(reader!=r||r.closed)return;
            int dest=r.pg+step;
            if(dest>=0&&dest<r.count&&!r.scrubbing&&!r.dragging)r.go(dest);
        };
        TextView button=btn(name,v->turn.run());
        button.setContentDescription(name+"，长按连续翻页");
        // DOWN is immediate. Only repeats wait for a painted page.
        class Repeat implements Runnable,View.OnTouchListener {
            final Paging clock=new Paging();
            int expected;
            void stop(){
                if(heldStop==cancel)heldStop=null;
                button.removeCallbacks(this);button.setPressed(false);
            }
            final Runnable cancel=this::stop;
            void step(boolean first){
                int before=r.pg;turn.run();
                expected=r.pg;
                if(before==expected||expected+step<0||expected+step>=r.count){stop();return;}
                long now=SystemClock.uptimeMillis();
                clock.turned(step,now,first);
                button.postDelayed(this,clock.waitMs(now,true));
            }
            public void run(){
                if(heldStop!=cancel||reader!=r||r.closed||r.scrubbing||r.dragging||r.pressed||
                   r.pg!=expected||!button.hasWindowFocus()||!button.isShown()){stop();return;}
                int wait=clock.waitMs(SystemClock.uptimeMillis(),r.canRepeat(step));
                if(wait>0)button.postDelayed(this,wait);else step(false);
            }
            public boolean onTouch(View v,MotionEvent e){
                int a=e.getActionMasked();
                if(a==MotionEvent.ACTION_DOWN){
                    if(r.scrubbing||r.dragging)return true;
                    stopPaging();heldStop=cancel;v.setPressed(true);v.drawableHotspotChanged(e.getX(),e.getY());
                    step(true);
                }else if(a!=MotionEvent.ACTION_MOVE||e.getX()<0||e.getY()<0||e.getX()>=v.getWidth()||e.getY()>=v.getHeight())stop();
                return true;
            }
        }
        button.setOnTouchListener(new Repeat());
        return button;
    }
    void fitSide(){
        if(!wide||panel<0)return;
        int top=bars?header.getHeight():0,bottom=bars?footer.getHeight():0;
        if(side.getPaddingTop()!=top||side.getPaddingBottom()!=bottom)side.setPadding(0,top,0,bottom);
    }
    void startMode(int mode){
        reader.cards.close();int next=reader.mode==mode?0:mode;
        reader.interruptGesture();reader.mode=next;bars=true;status();
    }
    boolean lastSelected;
    int lastPage=-1,lastMode,lastCurrent,lastSize,lastPanel;
    int chapterAt(int page){
        if(selectedChapter>=0&&selectedChapter<chapters.size()&&chapters.get(selectedChapter).page==page)return selectedChapter;
        int best=-1,closest=-1;
        for(int i=0;i<chapters.size();i++){
            int p=chapters.get(i).page;
            if(p<=page&&p>closest){best=i;closest=p;}
        }
        return best;
    }
    void focusNav(ListView list,int type){
        if(list==null||reader==null)return;
        int index=type==0?tree.position(chapterAt(reader.pg)):type==1?reader.pg:current;
        if(index<0)return;
        if(index<list.getFirstVisiblePosition()||index>=list.getLastVisiblePosition()){
            list.setSelectionFromTop(index,type==0&&index>0?dp(48):0);
        }else{
            for(int i=0;i<list.getChildCount();i++){
                View row=list.getChildAt(i);
                row.setBackgroundColor(i+list.getFirstVisiblePosition()==index?accentSurface():Color.TRANSPARENT);
            }
        }
    }
    final Runnable followPage=()->{
        if(reader!=null&&wide&&bars&&panel==navType&&navList!=null&&navList.isAttachedToWindow())focusNav(navList,navType);
    };
    void status(){
        if(reader==null||topBar==null)return;
        header.setVisibility(bars?View.VISIBLE:View.INVISIBLE);
        boolean selected=reader.pendingSelection!=null;
        footer.setVisibility(bars||selected?View.VISIBLE:View.INVISIBLE);
        selectionBar.setVisibility(selected?View.VISIBLE:View.GONE);
        if(!selected&&selectionBar.getChildCount()>0)selectionBar.removeAllViews();
        bottomBar.setVisibility(selected?View.GONE:View.VISIBLE);
        progress.setVisibility(searching&&!selected?View.VISIBLE:View.GONE);
        if(searching)progress.setText("查找中  "+scannedPages+" / "+reader.count+" 页　·　停止");
        searchBar.setVisibility(!selected&&origin!=null&&!results.isEmpty()?View.VISIBLE:View.GONE);
        side.setVisibility(wide&&panel>=0?View.VISIBLE:View.GONE);fitSide();
        if(selected==lastSelected&&lastPage==reader.pg&&lastMode==reader.mode&&lastCurrent==current&&lastSize==results.size()&&lastPanel==panel)return;
        if(wide&&panel==navType&&navList!=null&&(reader.pg!=lastPage||current!=lastCurrent||lastPanel!=panel)){
            ui.removeCallbacks(followPage);ui.postDelayed(followPage,160);
        }
        if(selectedChapter>=0&&chapters.get(selectedChapter).page!=reader.pg)selectedChapter=-1;
        lastSelected=selected;lastPage=reader.pg;lastMode=reader.mode;lastCurrent=current;lastSize=results.size();lastPanel=panel;
        titleText.setText(selected?"拖动端点微调":reader.mode==0?title:reader.mode==1?"拖动选字 · 返回取消":"拖动框选 · 返回取消");
        updatePageNumber();
        returnLabel.setText((current<0?"共 "+results.size()+" 项":(current+1)+"/"+results.size())+" ▾");
        for(int i=0;i<6;i++){
            TextView t=(TextView)toolBar.getChildAt(i);
            boolean active=i<4?wide&&panel==i:reader.mode==i-3;
            t.setTextColor(active?WHITE:TEAL);t.setBackgroundColor(active?TEAL:surface());
        }
    }
    void toggleBars(){reader.cards.moved();bars=!bars;status();reader.invalidate();reader.detailLater();}
    void save(){saveProgress();}
    boolean saveProgress(){
        if(reader!=null)try{library.put(key,"view",origin==null?reader.state():origin);}
        catch(android.database.SQLException e){toast("无法保存进度，请检查存储空间");return false;}
        return true;
    }
    PictureDialog picture;
    void viewPicture(int page,List<Figure> items,int index,File file,Runnable remove){
        viewPicture(page,items,index,file,remove,0);
    }
    void viewPicture(int page,List<Figure> items,int index,File file,Runnable remove,long tapTime){
        if(picture!=null||reader==null||reader.closed||isFinishing()||isDestroyed())return;
        reader.halt();
        picture=new PictureDialog(this,page,items,index,file,remove);
        picture.tapTime=tapTime;picture.show();
    }
    void closeDoc(){
        if(picture!=null)picture.dismiss();
        if(jumpDialog!=null)jumpDialog.dismiss();
        save();Reader old=reader;old.stop();reader=null;generation++;
        worker.execute(()->{old.doc.destroy();com.artifex.mupdf.fitz.Context.shrinkStore(35);});
        ui.removeCallbacks(followPage);navList=null;navType=-1;selectedChapter=-1;pageText=new TextCache();previousPanel=-2;
        searching=false;hitsByPage.clear();updateResults=null;
        back.clear();forward.clear();undo.clear();origin=null;results.clear();current=-1;query="";panel=-1;thumbs.evictAll();password="";attach=null;
    }
    void leave(){
        if(busy){toast("正在处理文件，请稍候");return;}
        if(origin!=null){
            alert().setTitle("下次从哪里继续？").setItems(new String[]{"搜索前的原位","现在这一页"},(d,i)->{endSearch(i==0);leave();}).setNegativeButton("取消",null).show();return;
        }
        closeDoc();shelf();
    }
    void jump(double pos){
        back.push(reader.state());if(back.size()>80)back.removeLast();forward.clear();reader.go(pos);
    }
    void navigate(boolean prev){
        ArrayDeque<JSONObject> a=prev?back:forward,b=prev?forward:back;
        if(a.isEmpty()){toast("没有更多跳转记录");return;}b.push(reader.state());reader.restore(a.pop());
    }
    JumpDialog jumpDialog;
    void updatePageNumber(){
        if(reader==null)return;
        int pdf=reader.pg+1,printed=reader.numbers.printed(pdf);
        String second=printed>0&&pdf!=printed?"书上第 "+printed+" 页":"跳页";
        indicator.setText("PDF "+pdf+" / "+reader.count+"\n"+second);
        indicator.setContentDescription("跳页，PDF 第 "+pdf+" 页，共 "+reader.count+" 页"+(printed>0?"，书上第 "+printed+" 页":""));
    }
    void pageJump(){
        if(reader==null||jumpDialog!=null)return;
        reader.halt();reader.startNumbers();
        jumpDialog=new JumpDialog(this,reader);jumpDialog.show();
    }
    void more(){
        // Keep each action alongside its label, including the optional reset.
        LinkedHashMap<String,Runnable> actions=new LinkedHashMap<>();
        actions.put("打开其他 PDF",()->pick(IMPORT));
        actions.put("后退",()->navigate(true));
        actions.put("前进",()->navigate(false));
        actions.put("适合页宽",()->reader.zoomAt(1,0,reader.anchor()));
        actions.put(eye?"本书切换到普通模式":"本书切换到护眼模式",()->bookMode(eye?0:1));
        if(prefs.contains(key+".display"))actions.put("本书恢复跟随书架",()->bookMode(-1));
        actions.put("首次读到时弹出批注"+(reader.cards.enabled()?"  ✓":""),reader.cards::toggle);
        actions.put(skipTables?"选字时跳过表格  ✓":"选字时包含表格  ✓",()->{
            skipTables=!skipTables;prefs.edit().putBoolean("skip",skipTables).apply();
        });
        actions.put("撤销最近的修改",this::undo);
        actions.put("导出带批注 PDF",()->pick(PDF));
        actions.put("导出 Markdown 与配图",()->pick(MD));
        actions.put("阅读指南",()->info("阅读指南","点页码可按 PDF 页码或书上页码跳转。单击插图查看，双指缩放，左右滑动切换同页图片。扫描页或组合图可先框选，再点「看图」。\n\n点中间显隐工具栏。双指缩放，上下滑动连续阅读。拖动右侧滑块快速浏览，停住或松手看清正文。按住上一页或下一页可连翻，移出按钮即停。\n\n长按拖选，靠近上下边缘停住可跨页，移回正文即停。松手后可拖动端点调整，也能直接复制、高亮、批注或搜索。点已有标记先看内容，点编辑可修改。自动浮出的批注点一下可停留，滑动正文收起。拖选正文默认跳过图注，直接选中图注可复制。框选插图时靠边可在本页内滚动。\n\n点搜索计数看列表，长按输入序号。搜索结果可返回原位。导出 PDF 包含标记和文字，配图请用 Markdown 导出。"));
        String[] labels=actions.keySet().toArray(new String[0]);
        menu("阅读工具",labels,i->actions.get(labels[i]).run());
    }
    String summary(JSONObject o){
        String s=o.optString("note").trim();
        if(s.isEmpty())s=o.optString("quote").trim();
        if(s.isEmpty())s="区域批注";
        return (o.optBoolean("star")?"★  ":"")+s;
    }
    double location(JSONObject o){
        JSONArray parts=o.optJSONArray("parts");if(parts==null)return o.optDouble("pos",0);
        JSONObject p=parts.optJSONObject(0);
        return p.optInt("page")+Math.max(0,p.optJSONArray("boxes").optJSONArray(0).optDouble(1)-.12);
    }
    void fillSide(){navList=null;navType=-1;side.removeAllViews();side.addView(makePanel(panel,null),MATCH,MATCH);}
    void showPanel(int n){
        reader.cards.moved();
        if(wide){
            panel=panel==n&&n!=4?-2:n;if(panel>=0)fillSide();status();
        }else{
            Dialog dialog=new Dialog(this);
            if(eye)dialog.getWindow().setBackgroundDrawable(new ColorDrawable(surface()));
            if(n==0){outlineDialog=dialog;dialog.setOnDismissListener(d->{if(outlineDialog==d)outlineDialog=null;});}
            dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
            dialog.setContentView(makePanel(n,dialog));dialog.show();
            dialog.getWindow().setLayout(MATCH,Math.min(dp(610),(int)(getResources().getDisplayMetrics().heightPixels*.8f)));dialog.getWindow().setGravity(Gravity.BOTTOM);
        }
    }
    void updateTree(ListView list,ArrayList<Object> items,int id,int y){
        tree.rebuild();items.clear();items.addAll(tree.visible);
        prefs.edit().putString(key+".folds",tree.save()).apply();
        ((BaseAdapter)list.getAdapter()).notifyDataSetChanged();
        if(id>=0)list.setSelectionFromTop(tree.position(id),y);
        else list.setSelectionFromTop(Math.max(0,tree.position(chapterAt(reader.pg))),dp(48));
    }
    View makePanel(int n,Dialog dialog){
        Runnable hide=()->{if(dialog!=null)dialog.dismiss();else{panel=-2;status();}};
        LinearLayout container=col(),cap=row();container.setBackgroundColor(surface());pad(cap,10,0);
        flex(cap,bold(new String[]{"目录","缩略图","书签","笔记","搜索结果"}[n],16,INK));
        if(n==2)cap.addView(btn("新增",v->{if(dialog!=null)hide.run();addMark();}));
        if(n==4)cap.addView(btn("按序号",v->jumpResult(dialog)));
        cap.addView(btn("关闭",v->hide.run()));container.addView(cap,MATCH,WRAP);line(container);
        ArrayList<Object> items=new ArrayList<>();
        if(n==0)items.addAll(tree.visible);
        else if(n==1)for(int i=0;i<reader.count;i++)items.add(i);
        else if(n==4)items.addAll(results);
        else{
            for(JSONObject o:reader.notes)if("mark".equals(o.optString("kind"))==(n==2))items.add(o);
            Collections.sort(items,(a,b)->Double.compare(location((JSONObject)a),location((JSONObject)b)));
        }
        if(items.isEmpty()){
            TextView empty=text(n==0?(reader.outlineReady?"本书没有内置目录，可按缩略图浏览。":"正在读取目录…"):n==4?"没有匹配结果":"暂无记录",14,MUTED);pad(empty,14,12);container.addView(empty);
            if(n==0)container.addView(btn("查看缩略图",v->{if(dialog!=null)hide.run();showPanel(1);}));
            return container;
        }
        ListView list=new ListView(this);
        if(n==0&&!tree.branch.isEmpty()){
            LinearLayout actions=row();container.addView(actions,MATCH,WRAP);
            String[] names={"全部折叠","全部展开","当前章节"};
            for(int a=0;a<3;a++){
                int action=a;
                TextView button=btn(names[a],v->{
                    if(action==0)tree.folded.or(tree.branch);
                    else if(action==1)tree.folded.clear();
                    else tree.reveal(chapterAt(reader.pg));
                    updateTree(list,items,-1,0);
                });
                pad(button,0,0);button.setTextSize(13);flex(actions,button);
            }
            line(container);
        }
        list.setFastScrollEnabled(true);
        list.setOnTouchListener((view,event)->{
            if(event.getActionMasked()==MotionEvent.ACTION_DOWN)ui.removeCallbacks(followPage);
            return false;
        });
        list.setScrollBarStyle(View.SCROLLBARS_INSIDE_INSET);
        list.setPadding(0,0,dp(10),0);
        flex(container,list);
        ArrayList<Object> source=new ArrayList<>(items);
        if(n==2||n==3){
            EditText f=field("筛选关键词，输入 ★ 查看收藏","");container.addView(f,2,new LinearLayout.LayoutParams(MATCH,WRAP));
            watch(f,s->{items.clear();for(Object o:source){JSONObject b=(JSONObject)o;if((summary(b)+" "+b.optString("quote")).toLowerCase(Locale.ROOT).contains(s.toLowerCase(Locale.ROOT)))items.add(o);}((BaseAdapter)list.getAdapter()).notifyDataSetChanged();});
        }
        Reader r=reader;
        list.setAdapter(new BaseAdapter(){
            public int getCount(){return items.size();}
            public Object getItem(int i){return items.get(i);}
            public long getItemId(int i){return i;}
            public View getView(int i,View recycled,ViewGroup parent){
                Object item=items.get(i);LinearLayout line=row();pad(line,13,12);double dest;String label;
                if(n==0){
                    int id=(Integer)item;
                    Engine.Chapter ch=chapters.get(id);label=ch.title;dest=ch.page;
                    int indent=dp(Math.min(6,ch.level)*12);
                    line.setPadding(indent,0,dp(12),0);line.setMinimumHeight(dp(48));
                    if(tree.branch.get(id)){
                        boolean folded=tree.folded.get(id);
                        TextView arrow=btn(folded?"▶":"▼",view->{
                            tree.folded.flip(id);updateTree(list,items,id,line.getTop());
                        });
                        arrow.setFocusable(false);arrow.setTextSize(13);pad(arrow,0,0);
                        arrow.setContentDescription((folded?"展开 ":"折叠 ")+label);
                        line.addView(arrow,dp(48),dp(48));
                    }else line.setPadding(indent+dp(48),0,dp(12),0);
                }
                else if(n==1){
                    int pg=(Integer)item;label="";dest=pg;ImageView img=new ImageView(Main.this);line.addView(img,dp(114),dp(152));Bitmap b=thumbs.get(pg);
                    if(b!=null)img.setImageBitmap(b);
                    else img.post(()->{if(!r.closed&&img.isAttachedToWindow())worker.execute(()->{
                        if(r.closed||!img.isAttachedToWindow())return;try{Bitmap rendered=Engine.thumbnail(r.doc,pg);ui.post(()->{if(r==reader){thumbs.put(pg,rendered);img.setImageBitmap(rendered);}});}catch(Exception|OutOfMemoryError ignored){}
                    });});
                }else if(n==4){Search.Hit h=(Search.Hit)item;label=(i+1)+"  "+h.snippet;dest=h.page;}
                else{JSONObject o=(JSONObject)item;dest=location(o);label=summary(o);}
                TextView v=text(label,15,INK);if(n==0)pad(v,0,8);if(n==4){
                    Search.Hit hit=(Search.Hit)item;
                    SpannableString styled=new SpannableString(label);
                    int delta=label.length()-hit.snippet.length()-hit.offset;
                    for(int[] range:hit.spans){
                        int a=Math.max(range[0]+delta,label.length()-hit.snippet.length()),b=Math.min(range[1]+delta,label.length());
                        if(b>a)styled.setSpan(new android.text.style.BackgroundColorSpan(0xffffe4a0),a,b,Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                    }
                    v.setText(styled);
                }else v.setMaxLines(4);v.setEllipsize(TextUtils.TruncateAt.END);flex(line,v);
                TextView pg=text("  "+(1+(int)dest),13,TEAL);line.addView(pg);if(n==0?i==tree.position(chapterAt(r.pg)):n==4?i==current:(int)dest==r.pg)line.setBackgroundColor(accentSurface());
                return line;
            }
        });
        if(n==4){
            Runnable update=()->{
                if(items.size()>results.size())items.clear();
                items.addAll(results.subList(items.size(),results.size()));
                ((BaseAdapter)list.getAdapter()).notifyDataSetChanged();
            };
            updateResults=update;
            list.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener(){
                public void onViewAttachedToWindow(View v){}
                public void onViewDetachedFromWindow(View v){if(updateResults==update)updateResults=null;}
            });
        }
        list.setOnItemClickListener((p,v,i,id)->{
            if(r!=reader)return;if(dialog!=null)hide.run();Object o=items.get(i);
            if(n==4){resultAt(i);return;}
            if(n==0){
                selectedChapter=(Integer)o;
                Engine.Chapter chapter=chapters.get(selectedChapter);
                jump(chapter.page);
                reader.chapter=chapter;reader.focusChapter();
                if(wide)focusNav(list,n);
            }else if(n==1)jump((Integer)o);
            else {
                JSONObject item=(JSONObject)o;
                jump(location(item));
                if(n==2)reader.restore(item);
                else r.post(()->{if(r==reader)r.cards.show(Collections.singletonList(item),0,false);});
            }
        });
        list.setOnItemLongClickListener((p,v,i,id)->{if(n!=2)return false;if(dialog!=null)hide.run();edit((JSONObject)items.get(i));return true;});
        if(n==0||n==1||n==4){
            if(dialog==null){navList=list;navType=n;}
            focusNav(list,n);
        }
        if(n==2||n==3){TextView guide=text(n==2?"点按定位，长按编辑或删除":"点按查看批注，点编辑可修改或删除",12,MUTED);pad(guide,12,8);container.addView(guide);}
        return container;
    }

    void addMark(){
        JSONObject mark=change(reader.state(),"id",uid(),"kind","mark","note","第 "+(reader.pg+1)+" 页");edit(mark);
    }
    void reloadPhotos(LinearLayout pics){((Runnable)pics.getTag()).run();}
    void pickImages(){
        if(Build.VERSION.SDK_INT>=33){
            try{
                Intent photos=new Intent(MediaStore.ACTION_PICK_IMAGES).setType("image/*");
                photos.putExtra(MediaStore.EXTRA_PICK_IMAGES_MAX,MediaStore.getPickImagesMaxLimit());
                startActivityForResult(photos,PHOTO);return;
            }catch(ActivityNotFoundException|SecurityException ignored){}
        }else{
            try{
                startActivityForResult(new Intent(Intent.ACTION_GET_CONTENT).setType("image/*")
                    .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_ALLOW_MULTIPLE,true),PHOTO);return;
            }catch(ActivityNotFoundException|SecurityException ignored){}
        }
        pick(PHOTO);
    }
    void showArea(JSONObject o){
        JSONObject part=o.optJSONArray("parts").optJSONObject(0);
        RectF b=Engine.box(part.optJSONArray("boxes").optJSONArray(0));
        viewPicture(part.optInt("page"),Collections.singletonList(new Figure(b.left,b.top,b.right,b.bottom,0)),0,null,null);
    }
    void selectionAction(String label,JSONObject item,Runnable run){
        TextView action=btn(label,v->{
            if(reader==null||reader.pendingSelection!=item)return;
            reader.interruptGesture();status();run.run();
        });
        pad(action,1,1);flex(selectionBar,action);
    }
    void offerSelection(JSONObject item,boolean area){
        selectionBar.removeAllViews();
        String quote=item.optString("quote");
        if(area)selectionAction("看图",item,()->showArea(item));
        else if(reader.canCopy)selectionAction("复制",item,()->{
            getSystemService(android.content.ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("摘录",quote));
            if(Build.VERSION.SDK_INT<33)toast("已复制");
        });
        selectionAction(area?"标记":"高亮",item,()->{
            if(item.toString().length()>250000){toast("记录过长，请缩小选区");return;}
            modify(item.optString("id"),item,true);
        });
        selectionAction("批注",item,()->edit(item));
        if(!area)selectionAction("搜索",item,()->{query=quote.replace("\n","");searchForm();});
        selectionAction("取消",item,()->{});
    }
    void edit(JSONObject source){
        JSONObject o=parse(source.toString());String id=o.optString("id");boolean exists=library.get(key,id)!=null;
        boolean mark=o.optString("kind").equals("mark"),area=o.optString("kind").equals("area");
        LinearLayout h=col();
        final AlertDialog[] editor=new AlertDialog[1];
        if(area)h.addView(btn("查看框选图片",v->showArea(o)));
        if(!mark&&!area){
            TextView quote=text(o.optString("quote"),15,MUTED);quote.setTextIsSelectable(true);quote.setMaxLines(6);quote.setVerticalScrollBarEnabled(true);h.addView(quote);
            
            if(reader.canCopy)h.addView(btn("复制摘录",v->{getSystemService(android.content.ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("摘录",o.optString("quote")));toast("已复制");}));
        }
        EditText t=field(mark?"书签名称":"写下批注…",o.optString("note"));t.setSingleLine(false);t.setMinLines(mark?1:3);t.setGravity(Gravity.TOP);t.setFilters(new InputFilter[]{new InputFilter.LengthFilter(12000)});h.addView(t,MATCH,WRAP);
        CheckBox star=new CheckBox(this);star.setText("收藏");star.setChecked(o.optBoolean("star"));
        CheckBox style=new CheckBox(this);style.setText(area?"填充区域":"下划线");style.setChecked(area?o.optBoolean("filled"):o.optString("kind").equals("line"));
        LinearLayout choices=row();choices.addView(star);if(!mark)choices.addView(style);h.addView(choices);
        if(!mark){
            LinearLayout colors=row();h.addView(colors,MATCH,WRAP);
            for(String c:new String[]{"gold","mint","sky","rose"}){
                TextView swatch=btn(c.equals(o.optString("color","gold"))?"● ✓":"●",v->{
                    change(o,"color",c);for(int i=0;i<colors.getChildCount();i++){TextView s=(TextView)colors.getChildAt(i);s.setText(v==s?"● ✓":"●");}
                });
                swatch.setTextSize(22);swatch.setTextColor(Engine.color(c));flex(colors,swatch);
            }
            JSONArray photos=o.optJSONArray("photos")==null?new JSONArray():o.optJSONArray("photos");
            change(o,"photos",photos);LinearLayout pics=row();HorizontalScrollView horizontal=new HorizontalScrollView(this);horizontal.addView(pics);h.addView(horizontal);
            Runnable reload=()->{
                pics.removeAllViews();
                for(int i=0;i<photos.length();i++){
                    int index=i;File f=library.photo(photos.optString(i));
                    ImageView image=new ImageView(this);pics.addView(image,dp(74),dp(74));
                    worker.execute(()->{try{Bitmap small=Engine.decode(f,256);ui.post(()->image.setImageBitmap(small));}catch(OutOfMemoryError ignored){}});
                    image.setContentDescription("查看配图 "+(index+1));
                    image.setOnClickListener(v->viewPicture(-1,null,0,f,()->{photos.remove(index);reloadPhotos(pics);}));
                }
            };pics.setTag(reload);reload.run();
            LinearLayout actions=row();
            TextView progress=text("",13,TEAL);progress.setVisibility(View.GONE);
            Consumer<List<Uri>> add=files->{
                if(files.isEmpty()){toast("请选择可读取的图片");return;}
                AlertDialog dialog=editor[0];
                dialog.getButton(-1).setEnabled(false);dialog.getButton(-3).setEnabled(false);
                for(int j=0;j<actions.getChildCount();j++)actions.getChildAt(j).setEnabled(false);
                progress.setText("正在添加 "+files.size()+" 张图片…");progress.setVisibility(View.VISIBLE);
                worker.execute(()->{
                    LinkedHashSet<String> good=new LinkedHashSet<>();int failed=0;
                    for(Uri u:files)try{
                        String p=library.cache(u,true);
                        good.add(p);
                    }catch(Exception|OutOfMemoryError e){failed++;}
                    int errors=failed;
                    ui.post(()->{
                        if(isDestroyed())return;
                        dialog.getButton(-1).setEnabled(true);dialog.getButton(-3).setEnabled(true);
                        progress.setVisibility(View.GONE);
                        for(int j=0;j<actions.getChildCount();j++)actions.getChildAt(j).setEnabled(true);
                        if(!dialog.isShowing())return;
                        for(int i=0;i<photos.length();i++)good.remove(photos.optString(i));
                        for(String p:good)photos.put(p);
                        if(!good.isEmpty()){
                            reload.run();horizontal.post(()->horizontal.fullScroll(View.FOCUS_RIGHT));
                        }
                        if(errors>0)toast(errors+" 张未添加，请检查格式、读取权限和 12 MB 大小限制");
                        else if(good.isEmpty())toast("图片已在这条批注中");
                    });
                });
            };
            TextView gallery=primary("＋ 相册",v->{attach=add;pickImages();});
            TextView documents=btn("文件",v->{attach=add;pick(PHOTO);});
            TextView paste=btn("粘贴图片",v->{
                try{
                    ClipData clip=getSystemService(android.content.ClipboardManager.class).getPrimaryClip();
                    if(clip==null){toast("请先复制图片");return;}
                    Intent pasted=new Intent();pasted.setClipData(clip);
                    List<Uri> images=selectedFiles(pasted,false);
                    if(images.isEmpty()){toast("剪贴板没有可读取的图片");return;}
                    add.accept(images);
                }catch(SecurityException e){toast("无法读取剪贴板，请从相册选择");}
            });
            for(TextView button:new TextView[]{gallery,documents,paste}){pad(button,1,0);button.setTextSize(13);flex(actions,button);}
            gallery.setContentDescription("从相册添加配图，可多选");documents.setContentDescription("从文件添加配图，可多选");
            int slot=h.indexOfChild(t)+1;
            h.removeView(horizontal);
            h.addView(actions,slot,new LinearLayout.LayoutParams(MATCH,WRAP));h.addView(progress,slot+1,new LinearLayout.LayoutParams(MATCH,WRAP));h.addView(horizontal,slot+2,new LinearLayout.LayoutParams(MATCH,WRAP));
        }
        String pages=""+(1+(int)location(o));
        JSONArray spans=o.optJSONArray("parts");
        if(!mark&&spans!=null&&spans.length()>1)pages+="–"+(1+spans.optJSONObject(spans.length()-1).optInt("page"));
        AlertDialog.Builder builder=form((mark?"书签":area?"区域批注":"文字批注")+" · 第 "+pages+" 页",h)
        .setPositiveButton("保存",(d,i)->{
            change(o,"note",t.getText().toString(),"star",star.isChecked());
            if(!mark)change(o,"kind",area?"area":style.isChecked()?"line":"highlight","filled",area&&style.isChecked());
            if(o.toString().length()>250000){toast("记录过长，请缩小选区");return;}
            modify(id,o,true);
        });
        if(exists)builder.setNeutralButton("删除",(d,i)->modify(id,null,true));
        if(!mark&&!area&&!exists)builder.setNeutralButton("搜索摘录",null);
        AlertDialog dialog=builder.create();editor[0]=dialog;
        dialog.setOnDismissListener(d->attach=null);
        dialog.setOnCancelListener(d->{
            if(!t.getText().toString().equals(source.optString("note"))||star.isChecked()!=source.optBoolean("star")||
              !o.optString("photos","[]").equals(source.optString("photos","[]"))||
              !o.optString("color").equals(source.optString("color"))||style.isChecked()!=(area?source.optBoolean("filled"):source.optString("kind").equals("line"))){
                alert().setTitle("放弃未保存的修改？").setPositiveButton("继续编辑",(x,i)->dialog.show())
                    .setNegativeButton("放弃",null).setCancelable(false).show();
            }
        });
        dialog.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE |
            android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        dialog.show();t.requestFocus();t.setSelection(t.length());
        dialog.getButton(-2).setOnClickListener(v->dialog.cancel());
        if(!mark&&!area&&!exists)dialog.getButton(-3).setOnClickListener(v->{
            if(t.length()>0||star.isChecked()||o.optJSONArray("photos").length()>0){
                toast("已有未保存的内容，请先保存");return;
            }
            dialog.dismiss();query=o.optString("quote").trim().replace("\n","");searchForm();
        });
    }
    void modify(String id,JSONObject item,boolean remember){
        if(item!=null)try{Library.validate(item,id);}catch(Exception e){error(e);return;}
        if(remember){undo.push(obj("id",id,"previous",library.get(key,id)));if(undo.size()>30)undo.removeLast();}
        if(item==null)library.remove(key,id);else library.put(key,id,item);
        reader.notes.clear();reader.notes.addAll(library.list(key));reader.cards.seen.add(id);reader.cards.rebuild();reader.invalidate();if(wide&&(panel==2||panel==3))fillSide();
        toast(remember?(item==null?"已删除，可在更多中撤销":"已保存"):"已撤销");
    }
    void undo(){if(undo.isEmpty()){toast("没有可撤销的操作");return;}JSONObject op=undo.pop();modify(op.optString("id"),op.optJSONObject("previous"),false);}
    void searchForm(){
        LinearLayout h=col();EditText input=field("关键词用空格分隔",query);input.setImeOptions(EditorInfo.IME_ACTION_SEARCH);h.addView(input,MATCH,WRAP);
        RadioGroup options=new RadioGroup(this);options.setOrientation(getResources().getConfiguration().screenWidthDp<400?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL);
        for(String s:new String[]{"任一词","同一句","同一页"}){RadioButton b=new RadioButton(this);b.setId(View.generateViewId());b.setText(s);options.addView(b);}
        options.check(options.getChildAt(scope).getId());h.addView(options);
        watch(input,s->options.setVisibility(Search.multiple(s)?View.VISIBLE:View.GONE));
        options.setVisibility(Search.multiple(query)?View.VISIBLE:View.GONE);
        AlertDialog.Builder f=form("全文搜索",h).setPositiveButton("查找",(d,i)->{
            scope=options.getVisibility()!=View.VISIBLE?0:options.indexOfChild(options.findViewById(options.getCheckedRadioButtonId()));
            query=input.getText().toString().trim();if(!query.isEmpty())search();
        });
        if(!results.isEmpty())f.setNeutralButton("已有结果",(d,i)->showPanel(4));
        AlertDialog dialog=f.show();
        input.requestFocus();input.selectAll();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
        input.setOnEditorActionListener((v,i,event)->{if(i==EditorInfo.IME_ACTION_SEARCH||(event!=null&&event.getKeyCode()==KeyEvent.KEYCODE_ENTER)){
            if(event==null||event.getAction()==KeyEvent.ACTION_DOWN)dialog.getButton(-1).performClick();
            return true;
        }return false;});
    }
    void search(){
        final long began=SystemClock.elapsedRealtime();
        final TextCache cache=pageText;
        int token=++generation;
        String book=key,pass=password;
        int sc=scope;
        Set<String> terms=Search.terms(query);
        if(origin==null){origin=reader.state();previousPanel=panel;}
        reader.interruptGesture();reader.hit=null;reader.awaitHit=false;
        results.clear();hitsByPage.clear();current=-1;updateResults=null;
        if(panel==4)panel=-2;
        searching=true;scannedPages=0;bars=true;status();reader.invalidate();
        searcher.execute(()->{
            int total=0,missed=0,extracted=0;
            long last=began;
            ArrayList<Search.Hit> batch=new ArrayList<>();
            try{
                if(token!=generation)return;
                Document doc=Engine.open(library.pdf(book),pass);
                try(PageIndex index=new PageIndex(getCacheDir(),book,doc,pass)){
                    int pages=doc.countPages();
                    for(int i=0;i<pages&&token==generation;i++){
                        try{
                            String[] row=index.get(i);
                            String raw;
                            Search.Text text=null;
                            if(row!=null)raw=row[0];
                            else{
                                raw=cache.get(i);
                                if(raw==null){
                                    Page p=doc.loadPage(i);
                                    try{raw=Engine.searchText(p);}finally{p.destroy();}
                                    extracted++;cache.put(i,raw);
                                }
                                text=new Search.Text(raw);
                                index.put(i,raw,text.key);
                            }
                            if(Search.candidate(text==null?row[1]:text.key,terms,sc)){
                                if(text==null)text=new Search.Text(raw);
                                for(Search.Hit h:Search.find(raw,text,terms,sc,i)){
                                    batch.add(h);
                                    if(++total>=5000)break;
                                }
                            }
                        }catch(RuntimeException damaged){missed++;}
                        long now=SystemClock.elapsedRealtime();
                        if(total>=5000)break;
                        if(now-last>=160||(!batch.isEmpty()&&batch.size()==total)){
                            publish(token,batch,i+1,false,0);
                            batch=new ArrayList<>();last=now;
                        }
                    }
                    if(token==generation)publish(token,batch,pages,true,missed);
                }finally{doc.destroy();}
                if(token==generation)android.util.Log.i("ShelfPerf","Search elapsedMs="+
                    (SystemClock.elapsedRealtime()-began)+" extractedPages="+extracted);
            }catch(Exception|OutOfMemoryError e){
                ui.post(()->{if(token==generation&&reader!=null){stopSearch();error(e);}});
            }
        });
    }
    void publish(int token,List<Search.Hit> batch,int scanned,boolean done,int missed){
        ui.post(()->{
            if(token!=generation||reader==null)return;
            boolean first=results.isEmpty()&&!batch.isEmpty();
            for(Search.Hit h:batch)hitsByPage.computeIfAbsent(h.page,p->new ArrayList<>()).add(h);
            results.addAll(batch);scannedPages=scanned;searching=!done;
            if(first){
                if(wide)showPanel(4);
                resultAt(0);
            }else if(!batch.isEmpty()&&updateResults!=null)updateResults.run();
            status();if(!batch.isEmpty())reader.invalidate();
            if(!done)return;
            if(results.isEmpty()){
                toast(missed>0?"没有结果，部分页面无法读取":"未找到匹配文字，扫描页需要文字层");
                endSearch(true);
            }else if(results.size()>=5000)toast("结果较多，仅显示前 5000 项");
            else if(missed>0)toast("有 "+missed+" 页无法读取");
        });
    }
    void stopSearch(){
        generation++;searching=false;
        if(results.isEmpty())endSearch(true);
        else{status();toast("已停止，保留已找到的结果");}
    }
    void jumpResult(Dialog list){
        EditText t=field("输入结果序号",current>=0?String.valueOf(current+1):"");
        t.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        t.setImeOptions(EditorInfo.IME_ACTION_GO);
        AlertDialog dialog=form("前往第几处匹配",t).setPositiveButton("前往",null).create();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
        dialog.show();t.requestFocus();t.selectAll();
        dialog.getButton(-1).setOnClickListener(v->{
            int i;
            try{i=Integer.parseInt(t.getText().toString());}catch(NumberFormatException e){i=0;}
            if(i<1||i>results.size()){t.setError("请输入 1 至 "+results.size()+" 的序号");return;}
            dialog.dismiss();if(list!=null)list.dismiss();resultAt(i-1);
        });
        t.setOnEditorActionListener((v,action,event)->{
            if(action!=EditorInfo.IME_ACTION_GO&&(event==null||event.getKeyCode()!=KeyEvent.KEYCODE_ENTER))return false;
            if(event==null||event.getAction()==KeyEvent.ACTION_DOWN)dialog.getButton(-1).performClick();
            return true;
        });
    }
    void resultAt(int n){
        if(results.isEmpty()||origin==null)return;
        current=(n+results.size())%results.size();reader.hit=results.get(current);reader.go(reader.hit.page);reader.focusHit();status();
    }
    void endSearch(boolean restore){
        if(origin==null)return;reader.cards.moved();generation++;searching=false;hitsByPage.clear();updateResults=null;JSONObject v=origin;origin=null;reader.hit=null;reader.awaitHit=false;
        if(restore)reader.restore(v);
        else{back.push(v);if(back.size()>80)back.removeLast();forward.clear();}
        results.clear();current=-1;
        if(restore||panel==4){
            panel=previousPanel==4?-2:previousPanel;
            if(wide&&panel>=0)fillSide();
        }
        previousPanel=-2;reader.invalidate();status();save();
    }
    public void onBackPressed(){
        if(reader==null){if(busy){toast("正在处理文件，请稍候");return;}super.onBackPressed();return;}
        if(reader.cards.card!=null){reader.cards.dismiss();return;}
        if(reader.mode!=0||reader.dragging||reader.scrubbing){reader.interruptGesture();status();return;}
        if(!bars){toggleBars();return;}
        if(searching){stopSearch();return;}
        if(origin!=null){endSearch(true);return;}
        if(wide&&panel>=0){panel=-2;status();return;}
        leave();
    }
    public boolean onKeyDown(int code,KeyEvent e){
        if(reader!=null){
            if(e.isCtrlPressed()){
                if(code==KeyEvent.KEYCODE_F){searchForm();return true;}
                if(code==KeyEvent.KEYCODE_B){addMark();return true;}
                if(code==KeyEvent.KEYCODE_G){pageJump();return true;}
                if(code==KeyEvent.KEYCODE_Z){undo();return true;}
            }
            boolean arrow=code==KeyEvent.KEYCODE_DPAD_LEFT||code==KeyEvent.KEYCODE_DPAD_RIGHT;
            if(arrow||code==KeyEvent.KEYCODE_PAGE_UP||code==KeyEvent.KEYCODE_PAGE_DOWN){
                boolean left=code==KeyEvent.KEYCODE_DPAD_LEFT||code==KeyEvent.KEYCODE_PAGE_UP;
                if(arrow&&e.isAltPressed()){navigate(left);return true;}
                if(reader.scrubbing||reader.dragging||reader.pressed)return true;
                boolean first=e.getRepeatCount()==0;
                long now=SystemClock.uptimeMillis();
                if(first)stopPaging();
                else if(keys.key!=code||now<keys.due||keys.waitMs(now,reader.canRepeat(left?-1:1))>0)return true;
                int dest=reader.pg+(left?-1:1);
                if(dest>=0&&dest<reader.count){
                    reader.go(dest);
                    keys.turned(code,now,first);
                }else keys.key=0;
                return true;
            }
            if(code==KeyEvent.KEYCODE_SPACE){toggleBars();return true;}
        }
        return super.onKeyDown(code,e);
    }
}


