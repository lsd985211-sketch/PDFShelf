# PDF 书架

给 Windows 做的本地 PDF 阅读器。读到一半去查别的章节，查完还能回到刚才那一行。

[下载 2.3.6 安装包](https://github.com/lsd985211-sketch/PDFShelf/releases/download/v2.3.6/PDFShelf-Setup-2.3.6-win-x64.exe) · [发布页](https://github.com/lsd985211-sketch/PDFShelf/releases/tag/v2.3.6) · [使用说明](packaging/使用说明.txt)

支持 Windows 10 和 11 的 64 位系统。下载一个 exe 就够了。只有电脑缺少所需的 VC++ 运行库时，安装程序才会联网向微软下载，届时可能需要管理员确认。

## 在书里查找

按 Ctrl+F，输入几个记得的词，用空格隔开。比如搜“细胞膜 蛋白质”，两个词在同一句里出现就能找到，先后顺序无所谓。点命中总数可以展开列表，先看上下文，再决定跳到哪一页。

查完点“返回原位”，接着读刚才那一段。如果想留在查到的地方，点“从这里读”。直接关窗口时，书架也会问你要记住哪个位置。

## 书和笔记放在哪儿

把 PDF 拖进书架即可。书架记住文件路径，原书留在原来的文件夹里。想在桌面上直接打开某本书，可以右键书名创建快捷方式。

高亮、文字批注和框选的插图都能随书查看。要把笔记发给别人，可以导出一份带批注的 PDF，或者导出 Markdown 和配图。原文件不变。

换电脑时，记得带上原书。管理菜单里的备份只包含阅读数据，包括进度、书签和批注。数据目录是 `%LOCALAPPDATA%\CellBookViewer`。

## 开发

C++20 和 Win32，使用 MuPDF 和 PDFium。[构建和测试](BUILD.md) · [反馈问题](https://github.com/lsd985211-sketch/PDFShelf/issues) · [AGPL-3.0-or-later](LICENSE)
