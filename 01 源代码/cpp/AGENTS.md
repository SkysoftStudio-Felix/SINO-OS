# SINO 开发对话入口

适用范围：本仓库。先确定任务所属区域，读下表列出的入口与对应测试；接口或证据不足时再沿调用链扩大范围。无需先扫描全仓。

## 仓库结构

| 目录 | 说明 |
| --- | --- |
| `Source Code/` | 唯一开发源码目录 |
| `Source Code/src32/` | 内核（C++17 + x86 汇编） |
| `Source Code/src32/task/` | 进程、线程、调度；task.h 为跨模块接口，internal.h 不向其他子系统暴露 |
| `Source Code/src32/sync/` | 单核短临界区与同步边界；IrqGuard 保存/恢复原 IF |
| `Source Code/src32/mm/` | 独立内存管理子系统（page.cpp、slab.cpp、kmalloc.cpp、paging.cpp、uaccess.cpp） |
| `Source Code/src32/vfs/` | 新 VFS 引用/挂载/路径/范围/发布、授权、请求执行器、打开内容与文件/目录 v2（vfs.h、backend.h、authority.h、request.h、open_file.h、directory.h、abi.h；契约 docs/vfs-core.md）；现有 RAM 节点与启动文件服务仍在 legacy.cpp/h |
| `Source Code/user/` | Ring 3 CLI 程序（gsh、gcmd、tview、writer 等） |
| `Source Code/tools/` | 构建、发布与共享开发工具 |
| `Source Code/tests/` | 稳定套件、Ring 3 探针、共享工具；TESTING.md 为 AI 选测入口 |
| `Source Code/tests/development/` | 当前功能的临时测试；显式登记和收尾，不自动回归 |
| `Source Code/docs/` | 技术契约文档，README.md 为分类索引 |
| `Source Code/tutorials/` | 学习用 HTML 教程，开发时不修改；已 gitignore |
| `Source Code/disk32/` | 启动盘内容与字体资源 |
| `Documentation/` | 项目文档、许可与截图 |
| `Build Output/` | 构建产物（不提交） |
| `akn_learning/` | 本地个人教材，干净 clone 中没有它 |

解压发行包（`SINO-*-SysBASIC-*-Chinese/`）是参考副本，不是开发源码。

## 当前测试约定

日常验收范围：启动、严格进程、文件与持久化、流与会话、Shell。文字控制台专项允许仅针对其 PS/2 输入发送 QMP 按键并读取 VGA 文字内存。键盘扫描码、终端和编辑器的宿主逻辑测试保留。

每个开发步骤只自动运行与改动直接相关的命令和接口测试，合计最多 50 项（含选跑的旧用例）。每个专项的自动验收可执行最多 20 个相关用例。运行前确认用例数，成功只通过摘要脚本查看结果，失败才查看对应日志片段。统一回归用 `test-summary.ps1 -RunDirectory <本轮目录>`，独立专项用 `test-summary.ps1 -ReportFile <本次精确JSON路径>`；不自动猜测报告或把旧摘要当作当前验收。

**AI 选测必须先读 [模块 → 测试命令指南](Source Code/tests/TESTING.md)，只匹配本次模块及追加条件。** 不逐个查阅所有测试，不因修改 task/process.cpp 等共享文件就全跑关联模块。完整目录仅在指南没有对应项、需要明确追加或用户要求列举时查阅。

- 运行前说明模块、命令、选择原因和用例数；统一入口用同一选择加 `-List` 预览。重复/重叠选择自动去重；漏跑、重跑或额外 ID 不能通过。
- 通过后停止。仅因新的修改、失败或明确的未验证影响扩大或重跑；50/20 是上限，不是目标。测试器检查仅在测试框架变化时运行，纯文档/目录说明修改不启动系统回归。
- `-Full` 仅供用户显式全量验收，AI 不以此绕过本步限制。压力和全量 core 不自动追加。同一轮共用构建与摘要；源码/测试身份变化后遵守重建检查，不强行复用旧镜像。

稳定业务用例在 tests/host/suites/，不互相调用；固定 ID 在 tests/support/regression-cases.json，组合仅放在 regression-suites.js / regression-catalog.js。统一入口保留 24 个功能组 / 258 个固定 ID（core 23 组 / 249 项，stress 1 组 / 9 项）。新增或修改入口时同步更新模块指南；全部数量和其他专项见 [当前测试目录](Source Code/docs/test-catalog.md)。

常用测试选择（仓库根目录，PowerShell）：

```powershell
.\regression.ps1 -Suite persistence   # 独立持久化检查，4 项
.\regression.ps1 -Suite core -Full    # 非 GUI 基础回归，仅显式手动全量运行
.\regression.ps1 -BuildOnly           # 仅准备 ShellBridge 镜像及符号，不执行测试
```

