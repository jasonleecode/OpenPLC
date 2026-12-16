# TiZi Runtime v2

[设备与精简运行时](../docs/ucode-devices.md)涵盖 Linux Modbus TCP 服务端、RTU 从站、扫描统计及独立 MCU 静态库。

Runtime 已拆为平台无关核心、执行后端和平台适配层。它不依赖 RT-Thread：Linux 使用 POSIX，LPC824 使用裸机主循环；其他 MCU/RTOS 可以实现同一组 `TzEngine` / `TzPlatform` 回调。

**UCODE 模式是运行时后续开发的首要方向。** 当前通过 `-DTIZI_ENABLE_UCODE=ON` 启用，默认构建仍使用 NCC 和 XCODE。见 [Resource 文件格式](../docs/runtime-resource-v1.md)和 [UCODE 指令与跨架构验证](../docs/runtime-resource-r4.md)。

| 平台 | UCODE | NCC | XCODE | 通信与验证 |
|---|---|---|---|---|
| Linux | `.tzr` 字节码 | GCC `.so`，ABI v2 | WAMR 执行 `.xcode.bin` | TCP 和 POSIX 串口，UCODE 已通过 TCP 下载测试 |
| QEMU Cortex-M0 | 独立 C 执行器 | — | — | 与 x86-64 逐周期对照输出，仅验证执行内核 |
| LPC824 | 待移植 | ARM UserLogic B，ABI v2 | 当前资源配置不适用 | 硬件 UART，A/B 交叉编译完成，待真机验收 |
| 其他 MCU / RTOS | 待验证 | 需适配目标 ABI | 需移植 WAMR | 需适配平台接口 |

## 运行 UCODE 程序

Linux 启用 UCODE 时需要 OpenSSL 的 libcrypto 开发包，用于对已加载镜像计算 SHA-256。可直接下载[编辑器从 ST 或 LD 构建的镜像](../docs/ucode-editor.md)。下方示例演示命令行汇编方式。

在仓库根目录执行以下命令。需要 Python 3，测试中的下载回归需要本机 TCP 权限。

```sh
build_dir=$(mktemp -d)
cmake -S runtime -B "$build_dir" -DTIZI_ENABLE_UCODE=ON -DTIZI_ENABLE_XCODE=OFF
cmake --build "$build_dir" --parallel
ctest --test-dir "$build_dir" --output-on-failure
python3 tools/tizi_resource.py runtime/examples/latch.tzil -o "$build_dir/latch.tzr"
"$build_dir/tizi-runtime" --store "$build_dir/store" --image "$build_dir/latch.tzr" --mode UCODE --inputs 1 --autostart
```

最后一条命令在前台启动服务。样例输入 I0 保持有效，Q0 首次扫描时接通，Q1 在 20 ms 后接通。按 Ctrl+C 退出。若要同时启用 XCODE，配置时将 `TIZI_ENABLE_XCODE` 设为 `ON`。

旧脚本可继续使用 `--mode RESOURCE` 和 `-DTIZI_ENABLE_RESOURCE=ON`。同时指定两个构建选项时以 `TIZI_ENABLE_UCODE` 为准。已有 `.tzr` 文件无需重新汇编。

