# UCODE v16 循环与单次扫描保护

## 在 SmartSim 中验证

打开 [ucode_loops.tizi](../editor/tests/fixtures/ucode_loops.tizi)，选择随附的 Linux 驱动和 UCODE，构建后下载到 SmartSim。

1. 保持输入 I0 关闭，单步一次。FOR 按 5、3、1 累加，退出时 Idx 为 -1。REPEAT 将 Total 从 9 加到 10，输出 Valid 为真。
2. 打开 I0 后再单步。WHILE 的条件在这一拍始终为真。虚拟机会中止扫描，SmartSim 清零输出并撤下变量快照。PLC 日志显示故障原因、PC 和 `project.st` 位置。
3. 关闭 I0，复位后重新单步。Total 再次为 10。保持 I0 为真会再次触发故障。

样例包含故意无法退出的分支，仅用于 UCODE 仿真。NCC 和 XCODE 有各自的运行时限制。

## ST 语义

- `WHILE condition DO … END_WHILE;` 每轮先求值，条件为假时可以执行零次。
- `REPEAT … UNTIL condition END_REPEAT;` 先执行循环体，再求值。条件为真时退出。
- `EXIT;` 退出最内层循环，跳过剩余语句以及 FOR 的本轮增量。循环外使用会报编译错误。
- `FOR i := first TO last BY stride DO … END_FOR;` 先赋起点，再依次求终点和步长，各求值一次。默认步长为 1。正步长在 i 大于终点时退出，负步长在 i 小于终点时退出。终点包含在范围内。动态步长使用计数变量的整数类型。
- 循环体内不能直接给计数变量赋值。字面量或可解析的整型 CONSTANT 步长为零时拒绝构建。运行时步长为零时触发故障，计数变量加减溢出使用既有算术溢出诊断。
- 常量 FOR 在不含本层 EXIT、次数不超过 256 且展开量允许时仍可展开。运行时循环才要求 v16。旧目标下载前按镜像实际版本核对能力。

[编译器](../tools/tizi_control.py)把条件求值放在循环内部，条件中的函数调用会重新执行。FOR 的终点和动态步长另存为临时变量。一次扫描内输入采样值和逻辑时间不变，等待外部输入变化的程序应跨扫描保存状态。

## 执行预算与故障

| 执行入口 | 单次扫描指令数 | 实耗时间限制 |
|---|---:|---|
| SmartSim | 100000 | 单调时钟 50 ms |
| Linux Runtime | 100000 | 50 ms 与进程看门狗时限的一半，取较小值 |
| C 接口 `tz_resource_scan` | 100000 | 无平台时钟 |
| C 接口 `tz_resource_scan_limited` | `instructions` 为零时用默认值 | `timeout_us` 为零时关闭计时，非零需提供单调微秒时钟 `now_us` |

指令预算涵盖同一扫描中的所有程序和任务，每执行一条指令扣一次，含跳转和 END。VM 至多间隔 32 条指令检查一次时钟，发布输出前还会检查一次。时间限制只覆盖解释执行，和任务周期、RETAIN 持久化及 Linux 外层进程看门狗分别计时。该检查无法抢占正在执行的单条指令。

[VM](../runtime/core/resource.c) 在失败时保留故障并拒绝下一次扫描，调用方的输出参数保持原值。工作 RAM 可能含部分计算结果，禁止作为有效快照或保持记录使用。SmartSim 和 Linux Runtime 将外部输出清零，不保存失败扫描的 RETAIN。复位清除故障并重新初始化工作区。

[调试命令 0x35](runtime-v2.md) 沿用 35 字节格式。原因 6 表示指令预算耗尽，7 表示超时，8 表示 FOR 步长为零。PC 指向中止处的代码区字节偏移。若超时发生在最终 END，编辑器保留实际 PC 并定位到最后一条源语句。

## 镜像与验证

沿用 [v15](ucode-wide.md) 的头部和状态布局。新增的目标地址都是相对代码区起点的小端 u16。加载器按结构配对检查所有跳转，IF 和 LOOP 共享 8 层嵌套上限。循环边界会清除累加器的类型，下一条读取操作必须先获得有效输入。

| 操作码 | 汇编 | 约束和执行效果 |
|---|---|---|
| 26 | LOOP | 记录与其配对的 END_LOOP 之后的地址，执行时进入循环体 |
| 27 | END_LOOP | 仅能跳回配对 LOOP 后的第一条指令 |
| 28 | BREAK_IF | BOOL 为真时只能跳至最内层 LOOP 的出口 |
| 29 | CHECK_STEP | 要求 BOOL，假时触发原因 8，无地址操作数 |

[边界测试](../runtime/tests/resource_extended.py)覆盖跳转篡改、版本降级、死循环和计数溢出。[时钟测试](../runtime/tests/resource_test.c)用可控时钟验证扫描中途、END 和时钟回绕。[跨架构样例](../runtime/tests/loops.st)在主机和 QEMU Cortex-M0 上对照输出和状态 CRC。

随附的 Linux matiec 会将 REPEAT 的退出条件直接用作 C 的继续条件。[编辑器](../editor/src/core/compiler/StGenerator.cpp)在 C 后端输入中将循环转换成 `WHILE TRUE DO … IF condition THEN EXIT; END_IF; END_WHILE;`，保留工程原文和行号。UCODE 直接编译原始 REPEAT。[逐拍对照](../runtime/tests/compare_projects.py)保持 Hold 为假，对照 UCODE、原生和 WASI 的 Idx、Total、Stride、Valid 共 500 拍。此转换只适用于经编辑器生成的 C 后端输入，直接调用随附的 iec2c 仍需注意条件方向。
