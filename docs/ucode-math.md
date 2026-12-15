# UCODE 浮点数学函数（指令集 v7）

## 编码与执行

Resource 容器版本仍为 1。指令版本 7 复用 [v6 的初值表、状态布局和 REAL 编码](ucode-real.md)。下表指令均占 1 B，不带操作数，读取 REAL 累加器并写回 REAL。只在程序实际使用这些指令时升级到 v7。加载时拒绝旧版本中的新指令和非 REAL 累加器。

| 编号 | 函数 | 含义 | 输入范围 |
|---|---|---|---|
| 61 | SQRT | 正平方根 | 非负数，包含负零 |
| 62 | SIN | 正弦 | 有限弧度值 |
| 63 | COS | 余弦 | 有限弧度值 |
| 64 | EXP | 自然指数 | 有限数，结果须在 REAL 范围内 |

ST 支持位置参数和命名参数 IN。已定型的整数需先显式转换。按照项目自带 matiec 的 REAL 函数实现，使用 C 数学库的 double 函数计算，再舍入到 binary32。EXP 允许非正规结果和向零下溢。跨平台逐位一致性由样例验证，数学库差异可能影响其他输入的末位。

SQRT 的负数输入触发定义域故障 4，EXP 溢出触发算术溢出故障 2。沿用命令 0x35 的 35 B 响应，PC 相对首条指令。故障扫描停止，外部输出清零，需复位或替换程序后继续。通过 PC 和工程映射可定位到 ST 语句或 LD 图元。

完整构建链接数学库。裸机可在编译 resource.c 时定义 TZ_RESOURCE_NO_MATH，省去数学库依赖，加载器仅接受指令版本 1～6。

## 从编辑器试跑

打开 [ST 样例](../editor/tests/fixtures/ucode_math_st.tizi)或 [LD 样例](../editor/tests/fixtures/ucode_math_ld.tizi)，构建并下载到 SmartSim 或支持指令版本 7 的 Linux Runtime。ST 镜像为 64 B，状态区为 18 B。LD 镜像为 104 B，包含五个图元结果临时槽，状态区为 38 B。

1. 保持 I0 关闭，单步执行。SampleRoot 为 0.5，Wave 约为 0.47942555，Growth 约为 2.4284666。
2. 接通 I0，单步执行。SQRT 收到 -1.0，扫描失败。双击 PLC 日志中的 UCODE PC 行，查看 ST 赋值语句或 LD 图元 11。
3. 关闭 I0，复位并再次单步，核对计算结果已恢复。

[对照程序](../runtime/tests/math.st)包含正负角度、数量级达 10³⁰ 的弧度、接近零的指数结果等输入。[主机测试](../runtime/tests/resource_blocks.c)对照 matiec 标准库进行 1024 次扫描，逐项核对四个函数的 REAL 位模式和输出。[边界测试](../runtime/tests/resource_extended.py)覆盖 EXP 溢出分界两侧相邻的 binary32 输入、下溢、带符号零、未执行分支及非法指令。

## Cortex-M0 仿真测量

使用 ARM GCC 9.2.1、`-Os`、QEMU micro:bit 和 [Cortex-M0 对照测试](../runtime/tests/cortex_m0/compare.py)。完整构建链接 Newlib 数学库。精简构建定义 `TZ_RESOURCE_NO_MATH` 并移除 `-lm`。两者均链接 libgcc。每份可执行镜像扫描 128 次，逐次比对 x86-64 输出和状态区 CRC32。

| 构建 | 可执行样例 | Flash | 栈高水位 | VM 描述符 |
|---|---:|---:|---:|---:|
| 精简，最高 v6 | 11 份，拒绝 v7～v17 | 13,544 B | 640 B | 104 B |
| 完整，最高 v17 | 24 份 | 34,896 B | 1,132 B | 104 B |

Flash 从向量表起算，含测试框架、代码和只读常量，排除测试镜像、输入和期望结果。栈高水位含测试框架、加载和扫描。两次测量都未集成设备通信、调度器和驱动。完整构建还包含保持值保存和恢复代码。该结果用于估算各构建的开销，LPC824 真机容量和时序仍需实测。
