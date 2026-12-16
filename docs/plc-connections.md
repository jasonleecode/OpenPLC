# PLC 驱动与通信连接

## 在 TiZi 中添加一台 PLC

**先建连接，再选硬件。** 同一台电脑可以保存多条连接，兼容同一种通信方式的硬件可以复用这些连接。若使用 SmartSim，可跳过新建连接，直接选内置仿真。

1. 打开 **PLC → 连接 → 新建**，输入唯一名称，例如“装配线 1”。
2. 在“编辑连接”中点击 **选择**，从可用通信驱动中选择 **TCP** 或 **RS232**。点击 **设置**，填写下表中的参数。确认设置后可以添加注释，再点 **确定** 保存。连接列表支持编辑、删除和双击编辑。
3. 打开已保存的项目，选择 **PLC → 资源属性**（Alt+Enter），也可以右击项目树根节点打开。选择“硬件模块”，核对主频、内存分配、构建模式和镜像上限。缺少型号时，在这里点击 **安装驱动**，或从 **扩展 → 工具 → 安装驱动** 导入可信的 TiZi 驱动包。
4. 在“网络连接”中选择已保存的 TCP、RS232 连接或 SmartSim。旁边的 **连接** 按钮可以直接新建并选择连接。若端口类型或波特率与硬件不匹配，窗口会提示原因并禁用确认。切换硬件或编译模式后保存并重新构建项目。
5. 按 **Ctrl+D** 或选择 **PLC → 在线**，确认连接目标，按需输入会话令牌。握手成功后选择 **PC → PLC（下载）**。关闭下载窗口后自动重连。编辑或删除正在使用的连接前要先断开。

新连接默认适用于任意兼容的硬件模块。若只允许连接某种型号，可在“编辑连接”下方选择相应硬件。旧版连接保留原来的型号限制。取消参数窗口会保留原参数，取消资源属性不会修改项目。连接列表中的新建、编辑和删除会单独保存。

连接列表和每个项目的首选连接保存在当前用户的 Qt 设置中，按项目绝对路径关联。移动项目或换电脑后需要重新选择。项目文件保留构建用的驱动、目标和模式。会话令牌只用于本次连接，不写入连接记录、项目或状态栏。

| PLC 菜单操作 | 快捷键 |
|---|---|
| 在线或断开 | Ctrl+D |
| 构建当前资源 | F7 或 Ctrl+B |
| 重新构建当前资源 | Ctrl+F7 |
| 资源属性 | Alt+Enter |
| 设置或取消断点、条件断点、单指令执行 | F9、Shift+F9、F10 |

## 通信参数

| 通信方式 | 填写内容 | 示例 |
|---|---|---|
| TCP/IP | IPv4、IPv6 或主机名，端口 1–65535 | 本机 Linux Runtime 使用 `127.0.0.1` 和 `6699` |
| 串口 | 刷新并选择串口，或手填端口名，选择波特率 | `/dev/ttyUSB0` 或 `COM3`，115200，固定 8N1，无流控 |

默认使用 TiZi Runtime v2。旧设备可显式选择旧版协议。连接窗口也保留 SmartSim 和自定义 URI，如 `tcp://127.0.0.1:6699`、`serial:///dev/ttyUSB0?baud=115200`。驱动与项目不匹配时，先在项目设置中核对构建目标。驱动配置描述预期硬件，连接时仍需目标运行兼容的 [TiZi Runtime](../runtime/readme.md)。

## 驱动能声明哪些属性

