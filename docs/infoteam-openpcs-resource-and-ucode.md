# infoteam OpenPCS 的 Resource、UCODE 与 TiZi 跨平台运行方案

调研日期为 2026-12-14。本文依据 infoteam 的 SmartPLC/embedded 产品介绍、OpenPCS 7.0 用户手册和 TiZi 仓库现状整理。文中的 TiZi 方案用于架构讨论，尚未实施。

## 1. 结论

**infoteam 确实提供了一条将用户逻辑编译成通用指令，再由各平台的 PLC 运行时执行的路径。** 关键在于分清工程中的 Resource、链接后的资源文件、文件内的执行代码，以及设备上存放它们的空间。

| 问题 | 调研结果 |
|---|---|
| Resource 是什么？ | 在 OpenPCS 工程中，它代表一个执行环境，通常对应一台 PLC 或一个微控制器，管理硬件描述、通信连接和任务。链接器还能生成对应的 `.pcd` 资源目标文件。 |
| 下载的是编译结果吗？ | 是。编译器可以生成通用的 UCODE，也可以生成特定处理器的本地机器码。链接器再把对象组织成资源。 |
| PLC 是否预留 4 KB 保存程序？ | 手册确认有资源容量限制和可配置的告警阈值。未查到 SmartPLC 统一预留 4 KB 的规定，也未证实用户可以在编辑器中直接调整设备的物理分区。 |
| ARM、x86、RISC-V 能否运行同一份逻辑？ | UCODE 的设计目标是跨平台。目标必须有兼容的虚拟机和运行时服务。本次未找到 infoteam 已交付 RISC-V 版本的官方证明。 |
| 只要不操作硬件，同一份文件就一定能运行吗？ | 还要核对资源格式、数据类型、固件功能块、内存和任务能力。含本地机器码的资源还受 CPU 和调用约定限制。 |

