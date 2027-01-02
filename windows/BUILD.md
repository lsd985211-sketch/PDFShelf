# 在 Windows 上构建 PDFShelf

在 Windows x64 上准备以下工具。

| 工具 | 用途 |
| --- | --- |
| [Zig 0.14.1](https://ziglang.org/download/) | 编译和链接。将 `zig.exe` 加入 PATH，或设置 `ZIG_EXE` 为其完整路径 |
| Python 3.11+ x64 与 PowerShell 7 | 在命令行中使用 `python` 和 `pwsh` |
| [Microsoft Visual C++ x64 运行库](https://aka.ms/vc14/vc_redist.x64.exe) | 本地构建需要 14.51.36247 或更高版本的 v14 运行库 |

[返回项目首页](../README.md) · [Android 构建](../android/README.md)

在 PowerShell 中执行以下命令。仓库按平台分目录，Windows 工程在 `windows/` 下。

```powershell
git clone https://github.com/lsd985211-sketch/PDFShelf.git
cd PDFShelf/windows
python build/prepare.py
pwsh -NoProfile -File build/build.ps1
.\build\release\PdfShelf.exe
```

首次准备依赖需要联网。[prepare.py](build/prepare.py) 从 PyPI 下载两个固定版本的 Windows x64 wheel，校验 SHA-256 后提取头文件、动态库和许可文件。它不会向 Python 环境安装包。运行时请保留 `build/release` 中的 DLL 和 `assets` 文件夹。

## 本地打包与验证

在编译成功后执行以下命令。打包脚本会重新生成 `build/release-root`，请勿在其中存放个人文件。

```powershell
python packaging/stage.py --no-build --no-installer
$exe = Resolve-Path .\build\release-root\dist\PdfShelf\PdfShelf.exe
(Start-Process -FilePath $exe -ArgumentList '--verify-only' -Wait -PassThru).ExitCode
```

返回 `0` 表示文件与版本清单一致。生成安装包另需 Inno Setup 7 和简体中文语言文件。设置 `PDFSHELF_ISCC` 指向 `ISCC.exe`，再执行 `python packaging/stage.py --no-build`。安装包输出到 `build/release-root/out`。

## 界面回归测试

在已登录的 Windows 桌面会话中执行。测试使用临时目录与自动生成的 PDF，无需提供书籍。除下述外壳通知测试外，界面测试使用独立桌面。推荐在 Python 虚拟环境中安装测试依赖。

```powershell
python -m pip install PyMuPDF==1.28.0 pywin32 psutil Pillow
pwsh -NoProfile -File build/build.ps1 -TestBuild
python -B tests/recovery_search.py
python -B tests/notes_recovery.py
python -B tests/shortcut_notify.py
python -B tests/shortcut_actions.py
python -B tests/open_mode.py
python -B tests/search_cards.py
python -B tests/search_follow.py
python -B tests/color_memory.py
python -B tests/table_selection.py
python -B tests/toolbar_anchor.py
python -B tests/reader_actions.py
python -B tests/record_safety.py
```

连续翻页和滚动条测试也使用独立桌面。运行 `python -B tests/scrub_quality.py` 可自动生成测试书，检查同一次拖动内的加速、减速、停顿、反向和松手定位。也可以传入 417 页纵向测试书，用同一文件运行 `tests/key_turns.py`、`tests/slider_motion.py` 和 `tests/scrub.py`。后者报告实际页面绘制次数、预览宽度、最长更新间隔和恢复清晰画面的耗时。

快捷方式测试只操作测试版的临时 `TestDesktop`。通知测试需要登录会话内的 Windows 外壳服务，使用同一桌面上的隐藏书架窗口接收事件。操作测试在独立桌面验证右键创建、重名保护、切书、重新打开与长中文文件名。

## 安装器与离线运行库

安装器以 x64 模式运行，检查系统 DLL 的版本及可加载性。交互安装会在补齐前征询用户，静默安装维持自动处理。离线环境可将 [Microsoft VC++ x64 14.52.37025](https://download.visualstudio.microsoft.com/download/pr/c5d455ba-0384-409f-a5c4-c8faba4b0205/7ACA0477C32519E54D888102ECF02495C8C05F83D61858A73BF75958DDC29835/VC_redist.x64.exe) 命名为 VC_redist.x64.exe 放到安装包旁。安装器会按 [runtime.iss](packaging/runtime.iss) 中的 SHA-256 校验。若系统登记了更新版本但无法加载，请用 Windows 的已安装应用修复该版本后重试。

[安装器回归测试](tests/runtime_check.py)需要 Inno Setup 7 和上述离线包。在 PowerShell 中设置 `PDFSHELF_ISCC` 后运行以下命令。测试模拟安装与修复流程，不会安装或修改系统运行库。

```powershell
python -B tests/runtime_check.py .\VC_redist.x64.exe
```

## 许可证和第三方组件

PDFShelf 的项目代码采用 [GNU AGPL 第 3 版或后续版本](../LICENSE)（`AGPL-3.0-or-later`）。第三方组件保留各自的许可证。

- [MuPDF](https://mupdf.readthedocs.io/en/latest/license.html) 用于 PDF 渲染、文本提取和批注。构建使用 [PyMuPDF 1.28.0](https://pypi.org/project/PyMuPDF/1.28.0/) 内的 MuPDF 1.29.0 头文件与动态库。
- [PDFium](https://pdfium.googlesource.com/pdfium/) 用于预览。构建使用 [pypdfium2 5.16.1](https://pypi.org/project/pypdfium2/5.16.1/) 内的 PDFium 8216 和随附许可声明。
- SQLite 通过 Windows 自带的 `winsqlite3.dll` 调用。

[2.3.6 基线源码](https://github.com/lsd985211-sketch/PDFShelf/tree/v2.3.6)和 [MuPDF 源码](https://github.com/lsd985211-sketch/PDFShelf/releases/download/v2.3.6/mupdf-1.28.0-source.tar.gz)均可单独获取。MuPDF 源码包包含第三方库。使用归档中的源码时，先在解压目录执行 `git apply <补丁路径>` 应用[上游版本头文件变更](notices/mupdf-version.patch)，再按上游 Windows 构建流程生成 C++ 封装和 DLL。该变更将版本号从 1.28.0 更新为随 wheel 提供的 1.29.0。预编译文件的获取方式与哈希见 [prepare.py](build/prepare.py)。[PyMuPDF 打包脚本](https://github.com/pymupdf/PyMuPDF/tree/e9cdfc9e7fe3260efcc9d28713903f075ab05bce)与[第三方声明](notices/)可供核查。
