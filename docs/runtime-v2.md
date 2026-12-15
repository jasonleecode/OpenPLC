# Runtime v2：协议、实现与验收

2026-11-05。实现入口：`runtime/core/runtime.c`、`runtime/include/tizi_wire.h`、`runtime/platforms/{linux,lpc824}`。编辑器与设备复用同一帧编解码头文件；符号 ABI v2 与线路协议 v2 是两个独立版本。

## 帧与会话

`7E + escaped(header + payload + CRC32) + 7E`。数据中的 `7E/7D` 编码为 `7D` 加原字节 XOR `20`。CRC32/IEEE 覆盖整个头和载荷；数值均为小端。

| 偏移 | 长度 | 字段 |
|---|---|---|
| 0 | 1 | 版本，固定 2 |
| 1 | 1 | 0 请求，1 响应 |
| 2 | 1 | 命令 |
| 3 | 1 | 请求为 0；响应为错误码 |
| 4 | 4 | 事务序号，非零 |
| 8 | 4 | 会话 ID，HELLO 请求为 0 |
| 12 | 2 | 载荷长度，最大 272 |
| 14 | 载荷长度 | 载荷 |
| 末尾 | 4 | CRC32 |

解析器有界，不按未校验的长度分配内存。字节间隔超过 250 ms 的半帧丢弃；新分隔符重新同步。校验错误帧不执行，也不占用事务号。

HELLO 通过后，事务序号严格递增。最后一条请求原样重发，返回缓存响应；相同序号而命令/载荷不同会拒绝。仅支持一条在途请求，不是无限历史去重。编辑器超时后最多重发一次相同事务；仍无响应则要求重连，不在会话状态不明时继续破坏性操作。

会话绑定传输通道，一个 TCP 客户端或串口会话独占控制。有效命令续租，租期 5 秒。TCP 断开、显式 CLOSE、串口失联或超时清除强制值、条件、快照和未完成下载，默认停机并清零输出。Linux 可显式指定 `--continue-on-disconnect` 保持扫描，但仍清除调试强制与条件；下载中断仍停止。复位或状态轮询不赋予其他客户端所有权。

## 命令

| 命令 | 请求 | 成功响应 |
|---|---|---|
| 30 HELLO | 访问口令字节，可空 | modes:u8、maxPayload:u16、imageLimit:u32、snapshotLimit:u32、DI:u8、DO:u8、leaseMs:u16、nativeFormat:u8；会话 ID 在响应头 |
| 31 CLOSE | 空 | 空 |
| 01 PING | 空 | 版本字符串 |
| 13 CAPABILITIES | 空 | `TZCP`、version=1、mode/verify 位、page:u16、base:u32、size:u32；保留下载能力查询结构 |
| 10 STATUS | 空 | state:u8、scanUs:u32、scanCounter:u64、logicNs:u64、overruns:u32、periodMs:u32、fault:u16 |
| 11 RUN | 0 停止 / 1 运行 / 2 暂停 | 空 |
| 12 IO | 空 | DI 位图:u8、DO 位图:u8 |
| 20 DEBUG_INFO | 空 | metadataVersion=1、capabilities:u8、symbolCount:u16、buildId:32 字节 |
| 26 SYMBOL | index:u16 | type:u8、size:u16、UTF-8 全路径 |
| 21 READ | index:u16 | forced:u8 + 类型值 |
| 22 WRITE / 23 FORCE | index:u16 + 类型值 | 空 |
| 24 RELEASE | index:u16 | 空 |
| 29 RELEASE_ALL | 两字节 0 | 空 |
| 25 CONTROL | 0 复位并停止 / 1 执行一个扫描 | 空 |
| 27 CONDITION | index:u16、op:u8、类型值；index=65535 时仅两字节，清除条件 | 空 |
| 32 SNAPSHOT | 所选 index:u16 数组 | bytes:u32、scanCounter:u64、logicNs:u64 |
| 33 SNAPSHOT_READ | offset:u32 | 不超过 272 字节的快照片段 |
| 34 UCODE_SNAPSHOT | 空 | tick:u64、logicNs:u64、实际输出:u8、镜像 SHA-256:32 字节、采样输入:u8、扫描前 Q:u8、扫描前 M:u8、扫描后状态区 |
| 35 UCODE_FAULT | 空 | 见下文故障记录 |
| 36 UCODE_LIMITS | 空 | schema:u8、format:u8、minVersion:u8、maxVersion:u8、imageBytes:u32、stateBytes:u32 |
| 37 UCODE_CAPTURE | 空 | 冻结大快照，返回总字节数 u32 |
| 38 UCODE_EDIT | 镜像 SHA-256、动作 u8、区号 u8、索引 u8、可选值 | 当前强制地址列表，每项为区号和索引两个字节 |
| 40 DOWNLOAD_BEGIN | mode:u8、size:u32、crc32:u32 | 空 |
| 41 DOWNLOAD_WRITE | offset:u32 + 1–256 字节，严格顺序 | 空 |
| 42 DOWNLOAD_COMMIT | 空 | 校验、加载、提交成功；保持停止 |
| 43 DOWNLOAD_ABORT | 空 | 空 |

