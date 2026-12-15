# UCODE v12 整数与显式转换

完整 VM 支持 8、16、32 位有符号和无符号整数。使用新增类型或新增转换时，目标的 `max_instruction_version` 至少为 12。已有 INT、DINT 运算和转换继续按所需的最低版本生成。精简 VM 仍只支持 v1～v6。

## 用 ST 和 LD 样例核对结果

打开 [ST 工程](../editor/tests/fixtures/ucode_integers_st.tizi)或 [LD 工程](../editor/tests/fixtures/ucode_integers_ld.tizi)，构建 UCODE，下载到 SmartSim 或完整 Linux Runtime。切换输入 I0，单步扫描并查看变量。

| I0 | SignedWide | SmallValue | Result | LowPart |
|---|---:|---:|---:|---:|
| 0 | -128 | 255 | 4294967295 | 65535 |
| 1 | -128 | 255 | 4294967040 | 65280 |

两份工程都将 SINT 的最小值扩展到 DINT。I0 接通时，从 UDINT 的最大值减去 255。要取得低 16 位，先求余再缩窄。直接执行 `UDINT_TO_UINT(UDINT#4294967295)` 会触发溢出。

```iecst
SignedWide := SINT_TO_DINT(SignedValue);
Result := WideValue - USINT_TO_UDINT(SEL(Reduce, USINT#0, SmallValue));
LowPart := UDINT_TO_UINT(Result MOD UDINT#65536);
```

## 类型和运算

| 类型 | 槽前缀 | 每槽字节数 | 最小值 | 最大值 |
|---|---|---:|---:|---:|
| SINT | SI | 1 | -128 | 127 |
| USINT | USI | 1 | 0 | 255 |
| INT | W | 2 | -32768 | 32767 |
| UINT | UI | 2 | 0 | 65535 |
| DINT | D | 4 | -2147483648 | 2147483647 |
| UDINT | UDI | 4 | 0 | 4294967295 |

- 支持声明初值、`VAR RETAIN`、带类型的十进制和 2、8、16 进制常量，例如 `SINT#-128` 和 `UDINT#16#FFFF_FFFF`。普通十进制整数可从上下文推导类型。编译期拒绝超出声明范围的字面量。
- 四则运算、比较、MOD、MIN、MAX、LIMIT、SEL 和 MUX 的数据输入须同类型。MUX 索引和移位量仍使用 INT 或 DINT。位运算和 AT 定位沿用[位串与地址规则](ucode-bits.md)。
- 整数除法向零截断，除数为零触发除零故障。[MOD](ucode-mod.md) 的除数为零时返回零。无符号整数的 ABS 返回原值，有符号最小值取 ABS 触发溢出。
- 六种整数可用 `源类型_TO_目标类型` 显式互转，也可与 REAL、BYTE、WORD、DWORD 互转。整数与位串之间按数值转换，负数转无符号、算术越界和缩窄越界均触发溢出。故障记录包含指令位置，失败扫描不提交新输出。
- REAL 转整数取最接近的整数，恰好居中时取偶数。TRUNC 向零截断。两者都检查结果范围。REAL 只有单精度，`UDINT_TO_REAL(UDINT#4294967295)` 会得到 4294967296，再转回 UDINT 会溢出。

## 镜像和保持记录

TZRS 文件格式仍为 1。v12 头部共 52 B，前 46 B 沿用 [v9 布局](ucode-retain.md)。偏移 46～49 依次存放 SI、USI、UI、UDI 的保持掩码。偏移 50 的低、高四位分别存放 SI、USI 的槽数，偏移 51 同理存放 UI、UDI 的槽数。四类初值和状态按上述顺序追加在 UD 之后，按小端存放。

v12 每种整数最多 8 槽。[v13 扩展寻址](ucode-projects.md)将数值区上限提高到每种 64 槽。变量和表达式临时值共用槽位，所有类型共享 134 B 状态区，镜像上限仍为 4096 B。[v14](ucode-capacity.md) 将上限提高到每种 255 槽、状态区 8192 B、镜像 65536 B。实际用量见[构建报告](ucode-memory.md)。

数值操作数的槽区编号 8～11 依次表示 SI、USI、UI、UDI。操作码 85 用于数值转换，86 用于 REAL 向四种新整数截断，87 用于 SINT 取绝对值。85 和 86 后紧跟一个字节，高四位表示源类型，低四位表示目标类型。此处类型编号 0～10 依次为 INT、DINT、TIME、REAL、BYTE、WORD、DWORD、SINT、USINT、UINT、UDINT，跳过计数器 CV。TIME 不参与转换。

只要有新整数槽需要保持，记录使用 `TZR2`，描述符为原有 24 B 加四个新掩码，连同标识和 CRC32 的固定开销为 36 B。只保持旧类型时沿用 `TZR1`。未选中保持变量时不生成记录。恢复前检查长度、描述符和 CRC32，布局不匹配时使用声明初值。

## 回归验证

[编译器测试](../editor/tests/ucode_compiler.py)覆盖六种整数的转换组合和目标版本限制。[VM 边界测试](../runtime/tests/resource_extended.py)覆盖算术、转换和非法镜像。[保持变量样例](../runtime/tests/integers.st)还用于主机与 [Cortex-M0 仿真](ucode-math.md#cortex-m0-仿真测量)对照，扫描期间执行保持记录保存和恢复。
