# UCODE 标准功能块与故障定位

## Resource v1 指令版本 3

文件头和 CRC 保持不变。偏移 5 的字节取值 3 表示扩展功能块，沿用[指令版本 2](runtime-resource-r4.md)的状态布局和 134 B 上限。新加载器仍接受版本 1、2。版本 1、2 的镜像禁止使用下列编码，旧加载器会拒绝版本 3。多字节数据按小端排列。

| 操作 | 十进制操作码 | 操作数 | 结果 |
|---|---:|---|---|
| TON_ET、TOF_ET、TP_ET | 20、21、22 | 定时器号 u8、PT 毫秒 u32、ET 的 MS 槽号 u8 | BOOL 累加器从 IN 变为 Q，同时更新 ET |
| CTUD | 23 | 计数器号 u8、CD 边沿槽号 u8、CD、R、LD 三个位地址各 u8、PV u16 | 累加器从 CU 变为 QU，CV 保存在计数器槽中 |
| 读取 CV | 沿用数值操作码 | 数值操作数 24～31 对应 CV0～CV7 | 作为 INT 读取，禁止直接写入或使用立即数标志 |

v3～v13 定时器和计数器每类最多 8 个实例，[v14](ucode-capacity.md) 每类最多 32 个。指令版本 3、4 每个实例只能有一个调用点。[版本 5](ucode-mux.md)允许多个调用点。ET 占一个独立的 TIME 槽。CTUD 的 CU 使用计数器边沿记忆，CD 与显式边沿块共用 E 槽池。CTUD 的 QD 由 CV 等于 0 得出。PV 为 0～32767，PT 为 0～2147483647 ms。类型、实例、通道和槽号在加载时校验。

## 从编辑器运行

用 Linux 驱动打开[标准功能块工程](../editor/tests/fixtures/ucode_blocks_st.tizi)，构建后下载到 SmartSim。I0、I1 分别是加、减计数脉冲，I2 复位，I3 装载。示例的镜像为 90 B，状态为 26 B。下面的 ST 片段来自这个工程。

```iecst
BothCounter(CU := PulseUp, CD := PulseDown, R := ClearCount, LD := LoadCount, PV := 2);
Delay(IN := PulseUp, PT := T#20ms);
Present := BothCounter.CV;
Elapsed := Delay.ET;
Full := BothCounter.QU;
EmptyOut := BothCounter.QD;
```

