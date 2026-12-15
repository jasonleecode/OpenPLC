# Debug 修复与协议说明

2026-11-05。范围：本轮 Debug 检查发现的问题与能力缺口。软件验证和实际设备验收分开记录。

## 修复清单

| 原问题 | 当前行为 | 回归入口 |
|---|---|---|
| Custom URI 延时后假连接 | Serial/TCP 实际打开、PING、能力/符号握手；无效 URI、握手失败、超时均不显示在线 | `TiZiProtocolTests deviceDebug`、`debugReliability` |
| PLC 菜单仅修改界面 | 菜单和工具栏调用真实会话；Hot Start 继续，Cold Start 复位后启动；状态来自响应 | MainWindow 控制入口、会话及运行时回归 |
| 嵌套强制路径被截断 | 按完整 IEC 实例路径查找；`main.WORKER1.RESET` 与 `main.RESET` 分开处理 | `debugReliability` |
| 强制仅在扫描前后覆盖 | 使用 matiec force 标志及定位/外部变量的 fvalue，扫描内部赋值不能覆盖强制值；Write once 不覆盖正在强制的值 | NCC/WASM 下 X/Y 同一扫描取值回归 |
| INT 越界回绕、显示精度丢失 | 两端校验范围、有限浮点数、字符串长度；LREAL 17 位；64 位整数和时间用十进制字符串传输 | 边界、ULINT/LINT 极值、LREAL、UTF-8/转义字符串回归 |
| Stop 杀进程并留下旧值 | Stop 保留已加载程序、变量和连接；Run/Step 可继续；Quit/断线清空值、图形监视及历史 | `debugReliability`、`smartSimBackends` |
| 保存修改后仍调试旧程序 | 调试 ST、模式、目标、driver、编译/链接标志及 ABI 生成 SHA-256 身份；修改/未保存后阻止执行、写入/强制并清空显示 | 保存后 Step 被拒，重新下载后执行新逻辑；设备身份不匹配回归 |
| 暂停期间 TON 偷跑 | 逻辑时钟只随扫描推进；暂停/停止时冻结，复位归零 | 等待 1.2 秒后单步，1 秒 TON 仍未到时 |
| 无确认、超时与失联处理 | SmartSim 请求序号、单条在途队列、2 秒超时；设备单条在途队列、响应类型校验、拒绝/超时反馈；轮询持续检查在线状态 | 静默会话、真实 TCP 客户端断线/超时回归 |
| 仅 5 类型、resource1 首实例 | 由 matiec VARIABLES.csv 生成符号：20 种标量、程序/FB 实例、内建 FB、SFC 状态、配置/资源全局变量 | `debugMultipleInstances`、ST/LD/FBD/SFC NCC/WASM 回归 |
| 缺少真实图形在线值 | LD/FBD 编译器生成只读探针；按 POU 实例映射值和导线状态；SFC 显示实际 step.X；Monitor 开关控制覆盖层 | 图形程序构建运行和探针值回归 |
| Trace/条件暂停未形成闭环 | Debugger 选变量显示曲线；SmartSim 按扫描采样，保留最近 256 点并记录丢弃数；条件在扫描结束后判断并暂停 | history、COUNT>=5 精确停止回归 |
| 设备缺少符号调试 | Runtime A 协议 + B 区 ABI v2 调试入口；变量读写、强制/释放、复位、单步、条件暂停、程序身份 | ARM A/B 编译；生产 WAMR 的同一调试分发器；真实 Qt TCP 客户端 |

## UCODE 只读调试

