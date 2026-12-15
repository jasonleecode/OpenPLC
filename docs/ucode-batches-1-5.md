# UCODE 第 1 至 5 批验收清单

|批次|任务|验收方法|
|---|---|---|
|1|T01–02 SmartSim 异步交互和文件监视，T03、05 图形断点，T04、06–07 调度编辑，T08–10 驱动及固件接口|运行时控制不等待扫描，替换文件后调试失效，编号 0 可定位，改序后保存重开，损坏包不覆盖旧驱动|
|2|T11–14 字符串、日历、RTC，T15–17 数组和复合类型，T18–20 IL、SFC、64 位图形运算|编译有效例子并核对扫描结果，拒绝类型错误、越界和非法控制流|
|3|T21–28 事件、启动、统计、超期、看门狗、多资源和重启|检查任务执行次数、时间、故障响应和状态保留|
|4|T48–51 Watch、趋势、断点表和交叉引用|从调试器操作，切换变量、导出、定位并验证调试状态|
|5|T29–33 IR、类型检查、优化和临时存储，T34–37 分段格式、符号、版本和容量|比较优化前后运行结果，检查身份匹配、旧镜像兼容及损坏镜像拒绝|

## 1. 编辑器与驱动

- SmartSim 把扫描和交互命令放到工作线程，界面接收合并后的快照。运行、暂停、单步、断点和变量写入由界面排队提交。下载初始化和释放实例时仍要同步交接状态。工程变脏或磁盘文件改变时重新校验调试映射，文件被原子替换后重新注册监视。系统无法监视文件时使用轮询。
- 图形定位保留合法的 `localId="0"`，无图元时内部使用 -1。同一指令位置可能对应多个元件或连线，编辑器提示共享位置并同步标记。共享位置只能暂停一次。
- 在工程任务配置里调整任务顺序、实例顺序和所属任务。删除 PROGRAM 时清理原生工程中的实例引用和因此变空的任务。保存前检查引用、优先级、周期和事件变量。
- Library 监视驱动描述文件和目录。用 `editor/tools/pack_driver.py` 打包会生成逐文件 SHA-256。安装器在临时目录校验长度、路径、重名、摘要和 driver.json，再替换原目录。替换失败尝试恢复备份，恢复失败则保留备份并显示路径。旧版无摘要包只能做结构检查。摘要不验证发布者身份。
- 固件块保留 v17 的 TZ_DI_FILTER。v18 的 TZ_RANGE 示范了 3 个 DINT 输入 VALUE、LOW、HIGH 和 DINT、BOOL 两个输出 OUT、VALID。类型和顺序要与运行时注册表一致。单次调用输入和输出合计最多 16 个标量。新增接口时同步修改 [注册表](../runtime/include/tizi_firmware.def)、目标实现和 [驱动描述](../editor/tests/drivers/linux/driver.json)。

## 2. 语言和数据类型

工程的“自定义数据类型”入口可编辑别名、数组、枚举和结构体。支持同类型结构体和数组整体赋值、用户函数返回复合值和读取返回成员。动态下标可以使用算术表达式，按维度检测边界，受最多 8 个动态维度、单次 MUX 最多 255 个候选项和设备容量约束。

```iecst
VAR
    label1 : WSTRING[12];
    stamp : DT;
    pos : INT;
    nextTime : TOD;
END_VAR
label1 := LEFT("你好PLC", 3);
pos := FIND(label1, "好");
stamp := RTC();
nextTime := TOD#23:59:59 + T#2s;
```

- STRING 按 UTF-8 字节计长，WSTRING 按 UTF-16 码元计长，声明容量为 1–255。使用单引号和双引号区分两种字面量。支持 LEN、CONCAT、LEFT、RIGHT、MID、FIND、INSERT、DELETE、REPLACE。MID、DELETE、REPLACE 的起始位置从 1 开始，INSERT 在指定数量的码元之后插入。FIND 未命中返回 0。
- DATE、TOD、DT 支持 TIME 偏移，相同日历类型相减返回 TIME。TOD 跨午夜回绕。TIME 用有符号 32 位毫秒表示。RTC() 返回 UTC 的 DT。SmartSim 和 Linux 使用系统时钟。移植到有硬件 RTC 的主板时，平台层需要提供 TzResource.rtc_ms 回调，返回 Unix 纪元起的毫秒数。缺少时钟时报告故障。
- IL 支持条件调用、条件返回以及可结构化的条件回跳，回跳目标需要以 LD 或 LDN 建立累加器。交叉跳转等无法安全转换的控制流会报错。SFC 支持宏步中的子步序列、嵌套分支及 LD/FBD 图形动作体。子序列随父步重新进入而复位。宏步展开有深度限制。
- LD 和 FBD 的 64 位回归涵盖 LINT、ULINT、LREAL，编辑器用超过 32 位的整数验证实际执行。

## 3. 调度、测时与重启

以下配置片段假设已声明全局 BOOL 变量 fire，并定义了 Init、OnPulse 和 Control 三个 PROGRAM。

```iecst
RESOURCE R ON PLC
    TASK boot(STARTUP := TRUE, PRIORITY := 0);
    TASK event(SINGLE := fire, PRIORITY := 1);
    TASK regular(INTERVAL := T#20ms, PRIORITY := 2, WATCHDOG := T#5ms);
    PROGRAM startupInstance WITH boot : Init;
    PROGRAM pulseInstance WITH event : OnPulse;
    PROGRAM cycleInstance WITH regular : Control;
END_RESOURCE
```

