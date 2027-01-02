package cn.pdfshelf.reader;

import android.app.Dialog;
import android.graphics.drawable.*;
import android.text.InputType;
import android.view.*;
import android.view.inputmethod.*;
import android.widget.*;
import com.artifex.mupdf.fitz.Page;
import static cn.pdfshelf.reader.Main.*;

/** Both fields name the same destination. All conversion happens locally. */
final class JumpDialog extends Dialog {
    final Main h;
    final Reader r;
    final int current;
    final LinearLayout card;
    EditText pdf,printed,other;
    LinearLayout right;
    TextView feedback,action,adjust,labelButton;
    boolean binding,editingPrint;
    volatile int mode,task;
    int target;
    JumpDialog(Main host,Reader reader){
        super(host);
        h=host;r=reader;current=r.pg+1;
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        Window win=getWindow();
        win.setBackgroundDrawable(new ColorDrawable(0));
        win.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE |
                             WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
        ScrollView scroll=new ScrollView(h);scroll.setBackground(h.bg(h.surface(),22));
        card=h.col();card.setPadding(h.dp(20),h.dp(18),h.dp(20),h.dp(10));scroll.addView(card);
        setContentView(scroll);setCanceledOnTouchOutside(true);
        setOnDismissListener(d->{task++;if(h.jumpDialog==this)h.jumpDialog=null;});
        build(0);
    }
    public void show(){super.show();resize();}
    void resize(){
        int width=h.getResources().getDisplayMetrics().widthPixels;
        getWindow().setLayout(Math.min(h.dp(456),width-h.dp(28)),WRAP);
    }
    EditText input(LinearLayout parent,String label,String value,boolean numeric){
        TextView name=h.bold(label,14,INK);h.pad(name,0,6);parent.addView(name);
        EditText e=h.field("",value);e.setTextSize(21);e.setId(View.generateViewId());
        name.setLabelFor(e.getId());e.setSelectAllOnFocus(true);
        e.setInputType(numeric?InputType.TYPE_CLASS_NUMBER:InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        e.setImeOptions(EditorInfo.IME_ACTION_GO|EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        e.setOnEditorActionListener((v,id,key)->{
            if(id==EditorInfo.IME_ACTION_GO||id==EditorInfo.IME_ACTION_DONE||
               (key!=null&&(key.getKeyCode()==KeyEvent.KEYCODE_ENTER||key.getKeyCode()==KeyEvent.KEYCODE_NUMPAD_ENTER))){
                if(key==null||key.getAction()==KeyEvent.ACTION_DOWN)submit();return true;
            }
            return false;
        });
        e.setBackground(h.bg(h.paper(),12));
        e.setOnFocusChangeListener((v,focused)->{
            GradientDrawable b=h.bg(focused?h.surface():h.paper(),12);
            if(focused)b.setStroke(h.dp(2),TEAL);v.setBackground(b);
            if(focused)v.post(()->{if(v.hasFocus())e.selectAll();});
        });
        parent.addView(e,MATCH,WRAP);return e;
    }
    void build(int next){
        task++;mode=next;binding=true;card.removeAllViews();editingPrint=false;
        card.addView(h.bold(mode==0?"跳到哪一页？":mode==1?"校准书上页码":"按书内编号跳转",21,INK));
        TextView summary=h.text(mode==1?"当前 PDF 第 "+current+" 页上印的页码是多少？":
            mode==2?"输入文档自带的编号，例如 iv。":"当前 PDF 第 "+current+" 页，共 "+r.count+" 页",14,MUTED);
        h.pad(summary,0,5);card.addView(summary);
        if(mode==0){
            LinearLayout row=h.row(),left=h.col();right=h.col();
            h.flex(row,left);h.flex(row,right);right.setPadding(h.dp(10),0,0,0);
            pdf=input(left,"PDF 页码",""+current,true);
            printed=input(right,"书上页码","",true);
            printed.setHint("无页码");printed.setTextSize(20);
            card.addView(row,MATCH,WRAP);
            h.watch(pdf,s->sync(false));h.watch(printed,s->sync(true));
        }else{
            other=input(card,mode==1?"当前页印的数字":"书内编号","",mode==1);
            h.watch(other,s->validateOther());
        }
        feedback=h.text("",13,MUTED);h.pad(feedback,0,7);
        feedback.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        card.addView(feedback,MATCH,WRAP);
        if(mode==0){
            labelButton=h.btn("用书内编号查找",v->build(2));card.addView(labelButton);
        }
        LinearLayout foot=h.row();card.addView(foot,MATCH,WRAP);
        adjust=h.btn("",v->{if(mode==0)build(1);else if(mode==1){r.setPrinted(0);build(0);}});
        h.pad(adjust,0,2);adjust.setTextSize(13);adjust.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
        h.flex(foot,adjust);
        if(mode==1&&r.numbers.manual)adjust.setText("恢复自动");
        else if(mode!=0)adjust.setVisibility(View.INVISIBLE);
        foot.addView(h.btn(mode==0?"取消":"返回",v->{if(mode==0)dismiss();else build(0);}));
        action=h.primary(mode==1?"保存":"前往",v->submit());foot.addView(action);
        binding=false;
        if(mode==0)detected();else validateOther();
        EditText focus=mode==0?pdf:other;focus.requestFocus();focus.selectAll();
        focus.post(()->{if(isShowing()&&focus.hasFocus())h.getSystemService(InputMethodManager.class).showSoftInput(focus,0);});
    }
    void detected(){
        if(mode!=0)return;
        boolean known=r.numbers.offset!=PageNumbers.UNKNOWN;
        right.setVisibility(known?View.VISIBLE:View.GONE);
        labelButton.setVisibility(r.customLabels?View.VISIBLE:View.GONE);
        adjust.setText(known?"校准书上页码":"设置书上页码");
        sync(editingPrint&&known);
    }
    void hint(String s,boolean ok){
        feedback.setText(s);feedback.setTextColor(ok?MUTED:0xffa53123);
        action.setEnabled(ok);action.setAlpha(ok?1f:.42f);
    }
    void sync(boolean fromPrint){
        if(binding)return;
        editingPrint=fromPrint;
        String value=(fromPrint?printed:pdf).getText().toString();
        target=fromPrint?r.numbers.toPdf(value):PageNumbers.parse(value);
        boolean valid=target>=1&&target<=r.count;
        int num=valid?r.numbers.printed(target):-1;
        binding=true;
        if(fromPrint)pdf.setText(valid?""+target:"");else printed.setText(num>0?""+num:"");
        binding=false;
        if(!valid)hint(fromPrint?"请输入书上页码 "+r.numbers.range():"请输入 1 到 "+r.count+" 之间的页码",false);
        else if(target==current)hint(right.getVisibility()==View.VISIBLE?
            "改任意一栏，另一栏会自动换算。":r.sampling?"正在识别书上页码，可先按 PDF 页码跳转。":"从文件第一页开始数，封面也算一页。",true);
        else hint("将打开 PDF 第 "+target+" 页"+(num>0?"，书上第 "+num+" 页":""),true);
    }
    void validateOther(){
        if(binding)return;
        String s=other.getText().toString().trim();
        if(mode==1){
            int n=PageNumbers.parse(s);
            hint(n>0?"PDF 第 "+current+" 页对应书上第 "+n+" 页，仅对本书生效。":"请填写当前书页印出的数字。",n>0);
            if(s.isEmpty())feedback.setTextColor(MUTED);
        }
        else hint("支持罗马数字和带前缀的编号。",!s.isEmpty());
    }
    void submit(){
        if(!action.isEnabled()||r.closed||!isShowing())return;
        if(mode==1){r.setPrinted(PageNumbers.parse(other.getText().toString()));build(0);return;}
        if(mode==2){
            String wanted=other.getText().toString().trim();int token=++task;
            other.setEnabled(false);hint("正在查找编号…",false);feedback.setTextColor(MUTED);
            findLabel(wanted,0,token);return;
        }
        dismiss();h.jump(target-1);
    }
    void findLabel(String wanted,int from,int token){
        if(token!=task||r.closed||!isShowing())return;
        h.worker.execute(()->{
            int end=Math.min(from+12,r.count);
            for(int i=from;i<end;i++){
                if(token!=task||r.closed)return;
                try{
                    Page p=r.doc.loadPage(i);
                    try{if(wanted.equalsIgnoreCase(p.getLabel())){
                        final int n=i;
                        h.ui.post(()->{if(token==task&&!r.closed&&isShowing()){dismiss();h.jump(n);}});return;
                    }}finally{p.destroy();}
                }catch(RuntimeException ignored){}
            }
            h.ui.post(()->{
                if(token!=task||r.closed||!isShowing())return;
                if(end<r.count)findLabel(wanted,end,token);
                else{other.setEnabled(true);other.requestFocus();hint("找不到这个编号，请检查后再试。",false);}
            });
        });
    }
}
