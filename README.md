# ScreenCapPlus

轻量级 Windows 悬浮截图工具（原生 C++/Win32）。点一下托盘图标框选区域，截图会以无边框、置顶、可拖动的形式钉在屏幕上，并支持**多显示器**。

**作者：** Pumpking · **版本：** 1.0.0

灵感来自经典小工具 ScreenCap（ftchan5，2008），本项目为完整重写，并补上多屏支持。

## 功能

- 托盘左键一键截图
- 可在任意显示器框选，支持跨屏选区
- 托盘右键「滚动截屏」：指向窗口自动高亮，点击后自动滚动拼接，到底结束
- 截图无边框、始终置顶、可拖动
- 双击关闭单张截图
- 可同时保留多张
- 截图右键：保存 / 复制 / 隐藏
- 托盘菜单：隐藏全部 / 显示全部 / 关闭全部 / 退出
- 防止重复启动
- `Esc` 取消截图，或关闭当前聚焦的图钉

## 下载

到 [Releases](https://github.com/gn131131/ScreenCapPlus/releases) 下载最新的 `ScreenCapPlus.exe`，直接运行即可。

## 运行要求

- Windows 10 / 11（x64）
- 无需安装运行库，下载后双击即可使用（约 180KB）

## 使用方法

1. 运行 `ScreenCapPlus.exe`（无主窗口，只显示托盘图标）
2. 左键点击托盘图标开始截图
3. 拖动框选区域；按 `Esc` 取消
4. 截图钉在屏幕最上层，可随时拖动对照

## 自行构建

需要 Visual Studio 2022（含「使用 C++ 的桌面开发」）。

```bat
build.bat
```

生成文件：`publish\ScreenCapPlus.exe`。

## 许可证

MIT，详见 [LICENSE](LICENSE)。

概念灵感来自 ScreenCap（ftchan5 / CUHK，2008）；本仓库代码均为原创。
