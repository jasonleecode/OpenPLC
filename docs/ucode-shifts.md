# UCODE v10 移位和循环移位

## 语义

ST 可使用位置参数或命名参数，例如 `SHL(BYTE#16#81, 1)` 和 `ROR(IN := WORD#1, N := 1)`。LD 使用同名标准库图元。IN 和结果为同一类型，支持 BOOL、BYTE、WORD、DWORD，位宽分别为 1、8、16、32。N 支持 INT、DINT 及其表达式，包括计数器 CV。

| 条件 | SHL、SHR | ROL、ROR |
|---|---|---|
| N 为 0 | 保持原值 | 保持原值 |
| 0 < N < 位宽 | 左移或右移，空位补零，超出位宽的位丢弃 | 左旋或右旋，移出的位从另一端补入 |
| N ≥ 位宽 | 结果为零 | 先对位宽取余，再旋转 |
| N 为负数 | 拒绝负数字面量，运行时负值触发故障 | 同左 |

BOOL 右移或左移任意正数位得到 FALSE，旋转保持原值。运行时对有符号移位量先判负，再按无符号位串运算。避免 C 中移位量为负或达到操作数宽度的未定义行为。

## 编码与版本

沿用 TZRS 格式 1 和 [v9 头部及初值表](ucode-retain.md)。出现移位指令时要求最低指令版本 10。旧程序保持原编码。下面每条指令读取累加器中的 IN，紧接一个数值操作数 N，结果仍在累加器。汇编形式如 `LD UD0` 后跟 `ROL INT:3`。加载器检查版本、累加器类型、N 的类型、槽号及字面量范围。

| 十进制操作码 | BOOL | BYTE | WORD | DWORD |
|---|---:|---:|---:|---:|
| SHL | 68 | 69 | 70 | 71 |
| SHR | 72 | 73 | 74 | 75 |
| ROL | 76 | 77 | 78 | 79 |
| ROR | 80 | 81 | 82 | 83 |

动态负数触发原因码 5。沿用 Runtime v2 的 0x35 扩展故障记录，偏移 35 处为小端 i32 移位量，偏移 39 处为 u8 位宽。故障扫描不提交输出或保持值。SmartSim 和 Linux Runtime 均需复位或重新下载才能继续。

## 编辑器验证

用 [ST 样例](../editor/tests/fixtures/ucode_shifts_st.tizi)或 [LD 样例](../editor/tests/fixtures/ucode_shifts_ld.tizi)构建并下载到 SmartSim 或支持指令版本 10 的 Linux Runtime。ST 镜像占 116 B，状态区占 19 B。LD 镜像占 157 B，状态区占 36 B。

1. 关闭 I0，执行单步，在监视器中核对下表。
2. 接通 I0 再单步，最后一个 ROR 的 N 变为 -1。PLC 日志显示实际移位量和 32 位输入宽度。双击日志可定位到 ST 赋值或 LD 图元 14。
3. 关闭 I0，执行 Reset，再单步验证恢复。

| 变量 | 运算 | 十进制结果 |
|---|---|---:|
| LeftByte | SHL(BYTE#16#81, 1) | 2 |
| RightWord | SHR(WORD#16#8001, 1) | 16384 |
| RotatedLeft | ROL(DWORD#16#8000_0001, 1) | 3 |
| RotatedRight | ROR(DWORD#1, 1) | 2147483648 |

[运行时样例](../runtime/tests/shifts.st)使用 0～65 的动态移位量和两种 DWORD 输入。主机执行 1024 次扫描，在 C 移位有定义的范围内对照仓库内的 matiec 函数，其余边界按上表规则验证。[边界测试](../runtime/tests/resource_extended.py)另用 Python 整数检查四种宽度和四种操作，覆盖零、位宽前后、两倍位宽和 DINT 最大值。