开发中临时测试放在 [tests/development/](Source Code/tests/development/README.md)，按模块/功能命名，在 [INDEX.md](Source Code/tests/development/INDEX.md) 登记命令、数量及启用/收尾条件。只在当前功能需要时运行，不默认加入稳定回归；功能完成必须决定提升稳定覆盖、合并重复、迁入压力专项或删除临时验证，并清理活动登记。

## 常用命令（Windows PowerShell，仓库根目录）

| 意图 | 命令 | 说明 |
| --- | --- | --- |
| 确认基线 | `git status -sb`、`git log -1 --oneline` | 编辑前先看；保留已有改动 |
| 运行系统 | `.\启动开发版.cmd` | 重新构建并打开可见 QEMU；先关闭旧开发窗口 |
| 只编译 | `powershell -NoProfile -ExecutionPolicy Bypass -File .\dev.ps1 -BuildOnly` | 生成 ISO，不启动 VM |
| 无界面启动检查 | `node 'Source Code/tests/host/test-boot.js' 'Build Output/dev/runs/<本轮构建编号>'` | 使用 BuildOnly 目录，核对 ISO 和启动日志 |
| 编译并验证 Ring 3 | `powershell -NoProfile -ExecutionPolicy Bypass -File .\dev.ps1 -VerifyOnly` | 转入 process 无界面专项，8 项，使用私有盘 |
| 执行客户机命令 | `powershell -NoProfile -ExecutionPolicy Bypass -File .\test.ps1 -Command 'echo hello'` | 在私有无窗口 VM 中执行 |
| Shell 通道自测 | `powershell -NoProfile -ExecutionPolicy Bypass -File .\test.ps1 -SelfTest -Full` | 验证文本、文件、管道、状态及协议 |
| Shell 命令检查 | `powershell -NoProfile -ExecutionPolicy Bypass -File .\test.ps1 -SelfTest -Suite commands -Full` | 103 项命令与语法检查 |
| 全量基础回归 | `powershell -NoProfile -ExecutionPolicy Bypass -File .\regression.ps1 -Suite core -Full` | 按功能组合的非 GUI 回归，仅按需全量运行 |
| 查看回归结果 | `.\test-summary.ps1 -RunDirectory 'Build Output/dev/runs/<编号>'` | 不重跑，正常通过不展开；独立报告用 `-ReportFile` |
| 运行独立 CLI | `.\run.ps1 -Program /boot/clitest.snx -Arguments echo` | 严格进程，独立 stdout/stderr |
| 找接口 | `rg -n 'SYS_READ' 'Source Code/src32/task/process.cpp' 'Source Code/user/sdk.h'` | 替换符号和文件 |

