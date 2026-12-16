# OpenPLC-X

OpenPLC-X 是基于 IEC 61131-3 的开源 PLC 开发平台。TiZi 编辑器支持 LD、ST、IL、FBD 和 SFC，可导入 Beremiz 的 PLCopen XML 项目。

**UCODE 模式是后续开发的首要方向。** 目标是让用户在编辑器中编译一次，就能把同一份 PLC 程序交给 SmartSim 和不同 CPU 上的运行时执行。当前可在 Linux 上[试跑 UCODE 样例](#在-linux-上试跑-ucode-模式)。

<img width="1584" height="1015" alt="TiZi Editor" src="https://github.com/user-attachments/assets/25d98048-7b1e-4d24-80c2-1759bfe5dbc8" />

---

[驱动管理、设备功能块与 Modbus](docs/ucode-devices.md)介绍了 SmartSim 和 Linux 的通道映射、MCU 精简库、扫描计时及 Library 插件。

## 项目组成

| 目录 | 说明 |
|------|------|
| `editor/` | TiZi 图形化 PLC 编程工具，支持简体中文和英文界面切换 |
| `runtime/` | PLC Runtime — 运行在目标硬件上的 PLC 执行核心 |
| `library/` | 第三方库（matiec 编译器源码、WAMR WebAssembly 运行时等）|
| `tools/` | UCODE 编译器、汇编器、lpc21isp 烧录工具等 |
| `docs/` | 编译、仿真、通信协议和字节码实验记录 |

---

## 编译与执行方式

| 模式 | 生成物 | 运行环境 |
|---|---|---|
| **UCODE 通用字节码** | [编辑器](docs/ucode-editor.md)将 ST、LD、FBD、IL、SFC 子集编译为 `.tzr`，也可汇编 `.tzil` | SmartSim、启用 UCODE 的 Linux Runtime 或独立 C 执行器 |
| NCC 原生代码 | GCC 生成 Linux `.so`，ARM 工具链生成 LPC824 `.bin` | 对应 CPU 和 ABI 的 Runtime |
| XCODE WebAssembly | WASI Clang 生成 WASM，封装为 `.xcode.bin` | 启用 WAMR 的 Runtime，当前参考实现为 Linux |

### UCODE 模式

UCODE（Universal Code）是 TiZi 的跨平台 PLC 字节码。Resource 是存放字节码、扫描周期和状态区需求的资源文件（`.tzr`）。

[项目编辑和文件交换](docs/ucode-batch-7.md)支持 LD、FBD 网络编号与注释。按 **Ctrl+Shift+F** 在工程中查找和替换，按 **F2** 同步重命名 POU 或变量。文件菜单可导出 PLCopen XML、导入和导出变量表 CSV。

[UCODE 部署与诊断](docs/ucode-batch-6.md)支持 Linux Runtime 在线修改、变量迁移、工程源码恢复、双槽回滚、断点续传和故障记录。首次请从 PLC 菜单选择“UCODE 部署与诊断”。SmartSim 支持从 Debugger 手动绑定 DI、DO、AI 和 AO。

[UCODE v18 与 Resource 格式 2](docs/ucode-batches-1-5.md) 增加 WSTRING、字符串函数、日期时间运算、RTC、复合返回值和多输入多输出固件块。任务配置支持多个资源、启动任务、事件任务和看门狗。在线调试时可在右侧监视页管理变量、断点和引用，查看多变量趋势并导出 CSV。

新建工程选择随附的 Linux 驱动时默认使用 UCODE，支持[多 POU 联合编译、用户函数与功能块、混合语言和多周期任务](docs/ucode-projects.md)。旧工程保留原模式。

[UCODE 在线调试](docs/ucode-online.md)支持 ST 和 IL 行断点（F9）、条件断点（Shift+F9）、单指令（F10）、扫描中间值、调用栈、扫描结束时的条件暂停、标量写入、强制、释放、趋势采样及 FBD 连线数值显示。SmartSim 和启用编辑能力的 Linux Runtime 共用同一套变量映射。LPC824 当前支持 NCC，移植评估见[固件容量测量](docs/ucode-lpc824-budget.md)。

[UCODE v17](docs/ucode-firmware.md) 支持固件功能块。打开[双实例滤波工程](editor/tests/fixtures/ucode_filter.tizi)，可在 SmartSim 中比较 `TZ_DI_FILTER` 的直通和 20 ms 滤波输出。编译和下载时会核对目标接口。

[UCODE v16](docs/ucode-loops.md) 支持动态 FOR、WHILE、REPEAT 和 EXIT。打开[循环样例](editor/tests/fixtures/ucode_loops.tizi)，可在 SmartSim 中单步验证执行结果、扫描保护和故障复位。

[UCODE v15](docs/ucode-wide.md) 支持 LINT、ULINT、LWORD、LREAL、定长数组和结构体。打开[结构体数组样例](editor/tests/fixtures/ucode_compound.tizi)可逐拍查看三个独立计数器。另可打开[状态切换样例](editor/tests/fixtures/ucode_values.tizi)，验证[枚举、STRING、DATE、TOD、DT、CASE 和固定次数的 FOR](docs/ucode-values.md)。

可按[编辑器操作说明](docs/ucode-editor.md)在 SmartSim 中单步运行自保持样例，再将同一份镜像下载到 Linux Runtime，核对程序身份并监视变量和梯形图通断。底层虚拟机支持布尔逻辑、[BYTE、WORD、DWORD 位串和 AT 地址检查](docs/ucode-bits.md)、[移位与循环移位](docs/ucode-shifts.md)、[整数余数 MOD](docs/ucode-mod.md)、[SINT、USINT、INT、UINT、DINT、UDINT 和显式转换](docs/ucode-integers.md)、[REAL 单精度运算与数值转换](docs/ucode-real.md)、TIME、条件分支、边沿、双稳态、计数器和定时器。支持[选择与数学函数](docs/ucode-functions.md) SEL、MIN、MAX、LIMIT 和 ABS。另支持[MUX 多路选择和功能块重复调用](docs/ucode-mux.md)，以及[浮点数学函数 SQRT、SIN、COS 和 EXP](docs/ucode-math.md)。[RETAIN 保持变量](docs/ucode-retain.md)支持 SmartSim 会话内重下载和 Linux Runtime 进程重启恢复。[UCODE v14](docs/ucode-capacity.md) 在完整 Linux Runtime 上支持最大 64 KiB 镜像和 8 KiB 状态区，较小的设备可独立配置两项预算。[构建报告](docs/ucode-memory.md)显示指令、初值、变量、实例和临时槽占用。编辑器在下载前[核对设备支持的指令版本、I/O 和可用容量](docs/ucode-editor.md#构建和下载前的容量检查)。可使用[标准功能块样例](docs/ucode-blocks.md)查看 ET、CV 和预置值，从 PLC 日志定位除零、溢出对应的源码。

[跨架构测试](runtime/tests/cortex_m0/compare.py)对照了[六个汇编样例](runtime/examples/)和 [19 份 ST 程序](runtime/tests/)，包括 64 位运算、结构体、日期、字符串、[嵌套循环](runtime/tests/loops.st)和[多资源调度与 Unicode](runtime/tests/modern.st)。x86-64 与 QEMU Cortex-M0 各执行 25 × 128 次扫描，3200 次输出与状态区 CRC 对照全部一致。LPC824 当前仅支持 NCC，UCODE 的真机时序和内存预算仍待验证。详见 [Resource 格式](docs/runtime-resource-v1.md)和[指令集与跨架构测试](docs/runtime-resource-r4.md)。

[UCODE 路线图](docs/ucode-roadmap.md)列出了编译器、在线调试及 LPC824、RISC-V 验证的后续工作。

### NCC 与 XCODE 模式

这两种模式下，编辑器通过 [matiec](https://github.com/beremiz/matiec) 将 IEC 程序转换为 C，可在 **Project Settings** 中按驱动能力选择目标模式。

---

## 快速开始

以下各节均从仓库根目录执行，可按目标独立选择。

### 在 Linux 上试跑 UCODE 模式

需要 Python 3、CMake、C 编译器和 OpenSSL 开发包（Debian/Ubuntu 使用 `libssl-dev`）。下面的独立构建关闭 XCODE，无需 Qt、WAMR 或 PLC 硬件。

```bash
build_dir=$(mktemp -d)
cmake -S runtime -B "$build_dir" -DTIZI_ENABLE_UCODE=ON -DTIZI_ENABLE_XCODE=OFF
cmake --build "$build_dir" --parallel
python3 tools/tizi_resource.py runtime/examples/branch.tzil -o "$build_dir/branch.tzr"
printf '10 1\n20 1\n30 1\n' | "$build_dir/tizi-resource-trace" "$build_dir/branch.tzr"
```

每行输入为逻辑时间（毫秒）和数字输入位图。[分支样例](runtime/examples/branch.tzil)保持 I0 为真，前两次扫描接通 Q0，第三次切换到 Q1。预期输出位图依次为 `1`、`1`、`2`。

### 构建 TiZi 编辑器

```bash
cmake -S editor -B editor/build
cmake --build editor/build --parallel
# macOS: open editor/build/TiZi.app
# Linux: ./editor/build/TiZi
```

Linux 直接运行时使用内嵌窗口图标。要同时安装桌面启动器和图标，可执行 `cmake --install editor/build --prefix "$HOME/.local"`，并确保桌面会话的 `PATH` 包含 `$HOME/.local/bin`。

需要 CMake 3.16+、C11、C++17 和 Qt 6（Widgets、Core、Gui、Xml、Svg、PrintSupport、SerialPort、Network、LinguistTools）。

### 在 Linux 上运行编辑器生成的程序

```bash
cmake -S runtime -B runtime/build-host -DCMAKE_BUILD_TYPE=Release -DTIZI_ENABLE_UCODE=ON
cmake --build runtime/build-host --parallel
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --port 6699
```

在 **PLC → 连接 → 新建** 中为连接命名，点击“选择”选中 TCP，再点击“设置”填写 `127.0.0.1` 和端口 `6699`。在 **PLC → 资源属性** 中选择 Linux 硬件模块和这条连接。按 `F7` 构建，按 `Ctrl+D` 连接，下载并点击 Run。也可直接输入 `tcp://127.0.0.1:6699`。详见[安装驱动与配置 PLC 连接](docs/plc-connections.md)。上述命令同时启用 UCODE、NCC 和 XCODE。串口、存储、调试和平台适配见 [Runtime README](runtime/readme.md)。

### 构建 LPC824 固件（NCC）

```bash
make -C runtime                    # 生成 runtime/firmware.bin
make -C runtime upload TTY=/dev/ttyACM0   # 确认串口和目标板后再烧录
```

### 构建 XCODE 字节码

```bash
python3 editor/tools/install_wasi_sdk.py
# Editor → Project Settings → Linux/macOS driver → XCODE → Build
# Linux 上执行编辑器构建、WAMR 及 I/O 回归：
REQUIRE_XCODE_TOOLS=1 bash editor/tests/verify_xcode_pipeline.sh
```

安装器下载并校验本机对应的 WASI-SDK 30；也可用 `WASI_SDK_DIR` 指定已有安装。LPC824 的 driver 配置仅支持 NCC。资源充足平台可集成 [XCODE 引擎](runtime/app/xcode_runner.h)，提供目标内存预算和 `SystemAPI_t` I/O 回调；PC 回归不等于真机验收。

---

## UCODE 工作流程

```text
ST / IL / LD / FBD / SFC → 公共 IR 与类型检查 → UCODE 编译器 → .tzr → SmartSim 或 Linux Runtime
.tzil 汇编文本 → UCODE 汇编器 → .tzr
```

单 POU 的部分 LD、FBD 网络可从图形直接构造 IR，其他图形程序保留 ST 中转。Linux 驱动默认生成分段镜像，同时输出构建映射和独立调试符号。详见[编译器和文件格式](docs/ucode-batches-1-5.md#5-编译器和文件格式)。

## LPC824 的 NCC 工作流程

下图的 LPC824 和 16 KB 分区仅对应 NCC，B 区末尾 256 字节保留为提交记录。XCODE 使用支持 WAMR 的目标，其容量由设备报告；不能套用 LPC824 的内存配置。

```
┌─────────────────────────────────────────────┐
│              TiZi Editor (PC)               │
│      编写 LD/ST → NCC 编译 → .bin          │
└──────────────────┬──────────────────────────┘
                   │ 通过串口下载到 B 区
┌──────────────────▼──────────────────────────┐
│           PLC Hardware (LPC824)             │
│  Flash A (0x0000, 16KB): Runtime 固件       │
│  Flash B (0x4000, 16KB): UserLogic 程序     │
└─────────────────────────────────────────────┘
```

---

## 相关链接

- [matiec IEC 61131-3 编译器](https://github.com/beremiz/matiec)
- [WAMR WebAssembly Micro Runtime](https://github.com/bytecodealliance/wasm-micro-runtime)
- [PLCopen XML 标准](https://plcopen.org/technical-activities/xml-exchange)
