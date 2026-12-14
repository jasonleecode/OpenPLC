# UCODE REAL 与数值转换（指令集 v6）

## 镜像和状态

容器版本仍为 1。仅分配 REAL 槽、使用 REAL 立即数或引入下表指令时才需要指令集 v6。旧端必须拒绝 v6，新端继续读取 v1～v5。多字节数据均采用小端序。

- 头部字节 14 的低四位为定时器数，高四位为 REAL 槽数 F，各为 0～8。v1～v5 保持整字节定时器数。
- 在 20 B 头部和指令之间顺序存放 F 个 4 B IEEE 754 binary32 初值，含临时槽，默认 +0。CRC、镜像长度和 4096 B 预算均包含初值。跳转和故障 PC 仍以第一条指令为零点。
- 状态区在 TIME 之后追加 F0～F7，每槽 4 B。总上限仍为 134 B，各类型共享预算。加载与复位均恢复初值。
- 数值操作数 32～39 为 F0～F7，160 后跟 4 B REAL 立即数。沿用数值 LD、ST、四则、六种比较、MIN、MAX、LIMIT、SEL、MUX。MUX 的 K 仍为 INT 或 DINT。

## 无操作数指令

| 编号 | 指令 | 输入 | 输出 |
|---|---|---|---|
|51|ABS_REAL|REAL|REAL|
|52|INT_TO_REAL|INT|REAL|
|53|DINT_TO_REAL|DINT|REAL|
|54|REAL_TO_INT|REAL|INT|
|55|REAL_TO_DINT|REAL|DINT|
|56|INT_TO_DINT|INT|DINT|
|57|DINT_TO_INT|DINT|INT|
|58|TRUNC_INT|REAL|INT|
|59|TRUNC_DINT|REAL|DINT|
|60|NEG_REAL|REAL|REAL|

ST 可写 REAL#-1.25、0.5 或 1.5E-3。无类型整数字面量可由 REAL 上下文定型，已定型变量之间要求显式转换。TRUNC 由整数目标类型选择宽度。普通浮点转整数舍入到最近整数，正好居中取偶数，TRUNC 向零截断。缩窄超出目标范围时报告溢出。

运行目标需支持 IEEE 754 单精度，默认就近舍入，禁用 fast-math 和非正规数归零。比较按实际单精度值进行。加载拒绝 NaN、无穷及截断的初值和立即数。除以正负零报告故障 1，非有限计算结果和转换越界报告故障 2，均锁存故障指令 PC 并停止扫描。LREAL 和浮点硬件 I/O 映射暂未支持。

## 在编辑器中验证

打开 [ST 工程](../editor/tests/fixtures/ucode_real_st.tizi) 或 [LD 工程](../editor/tests/fixtures/ucode_real_ld.tizi)，构建后下载到 SmartSim 或支持 v6 的 Linux Runtime。打开变量监视，切换 I0 后分别执行一次单步。

| I0 | SEL 输出 | Scaled 经 ABS 后 | Result 经 REAL_TO_DINT 后 |
|---:|---:|---:|---:|
| 0 | -3.5 | 3.5 | 4 |
| 1 | 2.5 | 2.5 | 2 |

[逐扫描对照程序](../runtime/tests/real.st)使用非零初值、限幅、MUX 和转换。[参考测试](../runtime/tests/resource_blocks.c)调用 matiec 的标准函数，核对 1024 次扫描的 REAL 位模式、整数与输出，每 256 次扫描复位一次。跨架构测试在 x86-64 和 QEMU Cortex-M0 使用同一份镜像比对全部状态 CRC 和输出。尚未在 MCU 真机上测量浮点时序。
