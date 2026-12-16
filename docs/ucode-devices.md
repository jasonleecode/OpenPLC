# UCODE 设备接口、通信和精简运行时

2026-12-16 · 本轮复核的 10、16、17、20、23、26 使用本页编号。运动控制等高级功能另见 [T60～T79](../todo/todo.md#plc-高级功能)。

## 10　驱动管理

从 **扩展 → 工具 → 驱动管理** 查看当前生效的硬件驱动、版本、构建模式、兼容性和来源路径。驱动 ID 对应打包目录名，同 ID 的新包通过“安装或升级”导入。内置驱动也能通过用户目录中的同名包升级。旧无版本包可以单独安装，已有版本的驱动禁止降级或用无版本包覆盖。详情见[驱动声明](plc-connections.md#驱动能声明哪些属性)。

管理器检查配置结构、通信方式、端口、波特率和构建模式。UCODE 还检查 I/O、内存预算及资源格式。升级时核对当前项目和绑定该型号的已保存连接。连接中的驱动不能替换。安装前只使用可信来源的包，SHA-256 清单用于核对内容完整性，无法证明发布者身份。编译器可用性和设备实际能力还需要构建及连接验证。

只有带安装标记的用户驱动能卸载。当前项目或已保存连接引用的驱动需先解除引用。卸载把目录移到同级隐藏目录 `.removed-*/<id>`，如有内置版本将重新生效。可从状态栏取得备份路径。

## 16　编译优化

命令行用 `--optimize`，驱动用 `compiler.ucode.optimize = true`。精简驱动示例已启用，Linux 默认保持原调试配置。编译器复用整数加法、乘法和布尔逻辑中已有的累加器结果。带类型的固件调用可直接引用类型相符的变量槽。常量和复杂表达式仍按需分配临时槽。

[对照测试](../runtime/tests/resource_extended.py)在 `x := a + (b * c)` 后调用 `TZ_RANGE`。版本 1 格式的镜像由 183 B 减至 155 B，状态区由 38 B 减至 26 B。此数据仅适用于该用例。优化会改变临时槽和指令位置，部署时要使用同一构建的符号表。跨平台测试对同一镜像逐扫描比较 CRC，优化前后比较可见输出。

## 17　固件块与每个 VM 的设备上下文

Linux 驱动提供 `TZ_IO_WORD`，接口 ID 为 `0x8003`，ABI v1，需要 UCODE 指令 v18。将下列程序体放到 ST 程序中，在变量表中声明 `channel0 : TZ_IO_WORD` 和 `sample0 : DINT`。

```iecst
channel0(CHANNEL := 0, VALUE := sample0);
IF channel0.VALID THEN
    sample0 := channel0.OUT;
END_IF;
```

- `CHANNEL` 取 0～15，`VALUE` 取 0～65535。调用将 VALUE 写入该通道的输出映像，OUT 返回相同通道的输入值。无上下文或越界时返回 FALSE 和 0，不执行这次写入。
- 上例把本次读取值在下次扫描送出。每次新扫描采样输入并清空暂存输出，未写通道返回零，同一通道按调用顺序取最后一次有效写入。断点续跑保留原采样，完整成功的扫描才发布输出。
- SmartSim 中未绑定的 AI/AO 面板通道直接映射同号设备字。单击 AI 可输入 0～10000 mV，AO 面板显示上限为 10000 mV。显式变量绑定优先。设备字本身保留 16 位范围。
- [设备接口](../runtime/include/tizi_resource.h)使用宿主持有的 `TzDeviceIO`，镜像中没有硬件指针。带类型的块在 `typed` 和 `device` 中选择一个回调。自定义固件需要重新编译宿主并保持描述符、驱动和编译器一致。

## 26　Linux Modbus

默认关闭。使用下列命令仅在本机启用 TCP 服务端。编程协议和 Modbus 使用不同端口，Modbus 仅访问过程映像。

```sh
cmake -S runtime -B /tmp/tizi-rt -DTIZI_ENABLE_UCODE=ON
cmake --build /tmp/tizi-rt --parallel
/tmp/tizi-rt/tizi-runtime --store /tmp/tizi-modbus --modbus-port 1502 --modbus-unit 1 --metrics
```

下载并运行调用上述固件块的程序。默认只读，增加 `--modbus-write` 允许向虚拟输入写值。它与 `--inputs` 确定性回放互斥。TCP 始终绑定 `127.0.0.1`，不受编程服务的 `--bind` 影响。编程连接令牌不保护 Modbus。串口可独立或同时启用，使用 `--modbus-rtu /dev/ttyUSB1 --modbus-baud 19200`，与编程串口分开。RTU 从站采用 8N2，可选 9600、19200、38400、57600、115200，站号 1～247。广播写无应答。

| PDU 零基地址 | 读功能码 | 可选写功能码 | 对应变量 |
|---|---|---|---|
| 线圈 0～3 | 01 | 05、15 | Runtime 虚拟 DI |
| 离散输入 0～3 | 02 | 无 | PLC 的 DO 读回 |
| 保持寄存器 0～15 | 03 | 06、16 | TZ_IO_WORD 的 OUT |
| 输入寄存器 0～15 | 04 | 无 | TZ_IO_WORD 的 VALUE |

表中功能码按十进制表示。写寄存器 0 为 1234，待示例执行两次扫描后，输入寄存器 0 应读到 1234。此处的保持寄存器属于运行期过程映像，不提供掉电保持。当前未提供主动轮询其他设备的主站。协议参考 Modbus Organization 的[应用协议](https://www.modbus.org/file/secure/modbusprotocolspecification.pdf)、[串口说明](https://www.modbus.org/file/secure/modbusoverserial.pdf)和 [TCP 指南](https://www.modbus.org/file/secure/messagingimplementationguide.pdf)。[自动测试](../runtime/tests/modbus.py)使用本机 TCP 和 PTY，实线时序、串口转换器与现场设备仍需要验收。

## 20　MCU 独立库

```sh
cmake -S runtime -B /tmp/tizi-mcu -DTIZI_MCU_ONLY=ON \
  -DCMAKE_C_COMPILER=arm-none-eabi-gcc -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_C_FLAGS="-mcpu=cortex-m0 -mthumb"
cmake --build /tmp/tizi-mcu
python3 editor/tools/pack_driver.py runtime/platforms/mcu/compact -o /tmp/compact.cab
```

输出 `libtizi_mcu.a`，无操作系统、堆或 libm 依赖。链接板级程序时提供 C 内存操作和编译器支持库，开启 `--gc-sections`。离线驱动包用于限制构建预算，支持指令 v1～v6、最大 4096 B 镜像和 134 B 状态区，不包含 v18 固件块或下载协议。

板级程序按[头文件](../runtime/include/tizi_mcu.h)静态分配零初始化的 TzMcu，提供单调微秒时钟和不可变镜像。检查 tz_mcu_load 的返回值后调用 tz_mcu_start，循环调用 tz_mcu_poll。未到期返回 IDLE，到期最多扫描一次，漏拍累加并推进逻辑时钟。故障或停止时输出映像清零，板级调用方负责写回物理输出。重新启动会重置 VM 状态。加载失败后保持停止，禁止在未核对加载结果时启动。

## 23　计时和栈

- Linux 加 `--metrics`，收到 SIGINT 或 SIGTERM 正常退出时向标准错误报告周期扫描次数、最近周期间隔、最大绝对周期偏差、最大扫描执行时间、漏拍、任务看门狗超时、VM 扫描超时及进程通信超时。时间单位为微秒。周期偏差按相邻扫描起点间隔与标称周期之差的绝对值计算，区别于任务面板中的执行耗时极差。
- MCU 从 `TzMcu.metrics` 读取。单调时钟回退、超时或 VM 错误会停机。使用 [QEMU 启动代码](../runtime/tests/cortex_m0/trace.c)所示的栈预填和 `tz_stack_used` 读取高水位。只能在进入 C 代码前预填未使用的栈区。填充被完全覆盖时视为可能溢出。
- QEMU Cortex-M0 精简配置测得控制器含状态与统计共 376 B，测试栈高水位 1024 B，带测试程序且不含输入样本的代码 15348 B。仿真使用注入时钟验证漏拍、抖动和超时，不能推断板上实时性能。单独链接的 Cortex-M0+ 库为 14128 B Flash。实板须为中断、外设、启动、协议和栈留出余量，详见 [LPC824 容量评估](ucode-lpc824-budget.md)。

## 编辑器维护与 Library 插件

构建编排、连接、部署和驱动管理分到独立文件，UCODE 编译和产物验证由 [UcodeBuild](../editor/src/core/compiler/UcodeBuild.cpp) 执行。下载和在线变更共用命名连接校验。第三方工程测试使用 Beremiz 的 plcc 和 traffic，去掉本地构建设置并加入厂商扩展，连续两轮保存重开后对比生成的 ST 并验证扩展数据。

将下列 JSON 保存为 Qt `AppLocalDataLocation/plugins/library/kit.json`。Linux 默认根目录为 `~/.local/share/TiZiTeam/TiZi PLC Editor`。编辑、替换和移除文件后，面板自动刷新。

```json
{"api":1,"name":"调试常用","blocks":["TON","CTU","TZ_IO_WORD"]}
```

插件按名称引用已注册标准块和当前驱动支持的固件块，沿用预览、搜索、双击和拖放行为。重复名称去重，不支持的 API、未知块、符号链接和超限文件跳过。最多读取 128 个文件，每个 64 KiB、256 项。此接口只扩展元件目录，不加载动态库或自定义执行代码。
