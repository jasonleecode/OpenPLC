# XCODE 字节码编译核实与修复（2026-11-04）

当前状态：下述核实发现的问题已修复并完成 Linux 回归。默认工具链可安装且本机已就绪，编辑器按 driver 限制模式，下载在擦除前查询设备能力，WAMR 引擎已修复 API/可写内存/生命周期并接入 BOOL I/O，回归使用实际编辑器和生产运行器。LPC824 明确只支持 NCC，未扩大其硬件分区。

## 修复与验证

| 问题 | 修复 | 验证 |
|---|---|---|
| 绝对路径 SDK 链接失效 | 移除旧链接，新增固定 WASI-SDK 30 的本机安装器，校验官方 SHA-256；Linux/macOS x86_64/arm64 包可选，SDK 忽略提交 | 本机 Linux 安装和编辑器默认路径构建通过；其他宿主未实测 |
| 下载容量与产物不匹配 | 编辑器构建/下载采用 driver 的模式与镜像上限；下载协议查询实际设备容量、地址、页大小和模式，校验后才 ERASE；新增 VERIFY32，避免长度超过 65535 时截断 | Qt 客户端通过本地 TCP 设备替身完成 100001 字节镜像下载/校验；超容量、非法能力、模式不匹配均在擦除前拒绝 |
| LPC824 与 XCODE 边界 | 编辑器读取 driver 的 mode；LPC824 协议只报告 NCC、16 KiB、256 字节页 | 编辑器拒绝 driver 不支持的模式；NCC 的 runtime.c/main.c ARM 编译通过 |
| WAMR API/只读缓冲/清理 | 使用当前两参数 lookup API；校验导出签名；分配可写字节码副本；集中释放模块/实例/执行栈/运行时；异常返回 false 并结束实例，保留错误原因 | 生产引擎重复加载、同实例扫描、原始缓冲不变、坏镜像/导出/运行异常/小内存失败及恢复通过 |
| I/O 接口预留未实现 | 注册 tizi.get_di/set_do 到 SystemAPI_t；生成 BOOL AT %IX0.n/%QX0.n 的存储与扫描前读入/扫描后写出；超范围/不支持地址明确拒绝 | 编辑器生成带 I/O 的字节码；生产引擎验证输入、计数状态和输出；缺回调、越界访问均失败 |
| 脚本误判与本地回归 | 替换 objdump 检查及两个 iwasm 进程方案；使用真实编辑器 Build + 生产 WAMR 引擎；缺依赖返回 77，严格模式返回 1；加入本地 CTest 入口 | 本机五套 CTest 全部通过；缺 SDK 两种退出状态分别验证；按用户要求移除 CI 工作流，仅保留本地验证 |

设备能力协议：`CAPABILITIES=0x13` 返回 16 字节 `[TZCP:4][version=1:1][flags:1][page_size:u16LE][base:u32LE][capacity:u32LE]`。flags 的位 0/1/2 分别为 NCC、XCODE、VERIFY32；`VERIFY32=0x06` 请求 `[address:u32LE][length:u32LE][crc8:1]`。旧设备 NAK 或不回应能力查询时，保守回退到 NCC/16 KiB/256 字节页。XCODE 目标须明确报告支持。能力帧非法时失败，不能回退绕过限制。

编辑器并未按板卡型号硬编码模式限制：它读取 driver。`runtime/makefile` 是既有的 LPC824 专用构建（固定 Cortex-M0+、LPC824 链接脚本）。按用户要求，已删除其中针对 `MODE=XCODE` 的显式报错检查。目标能力通过 driver 描述，移除检查不表示该 LPC824 构建已完成 XCODE 移植。

XCODE driver 同时加入去除未用段与符号的链接选项。本机镜像从核实阶段的 72～80 KB 缩小到 ST 9451、LD 9681、FBD 10261、SFC 17679 字节；带 BOOL I/O 的案例为 9675 字节。容量修复不依赖压缩后能否恰好小于 16 KB。

生产运行器默认池 1 MiB、执行栈 64 KiB、镜像上限 1 MiB，目标可通过编译宏调整。此配置只用于资源充足平台，未应用于 LPC824。真实目标还需提供 WAMR 平台层、调度、存储与物理 I/O；测试 TCP 服务仍是协议替身，不能宣称已经完成真机部署。

可重复运行：

```bash
python3 editor/tools/install_wasi_sdk.py
REQUIRE_XCODE_TOOLS=1 bash editor/tests/verify_xcode_pipeline.sh
REQUIRE_XCODE_TOOLS=1 ctest --test-dir editor/build --output-on-failure
TIZI_TCP_TEST=1 editor/build/TiZiProtocolTests tcp
```

