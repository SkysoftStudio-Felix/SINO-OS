# 当前测试目录

日常按 [模块选测指南](../tests/TESTING.md) 选择命令；本文是完整目录，无需每次通读。临时开发项独立登记在 [development/INDEX.md](../tests/development/INDEX.md)，不计入下面稳定回归。

统一入口登记 **24 个功能组、258 个固定用例 ID**：`core` 23 组/249 项，`stress` 1 组/9 项。此数不包括下面独立列出的启动、内存、测试器单元检查和原有系统专项。组合按固定 ID 去重，重复入口不产生新覆盖；内部断言、夹具、兼容转发和辅助文件不额外计数。

## 统一入口：命令与接口

仓库根目录 PowerShell：`regression.ps1 -Suite <选择>`。`-List` 不构建、不启动 VM，显示计划中的 ID 和数量。默认总计最多 50 项、单组最多 20 项；表中标记全量的选择需要用户显式 `-Full`。开发步骤自动验收仍遵守 50/20 上限。

| 选择 | 用例数 | 范围 |
| --- | ---: | --- |
| `process` | 8 | 进程、故障隔离、抢占、资源与冷启动 |
| `policy` | 2 | 严格策略、权限与降级拒绝 |
| `completion` | 5 | 完成记录与观察者生命周期 |
| `cli` | 1 | 有限 CLI 参数、输入输出与回收 |
| `managed-cli` | 12 | SCS2 管理协议、取消、配额和故障 |
| `files` | 2 | 文件对象、授权、版本提交与冷启动 |
| `persistence` | 4 | 独立文本/二进制持久化 |
| `pipes` | 1 | 管道基础与并发传输 |
| `terminal` | 1 | 文本会话后端 |
| `interactive` | 1 | 交互启动代理 |
| `network` | 1 | Ring 3 回环网络 |
| `pipe-waits` | 10 | 管道阻塞与回收 |
| `completion-waits` | 8 | 完成记录阻塞等待 |
| `terminal-waits` | 11 | 字节读取、事件或字节就绪、输出背压及等待撤销 |
| `shell-waits` | 5 | Shell/SDK 等待、前台交接、零时长与分段 sleep |
| `infrastructure`（手动全量） | 47 | 存储、日志、语言资源和 6 个宿主模型 |
| `rtc-driver` | 1 | RTC 解码、采样和缓存 |
| `shell-transport`（手动全量） | 25 | Shell 通道和帧恢复 |
| `shell-commands`（手动全量） | 103 | 命令、语法和 Shell 文件操作 |
| `runner-rejects-failure` | 1 | 测试器拒绝客户机失败 |

`process` 和 `files` 包含各自的冷启动读取组；`persistence` 包含独立写入与读取组。这些数据依赖由注册表显式标明，业务套件不互相调用。

## 压力专项

`regression.ps1 -Suite stress`：9 项，包含 1 次显式资源基线准备和 8 次相同探针恢复循环。也可用 `-Suite process-stress`。不纳入普通 `core`。

## 独立系统专项（QEMU）