模式位包括 bit0（NCC）、bit1（XCODE）和 bit3（可选的 [UCODE](runtime-resource-v1.md)）。bit2 保留给 CAPABILITIES 的宽校验标志。DOWNLOAD_BEGIN 只接受单个已启用的模式值。UCODE 模式值为 `0x08`，镜像上限为设备上报值和 65536 B 中的较小者。设备提供只读状态，变量名和 LD 监视点由 PC 解析。Native format：1=宿主 ELF 模块，2=ARM UserLogic ABI v2。编辑器在开始下载前检查类型，避免将 Linux 模块当成 ARM 镜像擦写。NCC 不保证跨架构；目标执行后端进一步验证可加载性。

状态：0 Stopped、1 Running、2 Paused、3 Fault、4 Empty、5 Downloading。符号能力：bit0 单步、bit1 复位、bit3 条件暂停。条件运算依次为 `== != > >= < <=`，在扫描结束后评估；不是源代码语句断点。

错误码：0 成功、1 参数/值无效、2 不支持、3 无程序、4 忙、5 会话无效、6 拒绝访问、7 存储/I/O 失败、8 镜像/CRC 错误、9 执行故障、10 容量不足、11 事务顺序错误、12 超时保留码。拒绝请求有带命令/序号的响应，不再使用裸 ACK/NAK。

## UCODE 下载前能力协商

HELLO 与 CAPABILITIES 均保持原有 16 B 布局。仅 CAPABILITIES 的标志字节新增 bit4（`0x10`），表示支持命令 `0x36`。该位不属于 HELLO 模式位，也与 DEBUG_INFO 中的同值标志独立。

- 下载 UCODE 时，先核对 HELLO 和 CAPABILITIES 的 UCODE 模式位，以及 HELLO 的 DI、DO 数量。声明 bit4 的设备必须在 DOWNLOAD_BEGIN 之前响应 UCODE_LIMITS。查询无须已安装用户程序，读取设备能力不改变运行状态。
- 响应固定 12 B，小端序。schema 为 1，format 为 Resource 容器版本。minVersion 和 maxVersion 是连续支持的指令集闭区间。imageBytes 是可用的整份镜像字节数，含头部、初值和 CRC。stateBytes 是可供 VM 使用的状态区字节数，不含 VM 描述符、栈和调试快照。
- 编辑器取 HELLO 的通用上限、CAPABILITIES 的分区容量与 UCODE_LIMITS 的镜像上限三者的最小值。根据镜像头部检查格式、指令版本和状态区需求。查询失败、响应损坏或资源不兼容时不发送 DOWNLOAD_BEGIN。
- 未声明 bit4 的旧版 Runtime v2 沿用原下载流程，编辑器在下载日志中提示无法预检指令版本与状态容量。最终仍由设备加载器校验。NCC、XCODE 和旧串口协议不发送新查询。
- 当前 Linux 完整 VM 支持格式 1、指令 v1～v16、镜像 65536 B、状态区 8192 B。精简 VM 最高为 v6。这里报告可用预算，Linux 上的镜像通过文件存储，容量与设备物理 Flash 总量无关。

