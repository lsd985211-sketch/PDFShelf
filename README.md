# PDF 书架

适用于 Windows 的 PDF 阅读器。每本书的阅读进度、书签和批注单独保存在本机，不改动原 PDF。

**[下载 2.3.8 安装包（Windows x64）](https://github.com/lsd985211-sketch/PDFShelf/releases/download/v2.3.8/PDFShelf-Setup-2.3.8-win-x64.exe)** · [更新记录](https://github.com/lsd985211-sketch/PDFShelf/releases) · [使用指南](docs/usage.md) · [反馈问题](https://github.com/lsd985211-sketch/PDFShelf/issues)

![在书中查找“月相”，左侧列出匹配的句子和页码，右侧标出原文位置](docs/reader.png)

## 阅读与批注

- **查找原文**　按 `Ctrl+F` 搜索。多个词用空格隔开，可限定在同一句或同一页。查完点“返回原位”，回到搜索前的段落。
- **摘录正文**　跨过表格拖选时，摘录和高亮会跳过识别出的表格。按住 `Ctrl` 再拖选可保留表格。
- **整理笔记**　文字和插图都能加批注。可导出带批注的 PDF，或将笔记导出为 Markdown 和配图。

## 安装与备份

支持 Windows 10 / 11 x64。如果缺少 VC++ 运行库，安装程序会提示补装。[离线安装说明](BUILD.md#安装器与离线运行库)

将 PDF 拖入书架即可添加。书架只记录文件路径。换电脑时，除了[备份阅读数据](docs/usage.md#备份与迁移)，还需单独复制原书。

## 开发

当前源码版本为 2.4.0。PDF 书架使用 C++20 和 Win32 开发，采用 MuPDF 渲染页面、PDFium 生成预览。

[构建与测试](BUILD.md) · [第三方组件](BUILD.md#许可证和第三方组件) · [AGPL-3.0-or-later](LICENSE)
