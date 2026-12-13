SINO OS  |  2026-12-13

01 源代码     old_gui 是继续开发的图形版，cpp 是 AKN 命令行版。各自保留 README、LICENSE 和开发脚本。
02 GUI 版     SINO.iso 支持 BIOS 和 x64 UEFI。建议先用 BIOS 运行，F1 打开文件管理器，F2 打开终端。
03 命令行版   SINO.iso 使用 BIOS，进入 SI-SHELL 后键入 help。

Windows 使用方法
完整解压到可写目录，进入任一运行目录，双击“启动.cmd”。脚本使用 QEMU 的 BIOS 启动，两版各自创建一个 16 MiB 的 data.img 保存数据。不要同时启动同一个版本。备份时请先退出虚拟机。
需另装 Windows 版 QEMU（https://www.qemu.org/download/#windows）。可将 SINO_QEMU_DIR 指向含 qemu-system-i386w.exe 或 qemu-system-x86_64.exe 的目录。包中不含 QEMU。
也可直接将 ISO 挂载到虚拟光驱，选择标准 VGA 和 128 MiB 以上内存。GUI 版网络使用 E1000，音频使用 AC97。UEFI 测试使用 256 MiB、x64 OVMF、标准 VGA、关闭安全启动的虚拟机。镜像用于直接启动，未包含硬盘安装向导。
两版均用 QEMU 无窗口模式核验了启动日志，分别到达 SINO desktop ready 和 CONSOLE SHELL ready。未逐项验证交互或实体机。

源码构建
分别进入 old_gui 或 cpp，按各自 README 配置环境，再执行 powershell -ExecutionPolicy Bypass -File .\dev.ps1 -BuildOnly
图形版双启动 ISO 另需在 old_gui 的 Source Code 目录执行 node tools/build-uefi.js "原始 BIOS 版 SINO.iso 的完整路径"。输出为原镜像旁的 SINO-UEFI.iso，打包时已将它命名为 02 GUI 版\SINO.iso。
