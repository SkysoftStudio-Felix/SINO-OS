# SINO OS

SINO is an experimental 32-bit x86 operating system written in C and assembly. The desktop includes a text browser and LAN tools. The command-line edition boots straight into SI-SHELL.

[Download both editions](https://github.com/SkysoftStudio-Felix/SINO-OS/raw/main/SINO-OS-AKN-20261213.zip) · [Source](<SINO-OS-AKN-20261213/01 源代码>) · [中文](README.md)

> The desktop builds on [AKN’s old_gui](https://github.com/akingno/SINO-OS_Fork_by_AKN/tree/403105bc7324007ed8de7759e9e07ab1d00db55c). The CLI preserves [AKN’s cpp](https://github.com/akingno/SINO-OS_Fork_by_AKN/tree/3d3c74779627962b6d7c226a92d907dddd1261cb) unchanged.

## Screenshots

| File manager | MiniGL cube |
| :---: | :---: |
| ![Desktop and file manager](Documentation/Screenshots/sino-files.png) | ![Textured MiniGL cube](Documentation/Screenshots/sino-cube.png) |

<details>
<summary>Show SI-SHELL</summary>

![SI-SHELL help](Documentation/Screenshots/sino-shell.png)

</details>

## Changes since AKN

- **Network** — E1000, DHCP, a text browser with HTTP and HTTPS, LAN chat and file transfers.
- **Desktop** — Task manager, AC97 playback, MiniGL software rendering, a small game and revised thread scheduling.
- **Hardware** — USB hotplug, FAT32 image operations, read-only AHCI and NVMe access, GPT discovery and dual BIOS/x64 UEFI boot for the desktop.

[Full notes in Chinese](SINO-OS-AKN-20261213/我的改动清单.md) · [Original edition and SysBASIC](https://github.com/SkysoftStudio-Felix/SINO-OS/tree/bf0cad19002adf8f8f6d8be3efce1c044b05e252)

## Run

On Windows, install [QEMU](https://www.qemu.org/download/#windows), extract the ZIP and run **启动.cmd** in either runtime folder.

You can also mount the [desktop ISO](<SINO-OS-AKN-20261213/02 GUI 版/SINO.iso>) or [CLI ISO](<SINO-OS-AKN-20261213/03 命令行版/SINO.iso>). Screenshots were captured in QEMU. Physical hardware remains untested. Use chat and file transfer only on trusted networks because they are unencrypted.