- CTU、CTD 和 CTUD 的计数输入仅在上升沿生效。CTU 的 R 清零，CTD 的 LD 装入 PV。CTUD 的 R 优先于 LD，同时出现 CU 和 CD 上升沿时不计数。复位和装载也会采样边沿，释放控制信号时不会重复计数。固定 PV 时，CV 限制在 0 到 PV 之间。CTU.Q 和 CTUD.QU 表示到达上限，CTD.Q 和 CTUD.QD 表示到达零。
- TON 在 IN 变高时开始计时，IN 变低后清零。TOF 在 IN 变低时开始计时，超时后 ET 保持 PT，IN 变高后 ET 清零。TP 在上升沿触发，计时期间忽略新触发，超时且 IN 已低才重新待命。ET 以毫秒存储，最大为计时完成时的 PT。逻辑毫秒计数使用 32 位无符号差值，支持跨回绕计时。
- PT 为 0 时，三个新定时器指令均先进入计时状态，下次调用才判断到期。这与项目所用 matiec 的实现一致。旧 TON 指令仍在触发扫描立即接通。旧镜像无需重新编译，使用新版编译器重新构建零预置 TON 时需注意这个差异。
- 跳过调用时，输出、边沿记忆、CV 和 ET 均保持上次调用结果。下次调用按实际经过的逻辑时间计算 ET。复位会清空实例状态。编译器和加载器拒绝向 ET 或 CV 槽直接写值。
- 单调用点的预置常量 PT、PV 保存在 PC 符号表中。多调用点预置值的存储见[重复调用规则](ucode-mux.md#调用规则)。监视窗口将其与镜像中的实际输出 Q、QU、QD、ET、CV 一起显示。程序中可以读取输出，PT、PV 只接受字面量。定时器或计数器的布尔输出占用 M 位，复杂输入表达式还可能需要临时位。

## 双稳态与边沿触发

打开[双稳态 ST 工程](../editor/tests/fixtures/ucode_bistable_st.tizi)或[对应的 LD 工程](../editor/tests/fixtures/ucode_bistable_ld.tizi)，构建后在 SmartSim 中逐次单步。ST 镜像为 70 B，LD 镜像为 86 B，状态区均为 6 B。I0 接两个置位端和两个 CLK，I1 接复位端。从刚下载的状态开始，可按下表核对结果。

| 扫描 | I0 | I1 | Q0 置位优先 | Q1 复位优先 | Q2 上升沿 | Q3 下降沿 |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 0 | 0 | 0 | 0 | 0 | 1 |
| 2 | 0 | 0 | 0 | 0 | 0 | 0 |
| 3 | 1 | 0 | 1 | 1 | 1 | 0 |
| 4 | 1 | 0 | 1 | 1 | 0 | 0 |
| 5 | 0 | 0 | 1 | 1 | 0 | 1 |
| 6 | 0 | 0 | 1 | 1 | 0 | 0 |
| 7 | 1 | 1 | 1 | 0 | 1 | 0 |
| 8 | 1 | 1 | 1 | 0 | 0 | 0 |
| 9 | 0 | 0 | 1 | 0 | 0 | 1 |
| 10 | 0 | 1 | 0 | 0 | 0 | 0 |
| 11 | 0 | 0 | 0 | 0 | 0 | 0 |

在 Linux Runtime 使用 `--inputs 0,0,1,1,0,0,3,3,0,2,0` 可重放上表。点击 Reset 后重放从第一拍重新开始。表头的 Q0～Q3 是设备输出，下表的 Q1 和 Q 是实例引脚。

| 实例 | 输入 | 输出 | 调用时的行为 |
|---|---|---|---|
| SR | S1、R | Q1 | S1 优先，置位和复位同时有效时输出真 |
| RS | S、R1 | Q1 | R1 优先，置位和复位同时有效时输出假 |
| R_TRIG | CLK | Q | 对 CLK 的上升沿输出一次真，首次调用时高电平也会触发 |
| F_TRIG | CLK | Q | 检测反相 CLK 的上升沿，首次调用时低电平也会触发 |

SR 和 RS 使用已有布尔指令，每个实例的 Q1 独占一个 M 位，同时保存状态。输入均为假时保持 Q1。复位后 Q1 为假。R_TRIG 和 F_TRIG 各用一个 E 位保存边沿记忆，一个 M 位保存 Q。复位后 E 和 Q 均为假。

这四种块按实际调用顺序更新。跳过调用时输出与记忆均保持。同一扫描再次调用时读取前一次调用后的状态。如需保留第一次的脉冲，应在第二次调用前将 Q 赋给变量。指令版本 3 允许同类型触发指令多次引用同一 E 位。不同方向的触发器、CTUD 的 CD 边沿仍不得共用 E 位。指令版本 2 继续拒绝重复的边沿槽号。

## 故障定位与恢复

整数除零和数值溢出分别记录原因 1 和 2。PC 为出错指令相对代码区起点的字节偏移，从 0 开始。扫描失败后 SmartSim 和 Linux Runtime 将外部输出清零、停止执行并隐藏未完成的变量快照。复位或重新下载后才能继续。

Linux Runtime 通过 [v2 命令 0x35](runtime-v2.md#ucode-在线调试)返回镜像摘要、原因和 PC。编辑器校验摘要后，使用本地映射中包含 PC 的指令区间找到语句和可用的 LD 节点。双击 PLC 日志中的 `UCODE PC=` 行可跳转。源码已修改、没有匹配的映射或工作进程异常退出时，无法保证有可用的源码位置。

## 回归范围

运行 [UCODE 集成测试](ucode-editor.md#回归)可覆盖以下检查。

| 测试 | 内容 |
|---|---|
| [resource_blocks](../runtime/tests/resource_blocks.py) | 直接调用仓库中 matiec 的标准块 C 实现作为参照，对比 ST 编译的 6 种功能块，4 组预置值各执行 1024 次扫描，逐次检查 Q、QU、QD、ET、CV。覆盖跳过调用、回绕、零预置、边沿冲突和饱和。另用[双调用测试程序](../runtime/tests/bistable.st)对照 SR、RS 和两种触发器的 1024 次扫描，检查每个调用点的输出、反馈和复位。[选择与数学函数](ucode-functions.md)另有 1024 次逐扫描对照。[MUX 和重复调用](ucode-mux.md)各对照 1024 次 |
| [resource_cortex_m0](../runtime/tests/cortex_m0/compare.py) | 使用同一份镜像和输入序列，在 x86-64 与 QEMU Cortex-M0 对照 23 × 128 次输出与状态区 CRC32。另测精简 VM 对旧镜像的兼容性和对 v7～v16 的拒绝行为，详见[栈与 Flash 开销](ucode-math.md#cortex-m0-仿真测量) |
| [resource_extended](../runtime/tests/resource_extended.py) | 校验新旧版本、编造后重新计算 CRC 的非法操作数、槽位冲突和状态区写保护 |
| [resource_download](../runtime/tests/resource_download.py) 与 Qt 集成 | 检查 Linux 设备快照、故障记录、清零及恢复。编辑器测试覆盖 ST 计数器、LD 计数器构建、定时器监视、SmartSim 日志双击和实际 TCP 故障回读。双稳态 ST 与 LD 工程在 SmartSim 和 Linux Runtime 中重放相同的 11 次扫描，检查实例端口与 LD 线圈 |

仅在存在 matiec 头文件时构建对照测试。Cortex-M0 测试需要 ARM GCC 和 QEMU，尚未验证 LPC824 真机时序。
