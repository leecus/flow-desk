# FlowDesk C++ Native

适用于 Windows x64 的多窗格文件管理器。使用 C++20、Win32、Direct2D 和 DirectWrite，静态链接 CRT（`/MT`），无需单独安装 .NET 或 VC++ 运行库。

## 安装

在 [GitHub Releases](https://github.com/leecus/flow-desk/releases) 中选择标签以 `-cpp` 结尾的版本。

- **FlowDesk-Cpp-Setup-x64.exe** 安装到当前用户的 `%LOCALAPPDATA%\Programs\FlowDeskCpp`，提供开始菜单入口、可选桌面快捷方式和卸载程序。
- **FlowDeskCpp-x64.exe** 是可直接运行的单文件程序。

升级前请先关闭正在运行的 FlowDesk C++，再运行新版安装程序。

## 特性

- 单栏、双栏和四格布局，支持独立标签页、可拖动分隔线和键盘导航。`Ctrl+B` 折叠侧栏，`F6` 切换窗格。
- 石墨、海蓝、松绿和紫藤四套配色，支持浅色、深色模式及字号调整。
- `Ctrl+L` 编辑路径，`Ctrl+1` 切换列表，`Ctrl+2` 切换缩略图。
- `Ctrl+F` 打开搜索框，默认包含子目录，并保留当前标签页的搜索范围。关闭「子目录」可只查当前文件夹，`Ctrl+Shift+F` 可重新开启递归搜索。
- 普通关键词匹配文件名的一部分，带通配符时匹配完整文件名。`*` 匹配零个或多个字符，`?` 匹配一个字符，例如 `*.jpg`、`报告?.pdf`。也支持全角 `＊` 和 `？`。
- 从本地固定磁盘根目录递归搜索时，并行读取目录并分批显示结果。扫描结束后按所选列排序，切换排序无需重新扫描。
- 右键单个 ZIP，选择「解压到同名文件夹」或「解压到…」。遇到同名文件夹时自动编号。支持未加密的 Store 和 Deflate 格式，长任务可在进度窗口中取消。
- 目录读取和图片、视频缩略图加载在后台进行。视频封面取决于 Windows 的格式支持。
- 空格键或 `Alt+P` 打开预览，支持图片缩放、GIF 动画、视频封面、文本、代码和文件元数据。
- 支持复制、剪切、粘贴、新建文件夹（`Ctrl+Shift+N`）、重命名、收藏和删除确认。

## 编译

安装 Visual Studio 的 C++ 桌面开发工具链（MSVC x64、Windows SDK）。生成安装包还需安装 NSIS 3。以下命令在仓库根目录运行。

```powershell
.\cpp-native\build.ps1              # 构建主程序
.\cpp-native\build.ps1 -Test        # 编译并运行回归测试
.\cpp-native\build.ps1 -Installer   # 构建主程序和安装包
```

默认输出到 `cpp-native\build\`。安装包从主程序的版本资源读取版本号，发版时请同步更新 `app.rc` 中的 `APP_VERSION` 和 `APP_VERSION_TEXT`。

ZIP 读取使用随源码提供的 [miniz 3.1.2](third_party/miniz/LICENSE)，静态编入 EXE，无需额外安装解压软件。
