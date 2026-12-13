# 工作区文件客户端

`user/fs_client.h` 提供工作区相对路径、目录 v2 迭代、补全和原子行替换；底层使用同一 `file_v2::Client`，不包含旧节点索引、命令解释器或环境能力。目录格式和文件协议见 [vfs-core.md](vfs-core.md)。正式接入点为 Stage 10.2 的 gsh/gcmd/console_host；当前普通 Shell 仍使用原入口，不能把宿主测试视为产品长名验收。10.2 必须复用此助手并删除旧路径算法。

## 设计依据与边界

参考 [Linux realpath](https://man7.org/linux/man-pages/man3/realpath.3.html) 对实际路径的解析及错误语义，不能先消除不存在或非目录的中间分量。SINO 不引入 libc、符号链接跟随或 inode-cwd：只拼接 cwd 和原始输入，交给同一内核 walker；目录 open 成功并关闭临时句柄后，才保存去除点分量/重复斜杠的显示路径。未来若支持符号链接跟随，必须改用内核返回的解析路径，不能继续对请求文本作词法归一。

参考 [GNU Readline complete.c](https://gnu.googlesource.com/binutils-gdb/+/master/readline/readline/complete.c) 的全部匹配共同前缀、文件名引用及目录斜杠处理。这里不复制其实现或引入逐候选分配：只缓存有界候选、流式计算全部匹配前缀，显示使用独立转义文本。默认缓存 128 项不是目录或匹配总量上限。

此助手没有新增 ABI/磁盘格式单向门。名称 255、路径缓冲 4096（含 NUL）、位置/身份 u64 沿用文件 v2；交互行、argv、终端帧是独立容量，下面的成组迁移不得缩窄 SDK。根句柄只借用现有授权；cwd 不增加祖先目录句柄链，也不自动跟随其他进程的祖先改名，后续解析可以明确失败。最终保留的文件工具收敛于 gcmd，不迁移 tree/find 或另建长期 reader/writer 产品入口。

## 助手契约

`join_path` 接受工作区根内的 cwd 和原始输入。输入开头 `/` 表示该授权根，根请求写为 `.`；`/home/user`、`~` 和只读启动卷属于调用者路由策略，不由通用助手猜测。相对输入只加分隔符，保留 `missing/../a`、`regular-file/../a`、重复斜杠和末尾斜杠，由内核分别报告 NotFound/NotDir 等错误。先检查全部长度，失败不写输出；输出缓冲不能与输入别名。

`Session.initialize(root, Memory, Policy)` 显式分配一次会话内存。Memory 使用调用者提供的分配/释放函数，返回正常堆对齐存储；initialize 的失败不建立半份会话。默认分配约 57 KiB：五份 4096 字节路径/行暂存区、4096 字节目录缓冲和 128 个完整名称候选；Session 自身另含小型结果状态。大缓冲不进入用户线程栈；release 显式归还一次存储，不关闭借用的根句柄。Session 不可复制、不支持并发或回调重入；回调/用户态取消应以正常返回错误结束操作，再 release，不能从回调直接销毁会话。

`change_directory` 和 `back` 临时从根打开目标目录，成功后更新 cwd/previous_cwd；失败保持二者不变。根保存为空字符串，cd 的成功同时使旧补全结果失效。只有根句柄持久保留，临时句柄在成功、解码错误、回调错误、扫描超限路径均显式关闭，不借助会阻塞的 RAII 析构。

`scan(client, path, visit, rights)` 复用 `directory_v2::Iterator`，整批校验通过后才将 `EntryView` 交给回调。视图和目录句柄只在当前回调内有效，不能保存视图指针。默认只申请 FS_ENUM，不逐项 stat/load；详细列表明确申请 FS_READ|FS_LOOKUP|FS_ENUM，并用 `stat_child` 对需要的项另开 FILE/stat/close。stat_child 失败不污染输出；任何显示转义都不改变 EntryView 中的原始名称。一次扫描的回调前缀可能已输出，最终状态仍必须向用户报告。

Policy 的默认/允许上限如下，扫描预算包括不匹配项。目录页内部还受内核每页 4096 扫描单位及 SDK 最多两次 Again 自动重试约束。

| 资源 | 默认 | 可配置范围 | 超限行为 |
| --- | ---: | --- | --- |
| 目录缓冲字节 | 4096 | 32–65536 | 单条记录装不下时返回 S_LIMIT，不截断名称 |
| 缓存候选 | 128 | 0–256 | 继续扫描全部匹配，`matches/stored/more` 明确报告；0 为只计算前缀 |
| 已枚举记录 | 16384 | 1–65536 | S_LIMIT；本次补全结果不发布 |
| 成功页数 | 256 | 1–4096 | S_LIMIT，防止空推进页无限扫描；不按未扫描项猜测前缀 |

`complete` 跨页计算全部匹配的字节公共前缀，跳过 `.`/`..`，不隐含大小写/编码折叠。成功后 candidate(index) 返回会话缓存的原始名称；下次 complete/release/cd 后失效。缓存用尽仍返回完整 matches 和正确 common，`more=true` 的调用者必须提示“仅显示 stored/matches”，或用 scan 流式显示，不能宣称只存在前 128 项。扫描失败不更新调用者 Completion，旧缓存不可再取；重复 Tab 重扫但不重新分配。

`display_name` 将控制字节、高位字节和反斜杠显示为 `\xHH`；显示缓冲不足返回 S_LIMIT，原名不变。`apply_completion` 接受完整原始词跨度和原始目录前缀，用 `replace_word` 一次替换，保留词后的文本；空格、引号、反斜杠和 Shell 运算符用反斜杠引用。已知单一目录加 `/`，已知单一普通文件加空格，Unknown 不猜测类型或额外 stat。当前解析器不能忠实表达的控制字节/DEL 返回 S_NOTSUPPORTED，仍可显示并经 SDK 原名打开，不能把 `\xHH` 当作 Shell 输入编码。容量、内存准备或扫描错误保持编辑行、长度、光标和 cwd 不变，调用者不得先修改行再检查结果。

`copy_destination` 分别校验源路径、目标目录以及目标目录加源 basename 的总容量，不擅自删除源末尾斜杠。cp 另对两个实际打开且同时保活的 FILE 使用 `file_v2::same_file` 防止复制到自身，不以转义显示、截断路径或关闭后的整数身份比较。读写 offset/长度、Stat/Stage 观察 change 继续使用 u64；助手不负责命令调度或复制业务循环。

## 10.2 逐调用点迁移表

以下是必须共同核销的调用点，目标容量尚未修改现行 ABI。每个失败均向用户返回错误，不能执行被截断的参数前缀。普通 Shell 至少验收两条前 31 字节相同的名称在列出、Tab、打开和 cp 中互不混淆；SDK 的 255 字节名称/4096 字节路径能力不等于每条路径都能手动输入一行。

| 调用点 | 当前容量/行为 | 10.2 目标与失败行为 | 结构/所有者迁移 | 必须验证 |
| --- | --- | --- | --- | --- |
| gsh.cpp `cwd/previous_cwd/cwd_handle`、cd | 两份 128 字节及持久 cwd 句柄 | Session 的两份 4096；根句柄+路径；open 成功后提交，失败不变 | 用户内部；删除 cwd_handle 与旧 cd 拼装 | cd/`cd -`/根、深路径、失败不改状态、祖先改名后明确失败 |
| gsh.cpp `home_path`；gsh_parse.h `shell_path` | 128；先词法消除 `..` | 先做工作区/启动卷路由，再用 join_path；4096；不先归一 | 删除 shell_path 算法，普通文件命令共用本助手 | missing/../a、普通文件/../a、锚点越界、只读启动卷 |
| gsh.cpp `complete_input` | token/parent 256、path 128、candidates[128][128]、suffix 256；v1 每批 8 项 | Session 页缓冲 4096、完整 255 字节候选；行 1024；全部匹配 common，more 明示；失败不改行 | 目录 v2，删除旧 DirEntry 和补全数组 | >128 项后缀改变前缀、跨页、反复 Tab、带引号/空格、OOM/Limit |
| gsh.cpp `redirect_echo` 与写重定向 | path[128]；旧观察/stage | 路径 4096，FileStatV2/StageSpecV2/CommitInfoV2；保持原始引用；失败保留发布/确认区别 | 全量切换 v2；以真实 published/durable 报告自动保存 | 长名 `>`/`>>`、中间非目录、并发 change、提交失败不伪装成功 |
| gsh.cpp `execute` 的逐参数 home_path（原只读工具/写工具分支） | 每参 path[128]，分流多个 IX_* 工具 | 每参 4096 暂存、先验证 argv 总量；同一 gcmd；只申请所需目录权利 | gsh/gcmd/console_host/interactiveStart 一起迁移 | 两个长路径、转义后原名、错误参数不启动前缀、无环境 CAP_HOME |
| gsh_parse.h `SHELL_LINE/ShellWords`；line_edit.h `LineEditor`；gsh history/draft | line/draft 256，history 16×256，argv bytes 1024、16 参 | line/draft 1024，history 16×1024 放会话堆；解码 argv 3072、16 参；逐层显式拒绝溢出 | 内部解析器/编辑器/历史/提示符一组；保留引用规则 | 两条普通 255 名可输入；最坏转义超行明确拒绝；解析不执行前缀，光标/历史回归 |
| api.h `RUN_ARGS/CliInfo`、RunSpec/V2/V3、RunLimits；SDK/RunBridge/process 缓冲 | argv 1024、argc16；CliInfo=1120；交互 CliInfo 由 kpage_alloc 单页分配 | argv 3072；argc16；CliInfoV2=3168 可装单页；RunLimits 报真实值；不把文件路径上限当 argv 上限 | CliInfo size/version=新大小/2；指针式 RunSpec 各已发布布局保持原大小，全部验证者统一采用新额度；退役其文件 v1 调用而非另增兼容执行器 | 一页边界静态断言；各启动方式 1024 以上参数、3072/3073 边界、坏 offsets/uaccess、全部仍有效探针 |
| interactive.h `InteractiveSpec`；terminal.cpp `request`、IX_SUBMIT/REQUEST/START；process.cpp `interactiveStart` | v1=1116、argv1024；临时请求 kpage_alloc 单页 | v2=3164、argv3072；全部生产者/消费者一起换；拒绝 v1/坏大小，不扩大单页到越界 | 新大小/version2；同步 gsh/console_host/terminal/kernel/探针；不得只改一端 | 请求/结果、取消、权限收缩、单页布局、长参数往返与拒绝越界 |
| api.h `TerminalEdit`；terminal.cpp edit/prepare_text；console_host、terminal_edit_model.h、terminal_model.h | 无版本头 text[400]（416 字节），行[256]；prepare_text 临时 line256/committed512/echo256 | TerminalEditV2 增加 size/version，text1152；行1024、回显/提交暂存按最大输入整组计算；提示符显示限96并用省略号，原 cwd 不截断 | 同一 TERM_EDIT/EDIT_BLOCK 按请求字节数识别并只执行新布局；各端显式大小/version校验，旧编号保留，不原地扩宽 v1 | 1023 行+最长显示提示符、编辑确认/重绘/宽字符、旧短头拒绝、普通控制台与编辑模型 |
| terminal.cpp input/output；gsh `input[64]` | 环形输入/输出各1024；读块64 | 输入4096容纳完整行与待处理键；输出1024及反压保留；读块64仍仅传输批量 | 内部缓冲；不改变流读写 v2 的单次限额 | 长行跨64字节读取、阻塞唤醒、输入超量明确错误、不丢完整行 |
| console_host.cpp WorkspaceDirectory 与 InteractiveSpec 打包 | 工作区根+IX_SHELL v1，argv1024 | 同一新目录根、InteractiveSpecV2；不保存 cwd 祖先授权，不由普通程序取得 conhost 权利 | kernel 启动授权/console_host/gsh 一起切换 | 普通启动 Shell、非特权同名程序拒绝、正确 FS_* 委派 |
| gcmd.cpp `main/echo` | StartDirectory 必须 NotFound；echo out[1024]；无文件命令 | 按命令取得必要目录，非文件命令不要求目录；echo 分块输出或用3072容量缓冲并处理错误 | 删除全局拒绝目录；IX_COMMAND 按父授权收缩；保留功能合入同一 gcmd | 无目录 echo 继续可用；最小授权 ls/cat/写入、输出反压/长 echo |
| 从 tview.cpp 抽取 ls/cat | DirEntry[8]、u32 offset/范围、512 数据块；tree/find walk_paths[128][128] | ls 用 scan/display_name，普通枚举不 stat；cat u64 offset、512 块可保留；tree/find 连同固定遍历栈删除 | File/Dir v2；删旧 tview 产品及旧工具 IX 路径，不保留第二套 ls | 长名/控制字节列表、>4GiB 读取、Unknown kind、跨页/错误传播 |
| 从 write_tool.cpp 抽取 touch/mkdir/rmdir/rm/mv/echo 写入 | target128、u32 offset、v1 revision；RAM stage 路径 | 路径4096，u64 定位/观察；Stage/Publish/Commit v2，与自动保存规则一起接入 | gcmd 是正式调用者；删除旧 writer/write_tool 产品和分派 | 长目标、两个 rename 路径、只读/空间不足/冲突、发布后提交失败 |
| write_tool.cpp `copy_target/write_stage`、root/copy_root | target128；源/目标来自 CLI1024；u32 读写与 revision | 源/目标各4096；目标为目录时 copy_destination 再验总长度；双方同时保活 same_file；u64 分块 I/O，Stage 与确认分离 | 抽入 gcmd；启动卷来源通过保留的明确授权取得；不重新授予环境路径能力 | 同前31字节的两个文件、源/目标/组合三种超长、空格原名、硬链接自复制、>4GiB/短读写/提交失败 |
| DesktopRun.path、参数页可执行路径 | DesktopRun.path128、args256；params+256 的 executable[128] | 按总体清单退役，参数页原槽清零；不为移除产品放大结构 | 退役操作编号保持空号；保留 RunSpec/tracked 的有效机制测试 | 无旧 run 产品/调用；参数/启动来源由保留机制验证 |

选择 argv3072 是请求策略，不是文件系统路径限制：两个含头的结构仍小于4096，避免仅放大 RUN_ARGS 导致现有 kpage_alloc 后写越界。更改这些容量时也要检查 Process/Terminal 对象大小、uaccess 准备及32 KiB内核栈上的实际最坏帧；不能把超页对象继续交给单页分配器。临时大字符数组移入会话或既有受管存储，失败仍沿原 OOM/退出清理边界。

内核旧 syscall、可信启动来源、Executable()、制镜及宿主 Shell 通道的逐符号退役清单继续以 `akn_learning/plan_stage9/vfs_storage.md` 的 A7 表为准；上表补齐用户调用点及容量，不替代其余内核/工具迁移。真实调用者切换时用 files/persistence、interactive、shell-waits、普通控制台及定向长名/Tab/cp 用例验收，保持单步50/单项20上限，必要时拆开发步骤。

## 验证

稳定入口为 `node 'Source Code/tests/host/test-vfs.js' client`，先 `client --list`，3 个固定 ID：longnames、completion、failure。直接调用真实 file_v2 Client、codec、execute_request、OpenFile 和 VFS，用共享脚本后端与地址映射适配器隔离宿主；并以 freestanding i386 编译真实 SDK 的全部 Session 调用。相关 dirabi 3、sdk 5 也归于同一稳定入口，详见 [VFS 专项](../tests/host/vfs/README.md) 与 [选测指南](../tests/TESTING.md)。宿主失败注入不代替 Stage10 的实际页表 OOM、ext2 或控制台键盘验收。
