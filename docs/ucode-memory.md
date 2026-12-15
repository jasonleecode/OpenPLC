# UCODE 构建报告与内存布局

选择 UCODE 并执行 Build 后，在构建控制台查看镜像、状态区、槽位和剩余空间。更详细的记录在 `plc_program.map.json` 的 `memory` 对象中。映射文件保存在编辑器端，下载仍只需要 `.tzr`。以下规则适用于 Resource 格式 1、指令版本 1～15。

## 读取报告

以 [ST 数学函数程序](../runtime/tests/math.st)为例，在仓库根目录执行下面的命令，模拟 4 KiB 程序分区预留 256 B 的目标。

```sh
python3 -B tools/tizi_ucode.py runtime/tests/math.st -o /tmp/math.tzr --partition-bytes 4096 --reserved-bytes 256 --state-limit 134
python3 -m json.tool /tmp/math.map.json
```

| 项目 | 占用 | 如何核对 |
|---|---:|---|
| 镜像 | 143 B | 20 B 头部 + 28 B REAL 初值 + 91 B 指令流 + 4 B CRC |
| 指令中的常量 | 28 B | 已包含在 91 B 指令流中 |
| 镜像剩余空间 | 3697 B | 4096 − 256 − 143 |
| 状态区 | 34 B | 6 B 固定区 + 24 B 用户变量 + 4 B 表达式临时槽 |
| 状态区剩余空间 | 100 B | 134 − 34 |
| REAL 槽位 | 7/8 | F0～F5 给用户变量，F6 是可复用的临时槽 |

镜像和状态区各有独立上限，槽位数量也可能先达到上限。例如 [LD 数学样例](../editor/tests/fixtures/ucode_math_ld.tizi)只使用 38 B 状态区，但三个用户 REAL 变量和五个图元结果已占满八个 REAL 槽。此时新增 REAL 变量会自动使用[指令 v13 的扩展寻址](ucode-projects.md)，旧目标会报告版本不兼容。

## 驱动预算

目标驱动可在 `compiler.ucode` 中配置如下字段。下表给出的分区和预留大小用于演示。Linux 的默认驱动没有物理程序分区，省略这两项。

| 字段 | 示例 | 含义 |
|---|---:|---|
| `max_image_bytes` | 4096 | 驱动允许的最大完整镜像 |
| `partition_bytes` | 4096 | 可选，包含预留区的程序分区总长 |
| `reserved_bytes` | 256 | 可选，分区内的提交记录或其他保留空间，默认 0 |
| `max_state_bytes` | 134 | 可交给 VM 的状态缓冲区大小 |

镜像预算取驱动上限、当前格式上限 65536 B 和分区可用大小三者的最小值。只有声明分区时才参与第三项比较，非零预留必须小于分区总长。若驱动已将 `max_image_bytes` 设为 3840，报告仍按 3840 计算，不重复扣除预留。完整镜像已含文件头、初值与 CRC。状态区预算取驱动上限与当前 VM 上限 8192 B 的较小值。最高指令版本低于 14 时仍限制为 4096 B 镜像和 134 B 状态区。手动选择镜像也执行驱动检查，连接后还需通过[设备能力协商](runtime-v2.md#ucode-下载前能力协商)。

## 映射文件字段

`memory.image` 和 `memory.state` 均有 `used_bytes`、`limit_bytes`、`free_bytes`，另用 `target_limit_bytes` 和 `format_limit_bytes` 记录驱动及当前实现的上限。顶层的 `image_bytes`、`state_bytes` 保持兼容。

- `image` 中 `header_bytes`、`initial_bytes`、`code_bytes`、`crc_bytes` 相加得到镜像大小。版本 1～7 的头部为 20 B，版本 8 的头部为 22 B，版本 9～11 为 46 B，[版本 12](ucode-integers.md) 为 52 B，版本 13 为 64 B，[版本 14](ucode-capacity.md) 为 68 或 440 B，[版本 15](ucode-wide.md) 和[版本 16](ucode-loops.md) 为 72、444 或 572 B。初值表为每个 REAL 槽保存 4 B，并按[位串布局](ucode-bits.md)为每个 B、UW、UD 槽分别保存 1、2、4 B，含临时槽。从 v9 起还为 W、D、MS 槽分别保存 2、4、4 B。v12 追加 SI、USI、UI、UDI 的初值，每槽分别为 1、1、2、4 B。M0～M7 初值位于头部，v13 的扩展 M 位初值放在初值表末尾。指令内的 `inline_literal_bytes` 包含数值立即数载荷、定时器 PT、计数器 PV 和 MUX 的布尔常量字节。分支目标、索引和地址仍按指令开销计算。
- `memory.retain` 记录保持变量列表、布局标识、数据长度和完整[保持记录](ucode-retain.md)长度。保持变量已经计入状态区，记录保存在平台独立存储中。
- `state.fixed_bytes` 是 Q、M、定时器标志和历史位的总字节数，包含 v13 扩展 M 位。加上 `allocated_bytes` 中的用户变量 `variables`、功能块实例 `instances`、图形中间变量 `graph` 和表达式临时槽 `scratch` 才得到状态区总长。
- `state.m_bits` 分别统计各用途占用的 M 位。M 字节已计入固定区。SR 和 RS 的实例与 Q1 共用一个位。CTUD 的下降计数边沿历史占一个 E 位，CV 与计数器 C 槽共用存储。多次调用同一实例时，保存最近 PT、PV 的动态槽计入实例。
- `state.banks` 记录各类槽的使用数、容量及地址用途。按实际地址去重，例如只映射 M7 就只占一个 M 位。复用同一临时槽的多条指令也只计一次。图形编译器用声明标记区分生成的变量，用户自定义的 `TIZI_` 前缀不会误计为图形开销。

## 状态区字节顺序

`state.layout` 按下表记录各段的 `offset` 与 `bytes`。偏移从状态缓冲区起点按字节计数，连续存放，无额外对齐填充。多字节数据采用小端序，位号从最低位开始。输入 I 由扫描调用方传入。

| 顺序 | 段 | 大小 |
|---:|---|---:|
| 1 | Q、M | 各 1 B |
| 2 | timer_flags | 两张位图，每张至少 1 B，每 8 个定时器占 1 B |
| 3 | T，定时器起始时间 | 每槽 4 B |
| 4 | history，E 与计数器边沿历史 | 指令版本 1 为 0 B，版本 2～13 为 2 B，v14 每张位图至少 1 B，按各自槽数向上取整 |
| 5 | C、W，计数器当前值与 INT | 每槽 2 B |
| 6 | D、MS、F，DINT、TIME 与 REAL | 每槽 4 B |
| 7 | B、UW、UD，BYTE、WORD 与 DWORD | 每槽分别为 1、2、4 B |
| 8 | SI、USI、UI、UDI | 每槽分别为 1、1、2、4 B |
| 9 | LI、ULI、LW、LF | v15 起，每槽 8 B |
| 10 | extra_m，M8～M127，v14 扩展至 M231 | 每 8 位 1 B，向上取整 |

当前累加器 VM 的表达式中间结果存放在临时槽，`operand_stack_bytes` 为 0。固件原生调用栈、VM 描述符和通信缓冲区需要单独预算。`native_stack_bytes` 为 null，表示编译器无法从字节码推算固件栈高水位。可参考 [Cortex-M0 仿真测量](ucode-math.md#cortex-m0-仿真测量)，实际硬件仍需测量。
