# ScreenCapPlus

Lightweight floating screenshot tool for Windows. Click once, drag a region, and the capture stays on top as a borderless, movable pin — across **all monitors**.

**Author:** Pumpking · **Version:** 1.0.0

Inspired by the classic [ScreenCap](https://processchecker.com/file/ScreenCap.exe.html) by ftchan5 (2008). This is a from-scratch rewrite with multi-monitor support.

## Features

- Tray-icon capture — left-click to start
- Region select on any / across monitors
- Borderless, always-on-top floating shots
- Drag to move · double-click to close
- Multiple pins at once
- Right-click a pin: Save / Copy / Hide
- Tray menu: Hide All / Show All / Close All / Exit
- `Esc` cancels capture or closes the focused pin

## Requirements

- Windows 10/11
- [.NET 8 Desktop Runtime](https://dotnet.microsoft.com/download/dotnet/8.0)

## Build

```bash
dotnet build -c Release
dotnet publish -c Release -o publish
```

Run `publish/ScreenCapPlus.exe`.

## Usage

1. Start `ScreenCapPlus.exe` (tray icon only, no main window)
2. Left-click the tray icon
3. Drag to select; `Esc` to cancel
4. Use the floating pin as a reference overlay

## License

MIT — see [LICENSE](LICENSE).

Concept inspired by ScreenCap (ftchan5 / CUHK, 2008); all code here is original.
