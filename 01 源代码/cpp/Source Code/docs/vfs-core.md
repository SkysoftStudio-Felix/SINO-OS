# VFS 引用、路径与文件操作

公共内核接口在 `src32/vfs/vfs.h`，后端操作表和注册接口在 `backend.h`；挂载表、活节点链表、引用计数与序列属于 `internal.h`。公共引用隐藏实现指针，不暴露 legacy Node、RAM 页数组或 ext2 结构。这里不定义用户 ABI，现有文件接口仍遵守 [file-objects.md](file-objects.md)。

## 对象与所有权

`MountRef`、`NodeRef` 禁止隐式复制；`retain(source, empty_output)` 成功才建立新所有权，失败保持输出为空。`release` 清空引用，可重复调用，不分配、不阻塞、不访问设备。调用者必须显式释放引用，引用本身不通过析构隐式执行清理。`PathRef` 是挂载位置与节点引用的组合；复制该组合失败会回滚已取得的部分。名称、父目录导航栈及打开对象的游标/权利不存入共享节点。

后端注册表最多 16 个挂载，登记本身持有一份引用，表满返回 `Limit`。节点元数据通过 `kzalloc` 按实际活引用申请，不限制卷内文件总数；最后引用释放即移除活节点。相同挂载、相同 object_key 的活引用共用一个节点。查找当前使用活节点链表；没有常驻 inode 缓存、dcache 或 RCU。内部 `unregister_backend` 只用于未挂入命名空间的初始化回滚和独立测试，有节点或其他挂载引用时返回 `Busy`；没有动态卸载 syscall。

`load` 成功为后端对象建立保活条件，保证删除最后名称后 key 仍不能在该引用存活期间复用；失败由后端归还其部分资源。`forget` 与成功的 `load` 配对，必须不分配、不阻塞、不读写设备。若后端需要删除磁盘 inode 等延迟清理，在取得引用/执行修改时就须准备可接管的任务存储，`forget` 只能移交已经存在的记录。VFS 只同步归还自身固定大小元数据，不把设备清理塞入最后一次 release。

## 身份与版本

| 字段 | 含义与寿命 |
| --- | --- |
| `FileIdentity.mount_id` | 本次挂载的独立 u64 寿命身份，不回绕；重新登记获得新值 |
| `FileIdentity.object_key` | 后端卷内非零 key；ext2 将使用 inode 号，不使用名称、地址或 i_generation 代替 |
| `NodeStat.instance` | 本次内存节点实例的独立 u64 身份，全部释放后再装入会改变 |
| `NodeStat.change` | 挂载内 u64 序列分配的观察版本，装入和可见修改各取新值；活硬链接共享 |
| `NodeStat.directory_change` | 目录结构版本，与节点 change 分开；普通属性变化不会自动改变目录结构版本 |

这些值均不承诺跨重启有效；FileIdentity 也不承诺 inode 已释放且复用后永久唯一。`stat` 从后端取得 u64 大小、UID/GID/mode/链接数和时间，再填充内核身份与版本；失败不写输出。UID/GID/mode 是数据，不用于账户权限检查。

`prepare_change` 在后端副作用前预留 token 并保活节点；同一节点不能同时持有两个修改票据。`finish_change(ticket, changed)` 不再分配或申请版本号；没有可见效果时保持原版本，有真实效果时发布预留版本。短写后再发生 I/O 错误仍须按实际修改推进版本，并单独返回 I/O 错误，不能假装回滚。取消、失败与退出也必须结束票据并释放保活引用。序列和引用计数耗尽返回 `Limit`，不允许回绕；测试用同一计数器实现缩小上界，不在正式路径提供重置或注入开关。

## 观察到 stage 的转移

`observe` 是保存观察引用的内核辅助接口，供后续 FileStageV2 接入。对于已有目标，ABI 层先验证当前 FILE 句柄、类型和权利，再传入该对象持有的 NodeRef 与期望 change。辅助接口检查名称当前仍绑定同一活节点且 change 一致，随后取得自己的父目录和目标引用。成功后原 FILE 句柄可以关闭；不能只提交一个已失去保活条件的整数 token。空/已释放的观察引用返回 `BadHandle`，目录返回 `IsDirectory`，其他未支持类型返回 `NotSupported`。

缺目标使用显式 `Expectation::Absent`，不接受 FILE 引用或非零 expected_change。`check_observation` 再核对当前名称和版本：原地修改、名称替换、删除或删除重建均产生 `Changed`；后端 I/O/格式错误保持原错误。`release(Observation&)` 在发布结束或取消时归还观察引用，单纯复核不消费它。io.cpp 的 Stage 使用同一观察辅助接口；用户 FileStageV2 的句柄/权利验证仍由后续 ABI 层接入。

## 后端操作与调用边界

