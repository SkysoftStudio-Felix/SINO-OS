# 技术文档索引

本文按当前契约分类。源码和 ABI 的变动同步修改对应文档；历史构建结果不是当前验收证据，逐阶段计划与交接记录不放在这里。

| 类别 | 文档 | 内容 |
| --- | --- | --- |
| 总览与开发 | [architecture.md](architecture.md) | 架构、模块与硬边界 |
| 总览与开发 | [app-dev-guide.md](app-dev-guide.md) | Ring 3 应用构建、SDK 与入口 |
| 构建与验证 | [testing.md](testing.md) | 环境、构建、执行和读取结果 |
| 构建与验证 | [模块选测指南](../tests/TESTING.md) | 日常修改应选择哪些测试 |
| 构建与验证 | [test-catalog.md](test-catalog.md) | 系统、宿主、框架、探针和辅助文件分类 |
| 引导与运行时 | [boot-image.md](boot-image.md) | FAT12 启动镜像和 El Torito 布局 |
| 引导与运行时 | [runtime-infrastructure.md](runtime-infrastructure.md) | 日志与语言资源 |
| 内核与 ABI | [os-interface.md](os-interface.md) | 系统调用、能力、等待、线程和匿名内存 |
| 内核与 ABI | [mm-access.md](mm-access.md) | 内存所有权、配额、维护事务和用户复制 |
| 内核与 ABI | [task-subsystem.md](task-subsystem.md) | 调度、清理、内核栈及同步边界 |
| 内核与 ABI | [identifier-lifetime.md](identifier-lifetime.md) | PID/TID/Object/Handle 编码与寿命 |
| 文件与 IPC | [file-objects.md](file-objects.md) | 目录授权、文件对象、发布与提交 |
| 文件与 IPC | [vfs-core.md](vfs-core.md) | 新 VFS 引用、路径、授权、请求准备/执行、范围 I/O、文件/目录 v2 与 SDK、修改/发布、打开状态与预算清理 |
| 文件与 IPC | [fs-client.md](fs-client.md) | 工作区路径/目录/补全助手、原名与显示分离、Shell 调用点及容量的成组迁移 |
| 文件与 IPC | [bounded-cli.md](bounded-cli.md) | 有限 CLI、捕获与宿主协议 |
| 文件与 IPC | [stream-pipes.md](stream-pipes.md) | 管道端点、标准流和阻塞传输 |
| 文件与 IPC | [terminal-sessions.md](terminal-sessions.md) | 文本会话、前后台及等待 |
| 文件与 IPC | [interactive-runs.md](interactive-runs.md) | 交互启动、代理与资源归属 |
| 文件与 IPC | [network.md](network.md) | 回环网络、DNS 与 HTTP 客户端边界 |
| 控制台与应用 | [text-console.md](text-console.md) | 开机文字控制台和自动保存验收 |
| 控制台与应用 | [user-shell.md](user-shell.md) | Shell 解析、路径与命令结果 |
| 控制台与应用 | [shell-tools.md](shell-tools.md) | 命令发现、只读工具和日历查询 |
| 控制台与应用 | [file-tools.md](file-tools.md) | 文本显示、分页与文件一致性 |
| 控制台与应用 | [workspace-shell.md](workspace-shell.md) | 工作区写入、目录提交和持久化 |
| 控制台与应用 | [shell-editing.md](shell-editing.md) | 行编辑、补全和重绘协议 |

选测指南、测试目录和构建操作说明各保留一个入口；具体覆盖、用例数量集中在测试目录，其他契约文档只保留相关验证入口。
