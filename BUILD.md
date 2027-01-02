# 构建 PDF 书架

两个平台各自独立构建，互不需要对方的工具链。

| 平台 | 工具 | 说明 |
| --- | --- | --- |
| Windows 10 / 11 x64 | Zig 0.14.1、Python 3.11+ x64、PowerShell 7、VC++ 运行库 | [windows/BUILD.md](windows/BUILD.md) |
| Android 8.0 及以上 | JDK 21、Python 3.11+、Android SDK Platform 36、Build Tools 36.1.0 | [android/README.md](android/README.md#从源码构建) |

Windows 版输出 `windows/build/release/PdfShelf.exe`，安装包由 `windows/packaging/stage.py` 生成。Android 版输出 `android/build/PDFShelf-Android-1.1.0.apk`，签名文件不随源码分发。

## 两端共用的阅读规则

[shared/reading_rules.py](shared/reading_rules.py) 生成两端的主题继承、图注判定、正文引用排除和选区端点规则。改动后在仓库根目录运行 `python shared/reading_rules.py`，再运行 `python shared/reading_rules.py --check`。生成文件随源码提交，单个平台可以独立离线构建。Android 批注卡片的可见范围与延时从 Windows 的 reader_core.inc 和 reader_ui.inc 提取。若调整 Windows 计时或可见性判断，重新生成并检查两端行为。原生 PDF 文字坐标、手势、存储和菜单由各平台处理。

[返回项目首页](README.md)
