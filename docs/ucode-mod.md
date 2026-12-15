# UCODE v11 整数余数 MOD

## 规则

ST 支持 `a MOD b`、`MOD(a, b)` 和 `MOD(IN1 := a, IN2 := b)`。LD 的 MOD 图元使用 IN1、IN2 和 OUT。两个操作数和结果使用相同的整数类型。v11 支持 INT 和 DINT，[v12](ucode-integers.md) 另支持 SINT、USINT、UINT、UDINT。无类型整数字面量可以从上下文推导类型。混用两种位宽时需要显式转换。中缀 MOD 与乘除法同级，从左向右结合。

| 表达式 | 结果 | 说明 |
|---|---:|---|
| 17 MOD 5 | 2 | 商向零截断 |
| -17 MOD 5 | -2 | 非零余数与被除数同号 |
| 17 MOD (-5) | 2 | 负除数不改变余数符号 |
| -17 MOD (-5) | -2 | 负被除数 |
| 17 MOD 0 | 0 | 与仓库中 matiec 生成的零除数分支一致 |
| DINT#-2147483648 MOD DINT#-1 | 0 | 使用 64 位中间量，避免 32 位商溢出 |

MOD 的零除数规则只适用于余数运算。原有 DIV 除零仍报告故障。运算不会跳过子表达式的求值。

## 编码

沿用 TZRS 格式 1、[v9 头部和初值表](ucode-retain.md)。使用 MOD 时最低指令版本为 11。操作码 84 后跟一个数值操作数。累加器保存被除数，操作数为除数，结果写回累加器。允许读取计数器 CV 作为 INT。加载器拒绝旧版本中的该操作码、越界槽、截断的立即数和非法类型。

## 验证

打开 [ST 样例](../editor/tests/fixtures/ucode_mod_st.tizi)或 [LD 样例](../editor/tests/fixtures/ucode_mod_ld.tizi)，构建后下载到 SmartSim 或支持指令版本 11 的 Linux Runtime。ST 镜像为 92 B，状态区为 14 B。LD 镜像为 106 B，状态区为 20 B。

1. I0 关闭时单步，Remainder 为 -2，WideResult 为 1。
2. 接通 I0，除数变为 0。单步后 Remainder 变为 0，WideResult 仍为 1。
3. 关闭 I0 再次单步，Remainder 恢复为 -2，无需复位。

[主机对照程序](../runtime/tests/mod.st)交替改变被除数和除数符号，覆盖零除数。测试按仓库内 matiec 的 MOD_INT 和 MOD_DINT 核对 1024 次扫描。DINT 最小值与 -1 的余数使用数学期望值单独验证，避免原生 32 位 C 表达式的未定义行为。
