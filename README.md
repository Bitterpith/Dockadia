# Dockadia

这是 Windows 11 原生任务栏的全宽玻璃材质原型。它读取紧邻任务栏的一小条可见画面。毛玻璃以扩散和细颗粒为主，液态玻璃使用较轻的模糊、边缘像素位移和定向高光。渲染层放在任务栏后方，鼠标操作仍由 Windows 处理。

## 在 Windows 11 x64 上试用

1. 编译时运行 `build.cmd`。需要 MSVC x64 和 Windows SDK。
2. 预览时让任务栏背景透明。可以用 TranslucentTB 的「在桌面时 → 透明」，并取消覆盖它的窗口状态。保持原有的任务栏自动隐藏设置即可。
3. 打开 `out\Dockadia.exe`。右键托盘里的 **Dockadia**，选择「毛玻璃」「液态玻璃」或「液态玻璃 · DXGI 实验」。在浅色窗口、深色窗口和桌面之间切换，观察整条栏。命令行使用 `--liquid`、`--dxgi` 或 `--frosted` 切换，`--stop` 退出预览。

首版适用于位于主屏底边的全宽任务栏。毛玻璃取栏高约四分之一的相邻画面，沿横向扩散后复用一行底色填满整栏。两种 GDI 材质都随画面变化提高取样频率，动态时目标约 30 Hz，平稳后逐步降至每 250 ms 探测一次。画面相同时跳过模糊和重绘。全屏时暂停取样。

GDI 连续约 3.5 秒无需重绘后会释放整栏绘制缓冲。Windows 保留最后一帧，下一次需要绘制时重新创建缓冲。液态玻璃的 CPU 绘制在每帧内复用两条插值扫描线。

DXGI 实验模式用 Desktop Duplication 等待桌面变化。只有变化区域与取样带相交时才在 GPU 上缩小画面并复核像素。画面改变后，GPU 继续完成模糊、折射和 DirectComposition 提交。全屏时关闭捕获，退出全屏时恢复。当前适用于横向主屏，图形后端不可用时会回到 GDI 液态玻璃。

材质参数在 `src/frost.cpp`。设计参考包括 [FrostyGlass](https://github.com/ramensoftware/windows-11-taskbar-styling-guide/blob/main/Themes/FrostyGlass/README.md)、[Apple 材质设计指南](https://developer.apple.com/design/human-interface-guidelines/materials) 和 [Taskbar Liquid Glass](https://github.com/AlexVishnevsky/taskbar-liquid-glass#how-it-works)。
