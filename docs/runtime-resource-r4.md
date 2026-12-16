# TiZi UCODE 扩展指令与跨架构验证

2026-12-14。基础资源格式及构建方法见 [Resource v1](runtime-resource-v1.md)。本轮保留累加器作为实验实现。指令集最终选型仍要看目标 MCU 的预算和真实工程。

## 1. 三种指令模型的对照

[对照程序](../runtime/tests/resource_models.c)分别用累加器、操作数栈和寄存器实现相同的三段逻辑。每段先校验 1000 次扫描的所有过程槽，再分 100 批、每批 10000 次测量。下表为本机 x86-64、GCC 9.4、优化级别 O2 的一次结果。每格给出指令字节数和每扫描平均纳秒数。

| 逻辑 | 累加器 | 栈式 | 寄存器式 |
|---|---:|---:|---:|
| 自保持与停止互锁 | 9 B / 23.51 ns | 11 B / 17.72 ns | 9 B / 6.75 ns |
| 单个接通延时 | 6 B / 6.52 ns | 6 B / 7.18 ns | 4 B / 4.52 ns |
| 加法、比较与条件赋值 | 15 B / 10.25 ns | 19 B / 16.56 ns | 14 B / 6.92 ns |

这三个小内核都使用预先检查的操作序列和同一个定时器实现，省略资源头、类型信息和通用功能块参数。寄存器式直接引用过程槽并使用一个临时寄存器，栈式样例最多需要两个操作数。GCC 的 `-fstack-usage` 报告三个内核的静态栈帧分别为 8、32、16 B。这些数字只适合比较本次实验中的编码和执行成本。

寄存器式在这组短程序上有速度优势。继续使用累加器可以复用原布尔程序和加载器，在编辑器 IR 稳定前保留两种选择。后续应加入深层表达式、多个实例和分支密集的工程，在相同 MCU 上测量后再决定是否更换后端。

## 2. 格式与语义

`.tzr` 的版本仍为 1。文件偏移 5 标识指令后端。仅使用原指令时，[汇编器](../tools/tizi_resource.py)仍输出 1，原自保持样例与提交 `3a6a83c` 的产物逐字节一致。使用扩展指令自动切换到 2，旧加载器会拒绝。两种文件共用 Runtime v2 的传输模式 `0x08`。模式位只表示容器支持，后端版本在加载时验证。

后端 2 的头部偏移 18 低、高半字节分别为 INT 和 DINT 槽数，偏移 19 低、高半字节分别为 TIME 和计数器槽数。每类最多 8 个槽，使用最高索引加一确定数量。其余字段与基础格式一致。状态区按以下次序排列。

| 内容 | 字节数 |
|---|---:|
| Q、M、两组定时器标志和开始时间 | 4 + 4 × 定时器槽数 |
| 边沿历史和计数输入历史 | 2 |
| 计数器当前值 | 2 × 计数器槽数 |
| W、D、MS 数值区 | 2 × INT 槽数 + 4 × DINT 槽数 + 4 × TIME 槽数 |

最大状态区 134 B。复位时只有 M 读取头中的初值，其余状态清零。下面的操作码均按十六进制书写。

| 操作码 | 文本指令 | 语义 |
|---|---|---|
| 0B、0C | `TOF T0 20`、`TP T1 20` | 关断延时、脉冲。实例号 u8，预置毫秒 u32。与 TON 共用 T0～T7 |
| 0D、0E | `R_TRIG E0`、`F_TRIG E1` | 边沿检测，实例号 u8。F_TRIG 按仓库 matiec 实现检测反相输入的上升沿，首次输入低时输出真 |
| 0F、10 | `CTU C0 I1 3`、`CTD C1 I1 2` | 实例号 u8，复位或装载位地址 u8，预置值 u16，限 0～32767。累加器提供计数输入，结果为 Q |
| 11、12、13 | `IF`、`ELSE`、`END_IF` | IF 按布尔累加器选择分支。前两条带 u16 指令区相对起点偏移，目标必须紧跟对应分隔符。只允许前跳，最多嵌套 8 层 |
| 20～25 | LD、ST、ADD、SUB、MUL、DIV | 同类型数值读写和运算，除法向零截断 |
| 26～2B | EQ、NE、LT、LE、GT、GE | 同类型比较，结果为 BOOL |

