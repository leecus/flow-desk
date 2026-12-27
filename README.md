# FlowDesk

FlowDesk 是一款 Windows 多窗格文件管理器。可以在左侧浏览照片和视频，在右侧打开目标文件夹，按空格查看文件内容，再拖放整理文件。

**[下载 Windows x64 安装包](https://github.com/leecus/flow-desk/releases/latest/download/FlowDesk-Setup-x64.exe)** · [发布记录](https://github.com/leecus/flow-desk/releases)

## 安装

适用于 Windows 10 2004（内部版本 19041）及以上的 x64 系统。安装包包含 .NET 10 运行时，默认安装在当前用户的 `%LOCALAPPDATA%\Programs\FlowDesk`。可在 Windows 的「已安装的应用」中卸载。

首次打开时默认浏览 C 盘。关闭窗口时，FlowDesk 将标签页、布局、收藏、主题和字号保存在 `%LOCALAPPDATA%\FlowDesk\settings.json`，下次启动会恢复。

## 使用

- 单栏、双栏和四格布局支持独立标签页和可拖动分隔线。跨窗格拖放默认复制，按住 Shift 拖动可移动。
- 列表和缩略图视图可分别设置。缩略图按可见区域加载，缓存最多保留 192 项，估算像素数据上限为 24 MiB。
- 批量重命名支持查找替换和编号。例如，`旅行_{n}_{name}` 会保留原文件名并添加前缀和序号，应用前可核对新名称。
- 海蓝、松绿、紫藤均支持浅色和深色模式。使用顶部 A− 和 A+ 调整字号。

| 快捷键 | 操作 |
| --- | --- |
| Ctrl + T / Ctrl + W | 新建或关闭标签页 |
| Ctrl + L / Ctrl + F | 输入路径或筛选当前目录 |
| Ctrl + 1 / Ctrl + 2 | 切换列表或缩略图 |
| 空格 / Alt + P | 开关文件预览 |
| Ctrl + Shift + R | 批量重命名 |
| Ctrl + Shift + N | 新建文件夹 |

## 预览范围

支持图片、文本、代码、PDF 和视频。PDF 使用 PDFium 按页渲染。视频默认静音，点击播放才加载播放器，格式支持取决于 Windows 的解码器。

Office 预览提供 Word 正文摘录、Excel 单元格和 PowerPoint 幻灯片文字。表格最多读取前 100 行、每行前 12 个单元格。复杂排版和图表请使用原应用查看。旧版 DOC、XLS、PPT 需要系统安装对应的文本筛选器。

## 开发

在 Windows 上安装 .NET 10 SDK 后，从仓库根目录执行以下命令。

```powershell
dotnet build FlowDesk.csproj -c Release
dotnet run --project FlowDesk.csproj -c Release
```

运行界面自测时，请使用空的工作目录。测试会生成截图和 `verify.log`，临时数据会在结束时清理。可在工作目录提供两页以上的 `flow-test.pdf` 和可播放的短视频 `flow-test.mp4`，以覆盖 PDF 和视频测试。

```powershell
$app = (Resolve-Path .\bin\Release\net10.0-windows10.0.19041.0\FlowDesk.exe).Path
$work = New-Item -ItemType Directory -Path ("artifacts/test-" + [guid]::NewGuid())
Start-Process -FilePath $app -ArgumentList '--verify' -WorkingDirectory $work.FullName -Wait
Get-Content (Join-Path $work.FullName 'verify.log')
```

构建安装包需要 PowerShell 7 和 NSIS 3。运行 `pwsh -File .\installer\build.ps1`，脚本会在 `artifacts` 下创建独立目录并输出安装包路径和 SHA-256。第三方许可文本见 [installer/Licenses](installer/Licenses)。