日常启动检查先执行 `-BuildOnly`，再把该次输出目录传给 `tests/host/test-boot.js`。独立系统专项显式接收本次构建目录。GCC/Binutils 和 QEMU 路径不在环境中时，设置 `SINO_TOOLCHAIN` 与 `SINO_QEMU_DIR`，见 [环境说明](Source Code/docs/testing.md#环境要求)。

`node 'Source Code/verify-system.js'` 仅保留 1 个宿主键盘逻辑检查，不需要 ISO；系统功能验收使用 regression.ps1。注册表变更运行 tests/host/test-regression-plan.js（12 项），报告选择变更运行 tests/host/test-report-summary.js --group selections（4 项）；路径相对 Source Code/。

发行启动文件在 `Source Code/release/`：将 `SINO.iso`、`Start SINO.cmd`、`launch.ps1` 放在同一目录，从 ISO 启动，个人文件写入 `Data/data.img`。

Shell 宿主测试参数：`-ExpectedExitCode 1` 断言预期失败，`-TimeoutSeconds 5` 设置超时。报告在 `Build Output/dev/runs/shell-.../`。通道仅在 `-ShellBridge` 构建中启用。

## 系统地图（路径相对 Source Code/）

32 位 x86 BIOS，单体内核，纯文字控制台。窗口相关系统调用保留编号并返回错误。普通镜像通过 VGA 80×25 文字控制台自动进入 Ring 3 gsh；ShellBridge 镜像继续提供独立测试通道，gcmd、tview、writer 保留；brokerqa 是无界面 Shell / 会话探针，构建并打包到 ShellBridge 镜像。普通镜像自动启动 conhost.snx 和 gsh.snx，日志依次确认 `SINO CLI ready` 与 `CONSOLE SHELL ready`；US 键盘直接输入，文字屏幕仅显示 ASCII，UTF-8 文件数据保留。主循环依次推进 RTC、ShellBridge（启用时）、网络、用户线程；语言状态由 locale.cpp 持有。SYS_CONSOLE=0x150 仅授予内核启动的 conhost；普通或严格启动的相同程序也不能取得设备权限。

启动镜像固定 2.88 MB。开发、发行和验收默认 4096 MiB RAM、1 个虚拟 CPU；启动阶段的 64 MiB 临时映射保留。测试报告用 QMP 核对实际内存与 CPU；32 位非 PAE 仅管理 E820 在 4 GiB 以下的可用页，不保证安装 RAM 全部可用。

| 任务 | 起读文件 / 符号 | 对应验证入口 |
| --- | --- | --- |
| 开机文字 Shell | user/console_host.cpp、src32/console.cpp、task/process.cpp:SYS_CONSOLE、loader.asm | `node 'Source Code/tests/host/test-console.js' <普通 BuildOnly 目录>`；9 项，含阻塞空闲与键盘唤醒；追加 `--persistence` 为 3 项跨重启自动保存检查；契约 docs/text-console.md |
| 构建、引导 | build32.ps1、build-image32.js、src32/loader.asm、src32/kernel.cpp:kmain | `tests/host/test-boot.js ` |
| FAT12 启动卷 | src32/fs/boot_fat12.cpp:fs_init / fs_read / fs_read_at、src32/boot-ramdisk.h | 普通镜像无窗口启动；ShellBridge 验证 `/boot` 读取 |
| 物理页分配、启动页表 | src32/mm/page.cpp:page_init / kpage_alloc_run、page_internal.h:BuddyZone、src32/mm/paging.cpp:paging_bootstrap / paging_kernel_init | 普通镜像无窗口启动，核对启动日志 |
| 内核 slab 缓存 | src32/mm/slab.h、src32/mm/slab.cpp、src32/mm/page.h:PageFrame | 普通启动与 process 核对启动自检；页归属变更加 images、anonymous，详见 TESTING.md |
| 内核通用堆 | src32/mm/kmalloc.h、src32/mm/kmalloc.cpp、src32/mm/page.cpp:heap_page_alloc / heap_page_free | 普通启动与 process 核对大小类、清零、多页精确兜底、释放及页归属，基线见 TESTING.md |
| 用户页表、权限和线程栈 | src32/mm/paging.cpp、src32/mm/uaccess.cpp:uaccess_prepare、src32/task/process.cpp:launch_policy / alloc_user_stack | ShellBridge 中 `run -s /boot/poltest.snx paging-a/b` |
| 多用户页表与动态地址窗口 | src32/mm/paging.cpp:paging_user_map、src32/mm/vma.cpp:vma_find_gap | ShellBridge 中 `run -s /boot/poltest.snx paging-c` 系列；VMA 选址按 TESTING.md 验证 |
| 范围事务与配额 | mm/range.cpp、mm/address_space.cpp、task/process.cpp | `test-ranges.js <ShellBridge 目录>` 2 项（先 --list）；验证回滚、门禁及退出接管，追加规则见 TESTING.md |
| 匿名内存 | src32/task/process.cpp:anon_map / startRange，mm/range.cpp、address_space.cpp | ShellBridge 中 `run -s /boot/fstest.snx anon-*` 系列；范围改权与部分解除映射按 TESTING.md 选 e1 / e2 |
| 用户态 slab 分配器 | user/heap.h | `node 'Source Code/tests/host/test-user-heap.js'`；20 项，先 `--list` 预览 |
| SDK 堆与线程同步 | user/runtime.cpp、user/sdk.h | `node 'Source Code/tests/host/test-memory.js' heap '<ShellBridge 构建目录>'`；7 项，先 `heap --list` 预览；选测组合见 TESTING.md |
| 内存范围与用户复制边界 | src32/mm/e820.h、addr.h、uaccess.cpp；docs/mm-access.md | `node 'Source Code/tests/host/test-mm-boundaries.js'`；10 项，`--list` 预览；系统验收按 images / anonymous 选测 |
| 用户缓冲区校验 | src32/mm/uaccess.cpp、src32/task/process.cpp | ShellBridge 中 fstest.snx / termtest.snx 的 uaccess 系列 |
| 匿名页按需分配 | src32/task/process.cpp:anon_map / anonPage；task/scheduler.cpp:interrupt | ShellBridge 中 anon-lazy / anon-oom / anon-fault |
| 高页、SNX v2 与匿名内存 | src32/mm/page.cpp、src32/mm/paging.cpp、user/linker.ld | `tests/host/test-memory.js images ` 或 `anonymous <同一构建目录>`，不依赖历史镜像 |
| 调度、故障回收 | src32/task/scheduler.cpp:step / interrupt；task/process.cpp:serviceCleanup；src32/entry.asm | `regression.ps1 -Suite process`；8 项 |
| 系统调用与权限 | src32/api.h → src32/task/process.cpp:dispatchSyscall → src32/object.cpp；同步 user/sdk.h | `regression.ps1 -Suite policy`；契约 docs/os-interface.md |
| 内存回收优先级 | src32/task/process.cpp:launch_policy / SYS_RECLAIM_PRIORITY；src32/terminal.cpp:set_foreground | `regression.ps1 -Suite 'process,policy,shell-waits'` 15 项 + 普通启动 1 项；契约 docs/os-interface.md |
| 物理页水位与回收 | src32/mm/page.cpp:page_watermark；task/process.cpp:reclaimLowest；task/memory.cpp:serviceMemory / resumeMemory；task/scheduler.cpp:step | `node 'Source Code/tests/host/test-memory.js' reclaim '<ShellBridge 构建目录>'` 5 项（`reclaim --list`）；OOM 恢复选测见 TESTING.md；契约 docs/mm-access.md |
| 双池水位、低端兜底与迁移 | src32/mm/page.cpp:page_watermark_low / page_watermark_high / page_alloc；src32/mm/paging.cpp:paging_user_migrate_low；task/scheduler.cpp:migrateLowPages | `node 'Source Code/tests/host/test-memory.js' pools '<ShellBridge 构建目录>'` 4 项（`pools --list`）；PTE 迁移变化加 images 7、anonymous 7、普通启动 1；契约 docs/mm-access.md |
| 分池丢弃与进程回收 | src32/task/reclaim.cpp:selectPurge、scheduler.cpp:reclaimLow、process.cpp:purgeOneRegion / reclaimLowest | pools 4、reclaim 5、purgeable 5；预算接入组合见 TESTING.md |
| 共享维护预算、候选索引与页表 present 计数 | task/reclaim.cpp、task/scheduler.cpp、mm/maintenance.h、mm/paging.cpp、mm/page.cpp | `test-maintenance.js <ShellBridge 目录>` 4 项（--list）；组合见 TESTING.md；准备/迁移/提交/清理及嵌套析构共用 256 单位；普通切片 64，单次 AVL 更新可按高度借用更大额度后立即让出，整轮仍受 256 限制；事务门禁保护普通访问 |
| 进程组 | src32/task/process.cpp:SYS_PROCESS_GROUP / runStartBound / interactiveStart / reclaimLowest | `regression.ps1 -Suite 'process,cli,shell-waits'` 14 项、`reclaim` 5 项、普通启动 1 项；契约 docs/os-interface.md |
| 可丢弃匿名内存 | src32/task/process.cpp:anon_purgeable / anon_lock / purgeOneRegion；src32/task/scheduler.cpp:step | `test-memory.js purgeable ` 5 项、anonymous 7、reclaim 5、process 8、shell-waits 5、普通启动 1；契约 docs/os-interface.md |
| 地址空间所有权与增强空洞搜索 | mm/address_space.h/.cpp、mm/vma.cpp、task/process.cpp、mm/uaccess.cpp | anonymous 7、e2 6、普通启动 1；同一所有者贯通加载/触页/恢复/回收，追加规则见 TESTING.md |
| 统一分批清理与地址空间门禁 | task/process.cpp:serviceCleanup / serviceTransactions、object.cpp、task/wait.cpp | `test-cleanup.js <ShellBridge 目录>` 3 项（--list）；完成发布、门禁和退出接管，追加规则见 TESTING.md |
| 完成记录 | src32/task/process.cpp:serviceCleanup / SYS_SPAWN_TRACKED / SYS_PROCESS_RESULT | `regression.ps1 -Suite completion`；契约 docs/os-interface.md |
| 进程完成阻塞等待 | src32/task/process.cpp:serviceCleanup / user_completion_result / retry_wait；tests/guest/completion_tests.cpp | `tests/host/test-completion-waits.js `（8 项）；契约 docs/os-interface.md |
| 有限 CLI | src32/task/process.cpp:process_run_start、run_bridge.cpp、shell_bridge.cpp | `regression.ps1 -Suite cli` / `managed-cli`；run.ps1；契约 docs/bounded-cli.md |
| 目录授权与文件对象 | src32/filesys.cpp、vfs/legacy.cpp、task/process.cpp:RunSpecV2；tests/guest/file_tests.cpp | `regression.ps1 -Suite files`；契约 docs/file-objects.md |
| 管道与标准流 | src32/pipe.cpp/.h、object.cpp、task/process.cpp:RunSpecV3；tests/guest/pipe_tests.cpp | `regression.ps1 -Suite pipes`；契约 docs/stream-pipes.md |
| 管道阻塞读写 | src32/task/process.cpp:transfer_pipe / retry_wait、src32/pipe.cpp:pipe_release | `tests/host/test-pipe-waits.js `（10 项）；契约 docs/stream-pipes.md |
| 对象等待中的用户缓冲区 OOM | task/memory.cpp:parkMemoryWait / resumeMemory、task/wait.cpp:observeMemoryWait / handleClosed、object.cpp:handle_close | `tests/host/test-memory-waits.js <ShellBridge 目录>`（12 项，先 --list）；共用原 WaitKey/期限/join 占用和清理路径，选测组合见 TESTING.md |
| 文本会话后端 | src32/terminal.cpp/.h、task/process.cpp:SYS_TERMINAL；tests/guest/terminal_tests.cpp | `regression.ps1 -Suite terminal`；契约 docs/terminal-sessions.md |
| 终端阻塞读写与组合输入等待 | src32/terminal.cpp:wakeWaiter、task/process.cpp:SYS_TERMINAL / SYS_STREAM_WRITE / retryWait；user/sdk.h:TerminalWaitInput | `.\regression.ps1 -Suite terminal-waits`（11 项）；Shell 和 SDK 调用变化按 TESTING.md 追加；契约 docs/terminal-sessions.md |
| 阻塞等待 SDK 与 Shell | user/stream.h、user/sdk.h、user/interactive.h、user/gsh.cpp:external | `tests/host/test-shell-waits.js `（5 项，目录须含同次构建的 kernel-normal.exe）；契约 docs/os-interface.md |
| 交互启动代理 | src32/interactive.h、task/process.cpp、terminal.cpp；tests/guest/interactive_tests.cpp | `regression.ps1 -Suite interactive`；契约 docs/interactive-runs.md |
| Shell | user/gsh.cpp、gsh_parse.h、gcmd.cpp | `regression.ps1 -Suite shell-waits`；契约 docs/user-shell.md |
| 只读文件工具 | user/tview.cpp、file_text.h | tests/host/test-file-text.cpp 宿主模型；契约 docs/file-tools.md |
| 常用命令与欢迎文本 | user/gsh.cpp、gcmd.cpp、shell_commands.h、shell_banner.h | shell-commands（103 项，仅显式全量）；契约 docs/shell-tools.md |
| 写工作区 | user/write_tool.cpp、gsh.cpp；task/process.cpp 可信来源 | 文件机制按 files 选测；契约 docs/workspace-shell.md |
| 行编辑与文本模型 | user/gsh.cpp、line_edit.h、terminal_edit_model.h、terminal_model.h | tests/host/test-line-edit.cpp / test-line-model.cpp / test-terminal-model.cpp；契约 docs/shell-editing.md |
| 保存与恢复 | src32/vfs/legacy.cpp → src32/storage.cpp → src32/disk.cpp | files / persistence |
| 新 VFS 节点、挂载与观察 | src32/vfs/vfs.h、backend.h、mount.cpp、node.cpp、observation.cpp | `node 'Source Code/tests/host/test-vfs.js' reference`，6 项，先 --list；新增编译单元做 BuildOnly，仅接入启动时加普通启动；契约 docs/vfs-core.md |
| 新 VFS 路径、固定挂载与目录修改检查 | src32/vfs/path.cpp、mount.cpp、BackendOps.parent | `node 'Source Code/tests/host/test-vfs.js' path`，4 项，先 --list；挂载/引用生命周期或后端操作表变化加 reference 6 项；构建及启动追加规则同上 |
| 新 VFS 范围与修改/发布 | src32/vfs/io.cpp、NodeReservation、Stage | `node 'Source Code/tests/host/test-vfs.js' range`，6 项，先 --list；后端/引用/观察变化加 reference 6，命名空间检查变化加 path 4；专项说明 tests/host/vfs/README.md |
| 新 VFS 目录授权与可信来源 | src32/vfs/authority.h/cpp、filesys_acquire_directory 的纯权利判定 | `node 'Source Code/tests/host/test-vfs.js' authority`，3 项，先 --list；现有授权接入变化加 files/policy 4，交互委派变化加 interactive 1；对象生命周期变化另按 TESTING 追加 |
| 新 VFS 请求准备与执行 | src32/vfs/request.h/cpp、PreparedRequest、RequestAdapter | `node 'Source Code/tests/host/test-vfs.js' prepare`，3 项，先 --list；新增单元做 BuildOnly；真实 Object/syscall/uaccess 接入才按 TESTING 追加；不把宿主故障注入当作页表 OOM 验收 |
| 新 VFS 打开状态与两段释放 | src32/vfs/open_file.h/cpp、close_open_file / release_open_file_step | `node 'Source Code/tests/host/test-vfs.js' cleanup`，3 项，先 --list；新增单元做 BuildOnly；只有实际原 Object/filesys/完成发布变化才追加系统清理/进程，按 TESTING 选测 |
| 新 VFS 目录 v2 | src32/vfs/directory.h/cpp、BackendOps.iterate、user/directory_v2.h、DirPageV2/DirEntryV2 | `node 'Source Code/tests/host/test-vfs.js' dirabi`，3 项，先 --list，含 i386 布局/SDK 编译；后端、请求、打开适配变化分别按 TESTING 加 reference/prepare/cleanup；不验证真实 ext2 |
| 新 VFS 文件 v2 与 SDK | src32/vfs/abi.h/cpp、BackendStat/CommitResult、user/file_v2.h、sdk.h | `node 'Source Code/tests/host/test-vfs.js' sdk`，5 项，先 --list，含真实 SDK 的 i386 编译；元数据/范围/准备/路径变化按 TESTING 加 reference/range/prepare/path；不代替 Stage 10 集成 |
| 新 VFS 用户态路径/目录/补全助手 | user/fs_client.h；契约 docs/fs-client.md | `node 'Source Code/tests/host/test-vfs.js' client`，3 项，先 --list；SDK/共享夹具变化加 sdk 5，目录格式变化加 dirabi 3；原始路径不先归一，完整匹配前缀及预算显式；普通 Shell 于10.2接入 |
| 键盘解码 | src32/keyboard.cpp | tests/host/test-keyboard.js（宿主逻辑） |
| 时钟与 RTC | src32/rtc.cpp、src32/task/process.cpp:SYS_TIME | `regression.ps1 -Suite rtc-driver` |
| 网络 | src32/net.h、src32/net.cpp:net_poll、user/netlib.cpp | `regression.ps1 -Suite network`（仅回环） |
| 日志与语言资源 | src32/klog.cpp/.h、src32/locale.cpp/.h、resources/locale/ | tests/host/test-src32-refactor.js（41 项） |
| QEMU 测试基础设施 | tools/shell-test.js、tools/qmp.js、tests/support/regression-vm.js | 按改动选择；verify-system.js 仅宿主键盘检查 |

task 提取契约见 [task-subsystem.md](Source Code/docs/task-subsystem.md)。C ABI 入口在 task/entry.cpp；调度/中断在 task/scheduler.cpp，Thread 等待成员在 task/thread.cpp；加载缓冲私有且不可重入。

## 关键边界

加载器和用户栈 VMA 登记专项：`node 'Source Code/tests/host/test-memory.js' vma '<ShellBridge 构建目录>'`，2 项，先用 `vma --list` 预览。对应组合见 TESTING.md。

- 构建与加载只支持 SNX v2，内存映像上限 16 MiB，链接基址 `0x40000000`。用户栈有 16 KiB 映射和紧邻下方的 16 KiB 无映射 Guard VMA。主栈顶为 `0x80010000`，工作栈及 Guard 在 `[0x80010000, 0x80030000)` first-fit。拒绝 v1 与资源回收由 process 专项覆盖
- `tools/build-user.js` 为内置 Ring 3 C++ 程序及 SDK 运行时启用 GCC `-fstack-clash-protection`。编译选项变更时，核对 4 KiB 逐页探测指令，运行线程、进程与 Shell 等待、普通控制台共 30 项，映像边界变化加 images 7 项，详见 TESTING.md
- AddressPolicy 默认 128 份匿名分配、512 个片段，显式记录使用非回绕 64 位身份；预留/匿名驻留各有独立策略与计数。匿名选址优先 `[0x80030000, 0xFF800000)`，不足时回退到参数区之前并避开实际映像。整个参数/栈窗口永久布局保留。ANON_MAX_BYTES 为 USER_END - USER_BASE 的 ABI 请求上界，约 2040 MiB 首选容量单列 ANON_PREFERRED_BYTES；实际申请仍受连续洞限制。范围操作接入同一事务/门禁/退出清理，整份解除不申请新元数据。按实际接口选测，见 TESTING.md
- `SYS_ANON_MAP=0x14e` 通过 EAX 返回非零页对齐地址或 `0xffffffe0..0xffffffff` 中的错误编码。SDK `AnonMap` 返回 `u32`，用 `AnonMapStatus` 解码。返回约定迁移选 heap 7 项、三类 waits 29 项及 thread-waits 8 项，共 44 项
- 用户缓冲区先核对活动 CR3、完整 VMA 覆盖和 PTE 权限，再为匿名 VMA 分配后备页。跨相邻且权限足够的 VMA 合法。匿名驻留计数为 `u32`，VMA 含子树空洞摘要，进入 i386 128 字节 slab 类；Process 只持有一份 AddressSpace。选测见 TESTING.md
- SDK 堆提供 16 字节对齐，1–4080 字节使用 64 KiB slab，更大请求独立映射。每进程最多缓存 4 个 hot 和 12 个 cold 空 slab，预留失败时优先归还 cold 映射。契约见 [mm-access.md](Source Code/docs/mm-access.md#用户态堆)
- 当前正式 legacy VFS 全局 128 节点，单文件 64 KiB（含磁盘 SNX）；独立新核心按需分配活节点，固定挂载表 16 项，名称最多 255 字节、路径缓冲 4096 字节（含 NUL），解析无全局 cwd，父链检查最多 2048 步；文件位置/长度 u64，64 KiB 只限单次 I/O，create/stage 先预留节点，publish 替换 inode，commit 独立确认所发布版本
- 新目录 v2 为 40 字节页头、24 字节记录头，名称/NUL/补零按 8 字节对齐，最长记录 280 字节；普通枚举不隐含逐项 stat/load。每页共享 4096 扫描单位，Entry/Skip 的内部位置严格前进，Yield 只返回已完成安全前缀；SDK 对 Again 最多自动重试两次。v1 与当前正式调用者在 Stage 10 切换。
- 文件 v2 的 Io/Stat/Stage/Commit 为 32/56/32/56 字节；位置、长度、分配量、身份、change/确认序号为 u64。allocated_bytes 来自后端，commit 成功必须给出非零后端序号；重复/Changed 保留历史确认。新核心按参数大小先拒绝 v1，不新增兼容执行路径；Stat/Publish/Commit 的整个头先准备为可读写，错误报告遵守 v2 契约。
- 用户文件助手采用根句柄+路径式 cwd；只拼接原始输入，成功 open 后才更新 cwd。默认一次会话分配约57 KiB，目录缓冲4096、候选缓存128、扫描16384记录/256页；超候选预算继续计算全部匹配 common，并显式报告 more，扫描失败不修改行/cwd。普通 Shell 的1024行、3072 argv及相关版本/单页存储成组迁移在10.2实施，详见 docs/fs-client.md；当前正式容量未变。
- 64 进程，每进程 4 线程，24 句柄
- 每进程内核入口栈 32 KiB 可用 + 4 KiB 未映射保护页，当前分配 9 个连续页；KernelStack 统一管理生命周期。大小/回收变更选 process 8 项 + images 7 项 + 普通启动 1 项；布局/保护失败回滚自检并入原用例，不新增 ID。
- task::step 按就绪 FIFO 长度快照限制候选，至多派发一个线程；对象等待按索引/代数/原因定位，Yield/等待/有限运行期限使用可撤销堆，退出进入独立回收队列，不在正常调度/唤醒中全扫线程。主循环 IF=0 复查后调用 idle_halt（sti/hlt/ret）。仅空闲策略变更选 process 8 + shell-waits 5 + 普通启动 1，网络/RTC 待办变化各加 1；三类等待共同迁移选 process 8 + 三类 waits 29 + shell-waits 5 + 普通启动 1 + test-task-queues.js 4（--list），合计 47。task_schedule_stats 为 60 字节宿主观察布局，不是用户 ABI。
- 底层 Write 更新内存、Sync 提交用户目录快照；可写 gsh 的写入/创建/改名/删除命令成功后自动提交，再返回提示符，无需手动 sync；`/boot` 只读
- 启动镜像 2.88 MB，布局入口 `src32/boot-layout.h`；769 个保留扇区，4 KiB loader 后内核最多 380 KiB，止于 loader 的 0x70000 bounce buffer；NASM 和镜像构造器共同核对加载边界，容量从共享布局推导
- Feature 掩码 8388607（23 个已实现机制，含 SYS_MPROTECT=0x15b、SYS_ANON_UNMAP_RANGE=0x15c、FEATURE_MPROTECT=1048576、FEATURE_MPROTECT_RANGE=2097152、FEATURE_ANON_UNMAP_RANGE=4194304），含 FEATURE_EVENT_WAIT=32768、FEATURE_THREAD_JOIN=65536、FEATURE_RECLAIM=131072、FEATURE_PROCESS_GROUP=262144、FEATURE_PURGEABLE=524288；SYS_EVENT_WAIT_BLOCK=0x151，THREAD_CREATE/JOIN/DETACH/EXIT_CODE=0x152..0x155，SYS_RECLAIM_PRIORITY=0x156，SYS_PROCESS_GROUP=0x157，ANON_PURGEABLE/LOCK/UNLOCK=0x158..0x15a。Event 专项 `node 'Source Code/tests/host/test-event-waits.js' '<ShellBridge 构建目录>'` 为 8 项（--list）。线程专项 `test-thread-waits.js <ShellBridge 构建目录>` 8 项（--list）；由 probe.snx 覆盖 v2 参数/帧、结果/栈回收、超时/输出失效、单消费者与拒绝外进程 TID、detach/复用及退出清理，按实际接口变化追加覆盖，详见模块指南。
- 回收优先级独立于 CPU 调度。可信启动 conhost 为 −800，兼容进程默认 200，独立严格进程默认 400，带交互 CliInfo 的进程按终端前后台在 0 与 200 间切换。兼容且至少有一项能力的进程可查询自身评分，并在 0–400 内调高。
- 独立启动、宿主 managed run 和新终端会话根进程以自身完整 PID 为组号。`SYS_RUN_START` 继承调用者的组及评分加 100，评分限于 0–400。交互命令继承发起请求的 Shell 的组。`SYS_PROCESS_GROUP` 查询自身组。
- 物理页水位按全局或各池已发布页数计算。全局 LOW 和 CRITICAL 限制评分 400 的新匿名区。low 为 CRITICAL 时先尝试搬迁低端私有匿名页，迁移结束或暂停后按实际低端收益丢弃或回收。high 单独受压只触发定向丢弃。每轮最多丢弃一块区域或选择一个进程，同组其他合格成员下一轮释放。
- 负分及有效内存准备请求的进程受终止保护。Ring 3 匿名数据页与页表 OOM 进入线程内嵌请求，页表按 low 资源域恢复，不依赖全局临界。每请求实际补页至多重试 4 次；服务轮数保护按全部用户地址空间及片段几何计算，预留最多一张页表和一张数据页，取消/退出立即归还。安全且尚无副作用的 syscall 准备可重入；对象等待复用原 WaitKey、绝对期限、通知交接及 join 占用，关闭通过预置观察索引唤醒内存子阶段，其余 OOM 沿既有 `S_NOMEM` 返回，无效映射返回 `S_INVALID`。丢弃保留预留与配额，重新落零页后 `AnonQuery` 仍返回 `S_CHANGED`，直到持锁重建并重新标记。详见 [内存契约](Source%20Code/docs/mm-access.md)。
- 主线程槽保留，3 个 worker 槽含 joinable 退出记录。线程退出立即归还栈与 Guard，记录由成功 join（含非阻塞 query）或 detach 消费，最后活动线程退出即结束进程。每条 joinable 记录占 1 个私有 THREAD Object，共用 256 对象预算。TID 为全局不回绕 28 位代数加 3 位槽号，耗尽返回 S_LIMIT。join 只允许同进程，一个阻塞消费者占用目标。`0x111`、`0x112` 为无实现空号。
- PID 是正整数 `(每槽 24 位代数 << 7) | (进程槽 + 1)`，仅完整比较；失败预留不消耗代数，资源回收完成才复用槽。Object 为每槽 32 位不回绕代数；Handle 保持 `(23 位 cookie << 8) | (句柄槽 + 1)`，cookie 按槽号全局计数、均衡选空槽，不按进程重置。达到末代后退役/返回 S_LIMIT，详见 [identifier-lifetime.md](Source Code/docs/identifier-lifetime.md)。PID 专项 `test-pids.js <ShellBridge 目录>` 8 项、宿主 `test-identifiers.js` 6 项（均 --list），追加条件见 TESTING.md。
- 网络使用回环接口
- 严格策略（caps=0）默认拒绝，按白名单授权；兼容策略保留旧应用访问
- 管道读写、完成记录查询、终端字节读取、交互命令结果和手动复位 Event 支持显式线程级阻塞，超时为 0 表示无限等待，有限等待最多 60000 tick；Event 查询保留非阻塞，SDK 为 sino::event

独立 VM 配置宿主检查：`node 'Source Code/tests/host/test-vm-config.js'`，4 项，`--list` 预览。内存专项 images 7 项、anonymous 7 项、reclaim 5 项、purgeable 5 项、pools 4 项；OOM 为 ShellBridge 只读探针绑定页目录的定向注入，普通镜像不含注入后端。

## 设计检查

新增机制或修改接口时，方案先回答下列四项再实现；审计按同样四项检查。

- 前人做法：先查 Linux、xv6、BSD、Windows NT、SerenityOS 等如何解决同类问题，写明参考的具体机制、已知缺陷，以及采纳、改造或不采纳的理由。已有成熟方案的问题不从零设计。
- 单向门：系统调用语义与返回约定、SNX 头、用户地址布局、PID/TID/句柄编码、ABI 结构和磁盘格式一经依赖难以更改，对照后续 2–3 个阶段检查是否掣肘；内部实现保持最简。
- 迁移收尾：在新机制所在阶段迁移全部旧调用者并删除旧路径，不新增与旧入口并存的替代入口。兼容回退只为确实独立发布、仍需支持的旧版本保留。
- 真实调用者：面向应用的新机制写明正式路径上的调用者；暂时没有时写明接入的具体阶段，不以"有需求再接入"收尾。测试注入等专用设施除外；构建后从不运行的探针删除。

## 新代码约定

新增实现使用 freestanding C++17、显式底层类型的 enum class，优先 namespace 与职责明确的成员函数。控制语句均带 `{}`；C ABI/汇编边界使用 extern "C"，内部保持 C++ 链接。禁止异常、RTTI、STL、宿主运行库及隐式动态初始化；局部 RAII 只能用于不分配、不阻塞的资源管理。task/internal.h 仅供 task 实现，跨模块使用 task/task.h。

## 提交与推送

仅在用户明确要求时 push，并核对目标：origin 是 AKN fork，upstream 是原项目。结束时报告实际验证结果；修改入口、限制或测试命令时同步更新此页。