- 通过 v2 协议下载前检查 HELLO 的 `0x08` 模式位。支持[下载前能力协商](../docs/runtime-v2.md#ucode-下载前能力协商)的目标在 CAPABILITIES 中置位 `0x10`，命令 `0x36` 返回实际可用的指令版本、镜像和状态区容量。Linux [UCODE v17](../docs/ucode-firmware.md) 支持通过 `0x3b` 查询固件接口，预算为 65536 B 镜像和 8192 B 状态区。加载器会校验资源格式、指令、状态区需求和 I/O 能力。
- 通过协议安装后需显式运行。当前支持复位、单扫描、镜像身份核对、扫描快照、[标量编辑和强制](../docs/ucode-online.md)、[功能块与算术故障定位](../docs/ucode-blocks.md)、[指令版本 4 的选择与数学函数](../docs/ucode-functions.md)、[指令版本 5 的 MUX 与功能块重复调用](../docs/ucode-mux.md)、[指令版本 6 的 REAL 与数值转换](../docs/ucode-real.md)和[指令版本 7 的浮点数学函数](../docs/ucode-math.md)。Qt 和 SmartSim 复用 PC 上的符号表，支持 ST 和 IL 的普通断点和条件断点、单指令、暂停工作区快照与扫描结束条件。编辑器通过源码映射还原调用栈。
- 若配置时检测到 `arm-none-eabi-gcc` 与 `qemu-system-arm`，CTest 会额外运行 Cortex-M0 输出对照。可用 `ctest --test-dir "$build_dir" -N` 查看已注册的测试。

## 在 Linux 上运行 NCC 和 XCODE 程序

在仓库根目录：

```sh
cmake -S runtime -B runtime/build-host -DCMAKE_BUILD_TYPE=Release
cmake --build runtime/build-host -j4
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --port 6699
```

默认同时支持 NCC 和 XCODE。CMake 从 `editor/tools/wasm_linux` 读取 WAMR SDK，其他位置使用 `-DWAMR_ROOT=/path/to/sdk`。缺少 WAMR 时构建明确失败；使用 `-DTIZI_ENABLE_XCODE=OFF` 可关闭 XCODE，UCODE 开关独立生效。

编辑器选择 Linux driver、NCC 或 XCODE，保存并 Build，连接 `tcp://127.0.0.1:6699`，Download 后 Run。Linux NCC 现在生成可加载的 `plc_program.so`，由 Runtime 负责扫描周期和在线控制。它不再生成独立忙循环进程；SmartSim 仍走自己的仿真构建链路。

也可直接加载文件：

```sh
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --image /path/plc_program.so --mode NCC
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --image /path/plc_program.xcode.bin --mode XCODE
```

`--image` 是本次启动加载；通过 Download 安装的程序保存在 `--store/program.bin`，下次自动加载。默认加载后保持停止；`--autostart` 显式启动。一个存储目录只允许一个 Runtime 实例。

串口服务与 TCP 共用核心和程序，最多一个控制会话：

```sh
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --serial /dev/ttyUSB0 --baud 115200
```

两端使用独立串口设备和交叉连线；编辑器 URI 为 `serial:///dev/ttyUSB1?baud=115200`。支持 9600/19200/38400/57600/115200，8N1、无流控；设备失联后服务端周期重开端口。

默认仅监听回环地址。监听非回环地址需设置 `TIZI_ACCESS_TOKEN`，客户端 URI 通过 `?token=...` 提供 URL 编码的口令。口令不是 TLS；远程链路应置于可信网络或加密隧道。下载的原生代码与 Runtime 同一信任等级，工作进程隔离用于故障恢复，不是安全沙箱。

Linux 参考 I/O 为 4 路 DI/DO，`--inputs 0x1` 设置虚拟输入位。`--inputs 1,0,0,3,0` 按成功扫描次数依次重放，序列结束后保持最后一项。最多 256 项，每项为 0～15 的位图。复位或安装新程序后从头开始。真实电气 I/O 接入平台回调；不能把此参考输入当成已经驱动 Linux GPIO。LPC824 的回调直接连接板级 GPIO。当前生成器绑定 BOOL `%IX0.0..3` / `%QX0.0..3`，超出范围或其他未实现 AT 地址明确拒绝构建。

## 执行、故障与存储

- 共享核心负责运行、暂停、停止、复位、单扫描、扫描边界条件、逻辑时钟和超期统计。UCODE 使用镜像头中的周期，NCC 和 XCODE 使用 matiec 的 `common_ticktime__`。周期范围为 1–65535 ms。
- 暂停/停止冻结 PLC 逻辑时间；单扫描完成时推进一个周期，UCODE 指令暂停期间保留本拍已采样的输入；运行漏过周期时按实际调度间隔推进时间并报告超期。包装层处理 32 位系统 tick 回绕。
- 停止、暂停和故障清零物理输出。变量保留到 Reset；Reset 清除强制/条件、重建程序初始状态并保持停止。
- Linux 的 UCODE、NCC 和 XCODE 均在受监督的工作进程中执行。默认单次调用看门狗 200 ms，可用 `--watchdog-ms` 调整（1–2000）。崩溃、字节码陷阱和死循环不会带走 TCP/串口服务；状态进入 Fault，可 Reset 或重新下载。
- 下载必须经过会话、模式/格式/容量检查、顺序写入、整镜像 CRC32、实际加载验证。Linux 使用临时文件、文件同步、原子替换和目录同步；坏镜像、CRC 错误和未提交下载不会覆盖已有程序。
- Linux 的 [UCODE v9](../docs/ucode-retain.md) 将标量 RETAIN 保存到 `--store` 下的 `retain.bin`，兼容布局可在进程重启后恢复。Reset 清除该记录。保持值变化时同步写盘，耗时计入扫描和看门狗。NCC、XCODE 及真机断电保持仍待验证。

## LPC824

```sh
make -C runtime
make -C runtime user
```

`runtime/makefile` 仅负责 LPC824 NCC 固件；Linux Runtime 使用上面的 CMake 构建。

- Runtime A：Flash 16 KiB，RAM 4 KiB，链接器至少保留 1 KiB 栈。
- UserLogic B：Flash 可下载 16128 字节；末尾 256 字节作为提交记录。RAM 保留顶部 32 字节给 ROM IAP。
- 升级时同时部署新 A 和重新编译的 ABI v2 B，通过 v2 Download 安装 B。旧协议或只烧 B 原始 `.bin` 不会生成提交记录，不能直接当作已安装程序运行。
- 写入 B 前停止扫描/清零输出；第一页面延迟写入，最后写包含长度与 CRC 的提交记录。上电同时校验头、函数地址、长度和 CRC；未完成的镜像不启动。
- LPC824 没有双槽空间：下载中断后旧 B 可能已擦除，需重新下载；A 仍可接收协议。不能宣称具备 Linux 的旧镜像回退能力。
- 使用独立 WWDT，主循环喂狗；看门狗复位后保持故障状态，等待显式恢复。GPIO、IAP、WWDT 时序和断电恢复均待板级验证。看门狗时钟配置参考 [NXP LPC824 驱动文档](https://docs.mcuxpresso.nxp.com/mcuxsdk/25.06.00/html/drivers/LPC/LPC800/LPC824/index.html)。

## 在线协议和验证

启用 UCODE 后可使用[第六批部署服务](../docs/ucode-batch-6.md)，包括上传、双槽更新、在线迁移及故障查询。

协议、能力、状态、错误码及硬件验收表见 [Runtime v2 协议与验收](../docs/runtime-v2.md)。旧设备仅在 PLC 连接设置选择旧版协议或在编辑器 URI 显式添加 `protocol=legacy` 时使用旧 CRC8/ACK 协议，不自动降级。

```sh
ctest --test-dir runtime/build-host --output-on-failure
python3 runtime/tests/verify_runtime.py
```

集成脚本需要已构建的 `editor/build/TiZiPersistenceTests`、`TiZiProtocolTests`、WASI SDK 和本机 TCP/PTY 权限，实际调用编辑器 Build 生成两种镜像，不使用测试假服务端代替 Runtime。它不会访问板子或烧录硬件，也没有新增 CI。