驱动 ID 为安装目录名。编辑器先查找 Qt `AppLocalDataLocation/drivers/<id>/driver.json`，再读取可执行文件旁的内置 `drivers/<id>/driver.json`。可通过 **扩展 → 工具 → 驱动管理** [查看版本、升级或卸载](ucode-devices.md#10驱动管理)。源码构建还可读取 [editor/tests/drivers](../editor/tests/drivers)。硬件信息直接从驱动读取，未声明的数值显示“未声明”。

| 字段 | 含义 |
|---|---|
| `version` | 驱动版本，如 `1.0.0`。独立于 TZDR 版本和固件 ABI |
| `name`、`target_type`、`mcu`、`arch`、`clock_mhz` | 型号、目标类别、芯片、架构、配置主频。架构可以描述 ARM、x86 或 RISC-V，实际编译还需要对应的工具链、模板和运行时 |
| `ram_total_kb`、`flash_total_kb` | 物理容量，按 1024 字节换算 |
| `memory_map` | `runtime_flash_size_kb` 和 `runtime_ram_size_kb` 分配给运行时，`user_flash_size_kb` 和 `user_ram_size_kb` 分配给 PLC 程序和数据 |
| `mode`、`compiler` | 支持的编译模式以及各模式的编译器、参数、镜像和状态上限 |
| `communication` | 可选的通信能力和默认值。未声明时沿用 TCP 6699、串口 115200，默认允许两种方式 |

[Linux 驱动](../editor/tests/drivers/linux/driver.json)的通信配置如下。排列在首位的方式默认选中。

```json
{
  "communication": {
    "transports": ["tcp", "serial"],
    "tcp_port": 6699,
    "baud_rate": 115200,
    "baud_rates": [9600, 19200, 38400, 57600, 115200]
  }
}
```

- **Linux x86_64** 的 UCODE 配额为镜像 64 KiB、状态 8 KiB。这两个值限制 PLC 程序能使用的空间，主机的物理内存另计。若目标还声明分区和保留区，界面按构建器计算的有效上限显示。
- **[LPC824](../editor/tests/drivers/lpc824/driver.json)** 使用 ARM Cortex-M0+，驱动按 [BSP 时钟配置](../runtime/bsp/lpc_chip/sysinit_8xx.c) 标注 30 MHz。芯片规格可查 [NXP LPC82x 数据手册](https://www.nxp.com/docs/en/data-sheet/LPC82X.pdf)。32 KiB Flash 分给运行时和 PLC 程序各 16 KiB，8 KiB RAM 各分 4 KiB。程序区扣除 256 字节后镜像上限为 16128 字节。该驱动仅提供 NCC、`arm-none-eabi-gcc` 和 115200 串口。

从仓库根目录打包或检查驱动可用以下命令。安装驱动不会自动安装交叉编译器或烧写固件。

```sh
python3 editor/tools/pack_driver.py editor/tests/drivers/lpc824 -o /tmp/lpc824.cab
python3 editor/tools/pack_driver.py --inspect /tmp/lpc824.cab
```

## OpenPCS 调研与兼容范围

[OpenPCS 编程手册第 2.17 节](https://download.plcsystems.ru/GCAN/User%20manual/OpenPCS-Programming-Tool-Manual.pdf#page=99)说明 OEM 可提供硬件驱动包，通过 **Extras → Tools → Driver Install** 安装。已随软件提供的型号可直接选择。

[Fidelix 的 OpenPCS 配置指南](https://support.fidelix.com/en/knowledge/openpcs_hardware_connection_setup)展示了两条独立的配置路径。在 **PLC → Connections → New** 中创建命名连接，为 TCP 驱动指定 IP 和端口，或为 RS232 驱动指定 COM 口及波特率等参数。再到 **PLC → Resource Properties**，给资源分别指定 Hardware Module 和 Network Connection。

TiZi 参考了[完整的菜单和操作录屏](https://support.fidelix.com/hubfs/Knowledge%20center/KB-articles%20content/OpenPCS-hardware-connection.gif)，将通信驱动和硬件模块分开选择，沿用项目级构建目标。当前每个项目选择一个首选连接，不支持在同一项目里为多个资源分别绑定设备。以上硬件字段属于 TiZi 的驱动格式，公开材料未确认 OpenPCS 对每款 PLC 都使用这些字段。TiZi 的 `.cab` 使用 [TZDR 封装](../editor/tools/pack_driver.py)，无法直接导入 OpenPCS 的 Microsoft Cabinet 驱动包，也不会自动兼容厂商私有通信协议。