`BackendOps` 定义 root/load/forget/stat、单名称 lookup、u64 cookie 目录迭代、u64 offset 范围读，以及 create/remove/rename/write_at/truncate/stage/publish/commit 的内部函数形状。root/load/forget/stat 是登记必需项，其余可选。`operation_status` 不执行后端操作；修改操作先返回只读错误，再判断可选操作是否存在。缺失操作返回 `NotSupported`，不默认成功。范围检查、VFS 结果节点预留与变更分派由 io.cpp 完成；用户 Object/Handle 和用户输出区准备属于上层执行器。

create 使用已解析父节点和最终名称并排他创建；rename 不覆盖；stage 提供未链接私有对象；publish 替换目录项使其引用新 inode，旧链接和读句柄继续引用旧 inode；commit 单独确认所请求版本的持久化。写接口已由脚本后端驱动正式核心实现，内部后端函数形状仍可随真实 ext2 细化，但不能放宽观察协议、替换语义或错误/实际效果的区别。所有获取/后端调用遵守当前单核串行、同步返回模型；不得在同一挂载回调中重入 VFS 修改。将来设备等待可挂起时必须重验拓扑和观察，不能直接保留当前串行假设。

`Status` 使用显式 i32，与 `api.h` 的 -1..-24 映射一致；原 -1..-13 数值不变，新值先声明，legacy 现有行为不切换。全部负值仍落在 SYS_ANON_MAP 的 -32..-1 预留区，SDK 原有按预留区解码的实现无需修改。这里不引用 legacy 的 MAX_FILE/VFS_NODES，也不通过 storage_tracks_node 决定能力或只读属性。

## 路径与固定挂载设计