移植新平台时，在初始化 `TzPlatform` 时填写 `ucode.max_version`、`ucode.image_bytes` 和 `ucode.state_bytes`，并启用 `TZ_MODE_UCODE`。使用共享 VM 的平台可调用 `tz_resource_instruction_version()` 获取实际编译的最高版本。任一字段为零时，当前 Runtime 不声明 UCODE 支持。通用层将镜像预算限制在设备分区和格式上限之内，平台加载器仍需用实际状态缓冲区和 I/O 数量校验镜像。

## UCODE 在线调试

UCODE 的 DEBUG_INFO 返回版本 1、能力 `0x73`（单扫描、复位、UCODE 快照、故障指令查询和标量编辑）和 0 个设备符号。buildId 为运行时实际加载的完整 `.tzr` 的 SHA-256 原始字节，包含文件尾的 CRC。它标识镜像内容，不保证工程源码唯一。设备不接收 PC 侧变量名或地址表。

DEBUG_INFO 的能力位 `0x40` 表示支持 [0x38 在线编辑](ucode-online.md)。会话所有者发送 32 字节镜像摘要，再发送动作 1（单次写入）、2（强制）或 3（释放），区号和零起始槽号。区号 0～14 依次为 W、D、MS、F、B、UW、UD、SI、USI、UI、UDI、LI、ULI、LW、LF，15～17 为 M、I、Q 位。值采用对应槽位的小端编码，BOOL 为 0 或 1，TIME 为有符号 32 位毫秒。释放请求不附值。设备验证摘要、区号、槽范围、值宽度和浮点有限性。变量名称、源码常量和派生类型约束由 PC 端检查，设备没有工程符号表。最多同时强制 16 个地址。运行时仍要求独占会话，镜像摘要只校验版本匹配。

命令 `0x34` 在扫描边界返回一个完整帧。偏移 0、8 是扫描计数和逻辑纳秒数，16 是外部输出，17～48 是镜像摘要，49～51 是采样输入及执行前的 Q、M，52 起为 Resource v1 状态区。总长度等于 52 加镜像头中的状态区字节数，最多 272 字节。首次扫描前返回当前虚拟输入，不显示梯形图探针。暂停或停止后外部输出清零，状态区的 Q 保留上一次逻辑结果。运行故障返回错误码 9，禁止读取失败扫描的部分状态。

[v14 大状态区](ucode-capacity.md) 超过 220 字节时，发送空请求 `0x37` 冻结相同布局的完整快照，返回小端 u32 总长度，随后使用 `0x33` 分页读取。新抓取会替换旧快照。

能力位 `0x20` 表示支持命令 `0x35`。在 Fault 状态下发送空请求，成功时前 35 B 依次为 32 B 镜像 SHA-256、1 B 原因（1 为除零、2 为溢出、3 为 MUX 索引越界、4 为 SQRT 输入负数、5 为移位量负数、6 为扫描指令预算耗尽、7 为扫描超时、8 为 FOR 步长为零）和 2 B 小端指令偏移。原因 1、2、4、6、7、8 的总长度为 35 B。原因 3 的总长度为 40 B，偏移 35 为实际索引 K（小端 i32），偏移 39 为通道数（u8），有效索引从 0 到通道数减 1。原因 5 同样返回 40 B，偏移 35 为实际移位量 N（小端 i32），偏移 39 为输入位宽（1、8、16、32 或 64）。指令偏移从代码区起点计数。复位后记录清除。旧设备能力为 `0x13` 时编辑器只查询快照。

编辑器在握手及每次快照时核对摘要，按本地已校验镜像的布局解码。无匹配构建时不显示变量，允许重新下载。旧设备报告 `0x33` 时仅监视。条件暂停仍未接入 UCODE。下文的索引式快照适用于 NCC 和 XCODE。

## 快照与类型

