# 在 TiZi 中构建和运行 UCODE

> [第六批部署与诊断](ucode-batch-6.md)介绍在线修改、备份恢复和 SmartSim 的 I/O 绑定。本文保留原有阶段说明。v18 的功能范围、使用方法和兼容限制见[第 1 至 5 批验收清单](ucode-batches-1-5.md)。

Linux 驱动支持把[多 POU 混合语言工程](ucode-projects.md)编译为 Resource v1 镜像。SmartSim 和启用了 UCODE 的 Linux Runtime 都使用 [同一份 C 虚拟机](../runtime/core/resource.c)。新建工程可以直接选择驱动和模式。随附的 Linux 驱动默认选择 UCODE，macOS 提供 NCC 和 XCODE，LPC824 只提供 NCC。打开旧工程会保留已保存的模式，未声明模式时沿用 NCC。

## 从自保持样例开始

1. 打开 [LD 工程](../editor/tests/fixtures/ucode_latch_ld.tizi) 或 [ST 工程](../editor/tests/fixtures/ucode_latch_st.tizi)。建议先复制一份，Build 会保存工程。自建工程可在 New Project 或 Project Settings 中选择 Linux 驱动和 UCODE 模式。
2. 执行 Build。控制台显示镜像和状态区的使用量、上限及任务周期。成功后可从控制台复制镜像的完整路径。
3. 通过 Connect to PLC 选择 SmartSim，点击 Download。成功后程序处于停止状态。使用 Step 单扫描，或用 Run 连续运行。打开 Monitor / Edit 可在梯形图中观察布尔信号。
4. 点击 SmartSim 的 I0 和 I1 指示灯切换输入。复位后按下表逐次单步。复位保留面板输入，重新下载会清空虚拟输入。

| 扫描 | I0 启动 | I1 停止 | Hold | Q0 电机 | Q1 延时输出 |
|---:|---:|---:|---:|---:|---:|
| 1 | 1 | 0 | 1 | 1 | 0 |
| 2 | 0 | 0 | 1 | 1 | 0 |
| 3 | 0 | 0 | 1 | 1 | 1 |
| 4 | 1 | 1 | 0 | 0 | 0 |
| 5 | 0 | 0 | 0 | 0 | 0 |

从连续运行切到暂停或停止时，外部输出清零，内部状态保留。单扫描会更新输出。输入灯可在暂停时切换，画布保留上一次扫描的结果。自保持触点读的是本次线圈赋值前的 Hold，线圈显示本次写入的值。TON 从第 1 次扫描开始计时，经过 20 ms 后在第 3 次扫描接通。连续运行使用 Qt 定时器，每次触发推进一个逻辑周期，不能据此评估硬件最坏执行时间。

本轮两个样例的 ST 镜像为 57 B，LD 镜像为 65 B，状态区均为 14 B。LD 中的中间变量用于保存梯级信号，图形监视数据保存在 PC。

