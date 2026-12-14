# TiZi 画图与图转代码复盘 · 2026-12-14

检查版本为 `0581e76` 加工作区现有的两个样例改动。结论是优先修复断线、坏图保存和同一根线读出不同值的问题。当前这三类问题都能绕过部分已有检查。前半部分记录修复前的复现结果和建议。最新行为和旧图迁移方法见[第三批修复记录](#第三批修复记录)。

## 从画布到执行

`PlcOpenViewer` 维护图元、端口和连线。`PlcOpenSerialization` 克隆原始 XML，清空可编辑端口上的连接，再按场景写回。[ProjectManager](../editor/src/app/ProjectManager.cpp#L124) 保存前同步所有打开的图。[Build](../editor/src/app/MainWindow.cpp#L2492) 先保存，再从磁盘读取并调用 `StGenerator::fromXml(xml,true)`。[SmartSim](../editor/src/sim/smartsim.cpp#L556) 同样开启调试。生成的 ST 交给 matiec 转 C，后续才区分 NCC 和 XCODE。

这解释了两处测试盲点。直接读文件的生成器测试看不到保存时已经消失的错误。[命令行测试入口](../editor/tests/stgen_cli.cpp#L15) 默认也不生成调试变量。

## P0 · 先阻止程序无提示地改变

### 1. 删除中间连线会使下游触点获得隐式电源

在 Qt 场景中选中 A 到 B 的线，发出 Delete，随后执行一次撤销。每一步都同步场景并保存，再用开启调试的生成器、matiec 和宿主 C 程序读取第一周期的 Y。设 A 为假、B 为真。

| 操作 | 图上的通路 | 等价逻辑 | Y |
|---|---|---|---|
| 原图 | 左母线 → A → B → Y | A AND B | 0 |
| 删除 | 左母线 → A，另有 B → Y | B | 1 |
| 撤销 | 左母线 → A → B → Y | A AND B | 0 |

撤销后文件与原文件逐字节一致。[触点取值](../editor/src/core/compiler/StGenerator.cpp#L593) 缺省输入为 TRUE，普通线圈和输出变量缺省输入为 FALSE。另测初值 TRUE 的悬空 BOOL 输出框，首周期变成 FALSE。

建议允许保存草稿，构建时对显式母线图检查通路，对未接输入的写入节点报出 POU、localId 和端口。若需兼容没有母线的旧工程，应明确标出合法起点，避免把任意断线解释为新起点。

### 2. 打开画布再保存，原始错误会消失

实测使用项目加载、Qt 场景加载、场景同步、另存副本和 ST 生成。两类案例均未编辑图元。

| 输入 | 直接生成 | 打开画布后保存，再生成 |
|---|---|---|
| 原生和 PLCopen，输出 Y 引用不存在的 localId 999 | 报来源不存在 | 连接被删，生成 `Y := FALSE;` |
| 原生外层 XML 完整，内嵌 FBD 缺闭合标签 | 报 Invalid graphical XML | 保存为 `<FBD/>`，程序体为空 |

[加载失败](../editor/src/editor/scene/PlcOpenViewer.cpp#L202) 仅显示提示，场景仍能序列化。[写回](../editor/src/editor/scene/PlcOpenSerialization.cpp#L55) 会为缺失的根节点创建空图，并在[重建连接](../editor/src/editor/scene/PlcOpenSerialization.cpp#L150)时跳过不存在的源。构建会自动保存，可能覆盖原始证据。

建议解析失败时保留原文并禁止覆盖受损图。合法 XML 中的失效引用应保留并标红，显式修复或删除后才消除诊断。区分用户主动删除与导入时已损坏的连接。回归应覆盖坏图打开后直接构建、只改另一 POU 再保存、另存副本。

### 3. 同一触点扇出，两条支路会读到不同的值

A 初值 TRUE，左母线接常开触点 A，输出分到复位线圈 A 和普通线圈 Y。没有显式执行顺序。仅交换两个线圈的 localId，宿主 C 实测如下。

| 较小编号 | Y 前三个周期 |
|---|---|
| 复位 A | 0、0、0 |
| 写 Y | 1、0、0 |

[排序](../editor/src/core/compiler/StGenerator.cpp#L380) 在就绪节点中按编号选取。[首触点](../editor/src/core/compiler/StGenerator.cpp#L614) 输出的是表达式 A。先复位的支路改写 A，后面的 Y 重新读了 A。即使调试值显示触点导通，Y 也能读到假。

建议在源节点执行时保存共享输出，所有使用者及调试采样读取同一个值。保持其他独立触点按自身执行顺序读取变量。增测交换编号、交换文档顺序、连接器中转及多周期写回。

### 4. 功能块画出来的类型和实际运行的类型可能不同

- Qt 场景加载 CTU_0 后调用库拖放使用的 [addFunctionBlock](../editor/src/editor/scene/LadderScene.cpp#L83) 再加 CTU，保存后出现两次 `CTU_0();`。新建图元也没有同步声明实例。
- 图上为 R_TRIG，绑定变量表中声明为 F_TRIG 的 TriggerX。CLK 为 TRUE，编译成功，实际首周期 Q 为 0。[接口校验](../editor/src/core/compiler/StGenerator.cpp#L444) 只检查了是否有实例名和图上端口，没有比对声明类型。
- 两个 R_TRIG 共用同一实例，Y 接到第一个块。在两次调用后才写 Y，实测第一个块的调试 Q 为 1，Y 为 0。[输出映射](../editor/src/core/compiler/StGenerator.cpp#L690) 保留的是可变的实例字段。

建议用 POU 符号表分配实例名，声明和建块一起撤销。编译前验证实例存在、类型相符。显式共用实例应提示状态共享，调用后保存各自需要的输出。

### 5. 边沿和取反属性会静默丢失或作用到错误的表达式

| 最小图 | 实测 |
|---|---|
| SFC 转换接下降沿触点，A 持续为 TRUE | 转换变成 `:= A;`，第一周期已经执行下一步动作 |
| LD 线圈带 `edge="rising"`，输入持续为 TRUE | Y 连续三个周期均为 1 |
| NOT 的 IN 端带 `negated="true"`，A 为 TRUE | 只执行一次 NOT，Y 为 0 |
| 输入框表达式 `A AND FALSE` 整体取反，A 为 TRUE | ST 为 `NOT A AND FALSE`，Y 为 0，整体取反应为 1 |

[块端口及线圈解析](../editor/src/core/compiler/StGenerator.cpp#L253) 未读取上述属性。[SFC 简单条件](../editor/src/core/compiler/StGenerator.cpp#L791)和[带状态条件](../editor/src/core/compiler/StGenerator.cpp#L917)各自处理触点，均未使用 edge。[变量取反](../editor/src/core/compiler/StGenerator.cpp#L512)没有包住表达式。建议统一信号求值，未支持的修饰符明确拒绝并在画布显示原因。

## P1 · 图形编辑和调试

- **信号与在线显示相反。** A 为 TRUE 的取反输入框直连 Y，实测三个周期均为 Y=0、调试源值=1。[调试采样](../editor/src/core/compiler/StGenerator.cpp#L722) 读取原始变量，[画线着色](../editor/src/editor/scene/PlcOpenViewer.cpp#L1194) 使用源调试值。变量本身与端口输出要分别表示。
- **调试改变编译结果。** INT 值 55 经 connector/continuation 到 INT 输出，普通模式执行得到 55。开启调试后[连接器被写死为 BOOL](../editor/src/core/compiler/StGenerator.cpp#L720)，matiec 拒绝两条赋值。画布也缺少这两种节点的绘制分支。建议复用信号类型推导，增加连接器图元和跨端定位。
- **从空白 FBD 开始仍缺常用入口。** [工具栏](../editor/src/app/MainWindow.cpp#L862)与[空白右键菜单](../editor/src/editor/scene/LadderScene.cpp#L473)缺输入、输出、双向变量框及常量创建项。已有 VarBoxItem 支持导入和编辑。建议提供拖入变量、选择方向和输入常量的完整流程，用真实交互从空白画出 ADD 并运行。
- **接线检查太晚。** [非 SFC 接线](../editor/src/editor/scene/PlcOpenViewer.cpp#L772) 主要检查方向和是否同一图元，另有完全重复连线检查。多个来源会被生成器用 OR 合并。建议区分合法 BOOL 并联和不允许多源的数值端口。未知块端口[回退到第一个端口](../editor/src/editor/scene/PlcOpenViewer.cpp#L667)也应改为显示失效连接，避免误导。

最后两项来自源码检查。上述在线显示结论由实测调试变量和绘制逻辑推得，未连接设备查看屏幕。

## 验证范围和回归建议

Linux、Qt 6.5.3。编辑器构建成功，保存与交互、类型、图形语义 64/64、XCODE 测试通过。协议测试在沙箱内监听回环地址失败，沙箱外单独复跑 12 通过、3 跳过。工作区的 plcc.tizi 与 traffic.tizi 分别和 HEAD 版本比较，开启调试时生成的 ST 逐字节一致。

本次新增探针在临时目录执行，未加入 CTest。建议优先固定三条回归规则。

1. 同一坏图直接生成和经场景保存后生成，均须保留诊断。解析失败不能覆盖源图。
2. 固定一根线的源值，交换消费者编号不应改变这根线传递的值。用连续扫描验证。
3. 同一项目分别关闭和开启调试，经 matiec 编译并比较各周期业务输出。断言调试端口等于对应连线信号。

未做真机下载、全平台手工交互和大型画布性能验收。测试结果只覆盖上述工程和场景。

## 第一批修复记录

以上为修复前的复盘，保留作对照。下列改动对应本次工作区。

| 范围 | 修复后的行为 | 回归入口 |
|---|---|---|
| 损坏图 | 内嵌 XML 解析失败时只读保留原文，项目保存检查会拒绝覆盖。来源 ID 不存在时保留连接与扩展数据，红色虚线可重连、删除、撤销。新增图元避开失效引用的 ID | `damagedGraphRoundTrip` |
| 断线 | 含左母线的 LD 禁止触点缺输入。线圈、输出框和双向框缺输入时可保存草稿，构建会定位到 POU 和图元。无母线的旧图继续保留隐式梯级起点 | `disconnectedRung`、`coil_open` |
| 共享信号 | 先保存首触点的分支电流；有确定类型的共享变量和连接器在源节点保存值。重复调用同一 FB 实例时各次输出分别保存 | `coil_branch_3/4`、`reused_instance` |
| 实例 | 新增块时检查图上名称与变量表，自动建立局部实例声明。撤销建块时保留用户手工修改过的声明。未声明或类型不符的实例拒绝生成 | `blockDeclarations`、`missing_instance`、`wrong_instance` |
| 图形修饰和调试 | 支持 LD/FBD 块输入和输出取反，变量表达式整体取反。调试采用取反后的信号和连接器实际类型。暂不支持的 SFC 边沿触点、边沿线圈等明确拒绝编译 | `negated_pin_IN/OUT`、`negated_wire`、`integer_alias`、`sfcValidation` |
| 画图 | LD/FBD 工具栏“变量框”及画布空白右键可添加输入变量或常量、输出变量、双向变量。可识别的数值端口拒绝多源并联，保留布尔并联 | `savedProgramExecutes`、`numeric_parallel`、`bool_parallel` |

### 验证方法

在已配置 Qt 和测试目标的 Linux 工程根目录执行以下命令。协议和完整流水线需要允许本机 TCP 回环。

```bash
cmake --build editor/build --parallel 6
ctest --test-dir editor/build --output-on-failure
bash editor/tests/verify_build_pipeline.sh
editor/build/TiZiStgen --debug editor/tests/fixtures/native_ld_multi_output_negation.tizi
```

图形语义用例由 [audit_graph_compiler.py](../editor/tests/audit_graph_compiler.py) 构造，新增用例分别使用两种文件格式并开关调试。Qt 场景和窗口回归见 [editor_persistence_test.cpp](../editor/tests/editor_persistence_test.cpp)。Linux 编译冒烟测试适配当前模块接口，使用空 I/O 与调试回调执行一次扫描。实际输出另由多周期 C 断言和仿真测试验证。

后续仍需覆盖无母线图中隐式起点与断线的区分、复杂表达式类型推导、连接器图元的创建与跨端定位、显式共用实例提示，以及 SFC 边沿条件的执行语义。普通删除图元时保留声明，避免误删其他调用仍在使用的实例。

### 第一批验证结果

编辑器构建、Qt 场景与保存、类型、XCODE、完整编译流水线均通过。图形语义 128/128 通过，其中 72 个程序编译为宿主 C 并执行断言，56 个错误图按预期拒绝。协议套件在允许回环的环境下单独执行，12 通过、3 跳过。未进行真机验收。

## 第二批修复记录

本批补上第一批暂时拒绝的普通边沿线圈和 SFC 直接图形条件，并继续处理无母线断线和画布编辑问题。

| 范围 | 修复后的行为 | 回归入口 |
|---|---|---|
| 无左母线的 LD | 打开旧图时保留原有隐式起点。新触点、断开的下游触点和删除最后一条左母线后失去输入的触点需要接线。画布用红圈标出缺失输入，允许保存草稿，重开后构建仍会报错。接回或撤销后恢复 | `disconnectedRung` |
| 连接器与延续点 | LD/FBD 工具栏“变量与连接器”和空白右键均可创建。双击连接器改名会同步更新对应延续点，可整体撤销；双击延续点可换源，右键可定位另一端。源名称忽略大小写检查重复 | `connectorEditing` |
| 功能块 | 引脚按实际连接点绘制，端子与块体之间补画引线。共用实例的块显示琥珀色标题和提示，改名后更新 | `blockDeclarations`、`namedFbdPortsAndUnexposedXml` |
| 边沿线圈 | LD/FBD 的 P、N 线圈在上升沿、下降沿分别输出一个扫描周期的脉冲，初始历史值为 FALSE。后续串联支路仍接收原始通路信号 | `coil_rising`、`coil_falling`、`coil_invalid_edge` |
| SFC 图形条件 | 转换属性可选“图形条件”，可将常开、常闭、上升沿或下降沿触点接到转换左侧。直接图形条件使用当前扫描的输入与上次采样判断边沿 | `sfcEditing`、`sfcExecution`、`sfcValidation`、`sfc_reentry_rising/falling` |

### 回跳时的采样

测试中曾复现步骤回跳时漏采一次输入，导致下一周期误判边沿。把采样动作挂在各个用户步骤上时，同一扫描中后失活的步骤会清除动作。现在仅对需要边沿历史的 SFC 追加独立初始步和连续动作，每次扫描在转换判断后更新历史值。该步骤放在用户步骤之后，保持原有用户步骤的调试编号。回归包含信号恰好在回跳周期改变的场景。

### 兼容性与限制

- 旧文件中无左母线、无连接也无标记的触点无法追溯断线历史，按合法起点处理。新断线通过 PLCopen 的 `addData` 扩展 `urn:tizi:ld:requires-input` 记录。第三方工具若删除扩展数据，再导入时会失去这项保护。
- 边沿线圈叠加置位、复位或取反，以及边沿触点参与需要延迟计算的 SFC 功能块条件，仍会明确拒绝编译。复杂表达式的类型推导仍有限。

### 第二批验证结果

Linux、Qt 6.5.3 下重新构建通过。图形语义 **152/152** 通过，其中 96 项经 matiec 和宿主 C 编译并执行断言，56 项错误图按预期拒绝。新增 24 项边沿执行用例覆盖原生与 PLCopen 两种格式、调试开关和多周期输入变化。

Qt 画布与持久化测试 37 通过、3 跳过，类型测试 20 通过，XCODE 和完整编译流水线均通过。协议套件在允许 TCP 回环的环境下 12 通过、3 跳过。跳过项涉及单独运行的 XCODE、仿真和 TCP 集成入口，以及需要额外配置的生产运行时镜像。未进行真机下载或在线监控验收。

## 第三批修复记录

前两批记录保留当时的行为。当前版本对旧 LD 起点、复合表达式和边沿组合按以下规则处理。

### 旧梯形图如何迁移

没有左母线的旧文件中，原本就没有输入线的触点和后来被断开的触点可能具有完全相同的 XML。编辑器无法从图元位置或编号判断作者意图。为防止断线变成常通输入，**所有 LD 触点都需要可见的输入来源**。没有输入时画布显示红圈，允许保存草稿，构建会给出 POU 和图元编号。

- 触点是梯级起点时，可接左母线，也可右键选择“设为梯级起点（接入 TRUE）”。编辑器会添加一个普通 TRUE 输入框和一条线。一次撤销即可移除两者。
- 触点在梯级中间时，恢复上游连线。已接线的触点不提供设为起点的菜单项。
- 原生和 PLCopen 文件使用相同规则，不再依赖专用 `addData` 断线标记。旧草稿即使经第三方软件去除扩展数据，也不会因此获得隐式电源。无需迁移已有完整接线的工程。

### 表达式与分支

输入框会按运算符优先级解析括号、一元运算、算术、比较和逻辑运算。数组下标、功能块字段、类型化常量、类型转换、用户函数返回值和常用泛型函数参与类型推导。比较结果按 BOOL 处理，选择函数按数据参数推导，选择条件不参与结果类型合并。

例如 A 初值为 3，表达式 `(A + INT#1) * 2` 同时写 A 和 Y，本周期两个输出都为 8。生成器会先将共享表达式的结果保存到独立的 INT 临时变量。无法确定共享信号类型时会报告图元和表达式，不再在不同支路重新计算。遇到不兼容类型时应使用显式转换。最终 ST 合法性由 matiec 检查。

### 线圈与 SFC 扫描顺序

双击线圈可分别修改变量、边沿、取反和写入方式，所有修改作为一次操作撤销。画布按处理顺序组合显示 P 或 N、斜线、S 或 R。支持 XML 中 `true` 和 `1` 两种取反表示。

1. 线圈先读取原始通路，按上升沿或下降沿生成单周期脉冲，历史初值为 FALSE。
2. 若勾选取反，对检测结果取反，再执行普通写入、置位或复位。例如 P 与 S 组合只在上升沿置位，持续导通不会重复置位。下游导线仍传递原始通路。
3. SFC 直接图形条件在当前扫描判断。含状态功能块的条件沿用项目原有的步骤动作时序，采样动作先保存本次脉冲再更新历史，步骤动作使用该脉冲调用功能块，下一扫描的转换读取结果。两种条件的生效周期有区别。

### 回归入口

| 场景 | 主要用例 |
|---|---|
| 无母线断线、显式起点、撤销与重开 | `disconnectedRung`、`coil_unknown_start`、`savedProgramExecutes`、`savedCoilChainExecutes` |
| 复合表达式和调试类型 | `expressionTypes`、`expr_arithmetic`、`expr_selection`、`expr_conversion`、`expr_comparison`、`expr_generic`、`expr_unknown` |
| 组合线圈编辑和多周期写入 | `coilProperties`、`coil_rising_*`、`coil_falling_*`、`coil_inverted_set_*` |
| SFC 状态功能块接收边沿 | `sfc_fb_rising`、`sfc_fb_falling`，覆盖重复进入源步骤 |

生产运行时集成可在仓库根目录执行 `python3 runtime/tests/verify_runtime.py`，需要本机 TCP 回环和伪串口。编辑器编译、图形语义及完整流水线的命令见第一批记录。

### 第三批验证结果

- Linux、Qt 6.5.3 构建通过。图形语义 **220/220** 通过，其中 156 项经 matiec 转 C 后在宿主机编译并运行，64 项错误图按预期拒绝。
- 编辑器场景与保存测试 39 通过，类型测试 20 通过。另将 10 个现有样例分别以普通和调试模式生成 ST，经 matiec 转 C 共 20 次通过。
- 协议常规套件 12 通过。Qt 场景和协议套件各有 3 个单独运行的测试入口，已经分别通过 XCODE、SmartSim、TCP 流水线以及生产运行时集成进行验证。
- 完整编译流水线通过。Linux 生产运行时的 NCC 和 XCODE 两种镜像均通过 TCP 回环和伪串口集成测试，覆盖下载后持久化、调试、I/O 与异常恢复。未连接物理控制器验收。
