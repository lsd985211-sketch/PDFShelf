package qa;
import com.android.uiautomator.testrunner.UiAutomatorTestCase;
import com.android.uiautomator.core.*;
import android.graphics.Point;
public class ShelfTest extends UiAutomatorTestCase {
 private void pinch(String desc)throws Exception{
  UiObject page=new UiObject(new UiSelector().packageName("cn.pdfshelf.reader").descriptionContains(desc));
  assertTrue(page.exists());
  assertTrue(page.performTwoPointerGesture(new Point(835,410),new Point(1065,410),new Point(620,410),new Point(1280,410),40));
 }
 public void testZoom() throws Exception {pinch("PDF 正文");}
 public void testPicture() throws Exception {pinch("图片。双击");}
}