| 入口（tests/host/） | 用例数 | 范围 |
| --- | ---: | --- |
| `test-console.js <普通 BuildOnly 目录> --persistence` | 3 | 不调用 sync；创建、更新/改名、删除后跨 QEMU 重启验证，保留其他文件 |
| `test-console.js <普通 BuildOnly 目录>` | 9 | 开机提示、阻塞空闲与键盘唤醒、编辑/历史、工作区及分页、Ctrl+C 取消、ASCII 输入、退出重启、滚屏与输入固定 |
| `test-boot.js <普通 BuildOnly 目录>` | 1 | ISO 身份、El Torito、FAT12、计时器、普通启动隔离；ID 为 boot.ordinary |
| `test-event-waits.js <ShellBridge 目录>` | 8 | 严格策略能力发现、旧查询兼容、预置位/手动复位、广播/阻塞、重试保留原期限、超时/参数边界、关闭/复用、重复句柄权限、取消/故障回收；支持 --list，不自动加入 core |
| `test-thread-waits.js <ShellBridge 目录>` | 8 | SNX v2 参数/初始栈帧/正常返回、退出记录与栈回收、超时/输出解除映射、detach/TID 复用、单消费者/自身/外进程拒绝、参数/配额回滚、取消/故障、最后活动线程与未领取记录；支持 --list，不自动加入 core |
| `test-memory-waits.js <ShellBridge 目录>` | 12 | 用户缓冲区数据页/低端页表 OOM、通知票据交接、原期限、原句柄关闭且副本存活、对端关闭、退出/解除映射归还预留、完成记录、join 单消费者及超时清理、终端请求快照；支持 --list，独立私有 VM，不自动加入 core |
| `test-maintenance.js <ShellBridge 目录>` | 4 | 共享维护预算、稀疏页表跳过、无关 VMA 缺页不重置游标、高低池公平、失效候选轮转；密集提交/清理由 cleanup 覆盖；支持 --list，独立私有 VM，不自动加入 core |
| `test-pids.js <ShellBridge 目录>` | 8 | PID 槽复用/旧 kill 拒绝、容量/畸形标识、历史完成记录取消隔离、映像失败回滚；Shell/文件/管道/Event/线程实际编号消耗；支持 --list，不自动加入 core |
| `test-ranges.js <ShellBridge 目录>` | 2 | 范围事务准备/提交/元数据替换、通知与原期限、回滚和退出接管；--list 预览，不自动加入 core |
| `test-cleanup.js <ShellBridge 目录>` | 3 | 统一分批清理、嵌套对象先于完成发布、门禁内通知/绝对超时、准备取消与提交退出接管；支持 --list，不自动加入 core |
| `test-memory.js images <ShellBridge 目录>` | 7 | 4 GiB 和 2 GiB 单核/E820 与高页、定向映像/页表 OOM 回滚、SNX v2 启动与参数、线程栈复用 |
| `test-memory.js anonymous <ShellBridge 目录>` | 7 | 匿名映射、整窗稀疏预留、跨页 I/O、定向 OOM/首次触页故障及可写副本注入隔离 |
| `test-memory.js heap <ShellBridge 目录>` | 7 | SDK 分配与容量、四线程、独立大块、`realloc`、预留失败重试、hot/cold 缓存及内核实际丢弃后的重建 |
| `test-memory.js reclaim <ShellBridge 目录>` | 5 | 水位与准入、按评分和驻留页排序、回收后补页、low-only 页表恢复、有限失败、并发/竞争与取消预留、进程组继承与回收 |
| `test-memory.js purgeable <ShellBridge 目录>` | 5 | 可丢弃 ABI、锁计数、LOW 丢弃和重建、CRITICAL 回收顺序及最后解锁重启丢弃 |
| `test-memory.js pools <ShellBridge 目录>` | 4 | 双池阈值和定向回收、低端数据页迁移及目标分配失败重试、纯低端兜底与回收、全局匿名准入 |
| `test-memory.js vma <ShellBridge 目录>` | 2 | 映像和工作线程栈的 VMA 登记失败回滚及资源复用 |
| `test-memory.js mprotect <ShellBridge 目录>` | 6 | 整区权限校验和恢复、未驻留与驻留页的写保护故障、跨页 I/O、缺页重试 |
| `test-memory.js e1 <ShellBridge 目录>` | 6 | 匿名权限拆分与合并、分配身份、旧基址要求、片段上限、VMA 节点分配失败回滚及可丢弃条件 |
| `test-memory.js e2 <ShellBridge 目录>` | 6 | 尾部与中间解除映射、配额、跨片段及非法范围、空洞复用、VMA 节点分配失败回滚、阻塞读唤醒时按当前映射校验 |

上述入口均支持 `--list`（内存入口为 `test-memory.js images --list`）。内存用例按实际探针/配置契约执行计数，详细断言列在报告 conditions 中。默认配置为 4096 MiB、单核，并用 QMP 核对。定向注入覆盖映像、页表和匿名页的分配失败与回滚。