路径分量与最终名称分开处理，参考 [Linux pathname lookup](https://docs.kernel.org/filesystems/path-lookup.html) 的 component walk、mount 跳转和 lookup-parent 边界。Linux 为并发 rename/RCU-walk 维护复杂的重验和缓存；这里使用当前单核不可抢占、同步后端的串行约束，解析请求自己持有有界位置栈，不给每个目录永久保存祖先引用。若将来 I/O 等待可挂起，必须增加拓扑重验，不能把该串行假设当成异步安全性。

新核心路径策略为 4096 字节缓冲（含 NUL），单名称仍为 255 字节。公共内核入口显式区分 KernelAbsolute 与 Beneath，使用带长度的内核字节视图，不隐含 cwd；ABI 层在 9.2/10.1 先复制并准备用户路径。路径解析、父目录结果和挂载管理不新增 syscall、用户结构或磁盘格式，后续 9.3/10.1/10.2 沿用这些边界。对目录句柄的解析以本次起点为边界，祖先移动也不授予新位置的父级权限。

固定挂载表记录被覆盖目录的位置，命名空间根单独登记；挂载只允许接入已经可达的父挂载，阻止循环、重复覆盖和挂载根叠加。取消挂载仅作为没有活引用/子挂载时的初始化回滚接口，不提供用户动态挂载能力。挂载记录保活被覆盖目录，不保留普通打开目录的整条祖先链。目录移动的父链检查带固定步数预算，损坏或循环有界失败；根、挂载点及额外直接持有引用的目录自身保持 Busy。

`PathView.length` 不包含结尾 NUL；空路径、空指针或路径内部 NUL 返回 Invalid，长度达到 4096 返回 NameTooLong。KernelAbsolute 必须以 `/` 开始且不传 anchor；Beneath 必须传目录位置且路径不以 `/` 开始。重复 `/` 和 `.` 被接受；根的 `..` 留在根，Beneath 在本次起点遇到 `..` 立即 Denied，即使后面会重新进入也拒绝。非目录上的后续分量或末尾 `/` 返回 NotDirectory，缺少任意分量保持 NotFound，后端 I/O/格式错误原样返回。符号链接暂时返回 NotSupported，不跟随或伪装成缺失。

`resolve` 返回持有引用的最终位置。`resolve_parent` 只解析已存在的中间目录，并复制最终普通名称到 `ParentPath`，不查询或创建最终目标；末尾 `/` 记录为 require_directory，9.1 C 的创建/修改入口必须据此检查目标类型。根没有可修改的最终名称，返回 Busy；最终 `.`/`..` 返回 Invalid。请求内一次分配按实际分量数计算的引用栈，最多容纳 4095 字节路径的全部分量；不在 32 KiB 入口栈上放置长路径副本或大数组。所有失败释放已走过的位置，输出所有权保持为空，成功位置转移所有权后清理其他帧。

`attach_root/attach_mount` 在后端登记后建立固定拓扑；后者记录被覆盖目录的引用，拒绝重复覆盖、隐藏旧子树中的接入及挂载根叠加。正常遍历进入被覆盖目录时跳入新挂载；`..` 退回本次记录的可见父位置。通用父链检查从挂载根上行时，使用挂载记录取得被覆盖目录的真实父目录，而不调用该挂载根 inode 的普通 `..`。`BackendOps.parent` 仅返回卷内实际目录父 key；目录硬链接不受支持。挂载/回滚接口只供初始化使用，必须在向用户授予目录引用之前完成固定布局。

`namespace_change_status` 接收操作自身持有的唯一临时节点引用：根/挂载点总是 Busy，普通目录有额外直接引用才 Busy，文件读引用不阻止替换。持有后代不额外引用或锁定其全部祖先。`directory_move_status` 同时检查挂载、类型、直接引用和目标父链；移动到自己/自己的后代返回 Invalid，跨挂载返回 CrossDevice。父链最多前进 2048 次，循环、过深或自指链返回 Loop，无效父 key/非目录父节点返回 Corrupt；后台错误保持原值，不执行 rename。9.1 C 在分派实际 remove/rename 前调用这些检查，9.2 另外接入目录权利与清理。

正式加载/读取路径在 10.1、OpenAt/目录授权/Shell 在 10.2 接入；届时删除旧路径，不把 legacy 适配为新后端。测试脚本只验证新核心，不变更旧调用者。

## 目录授权

授权沿用现有 FS_* 句柄权利，目录边界采用 [Linux pathname lookup](https://docs.kernel.org/filesystems/path-lookup.html) 的显式相对起点/受限遍历思路。Linux 完整权限与并发 rename 模型不直接搬入：SINO 不检查 UID/GID/rwx/ACL，当前同步遍历复用现有 Beneath，未来可挂起 I/O 仍需重验拓扑。

DirectoryAuthority 是未来目录 Object 的私有内容，持有唯一的目录位置与可授予权利上限；AuthorityContext 是该对象及当前句柄权利的借用视图。复制/委派只收缩视图，分享同一对象，不重新绑定目录或增加整条祖先引用；持有视图期间必须由对象层保持 Object 存活，不能跨关闭/重放保存借用。子目录 open 才建立独立对象，以子目录自身为边界。OpenFile 已按两段边界持有其所有权，10.2 接到原 Object 清理模型，不另建对象池、引用计数或句柄代数。

CAP_HOME 只在受信任代码取得已配置工作区根时使用，后续已授予目录/文件操作只看 FS_*。UID/GID/mode 是保存的数据，不赋予目录范围外访问、内核执行或控制台权限。权限检查先于路径解析/后端访问；用户路径副本在准备阶段复制。只读与后端支持仍由现有操作预检/分派分别判断。普通文件打开后按固定 READ/WRITE 操作，不沿其硬链接名称重新扩大目录授权。

可信启动由内核配置的 SystemSource 持有系统目录和预先解析的控制台程序节点/版本；专用解析从该目录开始，拒绝其他挂载与错误节点，普通 AuthorityContext 不产生 SystemSource。初始化配置是内核调用，不接受用户提供的挂载、目录对象或“可信”标志；相同路径、UID 或可执行 mode 不替代该来源。真正 conhost/gsh 启动接入在 10.2，不新增特权 syscall 或 ABI 位。

本阶段只新增内部授权接口与统一的纯权利委派判定；已有 filesys_acquire_directory 复用该判定，其 RunSpec/交互启动调用者自动沿同一路径检查。旧节点、旧 grant 路径、启动程序选择与 syscall 分派不迁移，request 执行器统一准备/执行顺序，10.2 再替换旧字段和正式后端。这样不在同一阶段维护两个用户产品入口。

接口在 `authority.h`，实现只依赖公共 FS_* 常量和新核心。bind_directory_authority 只供内核用已解析位置创建对象；authority_context 的 current_handle_rights 必须来自已经验证 cookie/类型/代数的真实 Handle，不能由用户伪造。视图本身不拥有引用、不另记句柄身份；当前对象的关闭会使其借用失效，重放必须重新取得对象和视图，不能在复用对象存储后继续使用旧借用。对象/句柄保活继续由现有 Object 层负责。

directory_rights 对空/未知请求位返回 Invalid；不足的句柄权利或缺少 DELEGATE 返回 BadHandle，越过目录边界返回 Denied；后续只读返回 ReadOnly、缺少后端操作返回 NotSupported。authorize 只判权、不读取 metadata 或调用后端，因此不把只读/格式支持混为账户权限。常用请求对应关系如下：

| 操作 | 目录视图所需权利 |
| --- | --- |
| Lookup / Stat / Iterate | LOOKUP / 无内容权利 / ENUM |
| ReadAt / WriteAt、Truncate | READ / WRITE |
| Create / Remove | LOOKUP+CREATE / LOOKUP+REMOVE |
| Stage / Publish | LOOKUP+CREATE+WRITE |
| Commit | COMMIT |
| Rename | 源 LOOKUP+REMOVE；目标 LOOKUP+CREATE，调用 authorize_rename |
| 显式委派 | DELEGATE，加所有请求位；只传实际请求位，不自动附带 DELEGATE |

Root 是内核配置，不经目录操作 authorize；Rename 必须使用双侧检查。authority_resolve 要求 LOOKUP 和请求位后调用同一 Beneath walker；authority_parent 在所选操作检查后解析父目录。open_directory_authority 只为显式子目录 open 建新对象，并把其上限缩为请求权利；attenuate_authority/delegate_authority 只是同一对象的新视图，不分配、读盘或增加目录 NodeRef。文件对象使用 file_authority 检查固定 READ/WRITE 和 Stat，不再向其父授权查询权限；Stage 的对象状态与创建时授权由 OpenFile 持有。

grant_workspace_root 先检查 CAP_HOME，再绑定内核配置好的工作区根，不接收用户绝对路径，也不调用 storage_tracks_node。readonly 不会被 CAP_HOME 或 FS_WRITE 吞掉，继承了写权的严格子进程也无需重新持有 CAP_HOME。普通账户信息仍只作 metadata 保存。

configure_system_source 在可信初始化中解析控制台程序并保活节点/change；resolve_system_program 从该系统目录解析，返回普通程序或显式 ConsoleHost 用途。不同挂载的同名文件被拒绝，ConsoleHost 必须匹配预配置活节点且 change 未变；变更后返回 Changed。此对象不由普通目录 open/dup/委派产生，不表示任意普通启动同一文件就获得控制台权限。10.2 的可信内核启动分支才使用 ConsoleHost 用途，普通加载仍不授予 SYS_CONSOLE。

| 正式入口 | 当前检查与本阶段接入 | 新目录字段的切换 |
| --- | --- | --- |
| filesys_acquire_directory | 校验原句柄/旧节点后调用同一 directory_rights/delegation_rights，再复用原 Object 引用 | 10.2 换为新目录内容和 AuthorityContext，不再读旧节点字段 |
| runStartBound / RunSpecV2、V3 | 继续经 acquire，按请求位传递，不隐式增加 DELEGATE | 10.2 把已保活 Object 接到新内容；失败/退出继续原清理 |
| interactiveStart | 继续经 acquire；现有交互协议仍禁止请求 DELEGATE，并保留程序白名单 | 10.2 改用 SystemSource 与新目录内容，现有 session 所有权不变 |
| SYS_START_DIRECTORY | 继续查询原始 handed-in 句柄，关闭后返回 BadHandle，不重造/重新授权 | 10.2 保持编号和返回语义，仅切换对象内容 |

宿主 authority 专项验证新对象/视图/来源，files、policy、interactive 的真实 Ring 3 用例验证本次共用委派判定的既有调用链；不把这两种证据互相替代。用户缓冲准备、对象关闭与预算清理的内部契约见下文。

## 范围与修改分派

定位 I/O 采用 u64 文件位置和有界 u32 单次传输，64 KiB 仅限制一次调用。请求超过 IoMax 返回 Limit，非零传输的空指针返回 Invalid，offset+bytes 的 u64 溢出返回 FileTooLarge，均在后端 stat/读写前拒绝；有效零长度允许空缓冲，不查询大小或传输数据。内核数据区的有效性与容量由上层准备阶段保证。

读先检查范围，再按实际大小裁剪 EOF；成功、短读、洞内容与设备错误分开。EOF 返回 Ok/0，不调用 read_at；洞由后端提供零内容，错误不会转成零填充成功。后端不得报告超过请求/EOF 裁剪后上限的字节数，超量返回 Corrupt/0。读取失败后的数据区不可依赖。append 在当前串行操作内读取 EOF 后执行一次有界定位写，不建立隐式共享游标；truncate 接受 u64 长度，不受单次 I/O 大小限制，格式上限由后端返回 FileTooLarge。

参考 [Linux VFS 的独立 inode/file 和 rename 语义](https://docs.kernel.org/filesystems/vfs.html)，替换发布改变目录项关联，已打开节点和其他硬链接继续保留旧 inode。发布可见性与持久化确认分开；不把原子命名空间替换解读为同步磁盘失败时可以回滚。后端 `MutationResult` 报告 status/changed，`WriteResult` 另有实际 bytes；包括零传输字节但已有属性效果的错误，也通过 changed 推进版本。成功传输字节与 changed 矛盾或超量报告返回 Corrupt，并保守失效旧观察。成功的结构修改必须报告 changed=true，不能用空成功冒充实现。

创建结果预留使用持有挂载资源的 `NodeReservation`，`reserve_node` 在调用后端前分配节点及实例/change 序列。create 要求同挂载、同类型的预留和空 NodeRef；未预留返回 Invalid，跨挂载预留返回 CrossDevice。后端调用前的检查失败保留该预留供调用者取消/调整；调用后消耗预留。`release(NodeReservation&)` 可重复取消，不访问设备。

create/stage 的成功 `CreatedNode` 带已保活的新 key 和元数据，这份保活等价于 load 的成功结果；VFS 直接接管，不在可见创建后重新 load/分配。后端失败不转交保活资源，若失败已经产生可见修改则明确报告并推进父目录版本。backend 必须保证新 key 不与活节点冲突；违约类型/key 返回 Corrupt，而不是继续用错对象。上层 Object/Handle 与用户结果区仍须在 9.2 准备阶段预留，VFS 不代替对象系统。对已有打开节点的 truncate 不分配结果对象，其调用者也须先完成打开结果预留。

remove/rename 接受 ParentPath，复用已解析父目录与最终名称，不在后端重新拼接路径。末尾斜杠要求目录，类型错误分别返回 IsDirectory/NotDirectory；目录非空由后端返回 NotEmpty。rename 的父挂载不同返回 CrossDevice，目标存在返回 Exists；结构保护与父链检查在修改票据增加引用前完成。票据为修改的目录、原节点和新节点预留版本；成功或错误中实际发生的效果统一推进，纯失败保持旧值。

`Stage` 自持旧目标观察与私有节点。stage 成功后原 FILE 观察引用可关闭，私有数据可范围读写；目标存在时继承 UID/GID/mode，缺目标默认 UID/GID=0、mode=0644。初始数据为空且 links=0；具体时间由后端按系统 RTC 语义设置。扩展元数据支持通过 observed_key 由后端检查，不支持时拒绝 stage，不能只复制几个属性就悄悄丢弃其他属性。

publish 预留所有版本后再次核对名称和旧 change，仅把该私有 inode 绑定到目标；旧 inode 的链接属性版本也更新，旧读句柄继续读取旧数据。后端 publish 的 changed=true 必须表示新 inode 确已绑定，即使随后返回 I/O 错误；此时 stage_info 仍报告 published=true/durable=false，不谎报回滚。changed=false 的失败保持私有 stage，可在目标仍匹配时重试。发布完成归还旧观察，stage 持有新 inode 供提交确认，之后 Stage 数据读写返回 Busy；重复 publish 只检查所发布版本，不再次执行替换。

commit 在发布前返回 Again，可选后端缺失返回 NotSupported，I/O 失败保留 published 状态；成功设置历史 durable 确认，可重复查询且不再重复同步。同一 inode 后来定位写、append、改名或删除等使版本改变时，publish/commit 返回 Changed，历史 durable 仍保持。`stage_info` 不做设备 I/O，其身份属于新 inode，published_change 指向被发布版本。release(Stage) 可重复调用，取消私有对象或归还已发布引用，不撤销发布、不隐式 commit；后端 forget 按已准备任务移交清理。

这些是内部接口，不新增 syscall 或磁盘格式；后续 9.2/9.3 的执行器与 v2 ABI、10.1 读取和 10.2 写后端将调用同一核心。引用/路径/范围覆盖已为稳定独立专项，保留 ID 并移除临时入口和活动登记。旧文件对象/快照和应用仍按 10.2 全量迁移并删除，不新增旧后端适配。

## 请求准备与执行

参考 [Linux 用户内存访问 API](https://docs.kernel.org/core-api/mm-api.html#user-space-memory-access) 的先检查/复制用户输入、再使用内核副本，以及不可缺页复制前必须确保映射的边界。Linux 的用户复制可失败、可睡眠，并不承诺设备读或修改可以回滚。这里适配现有 SINO 的同步 syscall 重放：一次执行先准备所有用户区，再取得对象借用、预留结果资源、访问后端；只有用户准备返回 NoMemory 可以请求恢复后整段重入。准备后元数据/后端 NoMemory 是普通失败，不能进入重放。设备错误可能已经改变读缓冲或文件内容。

`request.h/cpp` 提供唯一内部 `execute_request`，不是新 syscall 或 v2 线格式。输入头先复制到有界内核副本，再由 codec 解成内部 RequestSpec；路径完整复制，数据区和结果头检查范围/重叠并全部准备后，才校验真实句柄 cookie/类型/代数/当前权利。PreparedRequest 只活在本次同步调用，返回前归还借用、取消未发布预留和释放路径副本；没有跨恢复保存的用户地址、对象借用、kmap、IRQ guard、后端锁或块缓冲。适配层不得在准备回调中保存这些资源；后续若允许后端挂起，必须重新设计映射和拓扑重验。

| 请求 | 统一执行器准备 | 准备后执行 |
| --- | --- | --- |
| Open / mkdir | 输入头、路径；验证请求权利；预留打开对象/句柄及空内容 | lookup，必要时预留节点再 create/truncate；无失败点的对象发布 |
| Read / Write | FileIo 内核副本、完整数据区和 u64 范围 | 新取 FILE/Stage 借用并检查权利，范围 I/O |
| DirectoryRead | 读写头、完整数据区且不重叠 | 新取目录借用、ENUM 检查、调用统一记录编码器；仅成功发布续读头 |
| Remove / Rename | 请求、全部路径 | 新取双侧目录授权、解析父位置、挂载/结构检查和修改 |
| Stage / Publish / Commit | 输入、路径/观察参数、完整结果区 | 新取授权/观察节点；Stage 先预留打开结果；版本核对、发布/持久化及状态输出 |

UserRegion 使用 32 位用户地址，范围用 u64 计算，拒绝回绕、单次数据超限、输入头/数据/结果重叠；DirectoryRead/Stat/Publish/Commit 允许结果头恰好复用整个读写输入头，但禁止与数据区重叠。路径输出可别名，因为执行前已复制。copy_path 适配器逐段准备到 NUL（含 NUL，最多 4096 字节），不能要求整段 4096 字节都已映射。数据和结果指针只是本轮已准备映射，在当前单核同步执行中有效；重试重新复制头/路径并新取所有借用。

打开结果通过适配器预留原 Object/Handle 的空存储，不建立平行对象池；reserve 在任何后端 lookup 前完成，publish 不分配、不访问用户内存且不能失败。新目录持有的挂载引用也在 create 前取得，成功后只转交所有权，不能在可见创建/截断后为返回句柄再分配或 retain。取消通过既有对象清理所有权，OpenFile 提供可接管的内容，10.2 连接原 Object 引擎。

decode/encode 回调只处理已复制/准备字节，不得调用 uaccess、分配或访问后端；codec 必须检查准确结构大小/版本，encode 容量由 decode 确认。DirectoryRead 直接把已准备数据和活目录节点交给统一 read_directory 记录构造器；BackendOps.iterate 缺失时返回 NotSupported，不伪装为空目录。目录中途错误可能写入部分记录，但不发布成功头/cookie。Publish/Commit 对已授权的有效 Stage 即使失败也输出其实际 published/durable 状态；不因此重复修改。其他错误不写成功结果头。

Stage 的 READ/WRITE 用于本次创建的私有数据，COMMIT 只从来源目录当前权利继承；创建时不持有 COMMIT 的 Stage 不能在以后提交。输出准备或重入不扩大这些权利。

请求执行器及适配接口仍可调整；目录 v2 的公开布局另见下节，文件 v2 布局与 codec 见下节，不新增 syscall 编号或磁盘格式，10.1 把读取 syscall 的真实 uaccess/OOM 恢复接到同一入口，10.2 全量迁移旧分派并删除旧路径。本步不复制 legacy filesys_call。宿主 prepare 专项直接编译该执行器和正式 VFS，注入准备/后端错误；它只证明顺序契约，真实页表 OOM 与进程重入仍须由 10.1/10.2 正式 syscall 验证。

## 目录 v2 与弱一致续读

采用 [Linux getdents64](https://man7.org/linux/man-pages/man2/getdents.2.html) 的变长完整记录、64 位身份/续读位置、类型 UNKNOWN 思路。其文件系统相关 cookie 不供用户解释；这里固定 40 字节 DirPageV2 与 24 字节 DirEntryV2 头，名称加 NUL 后补零至 8 字节，最长记录 280 字节，不返回每项大小/change，也不逐项 load/stat。Linux 的完整类型编码和隐式 file position 不照搬，调用者显式回传本目录的 u64 cookie。

后端枚举参考 [Linux ext2 目录遍历和位置校正](https://codebrowser.dev/linux/linux/fs/ext2/dir.c.html)，内部修改版本可用于重新扫描当前块，但不把任意目录修订变成用户必须重启的 S_CHANGED。采用弱一致性：稳定目录不漏不重，修改期间允许新旧项重复/遗漏，记录仍必须合法且续读有进展。未来 ext2 在 10.1 负责块内位置校正和真实格式检查，本阶段脚本验证相同后端边界，不假装已有磁盘 ext2。

BackendOps.iterate 接收共享扫描预算，返回 Entry/Skip/End/Yield。每个检查的记录、空槽或块边界均在后端消费预算；Entry/Skip 的 next_cookie 必须严格大于输入位置。此为内部前进规则，ext2 字节位置满足，用户仍不得计算/跨目录复用 cookie。Skip 表示已检查无项区域的安全续读点；Yield 只在预算已耗尽且本步保留输入 cookie 时停止扫描，返回之前已完成的安全前缀，避免大页在预算边界反复失败。预算耗尽可返回零记录但前进的 cookie，无法保证安全则 Again；回退/不前进、未收费的成功和非法记录为 Corrupt。一页最多 4096 个扫描单位，后端不能在一次回调中藏无界扫描。

统一 read_directory 编码器不分配、不额外取得节点/版本引用，完整记录装下才推进。首条装不下返回 Limit；部分已编码时下一条装不下则成功返回已完成前缀。后端/记录构造失败不发布成功头或 cookie，数据区不可依赖。请求执行器直接调用该编码器，删除可注入的第二种目录编码入口；decode_directory_request/encode_directory_result 只处理已复制/准备的 v2 头，旧 legacy 分派不接入。

DirPageV2 的 size/version/reserved 是输入校验，buffer/capacity/cursor 是请求，used/count/done 是输出（忽略其输入旧值）；成功只更新输出和 cursor。SDK 的纯字节助手检查容量、对齐长度、名称/NUL/补零/类型、记录数和前进关系，支持未对齐缓冲，不把 object_key 当作持久观察 token。回调式 read_page 保留原请求，仅对 Again 自动重试至多两次；失败头保持原值，读取失败后的数据不保证回滚。

这是 9.3 A 的固定 ABI 单向门，api.h 与 SDK 共用同一声明并有 sizeof/offsetof 和 i386 编译断言；不改 v1 的 24/44 字节布局、不新增能力位。文件 SDK 已添加 syscall 包装及其余 64 位文件 ABI，C 统一 ls/补全助手，10.1 读取探针和 10.2 正式调用者沿用本编码器，并在 10.2 删除 legacy/v1，不增加新核心的 v1 兼容分支。

## 文件 v2、名称与 SDK

参考 [Linux 定位读写及 O_APPEND](https://man7.org/linux/man-pages/man2/open.2.html)、[stat 的逻辑长度/分配量区分](https://man7.org/linux/man-pages/man2/stat.2.html) 和 [fsync 的持久化边界](https://man7.org/linux/man-pages/man2/fsync.2.html)。保留显式 u64 位置、共享 inode 身份、追加时在同一修改边界选择 EOF；不采用隐式 file position 或 Linux 的全套 errno/libc。SINO 继续直接返回 S_* 负值，ReadOnly/NoSpace/Corrupt/FileTooLarge 不折叠成 Denied/Io，不设置全局 errno。发布可见性与持久化确认仍独立，关闭不隐式 commit。

api.h 固定 FileIoV2=32、FileStatV2=56、StageSpecV2=32、CommitInfoV2=56，均 size/version=实际大小/2；全部偏移有静态断言。用户地址/句柄/单次容量是 u32；位置、长度、allocated_bytes、mount_id/object_key、change、commit_sequence 是 u64。追加只允许 WriteAt 且 offset=0，普通文件和未发布 Stage 均适用。名称 255、路径缓冲 4096（含 NUL），整个路径先校验分量长度再解析，不裁剪也不消除 a/../b，非法请求不将截断名称交给后端。

BackendStat 明确报告实际 allocated_bytes（允许稀疏文件分配量小于长度，不能从 length 猜测）；只读取自挂载属性。BackendOps.commit 返回状态及非零 u64 确认序号，成功零序号为 Corrupt。序号在本挂载生命周期内由后端实际确认后推进，不要求增加磁盘格式；不能在未确认 I/O 时用 VFS change 或临时计数冒充成功。Stage 保存成功确认的历史序号，重复确认不再次同步，之后 Changed 仍保留其历史 durable/sequence。实际 ext2 的分配量及确认序号来源在 Stage 10 后端实现。

abi.h/cpp 的 file_request 仅将原文件 syscall 参数规范化并按参数大小分类 Shared/Legacy/V2，不执行业务；在读取用户结构前即可选路。OpenRequest/RenameSpec 和 Remove 参数布局保持共用；新核心 codec 拒绝 Legacy，绝不按 v2 读取短旧结构。decode_file_request/encode_file_result 接到同一 execute_request，不新增 syscall switch 业务实现。Stat/Publish/Commit 与 DirectoryRead 一样是完整准备后的读写头，只允许恰好复用整个输入头；数据/头重叠仍拒绝。Stat 失败不写输出，合法授权 Stage 的 Publish/Commit 错误仍写实际状态。

SDK 的 `file_v2.h` Client 共用这些结构，通过无所有权传输层发起原 syscall；sdk.h 的本机包装直接调用同一 Client。定位 I/O 不收窄 u64，Stat/Commit 响应校验后才交给调用者；目录包装复用已交付的安全迭代与最多两次 Again 重试。身份比较只比较两个同时保活 FILE Stat 的 mount_id/object_key，供 C 的 cp 拒绝同文件，不把关闭后的值当永久 token。Stage 明确用 expected_file+expected_change 或 EXPECT_ABSENT，绝不把整数 change 当作保活引用。

这是后续 2–3 阶段使用的公共 ABI 单向门；内部 codec/后端细节仍可调整。不改当前 legacy 分派、SystemInfo 或能力位，max_file 不参与新文件上限判断，10.2 才把该旧字段退役为零。10.1 读取探针、10.2 Shell/工具/写入及仍有效探针全部接到本 codec/SDK 后删除 v1/旧包装；不建立新核心的 v1 兼容分支。本步的宿主传输与 sparse 后端只证明相同代码和宽度契约，不替代 Stage 10 真实 syscall/uaccess/磁盘跨 4 GiB 验收。

## 打开状态与两段释放

参考 [Linux VFS](https://docs.kernel.org/filesystems/vfs.html) 的独立打开 file 与共享 inode、最后打开引用的 release 和 inode evict 分工。Linux 的部分释放允许阻塞，[workqueue](https://docs.kernel.org/core-api/workqueue.html) 也有独立工作线程；SINO 采用已有 Object 最后引用通知、filesys_close 与 filesys_release_step 的两段边界，重资源在 MaintenanceBudget 下接续，不引入另一套引用计数、句柄身份、队列或工作线程。

`open_file.h/cpp` 定义原 Object.value 将持有的 OpenFile 内容：类型/权利上限、节点或目录授权或 Stage、观察 change 和释放阶段。allocate_open_file 先分配完整内容并接管预留清理附件，open_file_reservation 对接 request.h 的空结果容器；publish_open_file 只转为 Live 并记录活节点版本，不分配/读盘。对象复制由原 Object 引用计数分享同一内容，独立 open 的内容分开而 NodeRef 仍指向同一 inode；没有隐式文件位置，APPEND 仍为一次显式操作。

状态为 Reserved → Live → Closing → 释放存储，未发布失败直接 Reserved → Closing。close_open_file 幂等且先撤销可见性，Live 的可选私有通知只执行一次，Reserved 取消不通知尚不存在的使用者。Object 引擎已有 task::objectClosed 通知，10.2 适配时该私有通知留空，不能重复通知同一等待者。目录权利同时撤销；节点/挂载引用为后续清理保活，不在 close 中遍历或访问设备。借用只在原 Object 的活引用保护下有效，不能跨最后关闭保存。

release_open_file_step 直接接收原清理 job 的 u32 cursor 和共享 MaintenanceBudget，自动逻辑关闭未发布结果；先分批清理附件，再逐项归还固定引用，最后释放内容。每次回调检查/实际资源工作/引用归还/固定存储释放分别按 Validate、附件实际种类、Reference、Unmap 收费；不生成或重置私人预算。附件每步必须推进 cursor 并实际收费，或明确返回装不下的下一步原子费用（至多 Turn−1），无进度假成功作为 Corrupt 有限终结。游标、附件和引用均由清理所有者持有，禁止借用用户地址或旧 syscall 栈。

附件的 step/finish/failed 及上下文在任何可见创建前预留，失败分配不接管它们。成功 finish 只作固定大小销毁；step 的首个错误停止重试，failed 以不分配/不读盘的固定步骤把剩余附件移交后端预留的待检查记录。该记录必须已经持有其所需的独立节点/挂载保活条件；交接完成之前 OpenFile 的引用不会归还，之后记录继续防止 key/挂载提前复用。原 Object 清理可以有限完成并取得错误状态，不把永久设备故障变成进程完成等待。这里不定义 ext2 孤儿格式或自动修复调度。

这些都是内部内容和适配接口，不改变 syscall、用户结构或磁盘格式。9.2 的 request 执行器通过同一 ReservedOpen/RequestBinding 接缝使用这些内容；10.1 读取与 10.2 正式文件对象切换时接入原 filesys/Object，删除旧 FileObject 路径，失败创建、Stage 取消、最后 close 和退出共用该释放所有权。本步不改变当前 legacy filesys/object 的正式字段或完成队列。

## 设计取舍与接入

参考 [Linux VFS 的 inode/file 分离及硬链接模型](https://docs.kernel.org/filesystems/vfs.html)：共享节点保存对象状态，打开对象另外保存游标和权利。完整 Linux 缓存、RCU 与可睡眠销毁机制不适合直接搬入当前内核；这里用显式引用与最后引用即释放，后端清理受上述非阻塞契约约束。版本不使用磁盘 ctime 或 ext2 i_generation，因为它们不能替代内核实例身份和持续有效的观察引用。

内部 key、大小、偏移、cookie 和 token 按 u64 保留后续大文件和 ext2 边界；挂载容量、链表查找与 BackendOps 写接口仍是可替换的内部实现。新核心独立于 legacy，不提供旧 RAM/FAT 适配器。正式只读调用者在 10.1 为 ext2 探针和加载/读取路径，可写文件对象、writer 的观察转 stage 与 Shell 在 10.2 全量接入并删除旧路径。io.cpp 提供范围与修改分派，authority/request/OpenFile 分别承担授权、准备与分批释放，原 Object 适配在 10.2 切换。

用户态工作区路径、目录扫描、补全及原子行替换共用 `user/fs_client.h`，具体契约和 10.2 的逐调用点/容量迁移见 [fs-client.md](fs-client.md)，普通 Shell 切换时删除旧算法。

引用/路径/范围、authority/prepare/cleanup 及 dirabi/sdk/client 验证统一使用稳定 [VFS 宿主专项](../tests/host/vfs/README.md)，直接编译正式实现；后端脚本与分配失败注入只在宿主测试中。按 [模块选测指南](../tests/TESTING.md) 选择，不自动执行全部组。