数值操作数的低 3 位是槽号，位 3～6 为类型编号，0、1、2 依次表示 INT、DINT、TIME。位 7 置位表示立即数，此时槽号必须为 0，后接小端有符号值。INT 占 16 位，DINT 和以毫秒计的 TIME 占 32 位。示例地址为 `W0`、`D0`、`MS0`，常量为 `INT:-7`、`DINT:12`、`TIME:500`。TIME 只支持读写、加减和比较，定时器预置时间目前仍使用立即数。

分支入口和汇合后要重新 LD 或 LDN 载入操作数，不能沿用上一条路径的类型。跳过的指令不会更新状态。单个功能块实例只能在一处调用。CTU 复位和 CTD 装载优先于计数上升沿。TP 在高电平持续时不重复触发。TOF 和 TP 的零预置按本轮测试保留触发扫描，原 TON 的零预置仍立即生效。

[加载器与解释器](../runtime/core/resource.c)检查所有分支、类型和槽边界。运行中除零或有符号溢出会使扫描失败，输出映像不会提交。直接调用者在失败时应停机、清输出并复位，因为之前的指令可能已改变内部状态。Linux Runtime 会进入 Fault，清零输出，接受复位或替换程序。

## 3. 完整资源测量

以下为 Linux Release 构建下直接调用 C 内核各 100000 次的结果。平均值和最大值包含读时钟开销和操作系统调度影响，不包含 PLC 通信与实际 I/O。这是观测值，不能作为 MCU 的最坏执行时间保证。

| 同一份资源 | 文件 | 状态 | 平均扫描 | 观测最大扫描 |
|---|---:|---:|---:|---:|
| [自保持](../runtime/examples/latch.tzil) | 43 B | 8 B | 155.81 ns | 28.47 µs |
| [算术](../runtime/examples/arithmetic.tzil) | 99 B | 16 B | 110.28 ns | 15.65 µs |
| [分支](../runtime/examples/branch.tzil) | 62 B | 10 B | 56.32 ns | 38.51 µs |
| [边沿与计数](../runtime/examples/pulses.tzil) | 55 B | 10 B | 188.27 ns | 42.93 µs |
| [三种定时器](../runtime/examples/timers.tzil) | 55 B | 18 B | 78.47 ns | 9.42 µs |

[跨架构测试](../runtime/tests/cortex_m0/compare.py)对每个样例只汇编一次。它把相同字节分别交给 x86-64 原生执行器和 QEMU micro:bit 上的 Cortex-M0 执行器，输入序列覆盖逻辑毫秒回绕。5 份资源各执行 128 次扫描，640 次输出一致。此测试检查 Q 映像，暂未比对所有内部变量。

以下是早期原型数据。当前 v6 与 v18 的测量见[设备验证](ucode-devices.md)。

在 QEMU 中，原型 VM 描述符为 28 B，预留状态缓冲 134 B，栈高水位为 240 B，三者合计 402 B。栈测量包括测试框架、加载和扫描。设备通信、调度器、驱动和中断栈没有放入此测试。Cortex-M0+ 使用 GCC 9.2.1 的 `-Os` 编译 `resource.c` 得到 2529 B 的 text 段，未计入最终链接的算术辅助函数和库。LPC824 与 RISC-V 尚待实机测试。

## 4. 复现

```sh
cmake -S runtime -B /tmp/tizi-resources-host -DCMAKE_BUILD_TYPE=Release -DTIZI_ENABLE_UCODE=ON
cmake --build /tmp/tizi-resources-host -j4
ctest --test-dir /tmp/tizi-resources-host --output-on-failure
/tmp/tizi-resources-host/tizi-resource-models
python3 tools/tizi_resource.py runtime/examples/branch.tzil -o /tmp/branch.tzr
/tmp/tizi-resources-host/tizi-resource-trace /tmp/branch.tzr --bench
printf '10 1\n20 1\n30 1\n' | /tmp/tizi-resources-host/tizi-resource-trace /tmp/branch.tzr
```

最后一条命令每行输入逻辑毫秒和 DI 位图，预期输出依次为 1、1、2。检测到 `arm-none-eabi-gcc` 和 `qemu-system-arm` 时 CMake 会注册 `resource_cortex_m0` 测试。完整网络测试需要允许本机 TCP。[Qt 编辑器和 SmartSim](ucode-editor.md)已支持单程序 ST、LD 子集，复用同一份镜像。
