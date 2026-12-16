# UCODE 固件功能块

v18 增加了多输入多输出的 TZ_RANGE 及带设备上下文的 [TZ_IO_WORD](ucode-devices.md)。下文记录首个 v17 接口。

> 本文保留原有阶段说明。v18 的功能范围、使用方法和兼容限制见[第 1 至 5 批验收清单](ucode-batches-1-5.md)。

同一份 UCODE 镜像可以在提供相同固件接口的目标上运行。镜像只保存接口描述、实例和调用指令，具体实现由目标运行时提供。普通 IEC 指令沿用原编码。只有调用固件功能块的程序才要求 v17。

## 从 Library 插入

选择支持 v17 的 UCODE 驱动后，在 Library 的**固件功能块**分类中搜索 `TZ_DI_FILTER`。预览显示接口编号、ABI、私有状态大小和端口。只有驱动声明与[注册表](../runtime/include/tizi_firmware.def)一致的功能块才会显示。切换模式或驱动会刷新分类，旧图中的接口仍可识别。

- 拖到 LD 或 FBD 画布上，会创建本地实例及 IN、PT、Q 端口。连接 BOOL 信号和 TIME 常量，参见 [FBD 滤波样例](../editor/tests/fixtures/ucode_filter_fbd.tizi)。
- 在 ST 或 IL 中先选中一个 BOOL 输入名，再双击该块。编辑器会插入调用并创建实例，默认延时为 `T#20ms`。IL 的位置参数由链接器转换为对应的 IN、PT 输入。

## 在 SmartSim 试用

打开[双实例滤波工程](../editor/tests/fixtures/ucode_filter.tizi)，选择 Linux 驱动和 UCODE，构建后连接 SmartSim 并下载。切换 DI0，每次单步执行 10 ms。DO1 在第一拍跟随 DI0，DO0 在第三拍跟随。反向切换同样生效。完整 ST 程序见 [firmware.st](../runtime/tests/firmware.st)。

```iecst
VAR
    rawInput AT %IX0.0 : BOOL;
    filtered AT %QX0.0 : BOOL;
    direct AT %QX0.1 : BOOL;
    slowFilter, fastFilter : TZ_DI_FILTER;
END_VAR
slowFilter(IN := rawInput, PT := T#20ms);
fastFilter(IN := rawInput, PT := T#0ms);
filtered := slowFilter.Q;
direct := fastFilter.Q;
```

`TZ_DI_FILTER` 从 FALSE 开始。每当采样值变化，实例重新记录候选值和起始时间。候选值稳定达到 PT 时才更新 Q。PT 必须是 0 到 2147483647 ms 的 TIME 常量。PT 为零时立即跟随。判断使用扫描逻辑时钟和 32 位无符号时间差，可跨毫秒计数回绕。

每个实例独占 6 B，依次存放候选值、当前输出和起始毫秒数。重复调用同一实例会共享状态。跳过调用期间时钟继续前进，无法观察未采样的输入变化。复位清空私有状态，RETAIN 不恢复这 6 B。此块只处理采样数据，未接入实际硬件驱动。

## 驱动声明与运行时绑定

[共享定义](../runtime/include/tizi_firmware.def)由 C 和 Python 同时读取。当前 ABI 仅支持 `IN: BOOL`、`PT: TIME` 和 `Q: BOOL`。在[驱动配置](../editor/tests/drivers/linux/driver.json)的 `compiler.ucode` 下声明最高指令版本和目标实际提供的接口。

```json
{
  "max_instruction_version": 17,
  "firmware_blocks": {
    "TZ_DI_FILTER": {
      "id": 32769, "version": 1, "inputs": ["BOOL", "TIME"],
      "output": "BOOL", "state_bytes": 6
    }
  }
}
```

编辑器把 `firmware_blocks` 作为 `--firmware` 参数交给 ST 编译器。未声明或描述不一致时，构建诊断包含所需块名、编号和 ABI 版本。生成的映射文件在 `firmware` 中列出各实例。手写汇编可以依次使用 `LD I0`、`TZ_DI_FILTER DEB 20`、`ST Q0`、`END`，目标兼容性仍由下载端和加载器检查。

平台通过 `TzPlatform.ucode.firmware` 公布注册表，并把相同的注册表传给 `tz_resource_load_bound`。注册表和回调由宿主拥有，在镜像运行期间必须保持有效且不可变。空表只接受无固件依赖的程序。`tz_resource_load` 默认使用 `tz_firmware_default()`。同一编号和 ABI 必须唯一匹配，签名、私有状态长度和回调均须有效。不兼容时加载器返回 `TZ_RES_FIRMWARE`，可通过 `missing` 读取编号、版本和已知的名称。

## 镜像和下载协议

- TZRS 格式仍为 1。v17 在 v15 的扩展字段之后、初值之前写入 1 B 实例数和逐实例描述。实例数为 1～32，私有状态总计不超过 255 B。
- 每个描述占 8 B，依次为小端编号 u16（从 `0x8000` 起）、非零 ABI 版本、IN 类型、PT 类型、Q 类型、状态字节数和相对偏移。除编号外各字段均为 u8。BOOL 编码为 1，TIME 为 2。偏移从 0 连续排列，私有状态位于边沿及计数器历史位之后、计数值之前。
- `FIRMWARE_CALL` 的编码为 `0x1e`、零起算实例索引 u8、PT 毫秒数 u32 小端。调用读取 BOOL 累加器，返回值写回 BOOL 累加器。
- [Runtime v2](runtime-v2.md#ucode-下载前能力协商) 先用 `0x36` 确认支持 v17，再用空请求 `0x3b` 查询接口。响应是每种接口描述的前 7 B 串联，省略实例偏移和计数。272 B 负载最多容纳 38 项。接口缺失、重复、签名冲突或查询失败均会阻止 `DOWNLOAD_BEGIN`。设备提交时再次校验镜像，失败时保留原程序。

## 验证范围

[编译器测试](../editor/tests/ucode_compiler.py)覆盖目标声明和镜像生成。[Qt 测试](../editor/tests/protocol_test.cpp)检查下载前拦截。[VM 测试](../runtime/tests/resource_test.c)覆盖自定义绑定、错误描述和复位。[逐拍测试](../runtime/tests/resource_extended.py)检查抖动、实例隔离及时间回绕。[下载测试](../runtime/tests/resource_download.py)检查接口查询及失败恢复。[跨架构测试](../runtime/tests/cortex_m0/compare.py)比较 x86-64 和 QEMU Cortex-M0 的输出及状态 CRC。尚未在实体板卡上验证。
