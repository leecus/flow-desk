# FlowDesk C++ Native

FlowDesk 的纯 C++20 / Win32 / Direct2D / DirectWrite 原生实现版本：无 .NET 运行时依赖、静态链接 CRT（`/MT`），单文件体积约 **346 KB**。

## 特性

- **极简无边框界面**：`WM_NCCALCSIZE` / `WM_NCHITTEST` 自定义一体顶栏 + Windows 11 原生圆角（`DWMWCP_ROUND`），支持浅色/深色模式、海蓝/松绿/紫藤三套主题与字号缩放。
- **多窗格与多标签**：单栏 / 双栏 / 四格布局、可拖动分隔线、独立标签页、可点击 `/` 面包屑路径栏（`Ctrl+L` 编辑路径）与实时筛选（`Ctrl+F`）。
- **双视图与异步缩略图**：虚拟化详细列表与缩略图画廊，图片采用 WIC 异步解码，视频封面走原生 `IShellItemImageFactory`。
- **内置文件预览（空格 / `Alt+P`）**：支持图片缩放预览、文本/代码等宽预览与文件元数据展示。
- **原生文件操作**：复制/剪切/粘贴（系统剪贴板 `CF_HDROP`）、新建文件夹（`Ctrl+Shift+N`）、重命名（`F2`）、移至回收站（`Delete`）、右键菜单与侧边栏实时磁盘剩余空间条。

## 编译

需安装 Visual Studio 2022/2026 C++ 桌面开发工具链（MSVC x64 + Windows SDK），在仓库根目录或 `cpp-native` 目录执行：

```powershell
powershell -ExecutionPolicy Bypass -File .\cpp-native\build.ps1
```

输出产物位于 `cpp-native\build\FlowDeskCpp.exe`。
