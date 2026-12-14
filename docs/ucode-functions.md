# UCODE 选择与数学函数

## 在编辑器里试用

打开[ST 样例](../editor/tests/fixtures/ucode_functions_st.tizi)或[LD 样例](../editor/tests/fixtures/ucode_functions_ld.tizi)，按[UCODE 操作步骤](ucode-editor.md)构建并下载到 SmartSim。两份工程都用下面的逻辑计算 DINT 变量 `Result`。

```iecst
Result := LIMIT(7, MIN(MAX(ABS(SEL(ChooseLow, -13, 5)), 6), 11), 10);
```

切换 I0 后执行 Step，在 Debugger 查看 Result。用 Linux Runtime 的 `--inputs 0,0,1,1,0` 可重放五次扫描，Result 应依次为 10、10、7、7、10。

| I0（ChooseLow） | SEL | ABS | MAX | MIN | LIMIT（Result） |
|---|---:|---:|---:|---:|---:|
| 0 | -13 | 13 | 13 | 11 | 10 |
| 1 | 5 | 5 | 6 | 6 | 7 |

ST 版本将嵌套表达式编译成 64 B 镜像，状态区为 10 B。LD 版本为每个图形函数的输出分配 DINT 临时槽，镜像为 84 B，状态区为 30 B。

## 参数和边界

支持位置参数和命名参数。每次调用选用一种写法。命名参数可调整顺序，缺失、重复、未知参数会产生编译诊断。所有数据输入须同类型。无类型整数常量从其他输入或目标变量推断宽度，也可显式写成 `INT#-12` 或 `DINT#100000`。不自动混合 INT 和 DINT。

| 调用 | 数据类型 | 结果 |
|---|---|---|
| `SEL(G, IN0, IN1)` | BOOL、INT、DINT、TIME | G 必须是 BOOL，假选 IN0，真选 IN1 |
| `MIN(IN1, IN2, ...)`、`MAX(IN1, IN2, ...)` | BOOL、INT、DINT、TIME | 至少两个输入。命名参数从 IN1 连续编号 |
| `LIMIT(MN, IN, MX)` | BOOL、INT、DINT、TIME | 将 IN 限制在 MN 和 MX 之间。若 MN 大于 MX，沿用项目内 matiec 的比较顺序，IN ≤ MN 时取 MN，其余情况取 MX |
| `ABS(IN)` | INT、DINT | 取绝对值。遇到 -32768（INT）或 -2147483648（DINT）时按 UCODE 溢出规则停止扫描并清零外部输出，详见[故障定位与恢复](ucode-blocks.md#故障定位与恢复) |

## Resource v1 指令版本 4

文件头偏移 5 的值为 4。运行这类镜像前需要更新 Linux Runtime，旧的加载器会拒绝未知指令版本。沿用[指令版本 3](ucode-blocks.md)的状态布局和 134 B 上限。使用新增指令时才要求版本 4，旧镜像继续按原指令版本校验。新增指令均要求已初始化的累加器，执行前后类型相同。数值操作数使用原有的槽号、只读 CV 或小端立即数编码，必须与累加器同类型。

| 操作码（十进制） | 汇编 | 类型与执行效果 |
|---:|---|---|
| 24 | `SEL G IN1` | BOOL，G、IN1 均为位地址。G 为真时取 IN1，否则保留累加器中的 IN0 |
| 44、45 | `MIN x`、`MAX x` | INT、DINT、TIME，与 x 比较，保留较小值或较大值 |
| 46、47 | `ABS` | INT、DINT 各用一个无操作数的操作码。最小负数触发算术溢出 |
| 48 | `SEL G IN1` | INT、DINT、TIME。G 是位地址，IN1 是数值操作数，IN0 来自累加器 |
| 49 | `LIMIT MN MX` | INT、DINT、TIME。累加器为 IN。若 IN ≤ MN 返回 MN，否则返回 IN 和 MX 的较小值 |

布尔 MIN、MAX 分别用 AND、OR 实现，布尔 LIMIT 等价于 `(IN AND MX) OR MN`。这些组合无需新操作码。SEL 的参数在选择前均求值，未选中的参数也可能发生算术故障。


## 验证

[函数对照程序](../runtime/tests/functions.st)与项目自带的 matiec C 标准函数共用 1024 次输入。逐次检查 BOOL 输出及 INT、DINT、TIME 状态，包括反向限幅、嵌套调用和正负输入。最小负数另用虚拟机测试和 Linux Runtime 的 `0x35` 故障记录检查，避免在 C 参照代码中对最小有符号整数直接求负。

[跨架构测试](../runtime/tests/cortex_m0/compare.py)将同一份镜像交给 x86-64 和 QEMU Cortex-M0，比较输出与状态区 CRC。编辑器集成测试还会实际构建两份样例，并通过 SmartSim 和 Linux TCP 读取结果。运行命令见[回归说明](ucode-editor.md#回归)。