四个 `test-*-waits.js <ShellBridge 目录>` 使用统一注册表：管道 10、完成记录 8、终端 11、Shell/SDK 5。它们与 `-Suite *-waits` 共用完全相同的用例，不额外计数；支持 `--list`。

## 测试框架检查

| 入口（tests/host/） | 数量 | 范围 |
| --- | ---: | --- |
| `test-regression-plan.js` | 12 | 去重、固定 ID、数量上限、依赖顺序、漏跑/重跑和报告身份 |
| `test-report-summary.js --group contracts` | 18 | 报告契约与失败状态 |
| `test-report-summary.js --group selections` | 4 | 功能选择与范围校验 |
| `test-report-summary.js --group io` | 12 | 报告读取、损坏/缺失报告与失败详情 |

报告检查三个组分别为 18/4/12 项；默认全部 34 项超过日常专项上限，应按修改范围选择组。计划检查独立为 12 项。

## 宿主逻辑与模型（不启动 QEMU）

| 入口（tests/host/） | 数量 | 范围与驱动 |
| --- | ---: | --- |
| `test-user-heap.js` → `test-user-heap.cpp` | 20 | 编译同名 C++，验证大小类、对齐、复用、realloc、hot/cold 缓存、解除提交后的重建及调试涂抹 |
| `test-mm-boundaries.js` → `test-mm-boundaries.cpp` | 10 | 编译同名 C++，验证地址溢出、E820、活动页目录、权限、准备先于分配、部分落页 OOM 和用户复制 |
| `test-identifiers.js` → `test-identifiers.cpp` | 6 | 编译生产编号算法，验证缩小代数耗尽、预留撤销、陈旧/畸形标识、cookie 均衡与不回绕 |
| `test-vfs.js reference / path / range / authority / prepare / cleanup / dirabi / sdk / client` → `vfs/test-*.cpp` | 6 / 4 / 6 / 3 / 3 / 3 / 3 / 5 / 3 | 编译正式 VFS/SDK/文件助手；引用、路径、范围、授权、准备、释放、目录/文件 v2 及用户路径/补全；共36项；后三组另含 i386 编译；显式选组并支持 --list，不加入统一 core，详见 [专项说明](../tests/host/vfs/README.md) |
| `test-task-queues.js` → `test-task-queues.cpp` | 4 | 编译生产 FIFO/定时堆，验证 96 节点、撤销、容量、tick 回绕和同期限次序 |
| `test-vm-config.js` | 4 | 配置参数、QMP 身份及开发/发行/测试入口一致性；使用模拟 QMP，不启动 VM |
| `test-keyboard.js` | 1 | 编译 `test-keyboard.cpp` 和生产键盘解码；`Source Code/verify-system.js` 直接转发到此入口 |
| `test-src32-refactor.js` | 41 | 编译 `test-src32-storage.cpp`、`test-klog.cpp`、`test-locale.cpp` 并验证语言生成器；纳入 infrastructure |
| infrastructure 中的 C++ 模型 | 6 | `test-terminal-model.cpp`、`test-gsh.cpp`、`test-file-text.cpp`、`test-text-scan.cpp`、`test-line-edit.cpp`、`test-line-model.cpp` |
| rtc-driver 中的 C++ 模型 | 1 | `test-rtc.cpp`；验证生产 RTC 解码、采样与缓存 |

前六个入口支持 `--list`（VFS 先指定组名），报告分别为 `Build Output/dev/runs/user-heap-*`、`mm-boundaries-*`、`identifiers-*`、`vfs-<group>-*`、`task-queues-*` 下的 JSON，以及 `Build Output/phase00a/vm-config-report.json`。这些独立宿主项不计入统一注册表。C++ 文件由对应驱动编译，不另算一次测试；内部断言也不另计数。

## 客户机探针与辅助模块

