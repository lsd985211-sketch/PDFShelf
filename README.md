# <img src="windows/docs/demo/icon.png" width="36" height="36" align="absmiddle" alt=""> PDF 书架

在 Windows 和 Android 上读教材、查资料、做批注。查完别的章节，一键回到刚才读的那一行；看到插图，单击就能放大。进度、书签和笔记保存在本机，原 PDF 保持不变。

**[下载最新版](https://github.com/lsd985211-sketch/PDFShelf/releases/latest)**　·　[更新记录](https://github.com/lsd985211-sketch/PDFShelf/releases)　·　[Windows 使用指南](windows/docs/usage.md)　·　[Android 说明](android/README.md)

最新发行页同时提供两个平台的安装包：

| 平台 | 安装包 | 同页其他文件 |
| --- | --- | --- |
| Windows 10 / 11 x64 | `PDFShelf-Setup-*-win-x64.exe` | SHA-256 校验文件 |
| Android 8.0 及以上 | `PDFShelf-Android-*.apk` | 源码包、SHA-256 校验文件 |

两个平台都支持覆盖安装，阅读进度、书签、批注和书架数据会保留。换电脑或换手机前请另行复制原书；阅读数据备份只包含进度、书签和批注等内容。

## 设置书架底色，也能为一本书单独设置

书架切换普通或护眼模式时，书架和菜单跟着换色。没有单独设置的书下次打开时也用这个颜色。阅读器“更多”里的切换只记在当前这本书上，选“本书恢复跟随书架”即可取消单独设置。

## 在书里查一句话，再回到原位

在 Windows 版按 <kbd>Ctrl</kbd> + <kbd>F</kbd> 输入关键词，点**结果总数**查看句子和页码。点一句话跳到原文，查完点**返回原位**。Android 上第一处命中会直接在正文中标出，点底部计数可查看结果列表。再次查找会复用本地缓存的文字层。

<details open>
<summary>演示 · 从第 1 页查找“月相”，跳到第 5 页再返回</summary>

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="windows/docs/reader.png">
  <img src="windows/docs/demo/search.gif" alt="输入月相，展开 6 处结果，选择含有周相的句子，查看第 5 页后点返回原位">
</picture>

</details>

## 给原文画重点，给插图写笔记

跨图拖选会略过识别出的图注。直接在图注中选字可以摘录图注。Windows 上拖选文字，松开鼠标后点**仅标记**即可高亮；想写下自己的理解，点**写批注**。两端点原文标记先看内容，点“编辑”再修改。“更多”里可开关首次读到时自动弹出批注。在 Windows 版右键单击插图可加批注；Android 版单击插图查看大图，框选后可直接看图或写批注。

<details open>
<summary>演示 · 给月相周期这句话加黄色高亮</summary>

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="windows/docs/demo/selection.png">
  <img src="windows/docs/demo/highlight.gif" alt="拖选关于月相周期的句子，在浮动工具栏保留黄色和高亮，点仅标记后文字留下黄色底纹">
</picture>

</details>

## 从书架开始阅读

<img src="windows/docs/demo/shelf.png" width="680" alt="书架左侧可搜索书名，右侧显示封面、页数、全屏阅读和创建桌面快捷方式按钮">

Windows 版把 PDF 拖进书架，或点**添加 PDF**。Android 版可以在书架点**打开 PDF**，也可以直接在文件管理器里点 PDF，选择「PDF 书架」。再次打开时会回到上次读到的位置。

## 两个平台各自的顺手之处

**Windows**

- 原生 Win32 窗口，支持全文搜索、返回原位、导出带批注的 PDF 或 Markdown 和配图。
- 鼠标拖动滚动条、滚轮缩放、方向键和 Page Up / Page Down 连续翻页。
- 可为常用书籍创建桌面快捷方式，适配 Windows 10 / 11 x64。

**Android**

- 手机和平板自适应：窄屏上下连续阅读，宽屏使用侧栏目录；点左右边缘翻页，点中间收起工具栏。
- 从文件管理器点 PDF 直接进入阅读，阅读中可换书，离开时自动保存进度。
- 点插图先显示原色预览，高清图就绪后可直接保存到相册或另存 PNG。
- 拖选松手后可微调端点、复制、高亮、写批注或搜索。选字和框选靠边都能滚动。
- 目录折叠、批注配图、阅读备份导入。单次跨页选字上限 16 页，扫描件可框选查看，不做 OCR。

两端的阅读数据可以手动迁移：先在 Windows 版取得备份目录，用 Android 版附带的转换脚本生成 ZIP，再在 Android 版导入。仅支持手动单向导入，详见 [Android 说明](android/README.md#电脑版-241-的阅读记录)。

## 项目结构

```text
windows/  Windows 桌面版（C++20 + Win32，MuPDF 渲染、PDFium 预览）
android/  Android 版（Java，MuPDF Fitz，自带构建脚本与测试）
```

- Windows 构建：[windows/BUILD.md](windows/BUILD.md)
- Android 使用与构建：[android/README.md](android/README.md)

## 许可

项目代码采用 [GNU AGPL 第 3 版或后续版本](LICENSE)。第三方组件保留各自许可证，详见 [Windows 构建说明](windows/BUILD.md#许可证和第三方组件) 与 [Android 第三方声明](android/assets/NOTICE.txt)。