本机五套 CTest、完整 `verify_build_pipeline.sh`、traffic 仿真通过。XCODE 每类产物通过生产引擎 3 次加载 × 100 周期扫描，带 I/O 案例额外断言输入/输出和计数状态。协议回归覆盖新旧设备、分片响应、超过 64 KiB 的校验、非法几何、容量与模式拒绝。新脚本每次在 `/tmp/tizi-xcode-*` 保留编译产物和错误日志；严格模式缺工具不能记 PASS。

## SmartSim 双后端修复（2026-11-04）

此前已通过实际 SmartSimWidget 复现：NCC/XCODE 两种项目设置均使用 gcc 编译为原生程序，WASI-SDK 路径无效也能运行。这个缺口现已修复：

- NCC：生成 C → gcc → 原生仿真进程。
- XCODE：生成 C → WASI-SDK → `.wasm` / `.xcode.bin` → 原生 JSON 通信宿主 + 生产 `xcode_runner` / WAMR。宿主不编译、链接生成的 PLC C；程序逻辑只在 WASM 实例中执行。
- 两种产物按模式分目录存放，握手报告并校验真实后端，面板显示 `NCC / Native` 或 `XCODE / WASM`。更改项目模式后必须重新下载。
- WASM 内导出调试变量元数据及类型化读写接口，BOOL/INT/DINT/REAL/LREAL 的监视、写值、强制/解除、trace、单步、暂停和复位复用现有 JSON 协议；SFC step 值可读。定位变量在初始化后绑定，XCODE BOOL 输入/输出经过生产 I/O import。
- 缺少 SDK/WAMR、驱动不支持 XCODE、镜像无效、缺调试导出和 WASM 异常会明确失败；不会回退 NCC。致命运行错误停止扫描并标记断开，普通指令错误不摧毁会话。
- 同时修复共享通信循环的 stdin 预读滞留，以及高频监视请求推迟扫描的问题。

`verify_xcode_pipeline.sh` 已加入真实 SmartSimWidget 回归：两种模式的 ST 调试操作和 I/O、LD 边沿、FBD CTU 多输出及复位、SFC traffic 步序；检查实际 WASM 镜像、缺工具链、坏镜像、运行异常和恢复。日志保留于 `/tmp/tizi-xcode-*/smartsim*`。

本次 Linux 验证通过：编辑器编译、五项 CTest（修复加载成功后的残留诊断误判后重跑 XCODE 项）、独立 FBD/traffic 原生仿真回归。最终 XCODE/SmartSim 证据目录：`/tmp/tizi-xcode-xzx4tke2/`，包含异常后的拒绝扫描、复位和再次握手记录。

SmartSim 使用带调试导出的专用字节码，不直接替代普通 Build 的发布镜像；两者复用驱动编译参数、wrapper、I/O 生成和生产引擎。当前监视仍限五种基础类型及 resource1 首个实例；TIME/STRING/无符号类型、多实例、图形在线值等仍属于 P2-04。已验证 Linux x86_64；macOS 需要提供匹配宿主架构的 WAMR 库，尚未实测。真机验证仍独立于桌面仿真。

## 初次核实记录（修复前）

以下保留最初核实的原始数据。初次核实没有修改生产实现；上述修复是后续用户授权完成的。

## 实测方法与结果

