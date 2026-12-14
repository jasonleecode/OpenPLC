# TiZi Runtime v2

Runtime 已拆为平台无关核心、执行后端和平台适配层。它不依赖 RT-Thread：Linux 使用 POSIX，LPC824 使用裸机主循环；其他 MCU/RTOS 可以实现同一组 `TzEngine` / `TzPlatform` 回调。

| 当前适配 | NCC | XCODE | TCP | 串口 | 验证状态 |
|---|---|---|---|---|---|
| Linux | GCC `.so`，ABI v2 | `.xcode.bin`，生产 WAMR 引擎 | 实际服务端 | POSIX termios | 编译、真实 TCP、PTY 串口、编辑器直连回归 |
| LPC824 | ARM UserLogic B，ABI v2 | 不适合此资源配置 | 无网络硬件适配 | 硬件 UART | A/B 交叉编译完成，待真机验收 |
| 其他 MCU / RTOS | 平台接口可移植 | 需要足够内存与 WAMR 移植 | 按平台实现 | 按平台实现 | 不宣称已移植 |

Linux 另提供默认关闭的实验后端。使用 `-DTIZI_ENABLE_RESOURCE=ON` 后可以加载和下载 `.tzr` 布尔指令程序。构建、样例和限制见 [Resource v1](../docs/runtime-resource-v1.md)。

## Linux 构建和运行

在仓库根目录：

```sh
cmake -S runtime -B runtime/build-host -DCMAKE_BUILD_TYPE=Release
cmake --build runtime/build-host -j4
./runtime/build-host/tizi-runtime --store /tmp/tizi-runtime --port 6699
```

默认同时支持 NCC 和 XCODE。CMake 从 `editor/tools/wasm_linux` 读取 WAMR SDK，其他位置使用 `-DWAMR_ROOT=/path/to/sdk`。缺少 WAMR 时构建明确失败；显式使用 `-DTIZI_ENABLE_XCODE=OFF` 可构建仅 NCC 的 Runtime，设备能力会如实报告。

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

Linux 参考 I/O 为 4 路 DI/DO，`--inputs 0x1` 设置虚拟输入位。真实电气 I/O 接入平台回调；不能把此参考输入当成已经驱动 Linux GPIO。LPC824 的回调直接连接板级 GPIO。当前生成器绑定 BOOL `%IX0.0..3` / `%QX0.0..3`，超出范围或其他未实现 AT 地址明确拒绝构建。

## 执行、故障与存储

- 共享核心负责运行、暂停、停止、复位、单扫描、扫描边界条件、逻辑时钟和超期统计。扫描基准为 matiec 的 `common_ticktime__`，当前支持整数 1–65535 ms；不再固定使用 10 ms。
- 暂停/停止冻结 PLC 逻辑时间；单步推进一个周期；运行漏过周期时按实际调度间隔推进时间并报告超期。包装层处理 32 位系统 tick 回绕。
- 停止、暂停和故障清零物理输出。变量保留到 Reset；Reset 清除强制/条件、重建程序初始状态并保持停止。
- Linux NCC 与 WAMR 都在受监督的工作进程中执行。默认单次调用看门狗 200 ms，可用 `--watchdog-ms` 调整（1–2000）。崩溃、字节码陷阱和死循环不会带走 TCP/串口服务；状态进入 Fault，可 Reset 或重新下载。
- 下载必须经过会话、模式/格式/容量检查、顺序写入、整镜像 CRC32、实际加载验证。Linux 使用临时文件、文件同步、原子替换和目录同步；坏镜像、CRC 错误和未提交下载不会覆盖已有程序。
- 下载镜像持久化不等于 IEC RETAIN 数据持久化。当前没有断电变量保持服务；相关边界与硬件需求保留在 TODO 的 P2-02，不声称支持断电恢复变量。

## LPC824

```sh
make -C runtime
make -C runtime user
```

`runtime/makefile` 仅负责 LPC824 NCC 固件；通用双模式构建使用上面的 CMake。没有恢复 `MODE=XCODE` 的硬编码拒绝分支，也不再把未配置 WAMR 的 LPC824 构建标成 XCODE。

- Runtime A：Flash 16 KiB，RAM 4 KiB，链接器至少保留 1 KiB 栈。
- UserLogic B：Flash 可下载 16128 字节；末尾 256 字节作为提交记录。RAM 保留顶部 32 字节给 ROM IAP。
- 升级时同时部署新 A 和重新编译的 ABI v2 B，通过 v2 Download 安装 B。旧协议或只烧 B 原始 `.bin` 不会生成提交记录，不能直接当作已安装程序运行。
- 写入 B 前停止扫描/清零输出；第一页面延迟写入，最后写包含长度与 CRC 的提交记录。上电同时校验头、函数地址、长度和 CRC；未完成的镜像不启动。
- LPC824 没有双槽空间：下载中断后旧 B 可能已擦除，需重新下载；A 仍可接收协议。不能宣称具备 Linux 的旧镜像回退能力。
- 使用独立 WWDT，主循环喂狗；看门狗复位后保持故障状态，等待显式恢复。GPIO、IAP、WWDT 时序和断电恢复均待板级验证。看门狗时钟配置参考 [NXP LPC824 驱动文档](https://docs.mcuxpresso.nxp.com/mcuxsdk/25.06.00/html/drivers/LPC/LPC800/LPC824/index.html)。

## 在线协议和验证

协议、能力、状态、错误码及硬件验收表见 [Runtime v2 协议与验收](../docs/runtime-v2.md)。旧设备仅在编辑器 URI 显式添加 `protocol=legacy` 时使用旧 CRC8/ACK 协议，不自动降级。

```sh
ctest --test-dir runtime/build-host --output-on-failure
python3 runtime/tests/verify_runtime.py
```

集成脚本需要已构建的 `editor/build/TiZiPersistenceTests`、`TiZiProtocolTests`、WASI SDK 和本机 TCP/PTY 权限，实际调用编辑器 Build 生成两种镜像，不使用测试假服务端代替 Runtime。它不会访问板子或烧录硬件，也没有新增 CI。
