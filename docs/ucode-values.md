# UCODE 枚举、字符串、日历类型和控制流

## 运行样例

在编辑器打开 [ucode_values.tizi](../editor/tests/fixtures/ucode_values.tizi)，按 Ctrl+B，下载到 SmartSim，复位后单步。工程将三次循环的计算结果写入数组，再用枚举切换状态。每拍结束时 `Total` 为 12，`Idx` 为 4，`Started` 为 `2024-02-29 12:34:56.789`。

| 扫描 | Phase | LabelText | Q2 Q1 Q0 |
|---:|---|---|---|
| 1 | BUSY | Run | 011 |
| 2 | DONE | Done | 110 |
| 3 | IDLE | Idle | 010 |
| 4 | BUSY | Run | 011 |

Phase、LabelText 和 Started 使用 RETAIN。Linux Runtime 进程重启后会从上一次成功保存的状态继续运行。复位恢复声明初值。命令行可以单独构建[同一逻辑的 ST 文件](../runtime/tests/values.st)。

```sh
python3 -B tools/tizi_ucode.py runtime/tests/values.st -o /tmp/values.tzr
python3 -m json.tool /tmp/values.map.json
```

## 类型和存储

[编译器](../tools/tizi_values.py)先检查 IEC 类型，再将运算转换为现有 VM 指令。镜像继续按实际使用的指令选择版本，包含 DT 的样例使用 [v15](ucode-wide.md)。在线监视按本地映射表还原名称和数值。

| 声明 | 存储 | 语义 |
|---|---|---|
| `TYPE Stage : (Idle, Busy, Done) := Idle; END_TYPE` | INT | 从 0 开始，按声明顺序编号。无初值时取第一项。支持 `Stage#Busy` 和无歧义的 `Busy` |
| `STRING[n]` | 1 个 USINT 和向上取整的 n/4 个 UDINT | 长度按字节计算，未声明长度时为 80，范围 1～255 |
| DATE 或 `D#2024-02-29` | DINT | 相对 1970-01-01 的天数 |
| TOD 或 TIME_OF_DAY | DINT | 从当天零时起的毫秒数 |
| DT 或 DATE_AND_TIME | LINT | 相对 1970-01-01 00:00:00 的毫秒数 |

- 枚举不允许直接写入任意整数。不同枚举类型不能互相赋值。保持布局标识包含成员名和顺序，重新排序后旧保持记录会失效。PLCopen 支持命名枚举的 values/value 列表，暂不支持自定义数值编号。
- STRING 使用单引号，保留大小写，非 ASCII 字符按 UTF-8 编码。支持 IEC 美元符转义、字面量赋值、变量复制、按字节比较、LEN，以及两个字符串变量或字面量的 CONCAT。编译时按源变量声明的最大长度和字面量的实际字节数核对目标容量，空间不足时拒绝构建。比如两个 STRING[8] 拼接应准备至少 STRING[16]。暂不支持 WSTRING、任意嵌套字符串表达式及字符串切片。
- 每个字符串数据字内第一个字节占最高 8 位，末尾补零。槽本身按 VM 小端规则存储。`map.json` 的 `strings` 字段记录容量和各个数据槽。编辑器仅显示还原后的字符串。
- 日期按公历校验，支持闰日。时刻接受最多三位小数，不自动应用操作系统时区。支持赋值、比较、`CONCAT_DATE_TOD`、`DT_TO_DATE`、`DT_TO_TOD`。1970 年以前的时间也能正确拆分。此处未接入硬件时钟，暂不支持完整的日期时长运算。

## CASE、ELSIF 和 FOR

[控制流转换](../tools/tizi_control.py)将新语句编译为顺序指令和前向分支。CASE 在进入时保存选择值，可用整数或枚举变量，支持多个标签、闭区间和 ELSE。分支内改写选择变量不会触发其他分支。重叠标签、逆序范围在编译时拒绝。ELSIF 按源顺序判断，遵循 VM 的条件嵌套限制。

```st
FOR idx := 5 TO 1 BY -2 DO
    total := total + idx;
END_FOR;
```

上例依次使用 5、3、1，退出后 idx 为 -1。省略 BY 时步长为 1。小型常量循环继续在编译期展开。动态起止值、动态步长、较大的循环和 EXIT 使用 [v16 循环指令](ucode-loops.md)，与 WHILE、REPEAT 共用扫描预算。

## 验证与兼容性

编辑器使用的 matiec 会漏掉部分带长度的 STRING 声明。UCODE 预校验在临时副本中将长度标注替换为等宽空格，保留原始行列位置。最终 UCODE 编译读取原始 `project.st` 并执行长度检查。

[逐拍测试](../runtime/tests/compare_projects.py)将编辑器导出的 UCODE、matiec 本机代码和 WASI 结果对照 500 拍。参考程序用普通 STRING，三路输出使用本地 BOOL，避免依赖硬件映射。比较项包括枚举序号、三路输出、总和与循环退出值。实际在线监视、重启、复位、枚举重排分别由[协议测试](../editor/tests/protocol_test.cpp)和[下载测试](../runtime/tests/resource_download.py)覆盖。跨架构验证使用 QEMU Cortex-M0，物理设备仍需测试。
