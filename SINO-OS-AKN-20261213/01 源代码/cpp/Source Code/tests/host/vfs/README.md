# VFS 宿主专项

直接编译正式 `src32/vfs/{mount,node,path,observation,io,authority,request,open_file,directory,abi}.cpp` 中本组所需单元及真实 SDK/文件助手，替换的只有宿主分配器、脚本后端和用户内存/Object 适配器；不复刻核心行为，不验证 legacy syscall、真实页表 OOM、ext2 或硬件掉电恢复。九组共 36 项独立用例，不加入统一 core/legacy 回归，不改变统一注册表的 258 项数量。dirabi/sdk/client 均为稳定覆盖，保留原 ID，不保留开发转发器。

| 选择 | 数量 | 固定 ID 与覆盖 |
| --- | ---: | --- |
| reference | 6 | `vfs.reference.*`：别名、寿命、失败、耗尽、观察交接、冲突；test-references.cpp |
| path | 4 | `vfs.path.*`：分量、挂载、原始字节名称、失败/循环/深度；test-paths.cpp |
| range | 6 | `vfs.range.*`：大偏移、范围、错误、修改、发布身份、打开目标；test-ranges.cpp |
| authority | 3 | `vfs.authority.*`：单用户/元数据、目录边界/委派、可信来源与权限分层；test-authority.cpp |
| prepare | 3 | `vfs.prepare.*`：逐段准备故障、重试重验、非法范围/重叠/错误输出；test-prepare.cpp |
| cleanup | 3 | `vfs.cleanup.*`：逻辑关闭/共享打开内容、实际缓冲分批释放/共享预算、预留失败/错误有限交接；test-cleanup.cpp |
| dirabi | 3 | `vfs.dirabi.*`：40/24 字节及 i386 布局、安全解码、跨页/扫描预算、损坏记录与修改后续读；test-dirabi.cpp |
| sdk | 5 | `vfs.sdk.*`：版本/大小、名称/路径、u64 范围、身份、观察到 Stage/发布/确认；test-sdk.cpp |
| client | 3 | `vfs.client.*`：原名与显示/引用、跨128项补全、缓冲复用、失败原子性和原始路径；test-client.cpp |

从仓库根目录 PowerShell 执行，必须显式选择一组：

```powershell
$env:SINO_TOOLCHAIN = Split-Path -Parent (Get-Command gcc).Source
node 'Source Code/tests/host/test-vfs.js' range --list
node 'Source Code/tests/host/test-vfs.js' range
.\test-summary.ps1 -ReportFile 'Build Output/dev/runs/<本次vfs-range目录>/range-report.json'
```

其他组的预览和执行只需替换组名。驱动以 GCC C++17、`-Wall -Wextra -Werror` 编译本组及正式核心；dirabi/sdk/client 另先以 `-m32 -march=i386 -ffreestanding` 编译生产头/真实 SDK 调用。无需 ISO、QEMU 或数据盘，不隐式执行其他组。产物为 `Build Output/dev/runs/vfs-<group>-*/vfs.exe`、build.log、output.log 和 `<group>-report.json`，失败另写 failure.log。成功只看本次精确报告的摘要，失败才看对应日志。request-support.h 共享 prepare/cleanup 夹具；range-support.h 共享 sparse 后端与分配器，sdk-support.h 共享 SDK/client 的地址映射和实际 OpenFile 适配，套件不相互调用。

范围组的内部断言包括超过 4 GiB 的 sparse 文件、64 KiB 单次上限、零长度与溢出、EOF/短读/洞/错误/超量返回、部分修改版本、创建结果预留与无后置分配、跨挂载/目录保护、UID/GID/mode 继承、旧硬链接与读句柄、观察冲突、发布 I/O 后可见性和 commit 失败/重试/历史确认。脚本后端的最后 forget 只登记预备清理任务，显式 drain 才完成清理，避免把隐式磁盘销毁当成合法 release。

cleanup 直接使用 OpenFile 的 ReservedOpen/RequestBinding 驱动同一 execute_request，关闭后不能取得有效借用或晚发布。513 份实际分配缓冲在扣除其他维护工作后的同一预算分多轮释放，检查真实 Unmap/Reference 计费、无关闭时分配/设备调用、错误只尝试一次、延后交接时的引用保活、后端待检查记录保留节点/挂载和无进度适配器的有限失败。测试驱动显式调用 step，不引入生产队列；正式原 Object 的完成发布由 10.2 接入时验证。

按 [模块指南](../../TESTING.md) 选择。只改范围分派默认 range 6 项；引用/后端契约变化加 reference 6 项，命名空间修改检查变化加 path 4 项。只改打开内容默认 cleanup 3，实际结果预留/借用适配变化加 prepare 3。已有授权委派变化才追加 authority。新增内核单元做 BuildOnly，仅进入启动初始化时追加普通启动；不因新核心而运行旧 files/persistence。未来用户态/真实磁盘/uaccess 路径在其接入阶段另外验证。

文件客户端的默认选择是 client 3 项，SDK 传输/共享夹具变化加 sdk 5，目录格式变化加 dirabi 3；不因共享头就全跑九组。client 使用真实 Shell 分词器核对引用往返，目录扫描不逐项 stat，明确请求详细元数据时才 open/stat/close；末尾第141项改变共同前缀，重复 Tab 不增加堆分配，失败不发布半份补全、不污染编辑行或 cwd。真实 gsh/gcmd/console_host 接入按 [fs-client.md](../../../docs/fs-client.md) 在 10.2 验证。
