package cn.pdfshelf.reader;
import android.content.*;
import android.net.Uri;
import java.util.*;
public class InputCheck {
    static int count;
    static void check(Intent it,boolean shared,Uri... expected) {
        if(!Main.selectedFiles(it,shared).equals(Arrays.asList(expected))) throw new AssertionError("case "+count);
        count++;
    }
    public static void main(String[] args) {
        Uri a=Uri.parse("content://example/a"),b=Uri.parse("content://example/b");
        ClipData clip=ClipData.newRawUri("image",a);
        Intent i=new Intent();i.setClipData(clip);check(i,false,a);
        clip.addItem(new ClipData.Item(a));clip.addItem(new ClipData.Item(b));check(i,false,a,b);
        clip.addItem(new ClipData.Item(Uri.parse("file:///ignored.png")));check(i,false,a,b);
        i.setClipData(ClipData.newPlainText("text","plain"));check(i,false);
        check(new Intent().setData(a),false,a);
        check(new Intent(Intent.ACTION_VIEW,a),true,a);
        check(new Intent(Intent.ACTION_SEND).putExtra(Intent.EXTRA_STREAM,b),true,b);
        Intent group=new Intent(Intent.ACTION_SEND_MULTIPLE);
        group.putParcelableArrayListExtra(Intent.EXTRA_STREAM,new ArrayList<Uri>(Arrays.asList(a,b,a)));
        group.setClipData(ClipData.newRawUri("PDF",a));check(group,true,a,b);
        System.out.println(count+" Android ClipData and Intent checks passed");
    }
}
