# TiZi PLC Runtime

基于 NXP LPC824（ARM Cortex-M0+）的裸机 PLC 执行核心。采用 A/B 双区 Flash 架构，支持通过串口从上位机（TiZi Editor）在线更新用户 PLC 程序。

---

## 硬件平台

| 项目 | 参数 |
|------|------|
| MCU | NXP LPC824M201JDH20 |
| 内核 | ARM Cortex-M0+ @ 30MHz |
| Flash | 32KB（分 A/B 两区，各 16KB）|
| SRAM | 8KB（分 Runtime / UserLogic 各 4KB）|
| 通信 | UART（下载协议 + 调试输出）|
| I/O | DI × 4（PIO0_16~19）、DO × 4（PIO0_12~15）|

---

## A/B 双区架构

```
Flash 地址映射：
┌─────────────────────────────────┐
│  0x00000000  Runtime A  16KB    │  ← 固件本体，通常只烧录一次
│  (扇区 0-15)                    │     ARM 向量表 + BSP + PLC 调度核心
├─────────────────────────────────┤
│  0x00004000  UserLogic B  16KB  │  ← 由 Editor 通过串口动态更新
│  (扇区 16-31)                   │     NCC: UserLogic_t 接口表 + ARM 代码
└─────────────────────────────────┘

SRAM 地址映射：
┌─────────────────────────────────┐
│  0x10000000  Runtime RAM  4KB   │
├─────────────────────────────────┤
│  0x10001000  UserLogic RAM  4KB │
└─────────────────────────────────┘
```

---

## 编译模式

此目录的 LPC824 固件只支持 NCC。XCODE 引擎供资源充足的平台集成，不是 LPC824 的可选运行模式。

### NCC 模式（默认）

B 区为 `arm-none-eabi-gcc` 编译的 ARM 原生机器码。Runtime 读取 B 区起始处的 `UserLogic_t` 接口表，验证魔数后调用 `setup()` / `loop()`。

```
B 区布局（NCC）:
[ UserLogic_t 结构体 | ARM 机器码 ... ]
```

`UserLogic_t` 接口：

```c
typedef struct {
    uint32_t magic;                      // USER_LOGIC_MAGIC (0xDEADBEEF)
    uint32_t version;                    // USER_LOGIC_VERSION
    void    (*setup)(const SystemAPI_t *api);   // 初始化（调用一次）
    void    (*loop)(void);               // 每个扫描周期调用
    uint8_t  di_count;                   // 期望 DI 数量
    uint8_t  do_count;                   // 期望 DO 数量
    uint16_t scan_ms;                    // 扫描周期 ms（0 = 使用 Runtime 默认）
} UserLogic_t;
```

### XCODE 引擎（资源充足的平台）

`app/xcode_runner.h` 提供 `xcode_runner_load(image, size, api)`、`xcode_runner_loop(ms)`、`xcode_runner_shutdown()` 和 `xcode_runner_error()`。使用 WAMR 2.4.3，加载时验证镜像并分配可写副本，失败释放资源；运行异常返回 false 并停止该实例。平台调度器据此停止扫描并显示错误。

默认池为 1 MiB、执行栈 64 KiB、镜像上限 1 MiB，可通过 `XCODE_HEAP_SIZE`、`XCODE_STACK_SIZE`、`XCODE_MAX_IMAGE_SIZE` 按目标预算配置。预算不足会返回错误，不能用 LPC824 的 8 KB RAM 配置。每次扫描从 `tizi.get_di` 读取输入，扫描后通过 `tizi.set_do` 写输出；当前支持 BOOL `%IX0.n`/`%QX0.n`（桌面 driver 为 4 入/4 出），无回调或索引越界会终止扫描。宿主需提供与 driver 一致的真实 I/O 回调。

```
B 区布局（XCODE）:
[ XCODE_WASM_MAGIC 4B | wasm_size 4B | .wasm 字节码 ... ]
```

---

## 目录结构

```
runtime/
├── app/
│   ├── main.c          主循环：验证 B 区 → 调用 NCC 或 XCODE 运行器
│   ├── runtime.c       PLC 扫描调度、I/O 驱动
│   ├── xcode_runner.c  XCODE 模式：WAMR 初始化 + plc_init/plc_run 调用
│   ├── libutil.c       工具函数（字符串、内存等）
│   └── debug.c         调试输出
├── bsp/
│   ├── lpc_chip/       NXP LPC82x 官方 BSP（外设驱动）
│   └── include/        Cortex-M0+ CMSIS 头文件、裸机 libc shim
├── user_logic/         UserLogic B 区示例（NCC 模式，可独立构建）
│   ├── user_logic.c    用户 PLC 逻辑实现
│   ├── lpc824_user.ld  B 区链接脚本（基地址 0x00004000）
│   └── Makefile
├── shared_interface.h  A/B 共享协议（地址常量 + UserLogic_t + SystemAPI_t）
└── makefile            主构建脚本
```

---

## 构建

### 工具链要求

- `arm-none-eabi-gcc`（GNU Arm 嵌入式工具链）
- `arm-none-eabi-objcopy`
- `make`

### 构建 Runtime A

```bash
# NCC 模式（默认）
make

# LPC824 使用 NCC；XCODE 引擎由资源充足目标独立集成

# 查看 ELF 段大小
make dump
```

产物：
- `firmware.elf` — ELF 调试文件
- `firmware.bin` — 烧录到 Flash A（0x00000000, ≤ 16KB）

### 构建 UserLogic B（NCC 示例）

```bash
make user        # 调用 user_logic/Makefile
make user_clean
```

---

## 烧录

使用 `lpc21isp` 通过 ISP 串口烧录 Runtime A：

```bash
make upload TTY=/dev/ttyACM0
# 或
make upload TTY=/dev/ttyUSB0 115200
```

UserLogic B 通过 **TiZi Editor** 的下载功能（串口/TCP）在线更新，无需重新烧录 Runtime A。

---

## SystemAPI — Runtime 提供给 UserLogic 的系统服务

UserLogic（B 区）通过 `SystemAPI_t` 函数表访问硬件服务，不与 Runtime A 的符号链接：

```c
typedef struct {
    uint32_t (*get_tick_ms)(void);           // 系统运行毫秒数
    void     (*uart_puts)(const char *s);    // UART 输出字符串
    void     (*set_do)(uint8_t idx, bool v); // 写数字输出（DO）
    bool     (*get_di)(uint8_t idx);         // 读数字输入（DI）
} SystemAPI_t;
```

---

## XCODE 回归与目标集成

```bash
# 仓库根目录；使用 Linux WAMR 静态库编译生产引擎并验证它
python3 editor/tools/install_wasi_sdk.py
REQUIRE_XCODE_TOOLS=1 bash editor/tests/verify_xcode_pipeline.sh
```

测试覆盖真实编辑器 Build、重复加载、同实例扫描、BOOL I/O、不可变镜像、坏头部、错误导出签名、运行异常与内存不足。目标整机仍需独立移植 WAMR 平台层、调度、I/O 和下载存储；这里没有把测试 TCP 服务当成设备 Runtime。

下载协议新增 `CAPABILITIES (0x13)` 和 `VERIFY32 (0x06)`。LPC824 只报告 NCC、16 KiB 和 256 字节页；未实现能力查询的旧设备回退到同样的 NCC 限制。支持 XCODE 的平台需报告其实际容量和模式，并实现 32 位长度校验。详见 [XCODE 修复记录](../docs/editor-xcode-audit.md)。