也可以试用[双稳态与边沿触发样例](ucode-blocks.md#双稳态与边沿触发)。同时置位 I0 和 I1 时，SR 保持接通，RS 断开。两种触发器检测 I0 的边沿。

[选择与数学函数样例](ucode-functions.md)演示了相同计算在 ST 嵌套表达式和 LD 连线中的写法。切换 I0，变量 Result 在 10 和 7 之间变化。

SmartSim 下载 UCODE 后，独立线程负责扫描、调试命令、保持记录和趋势采样。界面读取最新快照，绘制延迟时不会积压过期界面数据。单步、暂停和变量编辑会等待当前扫描边界。Qt 定时器的调度精度仍取决于操作系统，不能据此推断实体设备的实时性能。

SmartSim 连续运行 UCODE 时，变量表和指示灯最多每 50 ms 自动刷新一次。趋势图对所选变量每个完整扫描采样一次，保留最近 256 个样本。短脉冲可能只在趋势图上可见。暂停、断点、单步和手动修改会立即刷新。停在扫描中途时，趋势图等待该扫描完成再增加样本。

## 选择模式、清理与重建

新建工程和 Project Settings 都把可用的 UCODE 放在首位。驱动必须明确声明 UCODE 并提供有效的 I/O 数量和镜像、状态区预算。有多种模式时，只有驱动明确覆盖当前 VM 的指令版本、64 KiB 镜像和 8 KiB 状态区，才优先默认选中 UCODE。精简驱动仍可手动选择支持的 UCODE 子集。旧工程的驱动或模式缺失时，设置页标记为不可用，打开设置不会改写工程。

- **Build**（Ctrl+B）先保存工程，在临时目录中编译，验证通过后发布产物。构建失败会取消旧镜像的自动下载，仍可双击本次诊断定位源码。
- **Clean Build**（工具栏）按清单删除当前工程当前模式的生成文件，清空编辑器中的下载路径和诊断映射。无需保存编辑，也不会清除 PLC 或 SmartSim 已加载的程序。
- **Rebuild Active Resource**（PLC 菜单）先清理，再从当前源码构建。清理失败时会停止并提示，保留尚未保存的编辑。

开发构建的输出目录为 `editor/build/output/<工程文件名主干>-<路径哈希>/<模式>/`。同名工程和不同模式分别存放。UCODE 目录包含 `project.st`、`plc_program.tzr`、`plc_program.map.json` 和文件清单 `.tizi-outputs.json`。移动工程后路径哈希会变化。旧版 `output/<工程名>/` 目录不自动迁移或删除，升级后请重新构建，使用新路径。

## 构建和下载前的容量检查

[构建报告](ucode-memory.md)显示指令、内嵌常量、初值、变量、功能块实例、图形中间变量和表达式临时槽的实际占用。可通过驱动的 `partition_bytes` 和 `reserved_bytes` 指定程序分区大小及预留空间。映射文件中的 `memory` 字段保留每个状态段的偏移和各槽用途。

Linux 驱动在 `compiler.ucode` 中声明 I/O 数量、可用镜像与状态区字节数，以及 `max_instruction_version`。完整 VM 填 16，按 v6 精简 VM 构建的目标填 6。旧驱动未填写该字段时，编辑器按本地编译器和加载器的支持范围检查。构建控制台显示镜像实际需要的版本，PC 端的映射文件记录 `instruction_version`。手动选择 .tzr 也会按目标驱动检查。

连接设备后，编辑器按[下载前能力协商](runtime-v2.md#ucode-下载前能力协商)确认 PLC 是否支持当前镜像。以 [ST 数学样例](../editor/tests/fixtures/ucode_math_st.tizi)为例，完整 Linux Runtime 的下载日志显示 `UCODE v7（PLC v1～v17），镜像 64/65536 B，状态区 18/8192 B`。连接精简版时，版本检查在发送下载开始命令之前失败。驱动配置高于设备能力时，以镜像的实际需求和设备返回值判定。例如，完整驱动构建的 v6 程序仍可下载到精简设备。

旧版 Runtime v2 未声明查询能力时，编辑器会在日志中说明无法预检指令版本和状态区，继续执行原有镜像大小与 I/O 检查。设备在提交时仍可能拒绝不兼容的镜像。建议升级 Runtime 后再使用新指令。会话断开时设备仍按原来的策略处理运行状态。

含[固件功能块](ucode-firmware.md)的工程还会核对接口编号、版本、参数类型和状态大小。可以用[滤波样例](../editor/tests/fixtures/ucode_filter.tizi)检查驱动和运行时是否都提供同一接口。

## 将同一份镜像交给 Linux Runtime

在仓库根目录构建并启动支持 UCODE 的运行时。Linux 端需要 OpenSSL 的 libcrypto 开发包（Debian/Ubuntu 使用 `libssl-dev`）计算镜像摘要。以下命令只为本次演示关闭 XCODE。

```sh
cmake -S runtime -B /tmp/tizi-ucode -DTIZI_ENABLE_UCODE=ON -DTIZI_ENABLE_XCODE=OFF
cmake --build /tmp/tizi-ucode -j4
/tmp/tizi-ucode/tizi-runtime --port 6699 --store /tmp/tizi-ucode/store --inputs 1,0,0,3,0
```

在编辑器中断开 SmartSim，连接 `tcp://127.0.0.1:6699`，使用 Runtime v2 下载构建出的 `plc_program.tzr`。无需重新构建。示例运行时按上表重放输入。连续单步五次，输出掩码依次为 1、1、3、0、0，复位后从头重放。未启用模式位 `0x08`、使用旧协议或 I/O 数量不足时，编辑器在开始传输前拒绝该文件。

### 在线监视和诊断定位

连接后，编辑器核对 Linux Runtime 正在执行的镜像与本地构建的 SHA-256。匹配时，Debugger 显示变量以及功能块的 Q、Q1、QU、QD、ET、CV、PT 和 PV，Monitor / Edit 可打开 LD 和 FBD 画布监视。[在线调试](ucode-online.md)说明标量写入、强制和释放。每次轮询使用一份[完整扫描快照](runtime-v2.md#ucode-在线调试)，连续运行时可能跳过中间周期，逐次对照请使用 Step。镜像不匹配时仍可下载，旧值不会显示。不同源码有可能生成完全相同的字节码，变量名以当前 PC 工程为准。

运行中发生除零或溢出时，双击 PLC 日志中的 `UCODE PC=` 行定位出错的语句。可复位后重试。参见[功能块和故障定位](ucode-blocks.md)。

### 双语编译诊断

在控制台双击错误行即可查看源位置。切换 TiZi 的中文或英文界面时，已显示的 UCODE 编译诊断也会更新，变量名、端口名、地址和数值保持不变。编辑器通过 Qt 翻译常见的 ST 生成错误、matiec 语法和类型错误、UCODE 编译错误。未识别的外部消息保留原文，命令行工具继续输出英文。

| 控制台中的位置 | 双击后的行为 |
|---|---|
| `project.st:行:列` 或 `project.st:行-列..行-列` | 选中原始 ST 的单词或同一行内的错误范围。只有行号或范围跨行时选中起始行。 |
| `LD #编号` | 滚动到对应的触点、线圈或功能块并选中。生成的临时变量可追溯到唯一赋值图元时也能跳转。 |
| `VAR 名称` 或生成 ST 的变量声明行 | 跳到变量表，按诊断位置选中类型、初值、AT 地址或 RETAIN 限定符。 |

镜像、状态区和指令版本超限时，位置指向首次超出目标限制的声明或语句，用量显示编译结束时的总需求。例如，目标只支持 v10，程序首次使用 `MOD` 时，双击版本错误即可定位对应的 ST 赋值或 LD 图元。镜像预算包含结尾的 END 指令。超过 65536 字节格式上限时，编译器会提前停止并报告最低需求。

若目标预算连固定开销都容纳不了，或无法唯一确定来源，编辑器不会猜测跳转位置。修改工程后需重新构建以更新定位。

## 构建过程与边界

- [StGenerator](../editor/src/core/compiler/StGenerator.cpp) 从已保存工程生成 `project.st`，保留 LD 节点标记。matiec 的 `iec2iec` 执行检查。[Python 3 编译器](../tools/tizi_ucode.py) 解析限定语法、分配槽位并生成带类型的表达式和语句，再由[汇编器](../tools/tizi_resource.py)编码。需要 PATH 中的 Python 3.8 或更新版本，无第三方 Python 依赖。
- `plc_program.tzr` 是唯一需要下载的文件。`plc_program.map.json` 留在 PC，记录镜像 SHA-256、变量、周期、状态区、语句的指令字节范围和 LD 布尔监视点。指令范围相对代码起点，包含起点、不含终点。行列号指向生成的 `project.st`，部分错误还会给出 LD 的 localId。
- 编辑器比较当前工程指纹及镜像哈希。构建失败、工程改变或镜像被覆盖后，不再自动使用旧构建。重新打开工程后请重新 Build。修改已下载的工程会停止 SmartSim 的旧程序监视。
- 支持[多 PROGRAM、周期任务与实例隔离](ucode-projects.md)。TiZi 原生工程可为每个 PROGRAM 设置周期和优先级，默认周期为 10 ms。支持局部 BOOL、SINT、USINT、INT、UINT、DINT、UDINT、REAL、TIME，BOOL 的 `%IX0.n`、`%QX0.n`、`%MXn.k` 映射，布尔运算、整数和浮点四则运算、比较、IF/ELSE、TON/TOF/TP、CTU/CTD/CTUD、SR/RS 和 R_TRIG/F_TRIG。定时器的 PT 需为单一单位的整数字面量，例如 `T#20ms`。计数器的 PV 必须是 0～32767 的整数常量。SR、RS 和触发器允许在同一扫描内多次调用。含 ET、CV、CTUD 或重复调用同一触发器的镜像要求运行时支持指令版本 3，请同步更新 Linux Runtime。
- 支持 SEL、MIN、MAX、LIMIT 和整数 ABS。使用新增操作码的程序要求运行时支持指令版本 4，具体类型、参数和故障行为见[函数说明](ucode-functions.md#参数和边界)。
- [MUX 与定时器、计数器重复调用](ucode-mux.md)要求指令版本 5。动态索引越界时可以从 PLC 日志查看实际 K、有效范围和对应语句。
- [REAL、整数转换与 TRUNC](ucode-real.md)要求指令版本 6。打开 [ST](../editor/tests/fixtures/ucode_real_st.tizi) 或 [LD](../editor/tests/fixtures/ucode_real_ld.tizi) 样例后切换 I0 并单步，观察 Scaled 和 Result。REAL 初值和临时槽计入镜像与状态区预算。
- [SQRT、SIN、COS 和 EXP](ucode-math.md)要求指令版本 7。样例中的 I0 为 1 时触发负数开方故障，双击 PLC 日志中的 UCODE PC 行可定位到语句或图元。
- [BYTE、WORD、DWORD 和 AT 地址检查](ucode-bits.md)支持内部位串变量、按位运算、无符号比较与选择。使用位串时需要指令版本 8。%MB、%MW 和 %MD 的编号均按字节偏移计算。
- [RETAIN 和初始化](ucode-retain.md)要求指令版本 9。可在变量声明处指定 RETAIN 或 NON_RETAIN。重下载同一布局会恢复保持值，Reset 清除保持值并恢复声明初值。
- [SHL、SHR、ROL 和 ROR](ucode-shifts.md)要求指令版本 10。支持 BOOL、BYTE、WORD 和 DWORD，可用 INT 或 DINT 指定移位量。
- [整数余数 MOD](ucode-mod.md)要求指令版本 11。支持 INT 和 DINT，余数与被除数同号或为零，除数为零时返回零。
- [四种新增整数和显式转换](ucode-integers.md)要求指令版本 12。支持 SINT、USINT、UINT、UDINT 的运算、MOD、初值、保持和在线监视。
- [Linux 驱动](../editor/tests/drivers/linux/driver.json)配置 4 路输入和 4 路输出，镜像最多 64 KiB，状态区最多 8 KiB。[指令 v14](ucode-capacity.md) 支持每类数值 255 槽、内部 M 位 232 个，局部 BOOL、图形临时变量、功能块布尔输出和表达式中间结果共用该空间。容量不足会拒绝构建。
- SmartSim 和 Linux Runtime 均支持标量在线编辑、趋势、LD 布尔通断和 FBD 数值监视。无法从扫描前后状态还原的中间信号不显示。支持[条件暂停、ST 和 IL 条件断点、单指令、扫描中间值与调用栈](ucode-online.md)，符号和源码映射由编辑器保存。支持 ST、LD、FBD、IL、SFC 子集。支持 [64 位类型、定长数组和结构体](ucode-wide.md)，以及[枚举、STRING、DATE、TOD、DT、CASE、ELSIF 和有界 FOR](ucode-values.md)。[v16 循环样例](ucode-loops.md)覆盖动态 FOR、WHILE、REPEAT、EXIT、扫描故障和复位。

## 回归

```sh
cmake -S editor -B editor/build -DTIZI_BUILD_TESTS=ON
cmake --build editor/build -j4
python3 -B editor/tests/ucode_compiler.py
QT_QPA_PLATFORM=offscreen editor/build/TiZiPersistenceTests projectBuildModes cleanAndRebuild ucodeBuild ucodeDiagnostics ucodeDiagnosticLanguages ucodeBlocks ucodeBistable ucodeFunctions ucodeMux ucodeReal ucodeMath ucodeBits ucodeRetain ucodeShifts ucodeMod ucodeIntegers ucodeProjects
```

完整集成测试还需要 Linux 的 WASI SDK、WAMR、本机 TCP 和伪串口。测试会构建 NCC、XCODE 和多份 UCODE 工程，分别将 ST 和 LD 的原始构建产物交给真实 Runtime。

```sh
cmake -S runtime -B /tmp/tizi-all -DTIZI_ENABLE_UCODE=ON -DTIZI_ENABLE_XCODE=ON
python3 runtime/tests/verify_runtime.py --runtime-build /tmp/tizi-all
```

后续任务见 [UCODE 路线图](ucode-roadmap.md)。
