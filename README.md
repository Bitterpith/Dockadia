# Dockadia

Dockadia 为 Windows 原生任务栏提供可切换的主题，包含一些更有质感的材质或轻互动性的场景主题。

## 使用

适用于 Windows 11 x64。解压后，双击 `Dockadia.exe` 即可运行。

右键单击 Dockadia 托盘图标可打开主题菜单。左键单击可触发当前主题的互动。在「打击垫」中，左键依次切换双排经典优化、双排烟花和三排烟花，下次启动会记住选择。

更新时先退出 Dockadia。如果 Windows 提示文件正在使用，把新版解压到新文件夹再运行。如果旧版仍在原处，可在新版托盘菜单里重新勾选「开机自启动」。

## 构建

安装 Visual Studio Build Tools 的 MSVC x64 工具集和 Windows 11 SDK，运行 `build.cmd`。运行 `package.ps1` 可生成便携包，输出在 `out/`。

## 许可证

[MIT](LICENSE)
