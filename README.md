# SINO OS

SINO 是一个用 C 和汇编编写的 32 位 x86 实验操作系统。图形版支持中文桌面、网页浏览和局域网通信，命令行版启动后直接进入 SI-SHELL。

[下载完整包](https://github.com/SkysoftStudio-Felix/SINO-OS/raw/main/SINO-OS-AKN-20261213.zip) · [源码](<SINO-OS-AKN-20261213/01 源代码>) · [English](README.en.md)

> 图形版基于 [AKN 的 old_gui](https://github.com/akingno/SINO-OS_Fork_by_AKN/tree/403105bc7324007ed8de7759e9e07ab1d00db55c) 继续开发。命令行版保留 [AKN 的 cpp](https://github.com/akingno/SINO-OS_Fork_by_AKN/tree/3d3c74779627962b6d7c226a92d907dddd1261cb) 原版。

## 运行截图

| 文件管理器 | MiniGL 立方体 |
| :---: | :---: |
| ![中文桌面和文件管理器](Documentation/Screenshots/sino-files.png) | ![MiniGL 纹理立方体](Documentation/Screenshots/sino-cube.png) |

<details>
<summary>查看命令行版 SI-SHELL</summary>

![SI-SHELL 帮助命令](Documentation/Screenshots/sino-shell.png)

</details>

## 在 AKN 基础上的改动

- **网络**　接入 E1000 和 DHCP，新增 HTTP/HTTPS 文本浏览器、局域网聊天和文件传输。
- **桌面**　新增任务管理器、AC97 音频播放、MiniGL 软件渲染和小游戏，改进线程调度。
- **硬件**　新增 USB 热插拔、FAT32 镜像文件操作、AHCI 与 NVMe 只读访问及 GPT 分区识别。图形版支持 BIOS 和 x64 UEFI 双启动。

[完整改动清单](SINO-OS-AKN-20261213/我的改动清单.md) · [构建说明](SINO-OS-AKN-20261213/README.txt) · [原版与 SysBASIC](https://github.com/SkysoftStudio-Felix/SINO-OS/tree/bf0cad19002adf8f8f6d8be3efce1c044b05e252)

## 运行

Windows 安装 [QEMU](https://www.qemu.org/download/#windows) 后解压完整包，在「02 GUI 版」或「03 命令行版」中双击 **启动.cmd**。

也可以直接挂载 [图形版 ISO](<SINO-OS-AKN-20261213/02 GUI 版/SINO.iso>) 或 [命令行版 ISO](<SINO-OS-AKN-20261213/03 命令行版/SINO.iso>)。截图来自 QEMU，尚未验证实体机。聊天和文件传输未加密，仅建议在可信局域网使用。
