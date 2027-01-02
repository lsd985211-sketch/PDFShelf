# 构建 PDF 书架

两个平台各自独立构建，互不需要对方的工具链。

| 平台 | 工具 | 说明 |
| --- | --- | --- |
| Windows 10 / 11 x64 | Zig 0.14.1、Python 3.11+ x64、PowerShell 7、VC++ 运行库 | [windows/BUILD.md](windows/BUILD.md) |
| Android 8.0 及以上 | JDK 21、Python 3.11+、Android SDK Platform 36、Build Tools 36.1.0 | [android/README.md](android/README.md#从源码构建) |

Windows 版输出 `windows/build/release/PdfShelf.exe`，安装包由 `windows/packaging/stage.py` 生成。Android 版输出 `android/build/PDFShelf-Android-1.0.0.apk`，签名文件不随源码分发。

[返回项目首页](README.md)