客户机源码由宿主套件驱动，不独立计数。`tools/build-user.js` 是程序与源码对应关系的唯一构建入口；所有下列探针仅打包进 ShellBridge 镜像。

| 源码（tests/guest/） | 镜像程序 / 所属功能 |
| --- | --- |
| `cli_tests.cpp`、`completion_tests.cpp` | clitest / 有限 CLI；comptest / 完成记录及等待 |
| `file_tests.cpp`、`pipe_tests.cpp`、`terminal_tests.cpp` | fstest / 文件、匿名内存；pipetest / 管道；termtest / 文本会话 |
| `interactive_tests.cpp`、`policy_tests.cpp`、`nettest.cpp` | brokerqa / 交互代理与 Shell；poltest / 策略与分页；nettest / 回环网络 |
| `heap_probe.cpp`、`memory_v2_test.cpp` | heaptest / SDK 堆；memv2 / 宽映像及高页 |
| `reclaim_probe.cpp` | reclaim / 回收、双池、改权与范围事务；包含 `cleanup_probe.h`、`maintenance_probe.h`、`range_probe.h`、`memory_wait_probe.h` |
| `probe.cpp` | probe、fault、iofault、spin、udfault；同一源码不同 MODE |
| `event_probe.cpp/.h`、`pid_probe.cpp/.h`、`scheduler_probe.cpp/.h`、`thread_probe.cpp/.h` | 链接到 probe 的组件，由相应宿主专项调用；不是独立 SNX |
| `handle_fixture.h` | Event、管道、终端探针共用的句柄容量夹具 |

`tests/support/*-cases.json` 持有固定 ID；`regression-suites.js` / `regression-catalog.js` 只组合统一回归，`case-recorder.js` 统一记录执行。`guest-context.js`、`wait-probes.js`、`regression-vm.js`、`iso-boot.js` 提供观察与 VM 支持。Shell 场景在 `shell-command-cases.js` / `shell-transport-cases.js`；构建、通道、QMP 和卷检查共用工具在 tools/。

## 目录职责与重复覆盖边界

| 位置 | 职责 |
| --- | --- |
| tests/host/test-*.js | `test-core.js` 负责统一调度，`test-summary.js` 读取结果；其他为可运行入口；按上面的系统专项、宿主逻辑、框架三类选择 |
| tests/host/*.cpp | 宿主模型或生产算法适配；由表中 JS / infrastructure / rtc-driver 驱动 |
| tests/host/suites/ | 按进程、文件、IPC、内存维护等模块组织的业务实现，业务套件不相互调用 |
| tests/guest/ | Ring 3 探针、组件和夹具 |
| tests/support/ | ID 清单、选择/计划/记录器、VM 与观察工具 |
| tests/development/ | 仅当前开发专项，显式登记和收尾；当前无活动专项，入口见 [INDEX](../tests/development/INDEX.md)；VFS dirabi/sdk/client 已并入稳定 VFS，不保留开发转发入口 |

同一个阻塞等待从独立入口与统一入口运行，执行的是同一份用例，不是两套覆盖。宿主模型验证算法边界，真实 VM 验证 ABI、权限、调度与资源回收，不能按同名功能互删。Shell 通道中的 echo/pwd/解析错误用于协议、状态与恢复序列；Shell 命令测试用于命令语义，保留两者。

同一状态下读取同一输出的多条断言共用一次命令响应，不按属性数量重复执行命令。

## 查看已保存结果

统一回归使用 `test-summary.ps1 -RunDirectory '<本轮回归目录>'`；独立专项使用 `test-summary.ps1 -ReportFile '<本次精确 JSON 路径>'`。成功只看摘要；失败再查看摘要列出的失败项及对应日志片段。详见 [操作说明](testing.md#读取结果)。摘要不会重跑，也不重新校验当前源码/ISO。独立报告模式只核对已记录状态、非空且不重复的 ID 和可用的执行数量，不替代专项自身的计划及构建身份校验。
