# ScreenCapPlus

轻量级 Windows 悬浮截图工具。点一下托盘图标框选区域，截图会以无边框、置顶、可拖动的形式钉在屏幕上，并支持**多显示器**。

**作者：** Pumpking · **版本：** 1.0.0

灵感来自经典小工具 ScreenCap（ftchan5，2008），本项目为完整重写，并补上多屏支持。

## 功能

- 托盘左键一键截图
- 可在任意显示器框选，支持跨屏选区
- 截图无边框、始终置顶、可拖动
- 双击关闭单张截图
- 可同时保留多张
- 截图右键：保存 / 复制 / 隐藏
- 托盘菜单：隐藏全部 / 显示全部 / 关闭全部 / 退出
- `Esc` 取消截图，或关闭当前聚焦的图钉

## 下载

到 [Releases](https://github.com/gn131131/ScreenCapPlus/releases) 页面，打开最新版本后下载附件里的 **`ScreenCapPlus.exe`**，保存后直接运行即可。

> 只有把 exe 作为 Release 的 **Assets（附件）** 上传后，别人才能在 Release 页直接下载。仅发布源码压缩包时看不到独立 exe。

## 运行要求

- Windows 10 / 11
- [.NET 8 Desktop Runtime](https://dotnet.microsoft.com/download/dotnet/8.0)

## 使用方法

1. 运行 `ScreenCapPlus.exe`（无主窗口，只显示托盘图标）
2. 左键点击托盘图标开始截图
3. 拖动框选区域；按 `Esc` 取消
4. 截图钉在屏幕最上层，可随时拖动对照

## 自行构建

```bash
dotnet build -c Release
dotnet publish -c Release -o publish
```

生成文件在 `publish/ScreenCapPlus.exe`。

## 许可证

MIT，详见 [LICENSE](LICENSE)。

概念灵感来自 ScreenCap（ftchan5 / CUHK，2008）；本仓库代码均为原创。
