# TiZi UCODE 模式与 Resource v1 文件格式

2026-12-14。对应[调研方案](infoteam-openpcs-resource-and-ucode.md)和[待办 R1～R3](../todo/todo.md)。UCODE 表示 TiZi 的通用字节码执行模式，Resource 表示承载 UCODE 的资源文件（`.tzr`）。Linux Runtime 在独立工作进程中执行文件内的字节码。格式仍处于实验阶段，与 infoteam 的 `.pcd` 文件不兼容。

> 完整 VM 的容量和快照协议见 [UCODE v14](ucode-capacity.md)，64 位槽和保持记录见 [UCODE v15](ucode-wide.md)，循环指令和扫描保护见 [UCODE v16](ucode-loops.md)，固件接口与实例描述见 [UCODE v17](ucode-firmware.md)。

> 本页记录提交 `3a6a83c` 的基础指令和测量结果。文件头偏移 5 标识指令版本。原布尔资源仍按版本 1 加载。版本 2 加入[数值类型和控制流](runtime-resource-r4.md)，版本 3 扩展[标准功能块](ucode-blocks.md)，版本 4 加入[选择和数学函数](ucode-functions.md)，版本 5 支持[MUX 和功能块重复调用](ucode-mux.md)，版本 6 支持[REAL 与数值转换](ucode-real.md)，在指令流前增加 REAL 初值表。版本 7 支持[浮点数学函数](ucode-math.md)，沿用版本 6 的布局。版本 8 支持[位串与 AT 映射](ucode-bits.md)，在固定头后增加两字节的槽数信息，并扩展初值表。版本 9 支持[保持布局与冷暖启动](ucode-retain.md)，增加 INT、DINT 和 TIME 初值。版本 10 引入[移位和循环移位](ucode-shifts.md)，沿用版本 9 的布局。版本 11 增加[整数余数 MOD](ucode-mod.md)，布局不变。版本 12 加入[四种整数和显式转换](ucode-integers.md)，扩展槽数、保持掩码和初值表。版本 13 加入[扩展寻址](ucode-projects.md#指令-v13-与内存)，供多 POU 和较大工程使用。

## 快速验证

在仓库根目录运行以下命令。新后端默认关闭，使用独立的构建目录不会改变原来的构建配置。仅验证此原型时，可在第一条命令末尾追加 `-DTIZI_ENABLE_XCODE=OFF` 以免依赖 WAMR。

```sh
cmake -S runtime -B /tmp/tizi-resources-host -DTIZI_ENABLE_UCODE=ON
cmake --build /tmp/tizi-resources-host -j4
ctest --test-dir /tmp/tizi-resources-host --output-on-failure
python3 tools/tizi_resource.py runtime/examples/latch.tzil -o /tmp/latch.tzr
/tmp/tizi-resources-host/tizi-runtime --store /tmp/tizi-resource-demo \
    --image /tmp/latch.tzr --mode UCODE --inputs 1 --autostart
```

最后一条命令在前台启动本地服务，按 Ctrl+C 结束。`--image` 只用于本次启动。CTest 中的 `resource_download` 会使用临时目录和本机 TCP 端口，验证通过协议安装、重启自动加载和拒绝错误镜像。对目标发起下载时，需先确认 HELLO 的模式位 `0x08`，再用同一个值作为 DOWNLOAD_BEGIN 的模式。旧版设备不支持该位。下载成功后设备保持停止，需显式运行或单步。

[样例](../runtime/examples/latch.tzil)在 I0 启动时置位 M0，松开后保持，I1 停止优先。Q0 跟随 M0，Q1 延时 20 ms 接通。以 10 ms 周期从复位开始，下面是预期的逐扫描状态。

| 逻辑时间 | I0 | I1 | M0 | Q0 | Q1 |
|---:|---:|---:|---:|---:|---:|
| 10 ms | 1 | 0 | 1 | 1 | 0 |
| 20 ms | 0 | 0 | 1 | 1 | 0 |
| 30 ms | 0 | 0 | 1 | 1 | 1 |
| 40 ms | 1 | 1 | 0 | 0 | 0 |

C 单元测试可逐扫描改变输入。Linux 示例的 `--inputs 1` 保持 I0 有效，前三次单步的输出位图为 1、1、3。

## 资源布局

[生成工具](../tools/tizi_resource.py)和 [C 加载器](../runtime/core/resource.c)约定多字节字段为小端无符号数。每个文件含一个周期任务，程序从第 20 字节开始顺序执行。文件总长上限为 4096 B，包含头和 CRC。

| 偏移 | 字节数 | 定义 |
|---:|---:|---|
| 0 | 4 | ASCII `TZRS` |
| 4 | 1 | 格式版本 1 |
| 5 | 1 | 执行后端 1，布尔累加器指令 |
| 6 | 2 | 周期 1～65535 ms |
| 8 | 4 | 文件总字节数 |
| 12 | 1 | 所需 DI 数量，0～8 |
| 13 | 1 | 所需 DO 数量，0～8 |
| 14 | 1 | TON 实例槽数 N，0～8 |
| 15 | 1 | 复位时加载的 M 字节，默认 0 |
| 16 | 2 | 状态区大小，必须等于 4 + 4N |
| 18 | 2 | 保留字段，必须为 0 |
| 20 | 文件长度减 24 | 指令流，以唯一的 END 结束 |
| 文件末尾减 4 | 4 | 前面所有字节的 CRC32/IEEE，与 v2 传输 CRC 独立 |

加载时，先校验长度、格式、CRC、设备 I/O 能力、状态区预算，再遍历所有指令检查操作数和边界。加载失败不改写原 VM 和状态区。设备必须保证镜像在整个执行过程中只读，且状态区与镜像不重叠。Linux 参考目标只提供 4 路 DI 和 4 路 DO。CRC 仅检查数据完整性，不能认证来源。

## 指令与状态

`.tzil` 是 UCODE 汇编文本，每行一条指令，`#` 后为注释。它只用于验证后端，未实现完整 IEC IL 语法。位地址用 1 字节表示，I0～I7 编码 0～7，Q0～Q7 编码 8～15，M0～M7 编码 16～23。

| 操作码 | 指令 | 操作数和语义 |
|---|---|---|
| 01、02 | LD、LDN | 读一个位或其反值到累加器 |
| 03、04 | AND、ANDN | 与一个位或其反值做逻辑与 |
| 05、06 | OR、ORN | 与一个位或其反值做逻辑或 |
| 07 | XOR | 与一个位做异或 |
| 08 | ST | 将累加器写到 Q 或 M，累加器保持不变 |
| 09 | NOT | 翻转累加器，无操作数 |
| 0A | TON | 实例号 u8 和预置毫秒数 u32，累加器作 IN，结果 Q 写回累加器 |
| FF | END | 提交 Q 映像并结束本次扫描，无操作数 |

第一条必须是 LD 或 LDN。指令流不包含循环、跳转或动态分配，单次扫描的指令数受文件大小约束。Q 和 M 在扫描之间保留，扫描内读取 Q 时可见此前 ST 写入的值。复位清空 Q 和定时器状态，M 恢复指定初值。

每个 TON 实例在指令流中最多出现一次。首次看到有效输入时记录逻辑毫秒时间，达到预置时间后输出保持有效，输入无效时清除。预置范围为 0～2147483647 ms。使用 32 位无符号差值处理时钟回绕，要求扫描间隔不超过半个时钟周期范围。

状态区的前四个字节分别保存 Q、M、正在计时的位图和计时已完成的位图，后续每个定时器槽保存 4 字节开始时间。该区不含 VM 描述符、指令存储、运行栈或通信缓冲。

## 实测结果和边界

- 样例共 43 B，包括 20 B 头、19 B 指令和 4 B CRC。一个定时器的状态区为 8 B。
- [C 单元测试](../runtime/tests/resource_test.c)覆盖布尔真值表、自保持、互锁、初值、复位、计时回绕、截断、非法指令和失败后保留原状态。地址和未定义行为检查通过。
- [下载测试](../runtime/tests/resource_download.py)覆盖 65536 B 分片传输、65537 B 拒绝、CRC 和通道不兼容、单步和连续运行、重启恢复及直接加载。旧模式拒绝测试见 [core_test.c](../runtime/tests/core_test.c)。
- 启用新后端后，现有 `runtime/tests/verify_runtime.py` 的 NCC 和 XCODE 编译、TCP、伪串口、异常隔离和 Qt 客户端回归通过。
- 提交 `3a6a83c` 中 Cortex-M0+ 的独立 `resource.c` 目标文件在本机使用下列命令测得 text 897 B，data 和 bss 均为 0。这不含链接依赖、调用方提供的状态区和运行栈，不能据此推算完整固件的占用量。

```sh
arm-none-eabi-gcc -std=c11 -mcpu=cortex-m0plus -mthumb -Os -ffreestanding \
    -Wall -Wextra -Werror -Iruntime/include -c runtime/core/resource.c -o /tmp/tizi-resource.o
arm-none-eabi-size /tmp/tizi-resource.o
```

[Qt 编辑器和 SmartSim](ucode-editor.md)现可生成、下载和加载单程序 ST、LD 子集的 `.tzr`。符号表保存在 PC，v1 镜像不包含符号表，暂不支持在线修改和多任务。LPC824 分区和固件保持原样，尚未进行 ARM、RISC-V 真机验证。