同一 CONFIGURATION 下多个 RESOURCE 共用一条顺序执行的扫描链。配置级全局量共享，资源内实例名可以重复。启动任务优先，其余任务按优先级数值从小到大排列，同级保持声明顺序。周期范围为 1–2147483647 ms，优先级为 0–65535。启动、事件和未指定任务的实例以 10 ms 参与计算，所有周期的最大公约数必须在 1–65535 ms 内。事件按基础扫描采样 BOOL 上升沿，扫描之间的短脉冲可能被漏掉。

在 SmartSim 的扫描时间上悬停查看全扫描和各任务耗时。Linux 调试命令 0x3C 接收一个索引字节，0 为完整扫描，1 起为镜像任务表中的任务。返回七个小端 uint64，依次为执行次数、上次、最小、最大、平均、抖动和超期次数。耗时单位为微秒，抖动按最大与最小值之差计算，断点等待不计入耗时。超期计数与看门狗故障分开。达到 WATCHDOG 阈值时停止执行，报告任务索引和故障位置。平台必须提供单调计时和 TzProfile。检查在指令边界进行，无法抢占阻塞中的平台函数。

PLC 菜单提供三种启动方式。冷启动重新应用初值，暖启动要求有效且匹配的 RETAIN 记录，热启动继续已有状态并清除强制、输出和暂停上下文。故障后拒绝热启动，需重新初始化。Linux 控制命令 0x25 的子码 0、2、3 分别对应冷、暖、热初始化，随后发送运行命令。

## 4. 在线调试

右侧“监视”（Watch）页可选择或输入变量名，用加减按钮增删变量。调试趋势支持叠加多条曲线、滚轮缩放、移动游标读值和 CSV 导出。断点表支持启停、删除和双击定位。选中变量后打开引用和定义列表，双击可跳转至变量表、ST/IL 行或图元。检索使用当前构建的实例路径和工程源文本，过滤注释与字面量，结构体成员会定位到所属变量的声明。

## 5. 编译器和文件格式

- [公共 IR](../tools/tizi_ir.py) 记录源位置、实例、任务、表达式类型和控制流，统一校验赋值和分支结构，在后端检查操作数及目标类型。编辑器可把单 POU 的 LD、FBD 原图交给编译器直接构造纯逻辑和算术网络的 IR，包括共享输入和多个输出。编译器逐项核对已调度表达式。含状态、复杂网络、跨 POU 和 SFC 继续经过 ST 中转，映射中的 ir.direct_graph 指示实际路径。
- 命令行 `--optimize` 或驱动 compiler.ucode.optimize 开启常量折叠、常量分支消除和直线代码中单次赋值临时量的槽位复用。优化前也检查不可达分支。默认关闭，以保留原调试位置。构建映射中的 ir.optimization 记录折叠、移除和复用次数。
- Resource 文件格式与指令版本独立。Linux 驱动默认生成格式 2，指令上限为 v18。命令行默认格式 1，可加 `--resource-format 2`。任务看门狗要求格式 2。v18 将计数器和边沿槽上限从 32 提升到 128。Linux 驱动预算仍为 64 KiB 镜像和 8 KiB 状态。
- 格式 2 由 20 字节头、构建身份段、任务段、完整格式 1 载荷段和 CRC32 组成。每段头是小端 uint16 类型和 uint32 字节数。任务表最多 64 项，每项为起止 PC、周期和看门狗毫秒数。PC 为左闭右开区间。运行时校验内外头、长度、CRC 和指令边界。
- 构建身份是载荷、任务表及源文本的 SHA-256。构建目录保留 .map.json 和独立的 `<build_id>.tzsym`。调试时核对构建身份和镜像摘要。转换既有文件不会重新编译指令或生成源码调试信息，保留原始构建产物用于调试。

```sh
python3 tools/tizi_image.py legacy.tzr upgraded.tzr --format 2
python3 tools/tizi_image.py upgraded.tzr restored.tzr --format 1
```

输出必须使用新文件名。包含任务看门狗的镜像拒绝降级，避免丢失执行约束。旧设备仍需核对指令版本、固件接口、镜像和状态容量。

## 回归入口

```sh
cmake --build editor/build --parallel
ctest --test-dir editor/build --output-on-failure
python3 runtime/tests/verify_runtime.py --runtime-build /tmp/tizi-resources-host
```

编译、执行和界面用例分别位于 [编译器测试](../editor/tests/ucode_compiler.py)、[运行时扩展测试](../runtime/tests/resource_extended.py)、[生命周期测试](../runtime/tests/resource_test.c)和 [Qt 工程测试](../editor/tests/editor_persistence_test.cpp)。跨架构回归使用 QEMU Cortex-M0 与主机对照 25 个资源，每个执行 128 次扫描并核对输出和状态 CRC。[v18 样例](../runtime/tests/modern.st)还对照开启和关闭优化的结果，独立按输入上升沿推算预期输出。完整 VM 在这组用例中的栈高水位为 1596 字节，包含测试框架。实际开发板的 RTC、扫描时序、栈和存储预算需上板验证。