快照格式：count:u16，随后重复 `index:u16、valueLength:u16、forced:u8、rawValue`。所有所选变量在同一扫描边界读取；读取后续分片时 PLC 可以继续扫描，缓冲保持不变直到下一次 SNAPSHOT。状态查询本身可能属于下一周期，所以曲线使用快照自带的计数与逻辑时间。

Linux 缓冲 64 KiB，LPC824 为 256 字节。一次最多请求 136 个索引；超过设备容量明确返回错误，不伪造完整快照。编辑器优先采样当前选中的变量，再填入容量允许的变量；未采样的项标明 “Not sampled — select to watch”，不拿旧值或零值点亮图形。设备曲线按 250 ms 轮询收集最近 256 点，不是逐扫描无损记录器。需要观察短事件时使用扫描边界条件暂停。

20 种标量的编码与 `device_debug.h` 对齐，包含 64 位整数、浮点、STRING、TIME/DATE/TOD/DT。TIME 类使用目标 IEC timespec 的 8/16 字节布局，描述符报告长度；STRING 为长度字节加字符区。端侧校验长度/范围，图形探针只读，正在强制的变量不能被 Write once 覆盖。

## 软件回归

`runtime/tests/verify_runtime.py` 执行真实编辑器 Build、核心测试、真实 Runtime TCP/PTY 测试及 Qt 客户端直连回归。覆盖：

- UCODE 从 ST 和 LD 编译，按五次输入重放并核对镜像身份、变量、定时器 Q、画布探针和逻辑时间。
- NCC/XCODE 同一 ST 程序的编译、下载、重启加载、扫描和 BOOL AT 输入/输出。
- 碎片、转义、头部损坏、半帧超时、重同步、事务重试不重复单步/写入。
- 双客户端独占、租约超时释放强制值、断线清除调试状态。
- 变量读写/强制/释放、复位、暂停逻辑时间、精确条件暂停、一致性快照。
- 容量/顺序/CRC/不可加载镜像拒绝、中断下载保留 Linux 旧程序。
- 原生崩溃/死循环、WAMR 陷阱/死循环的故障隔离及重新下载恢复。
- 仅 NCC 构建与 LPC824 A/B 交叉编译；编译结果不代替实机执行。

本轮实测结果：共享核心/裸机基础库 2/2 通过；编辑器保存、类型、图形、XCODE/SmartSim 四组 CTest 全部通过；协议测试 14 通过，1 项旧假服务端脚本测试按其运行方式跳过（真实 Runtime 测试已单独执行）。真实 TCP/PTY 双模式、两种原生故障和两种 WAMR 故障全部通过。LPC824 最终 A 构建约 9.1 KiB Flash、2732 字节静态 RAM；这只代表编译/链接预算通过。

## 硬件到位后验收

以下明确处于待验证状态，没有使用 PTY 结果代替硬件验收：

- [ ] 烧录新版 LPC824 A；用串口读取 HELLO/STATUS/DEBUG_INFO，核对能力、版本和镜像身份。
- [ ] 下载带 BOOL AT 的 NCC B；验证实体 DI→逻辑→DO，以及暂停、停止、故障时输出状态。
- [ ] 实测扫描周期、超期统计和长时间运行；核对芯片时钟、串口波特率、USB 转串口丢帧。
- [ ] 下载中拔线、断电、坏 CRC、无效镜像；确认无提交记录的 B 不启动且 A 仍可再次下载。
- [ ] 用户程序死循环触发 WWDT，检查实际复位时长、启动故障状态与恢复流程。
- [ ] 反复连接、强制、拔线，确认租约到期后强制释放及输出归零。
- [ ] 资源充裕的目标板实现平台 I/O/存储/WAMR 内存预算后，对 NCC/XCODE 分别重复上述测试。

剩余产品范围：其他 MCU/RTOS 具体移植、模拟量和总线 I/O、[UCODE 保持变量](ucode-retain.md)的真机断电保存与恢复、硬实时指标等仍按目标需求单独验收。Linux 参考实现可运行 UCODE、NCC 和 XCODE。
