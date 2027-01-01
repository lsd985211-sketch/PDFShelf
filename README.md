# <img src="docs/demo/icon.png" width="36" height="36" align="absmiddle" alt=""> PDF 书架

在 Windows 上读教材、查资料、做批注。查完别的章节，一键回到刚才读的那一行。进度、书签和笔记保存在本机，原 PDF 保持不变。

**[下载最新版（Windows x64）](https://github.com/lsd985211-sketch/PDFShelf/releases/latest)**　·　[使用指南](docs/usage.md)　·　[更新记录](https://github.com/lsd985211-sketch/PDFShelf/releases)　·　[反馈问题](https://github.com/lsd985211-sketch/PDFShelf/issues)

## 在书里查一句话，再回到原位

按 <kbd>Ctrl</kbd> + <kbd>F</kbd> 输入关键词，点**结果总数**查看句子和页码。点一句话跳到原文。查完点**返回原位**，想留在新位置就点**从这里读**。

<details open>
<summary>演示 · 从第 1 页查找“月相”，跳到第 5 页再返回</summary>

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/reader.png">
  <img src="docs/demo/search.gif" alt="输入月相，展开 6 处结果，选择含有周期的句子，查看第 5 页后点返回原位">
</picture>

</details>

想缩小范围？试试输入 `月相 周期`，再选**同一句**。两个词的先后顺序不限。[查看搜索方法](docs/usage.md#全文搜索)

## 给原文画重点，给插图写笔记

拖选文字，松开鼠标后点**仅标记**即可高亮。想写下自己的理解，点**写批注**。下次点原文上的标记，就能重读笔记。

<details open>
<summary>演示 · 给月相周期这句话加上黄色高亮</summary>

<picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/demo/selection.png">
  <img src="docs/demo/highlight.gif" alt="拖选关于月相周期的句子，在浮动工具栏保留黄色和高亮，点仅标记后文字留下黄色底纹">
</picture>

</details>

- **摘录正文**　跨过已识别的表格时，摘录和高亮会跳过表格。要一并选中，按住 <kbd>Ctrl</kbd> 再开始拖选。
- **批注插图**　右键单击插图添加批注。扫描页没有文字层时，可在“更多”里选“框选区域”。
- **带走笔记**　导出带批注的 PDF，或导出 Markdown 和配图。[查看批注示例](docs/usage.md#选字和批注)

## 从书架开始阅读

将 PDF 拖进书架，或点**添加 PDF**。双击书名打开，再次打开时会回到上次读到的位置。常看的书可以右键创建桌面快捷方式。

<img src="docs/demo/shelf.png" width="680" alt="书架左侧可搜索书名，右侧显示封面、页数、全屏阅读和创建桌面快捷方式按钮">

支持 Windows 10 / 11 x64。从[最新发行页](https://github.com/lsd985211-sketch/PDFShelf/releases/latest)下载并运行安装包。缺少 VC++ 运行库时，安装程序会提示补装。[离线安装说明](BUILD.md#安装器与离线运行库)

**换电脑时请另行复制原书。** 书架记录的是文件路径，[阅读数据备份](docs/usage.md#备份与迁移)只包含进度、书签和批注等数据。

## 开发与许可

PDF 书架使用 C++20 和 Win32 开发，采用 MuPDF 渲染页面、PDFium 生成预览。

[构建与测试](BUILD.md) · [第三方组件](BUILD.md#许可证和第三方组件) · [AGPL-3.0-or-later](LICENSE)