infoteam 在 [PLCopen 产品资料第 12 页](https://www.plcopen-japan.jp/news/pdf/PLCopen_pps_2006.pdf#page=12)中明确将 SmartPLC/embedded 描述为执行目标无关 UCODE 的虚拟机。该资料说明了设计原理，不能据此认定任意两款控制器的完整资源文件都能互换。

对 TiZi，建议保留 NCC 和现有 XCODE/WASM，先验证一套紧凑的 PLC 字节码能否满足小型 MCU 的容量、扫描周期和调试需求。最终应以**同一份文件不经重新编译，在 SmartSim 和不同设备上产生一致的逐周期结果**作为跨平台验收标准。

## 2. OpenPCS 如何从工程生成资源

### 2.1 工程中的 Resource

OpenPCS 允许一个工程包含多个 Resource。每个 Resource 有自己的名称、硬件描述、连接和任务列表。下图是一个示意工程。

```text
Project
├── Programs
│   ├── Main
│   └── TemperatureControl
├── Function Blocks
│   ├── MotorFB
│   └── AlarmFB
├── Global Variables
├── Resource_Sim
│   ├── Hardware = SmartSIM
│   ├── Connection = Simulation
│   ├── Task_1 (10 ms)  → Main
│   └── Task_2 (100 ms) → TemperatureControl
└── Resource_Device
    ├── Hardware = Embedded PLC
    ├── Connection = Serial
    └── Task_1 (10 ms)  → Main
```

同一段程序可以被用于不同的执行环境。任务配置、硬件能力或编译选项发生变化时，最终资源也可能发生变化。参见 [OpenPCS 7.0 用户手册第 33～34 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=33)。

### 2.2 编译、链接和下载

OpenPCS 7.0 手册说明，不同语言编辑器生成的代码使用指令表 IL 作为公共中间语言。编译器可以生成 UCODE 或本地代码。下图概括了各阶段的职责，省略了增量构建等细节。

```text
       LD      FBD      ST      IL      SFC
        └───────┴────────┼───────┴───────┘
                         ▼
                  公共中间语言 IL
                         ▼
                      Compiler
               ┌─────────┴─────────┐
               ▼                   ▼
             UCODE            Native Code
               └─────────┬─────────┘
                         ▼
                   ITLink 链接器
                         ▼
                 Resource 对象 .pcd
                         ▼
                     下载与加载
                         ▼
                SmartPLC 运行时与调度器
               ┌─────────┴─────────┐
               ▼                   ▼
           虚拟机解释执行       本地机器码执行
```

| 文件 | 用途 |
|---|---|
| `.obj` | 程序组织单元（POU）编译得到的目标对象 |
| `.crd` | ITLink 以 `-t` 选项链接生成的任务对象 |
| `.pcd` | ITLink 以 `-r` 选项链接生成的资源对象 |

链接资源时，ITLink 还支持通过 `-s` 加入打包的源文件，便于之后从控制器上传工程。工程源码、调试符号和执行代码各有用途。手册没有公开完整的 `.pcd` 二进制格式，也没有证明所有厂商都把整个文件原样写入 Flash。

参见 OpenPCS 7.0 手册的[编译器与链接器说明，第 119～122 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=119)和[公共中间语言与任务顺序，第 128 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=128)。

### 2.3 UCODE 与本地代码可以共存

| 优化模式 | 代码生成策略 | 使用考虑 |
|---|---|---|
| Size | 只生成 UCODE，不调用本地代码编译器 | 优先考虑体积和可移植性 |
| Normal | 允许混合 UCODE 和本地代码 | 兼顾调试与执行性能 |
| Speed | 要求应用各部分均能编译成本地代码，否则报错 | 优先考虑执行速度 |

手册还举例说明，循环任务可采用 UCODE，定时或中断任务可用本地代码。UCODE 虚拟机能够进行部分运行时检查，某些调试能力仅在 UCODE 下提供。对具体工程，应同时测量执行时间、任务切换延迟和抖动。

参见 [OpenPCS 7.0 手册第 126～130 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=126)。

## 3. 一份字节码如何跨 CPU 执行

### 3.1 由虚拟机定义指令和数据语义

假设用户编写了以下 ST 程序。

```iecst
PROGRAM Main
VAR
    A : INT;
    B : INT;
    C : INT;
    Q : BOOL;
END_VAR

C := A + B;
Q := C > 100;
END_PROGRAM
```

可以把变量安排在一块由运行时分配的数据区中。

| 变量 | 类型 | 字节偏移 | 大小 |
|---|---|---:|---:|
| A | INT | 0 | 2 B |
| B | INT | 2 | 2 B |
| C | INT | 4 | 2 B |
| Q | BOOL | 6 | 1 B |

假设采用栈式虚拟机，编译结果可以表示为以下指令。这里的助记符和偏移量仅用于说明原理，未对 infoteam 的真实指令编码作出假设。

```text
LOAD_INT      0
LOAD_INT      2
ADD_INT
STORE_INT     4
LOAD_INT      4
PUSH_INT      100
GT_INT
STORE_BOOL    6
END
```

各平台只需实现相同的取数、加法、比较和写回规则。资源记录变量偏移，运行时决定数据区的实际地址。CPU 指令集、物理地址和宿主指针宽度都可以留在平台实现中。

```text
                   同一份通用字节码
             ┌────────────┼────────────┐
             ▼            ▼            ▼
          ARM VM        x86 VM      RISC-V VM
             │            │            │
          MCU 驱动      Linux 驱动    MCU 驱动
```

要让结果一致，TiZi 还需明确固定宽度类型、字节序、整数溢出、除零、浮点行为、时间单位、冷暖启动和任务顺序。即使程序没有 I/O，目标缺少某个数据类型或固件功能块仍会影响运行。OpenPCS 的相关诊断见[手册第 364～365 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=364)。

### 3.2 用过程映像隔离硬件差异

涉及实际 I/O 的逻辑也可以做到跨平台。以开关控制为例，程序只使用逻辑地址。

```iecst
VAR
    Start AT %IX0.0 : BOOL;
    Stop  AT %IX0.1 : BOOL;
    Motor AT %QX0.0 : BOOL;
END_VAR

Motor := Start AND NOT Stop;
```

| 逻辑地址 | STM32 示例 | LPC824 示例 | Linux 示例 | SmartSim 示例 |
|---|---|---|---|---|
| `%IX0.0` | PA0 | PIO0_0 | GPIO17 | 虚拟开关 0 |
| `%IX0.1` | PA1 | PIO0_1 | GPIO18 | 虚拟开关 1 |
| `%QX0.0` | PB0 | PIO0_8 | GPIO22 | 虚拟指示灯 0 |

表中引脚仅为映射示例。建议在扫描边界统一读写过程映像。

```text
读取硬件输入 → 更新 %I → 执行到期任务 → 提交 %Q → 写入硬件输出
     ▲                                                    │
     └──────────────── 等待下一扫描周期 ──────────────────┘
```

CAN、Modbus、PWM 和 ADC 等服务可通过版本化的固件功能块接口提供。加载时核对功能编号、接口版本和可用通道。如果目标缺少所需服务，应在进入运行状态前报告具体原因。

## 4. 4 KB 存储区如何理解

OpenPCS 的链接器诊断 L14009 表示资源估算大小超过 PLC 内存上限，L14010 表示达到配置的告警阈值。编辑器可按剩余内存百分比设置告警。两项设置分别涉及设备容量和开发阶段提醒，不能据此推断物理 Flash 分区能在编辑器中调整。

参见 [OpenPCS 内存告警选项，第 41 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=41)和[链接器诊断，第 364 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=364)。手册[第 185 页](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS%20software%20user%20manual.pdf#page=185)出现的 4 KB 属于单个 POU 的数据声明限制，不能作为整个资源区大小的证据。使用 OpenPCS 的 [GCAN-GT-410 手册第 21 页](https://gcanbus.com/wp-content/uploads/2021/12/gcan410.pdf#page=21)则标注了 32 MB 程序 Flash，该指标也不能直接等同于单个资源的可用容量。

对 MCU 方案，应分开管理三笔预算。

| 预算 | 存放内容 | 主要限制 |
|---|---|---|
| 固件 Flash | 虚拟机、调度器、通信、标准功能块、平台驱动 | 设备固件能否放下 |
| 用户 Flash | 资源头、指令、常量、初始值、提交记录 | 下载镜像能否完整保存 |
| 运行 RAM | 输入输出映像、变量、功能块实例、栈和通信缓冲 | 最大运行状态能否容纳 |

例如在 32 KiB Flash 上，可以试验给固件分配 28 KiB，给用户资源分配 4 KiB。虚拟机直接从 Flash 取指，RAM 中只保存可变状态和执行所需的工作区。这个布局是 TiZi 的候选方案，尚未验证可行性。

```text
Flash 32 KiB                       RAM 8 KiB
┌────────────────────────┐         ┌────────────────────────┐
│ Runtime、VM、驱动       │         │ Runtime、通信、系统栈   │
│ 标准功能块、调度、调试   │ 28 KiB  │ 过程映像等              │ 4 KiB
├────────────────────────┤         ├────────────────────────┤
│ Resource 与提交信息     │  4 KiB  │ 变量、实例状态、VM 栈    │ 4 KiB
└────────────────────────┘         └────────────────────────┘
```

如果沿用当前 LPC824 的 256 B 提交记录，4 KiB 分区最多剩下 3,840 B 容纳镜像，指令区还需扣除资源头、常量和表项。调整分区必须同步核对链接脚本、擦除扇区、下载容量和启动校验。

## 5. TiZi 当前实现与差距

### 5.1 已有编译与执行路径

```text
TiZi Editor → IEC 代码生成 → matiec / iec2c → C
                                             ├─ NCC   → GCC / ARM GCC → .so / .bin
                                             └─ XCODE → WASI Clang    → .xcode.bin
                                                                           ↓
                                                                      WAMR 执行
```

| 能力 | 当前实现 |
|---|---|
| 工程构建 | [MainWindow.cpp](../editor/src/app/MainWindow.cpp) 组织 IEC 编译、C 代码生成和目标工具链调用 |
| 仿真 | [smartsim.cpp](../editor/src/sim/smartsim.cpp) 有独立构建路径，XCODE 仿真使用共享解释器封装 |
| 字节码执行 | [xcode_runner.c](../runtime/app/xcode_runner.c) 校验镜像头，加载 WASM 模块，调用 `plc_init` 和 `plc_run` |
| I/O 绑定 | [XcodeIo.h](../editor/src/core/compiler/XcodeIo.h) 为支持的 BOOL 地址生成扫描边界读写和宿主接口 |
| 下载与调试 | [Runtime v2 协议](runtime-v2.md) 提供能力查询、镜像容量、分片下载、CRC、调试符号和变量快照 |
| 平台适配 | [Runtime 说明](../runtime/readme.md) 记录 Linux 的 NCC/XCODE 路径和 LPC824 的 NCC 路径 |

TiZi 的 NCC 已覆盖本地机器码路线。XCODE/WASM 与 UCODE 都通过虚拟机执行可移植代码，二者格式和指令集不同。当前 SmartSim 和设备仍有独立的构建流程，共用解释器源码还不足以证明同一个下载镜像已能跨平台复用。

### 5.2 当前 XCODE 的资源开销

[xcode_runner.c](../runtime/app/xcode_runner.c) 默认设置 1 MiB WAMR 内存池、64 KiB 执行栈参数和 1 MiB 镜像上限。这些是当前工程的配置值，不能当作 WAMR 的最低需求，也不能直接相加作为峰值 RAM。

以下数据取自调研时工作区已有的 `editor/build/output/<工程>/plc_program.xcode.bin`，没有重新构建。文件大小可能随工具链、优化选项和调试信息变化。

| 工程 | XCODE 文件大小 |
|---|---:|
| XcodeRegression_ST | 11,299 B |
| First_Steps | 14,330 B |
| XcodeRegression_LD | 14,974 B |
| XcodeRegression_FBD | 15,820 B |
| traffic_lights | 28,960 B |

其中 XcodeRegression_ST、First_Steps 和 traffic_lights 的 WASM 模块均声明初始线性内存为 2 页。按 [WebAssembly 核心规范](https://www.w3.org/TR/2026/CRD-wasm-core-2-20261013/)每页 64 KiB 计算，三个模块均要求 128 KiB 的初始线性地址空间。该值与文件大小、运行时实际峰值 RAM 分属不同指标。

### 5.3 LPC824 的现状

根据 [shared_interface.h](../runtime/shared_interface.h) 和 [LPC824 平台实现](../runtime/platforms/lpc824/main.c)，当前分区如下。

| 存储空间 | 总量 | Runtime A | UserLogic B |
|---|---:|---:|---:|
| Flash | 32 KiB | 16 KiB | 16 KiB，其中 256 B 保存提交信息 |
| RAM | 8 KiB | 4 KiB | 4 KiB |

当前用户镜像上限为 16,128 B。这里已有的 4 KiB 指用户 RAM，用户程序存储在另一块 Flash 中。LPC824 当前使用 NCC，本次没有在真机上运行 WASM 或新字节码。

## 6. TiZi 候选方案

### 6.1 统一资源容器，保留多种执行后端

```text
            LD / FBD / ST / IL / SFC
                        ↓
           类型、语义、符号和图形节点映射
                        ↓
                    带类型的 IR
          ┌─────────────┼─────────────┐
          ▼             ▼             ▼
         NCC       PLC 专用字节码      WASM
          └─────────────┼─────────────┘
                        ▼
                  TiZi Resource
                        ↓
                下载、校验与加载
                        ↓
         任务调度、执行后端、标准功能块、调试
                        ↓
                  过程映像与平台接口
          ┌─────────────┼─────────────┐
          ▼             ▼             ▼
       SmartSim       Linux       MCU / RTOS
```

建议首先让每个资源声明一种执行后端。混合执行可在基本兼容性和性能得到验证后再评估。以下是 TiZi 的候选字段，未定义具体偏移，也不代表 infoteam 的私有文件格式。

| 资源内容 | 建议用途 |
|---|---|
| 文件头、格式版本、大小、校验值 | 识别格式，校验完整性和各段边界 |
| 后端、指令集版本、所需功能 | 校验设备执行能力，本地代码额外声明架构和 ABI |
| 任务与程序入口表 | 记录周期、优先级、执行顺序和入口 |
| 指令区、常量区、初始化数据 | 保存执行内容和冷启动初值 |
| 内存需求 | 声明变量、实例、保留区、调用栈和操作数栈上限 |
| 逻辑 I/O 和固件功能块依赖 | 按设备能力绑定通道和服务 |
| 构建标识、符号和源位置映射 | 关联在线变量、画布节点及源码，详细调试表可按构建标识保存在编辑器侧 |
| 可选工程归档 | 支持从设备上传工程，容量紧张时省略 |

### 6.2 紧凑指令和常用功能块

对于简单梯形图，累加器式指令可作为第一轮体积实验。

```text
       Start        Stop          Motor
───────| |──────────|/|───────────( )────
```

| 示例指令 | 假设编码 | 大小 |
|---|---|---:|
| `LD IX0.0` | `01 00 00` | 3 B |
| `ANDN IX0.1` | `04 01 00` | 3 B |
| `ST QX0.0` | `08 00 00` | 3 B |
| `END` | `FF` | 1 B |
| 合计 | 仅指令流 | 10 B |

这只是编码示例。若平均每条基础指令占 3～4 B，4 KiB 的裸指令空间理论上约能存放千条指令。评估真实工程时应统计完整镜像大小、运行 RAM 和最坏扫描时间。

对于定时器，可将算法编入 Runtime。资源只需描述功能块、实例和参数。

```iecst
TON_1(IN := Start, PT := T#5S);
Motor := TON_1.Q;
```

100 个 TON 实例可以共享一份算法，但需要各自独立的状态。运行时应统一计时基准、复位和重启语义。编译器应在下载前报告所有实例占用的 RAM。

### 6.3 三种后端的取舍

| 维度 | NCC | 现有 XCODE/WASM | 候选 PLC 专用字节码 |
|---|---|---|---|
| CPU 可移植性 | 需按目标构建 | 需要兼容引擎和宿主接口 | 需要兼容解释器和功能块 |
| 执行性能 | 原生执行，适合性能敏感任务 | 取决于引擎与配置 | 需要实测解释开销和抖动 |
| 内存 | 受链接布局和程序影响 | 当前配置超出 LPC824 预算 | 可尝试直接从 Flash 取指和静态分配 |
| 调试 | 依靠生成代码和符号接口 | 依靠模块导出与引擎 | 可设计指令步进、执行预算和源码映射 |
| 工程成本 | 已有，需维护目标工具链 | 已有，需移植和配置引擎 | 新增编译后端、指令规范、验证器和解释器 |

专用虚拟机的主要成本是长期维护语言语义和兼容性。数组、字符串、复杂类型、函数调用、溢出、异常和在线修改都需要明确规则。仅凭简单梯形图的编码大小，尚不足以决定全面采用新后端。

## 7. 建议的验证顺序

1. **定义 Resource 最小格式。** 明确版本、后端、任务、代码、变量初值、RAM 需求、功能依赖和校验规则。复用现有下载协议，确认旧设备能明确拒绝不支持的镜像。
2. **实现最小虚拟机原型。** 先覆盖 BOOL、INT、DINT、TIME、逻辑与算术、比较跳转、基本 I/O、TON/TOF/TP、CTU/CTD 和上下沿检测。用相同样例比较累加器式、栈式和寄存器式设计。
3. **逐步接入统一 IR。** 从一小组 ST 和 LD 样例开始，保留图形节点到指令范围的映射。用现有 NCC/XCODE 执行结果交叉检查，再扩展 FBD、IL 和 SFC。
4. **让 SmartSim 和设备加载同一份文件。** 编译一次，记录镜像哈希。固定输入序列和逻辑时钟，逐周期对比输出、变量、定时器和计数器状态。检查目标不兼容、镜像损坏、指令越界和执行超时的处理。
5. **在 LPC824 上测量，再扩展到 RISC-V。** 记录固件尺寸、用户镜像大小、峰值 RAM、最坏扫描时间和抖动。验证断电重启、下载中断和容量边界。评估改分区对现有 NCC 设备的影响后再决定是否采用。

### 首轮 LPC824 可行性目标

| 指标 | 候选目标 |
|---|---|
| 固件 Flash | ≤ 28 KiB，包含通信、调试、驱动和解释器 |
| 用户 Flash | 4 KiB，包含资源及提交信息 |
| Runtime RAM | ≤ 4 KiB，计入系统栈和通信缓冲 |
| 用户 RAM | ≤ 4 KiB，计入实例和 VM 工作区 |
| 动态分配 | 优先静态分配，扫描期间不申请堆内存 |
| 下载方式 | 修改用户逻辑后只更新资源，保持兼容固件不变 |
| 跨平台一致性 | 先验证 SmartSim 与 ARM，再增加 RISC-V |

上述指标均待实测。下一步最有价值的实验是选用一段布尔自保持逻辑、一段带定时器的程序和一段含分支及算术的 ST 程序，比较三种指令模型的完整镜像体积、峰值 RAM、最坏扫描时间和调试映射成本，再决定指令集和分区大小。