UCODE 需先执行 Build。SmartSim 和支持命令 `0x34` 的 Linux Runtime 共用 PC 端的变量和 LD 监视点映射。设备握手及扫描快照的镜像摘要必须匹配本地构建。试用步骤见[UCODE 编辑器说明](ucode-editor.md)，快照布局见[Runtime v2](runtime-v2.md#ucode-在线调试)。UCODE 的条件暂停、行断点、单指令、标量编辑、强制、释放和趋势采样见[在线调试](ucode-online.md)。下文的条件暂停和 20 种标量调试适用于 NCC 与 XCODE。

## 使用与行为

1. 保存项目，按 `Ctrl+D` 选择 SmartSim、[已保存的 PLC 连接](plc-connections.md)或自定义地址 `tcp://host:port` / `serial:///dev/ttyUSB0?baud=115200`。
2. 选择 SmartSim 并确认后，仿真面板打开，状态栏显示 Connected 和 `SIM://SmartSim`。点击 Download 编译程序，运行时握手成功后才能运行和调试。设备端使用 Build 产物下载，身份不匹配时不显示符号值，Download 仍可用。
   工具栏只显示连接或断开图标，鼠标悬停时提示 Connect to PLC 或 Disconnect from PLC。连接期间按钮禁用，连接成功后切换为断开图标。确认断开或关闭 SmartSim 窗口后恢复连接图标。**PLC → 在线** 与 `Ctrl+D` 使用相同操作，连接期间禁用，握手成功后显示勾选。
3. Run 继续；Stop 保留会话；Reset 复位并停住；Step 执行一个扫描周期。单步是扫描级，不是 ST 语句级。
4. Debugger 支持 Write once、Force、Release 和 Pause when。整型必须在类型范围内；TIME 支持十进制纳秒或 `T#100ms`，DATE/TOD/DT 的编辑值为十进制纳秒。
5. 打开 Monitor 后显示图形在线覆盖层。多实例 POU 用实例下拉框选择；无法确定实例时不猜测显示。覆盖层不修改图形 XML。
6. 选中表格变量启动曲线。SmartSim 记录扫描采样；设备曲线记录 250ms 轮询快照，不能作为逐扫描采集证据。设备条件判断仍在目标扫描边界执行。
7. 断线、进程退出、程序修改后旧值和曲线清空；重新连接/下载重新建立会话。未声明支持的操作禁用并反馈原因。

完整标量列表：BOOL、SINT/INT/DINT/LINT、USINT/UINT/UDINT/ULINT、BYTE/WORD/DWORD/LWORD、REAL/LREAL、TIME/DATE/TOD/DT、STRING。符号范围以 matiec 导出的标量为准；数组聚合和用户自定义类型编辑不属于本轮新增支持，项目原有类型边界见类型文档及 P2-05。

## 设备协议

当前默认使用 Runtime v2：整帧 CRC32、事务号、会话租约、错误码及一致性快照。完整定义见 [Runtime v2 协议](runtime-v2.md)。下表为符号操作载荷；`protocol=legacy` 仅供旧固件使用，不自动降级。

| 命令 | 载荷/响应 |
|---|---|
| 0x20 DEBUG_INFO | 空请求；响应 version=1、capabilities:u8、count:u16、buildId:32 bytes |
| 0x26 SYMBOL | index:u16；响应 type:u8、size:u16、UTF-8 完整路径 |
| 0x21 READ | index:u16；响应 forced:u8 + 原生小端类型值 |
| 0x22 WRITE / 0x23 FORCE | index:u16 + 原生小端类型值 |
| 0x24 RELEASE | index:u16 |
| 0x25 CONTROL | 0=复位并停止；1=单扫描 |
| 0x27 CONDITION | index:u16、比较符:u8、类型值；index=65535 清除；比较符依次为 ==、!=、>、>=、<、<= |

能力位 1=单步、2=复位、8=扫描边界条件。GET_STATUS 首字节 0=停止、1=运行、2=条件/单步暂停。时间值为目标 IEC timespec，支持 32/64 位 long；STRING 为长度字节和字符体。设备端也校验长度、BOOL/浮点/字符串值，并拒绝写只读图形探针。

NCC UserLogic_t v2 在 v1 表末追加 debug 函数指针。新 Runtime 要求 ABI v2；显式旧协议连接可以操作旧 Runtime 的运行/停止和物理 I/O，不冒充符号调试。升级设备调试必须同时部署新版 Runtime A 与重新构建的 B 程序。LPC824 仍为 NCC；没有恢复 MODE=XCODE 的硬编码报错。

身份校验用于确认当前调试源代码、配置与符号版本，不是安全认证，也不是对固件每个字节做自哈希。下载 CRC 仍负责传输校验。符号描述按需生成，名称保留在 Flash，不为 LPC824 的每个变量分配一份 RAM 描述表。

## 本地验证

- `cmake --build editor/build --parallel 8`
- `ctest --test-dir editor/build --output-on-failure`：保留本地测试，无 GitHub Actions。
- `TiZiPersistenceTests debugReliability debugMultipleInstances`：NCC 和真实 WAMR 后端。
- `TiZiProtocolTests deviceDebug`：本机 TCP 监听需要运行环境允许 socket。
- `python3 editor/tests/verify_xcode_pipeline.py`：编辑器实际 Build、四种语言、实际引擎及故障恢复；含 LPC824 B 区 ABI v2 构建。
- `bash editor/tests/verify_sim_pipeline.sh`：原生扫描/强制回归。
- `make -C runtime`：LPC824 Runtime A 编译与链接容量检查。

本轮结果：四项非协议 CTest 全部通过（持久化、类型、图形语义、XCODE）；独立协议套件 12 通过、0 失败，新设备 TCP 调试用例通过。最后窗口套件复验 30 通过、0 失败；该命令跳过的 SmartSim 专项已由 XCODE 脚本单独验证。旧 `verify_tcp_runtime_server.sh` 的外部服务器测试未在本轮启动，不与新增的本机 TCP 调试用例混淆。原生仿真脚本与 ARM A/B 构建通过。

LPC824 链接结果：Runtime A text=5936、data=4、bss=300 bytes；单计数器 B 测试程序 text=4940、data=4、bss=156 bytes。两者均在各自分区内；这不代表任意大型程序都能装入 LPC824。

未执行实际 PLC 烧录及电气 I/O 验收。这里的硬件证据仅为 ARM 交叉编译/链接；软件测试和 TCP 测试不能替代真机验收。物理 I/O、断电保持及更多目标移植继续由既有 P2-02/P2-07 跟踪，不把这些项目级任务标成完成。