- 使用当前构建的生产对象文件链接临时 Qt 审计入口，通过 `MainWindow` 打开副本、设置 Linux/XCODE，调用与 Build 按钮相同的 `buildProject()`。没有通过重写命令行流水线替代编辑器入口。
- WASI-SDK 采用与仓库原链接同主版本的官方 [30.0 x86_64 Linux 包](https://github.com/WebAssembly/wasi-sdk/releases/tag/wasi-sdk-30)，解压至 `/tmp/openplc-xcode-audit/wasi-sdk-30.0-x86_64-linux`，通过环境变量 `WASI_SDK_DIR` 指定。归档 SHA-256：`0507679dff16814b74516cd969a9b16d2ced1347388024bc7966264648c78bfb`，与发布资源摘要一致。
- 校验 WASM 头、下载镜像小端魔数 `0x57415300`、字节码大小和载荷逐字节一致。
- 链接仓库附带的 Linux WAMR 2.4.3 静态库，加载未改动的编辑器产物；每个模块在同一个实例中调用一次 `plc_init`、连续 100 次 `plc_run`，均无异常。

| 项目 | WASM 字节数 | 镜像字节数 | 编辑器构建 / 单实例运行 |
|---|---:|---:|---|
| ST：自建 DINT 计数程序 | 72075 | 72083 | 通过 |
| LD：`native_ld_edge_scan.tizi` | 72318 | 72326 | 通过 |
| FBD：`native_fbd_fb_multi_output.tizi` | 72911 | 72919 | 通过 |
| SFC：`first_steps/traffic.tizi` | 80455 | 80463 | 通过 |

另以相同生成 C、原始 WASM wrapper 和 driver 编译选项增加测试专用 `audit` 导出，在 WASM 内读取状态作断言，四项通过：ST 连续 20 周期计数；LD 上升沿/下降沿仅触发一周期；FBD CTU 五次计数、Q/CV 与共享输出一致及复位；SFC traffic 初始步→ORANGE→延时后 RED。这是带测试探针的行为验证，与上表未改动产物的加载运行分别记录。

## 修复前已复现问题

1. **默认工具链不可用。** `editor/tools/wasm/wasi-sdk/{bin,lib,share,VERSION}` 指向 `/Users/jason/Downloads/wasi-sdk-30.0-arm64-macos/`。未配置环境变量时，真实编辑器构建报 `WASI-SDK not found`；`REQUIRE_XCODE_TOOLS=1 bash editor/tests/verify_xcode_pipeline.sh` 返回 1。临时 SDK 不等于已完成工具链分发。
2. **当前下载流程拒绝此次所有镜像。** `DownloadDialog::validateBinary()` 使用 `PlcProtocol::USER_FLASH_SIZE` 的固定 16384 字节上限，Linux driver 构建没有相同限制。真实点击下载对话框按钮，72083 字节的 ST 镜像被拒绝：`Binary is too large ... File: 72083 bytes / Limit: 16384 bytes`。发生在连接传输之前。需要按目标能力定义容量与协议，不能简单放大 LPC824 的硬件分区。
3. **目标运行器与 WAMR API 不兼容。** `runtime/app/xcode_runner.c:101–102` 传三个参数调用 `wasm_runtime_lookup_function`，仓库 WAMR 2.4.3 头文件只接受两个；编译报 `too many arguments`。此外把 Flash 的只读缓冲传给 `wasm_runtime_load` 丢弃 const，该 API 文档要求可写缓冲，需要重新设计加载和内存预算。这里没有尝试构建或验证完整 MCU 固件。
4. **既有回归脚本未可靠验收运行。** 补齐 SDK 后，`verify_xcode_pipeline.sh` 已生成字节码，但 SDK 30 的 `llvm-objdump -x` 报 `Invalid/Unsupported object file format`，脚本在运行前退出。即使越过该处，原脚本也分别启动两个 iwasm 进程调用 init/run，不能验证同一实例的连续状态；缺工具时默认退出 0，也不能当作 PASS。
5. **设备 I/O 尚未接入 XCODE host API。** 运行器明确忽略 `SystemAPI_t *api`，未注册 `get_di/set_do`。PC 字节码行为通过，不等于真实设备 I/O 闭环通过。

生产实现定位：[构建与封装](../editor/src/app/MainWindow.cpp)、[Linux driver](../editor/tests/drivers/linux/driver.json)、[WASM wrapper](../editor/tests/drivers/linux/templates/plc_wasm_main.c)、[下载校验](../editor/src/comm/DownloadDialog.cpp)、[目标运行器](../runtime/app/xcode_runner.c)。

## 本机证据与复现

现场保存在 `/tmp/openplc-xcode-audit/`：`ui_audit.cpp`/`build_ui_audit.py`（链接现有 QtTest 生产对象）、`run_module.c`（同实例加载执行）、`check_behavior.py`（WASM 行为探针）、`output/`（四类项目全部编译产物）、`*-ui.log`、`runtime-results.json`、`behavior-results.json`、`download.log`、`runtime-compile.log` 和 `existing-script.log`。临时目录不是仓库中可重复执行的正式回归。

可独立复现现有脚本与运行器的失败：

```bash
WASI_SDK_DIR=/tmp/openplc-xcode-audit/wasi-sdk-30.0-x86_64-linux \
  REQUIRE_XCODE_TOOLS=1 bash editor/tests/verify_xcode_pipeline.sh
cc -fsyntax-only -DXCODE_MODE=1 -Iruntime \
  -Ieditor/tools/wasm_linux/include runtime/app/xcode_runner.c
```

范围：Linux x86_64、Qt 6.5.3、WASI-SDK 30、WAMR 2.4.3；未验证 macOS、真机下载、完整嵌入式固件和硬件 I/O。P1-08 的软件修复已完成；真实设备 I/O 与目标移植仍归 P2-02/P2-07。
