# OpenPLC-X

基于 IEC 61131-3 标准的开源 PLC 开发平台，编译器选用 [matiec](https://github.com/beremiz/matiec)，支持 LD、ST、IL、FBD、SFC 等编程语言，兼容 PLCopen XML 格式（可导入 Beremiz 项目）。

<img width="1584" height="1015" alt="TiZi Editor" src="https://github.com/user-attachments/assets/25d98048-7b1e-4d24-80c2-1759bfe5dbc8" />

---

## 项目组成

| 目录 | 说明 |
|------|------|
| `editor/` | TiZi 图形化 PLC 编程工具，支持简体中文和英文界面切换 |
| `runtime/` | PLC Runtime — 运行在目标硬件上的 PLC 执行核心 |
| `library/` | 第三方库（matiec 编译器源码、WAMR WebAssembly 运行时等）|
| `tools/` | Resource 汇编器、lpc21isp 烧录工具等 |
| `docs/` | 编译、仿真、通信协议和字节码实验记录 |

---

## 编译与执行方式

TiZi 编辑器通过 matiec 将 IEC 程序转换为 C，再按目标驱动提供的选项编译。在 **Project Settings** 中可选择 NCC 或 XCODE。实验性的 Resource 路径使用独立命令行工具。

| 方式 | 生成物 | 运行环境 |
|---|---|---|
| NCC 原生代码 | GCC 生成 Linux `.so`，ARM 工具链生成 LPC824 `.bin` | 对应 CPU 和 ABI 的 Runtime |
| XCODE WebAssembly | WASI Clang 生成 WASM，封装为 `.xcode.bin` | 启用 WAMR 的 Runtime，当前参考实现为 Linux |
| Resource 实验字节码 | [汇编器](tools/tizi_resource.py)将 `.tzil` 转换为 `.tzr` | 显式启用 Resource 的 Linux Runtime 或独立 C 执行器 |

Resource 支持布尔逻辑、INT、DINT、TIME、条件分支、边沿、计数器和定时器。镜像上限为 4096 字节。当前 `.tzil` 是实验指令文本，编辑器和 SmartSim 尚未接入 `.tzr`。

[五个样例](runtime/examples/)在 x86-64 与 QEMU Cortex-M0 上各执行了 128 次扫描，同一份镜像的 640 次输出对照全部一致。LPC824 当前仅支持 NCC，Resource 的真机时序和内存预算仍待验证。详见 [Resource 格式](docs/runtime-resource-v1.md)和[指令集与跨架构测试](docs/runtime-resource-r4.md)。

---

## 快速开始

以下各节均从仓库根目录执行，可按目标独立选择。

### 构建 TiZi 编辑器

```bash
cmake -S editor -B editor/build
cmake --build editor/build --parallel
# macOS: open editor/build/TiZi.app
# Linux: ./editor/build/TiZi
```

需要 CMake 3.16+、C++17 和 Qt 6（Widgets、Core、Gui、Xml、Svg、PrintSupport、SerialPort、Network、LinguistTools）。

### 在 Linux 上运行编辑器生成的程序

```bash
cmake -S runtime -B runtime/build-host -DCMAKE_BUILD_TYPE=Release
cmake --build runtime/build-host --parallel
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --port 6699
```

编辑器选择 Linux 驱动，构建程序后连接 `tcp://127.0.0.1:6699`，下载并点击 Run。默认构建启用 NCC 和 XCODE。串口、存储、调试和平台适配见 [Runtime README](runtime/readme.md)。

### 在 Linux 上试跑 Resource 样例

只需 Python 3、CMake 和 C 编译器。下面的独立构建关闭 XCODE，无需 Qt、WAMR 或 PLC 硬件。

```bash
build_dir=$(mktemp -d)
cmake -S runtime -B "$build_dir" -DTIZI_ENABLE_RESOURCE=ON -DTIZI_ENABLE_XCODE=OFF
cmake --build "$build_dir" --parallel
python3 tools/tizi_resource.py runtime/examples/branch.tzil -o "$build_dir/branch.tzr"
printf '10 1\n20 1\n30 1\n' | "$build_dir/tizi-resource-trace" "$build_dir/branch.tzr"
```

每行输入为逻辑时间（毫秒）和数字输入位图。[分支样例](runtime/examples/branch.tzil)保持 I0 为真，前两次扫描接通 Q0，第三次切换到 Q1。预期输出位图依次为 `1`、`1`、`2`。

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

## 工作流程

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
