# TiZi（梯子）— PLC 图形化编程工具

基于 Qt6 的 IEC 61131-3 PLC IDE，仿 Beremiz 风格，支持 LD、ST、IL、FBD、SFC 编程语言，兼容 PLCopen XML 格式。

---

## UCODE 模式

新建工程选择随附的 Linux 驱动后，默认使用 UCODE，可将[多 POU 和多任务工程](../docs/ucode-projects.md)编译为 `.tzr`。旧工程沿用原模式，可在 Project Settings 切换。SmartSim 支持直接加载、虚拟输入、单扫描、暂停、复位和只读监视。相同镜像可下载到启用 UCODE 的 Linux Runtime，并通过扫描快照监视变量和画布。支持[定时器、计数器及算术故障定位](../docs/ucode-blocks.md)、[REAL 运算与数值转换](../docs/ucode-real.md)和[浮点数学函数](../docs/ucode-math.md)。[双语编译诊断](../docs/ucode-editor.md#双语编译诊断)随界面语言切换。双击带位置的错误可跳到 ST、LD 图元或变量表。[构建报告](../docs/ucode-memory.md)列出镜像与状态区明细。构建和下载前会检查指令版本、I/O 及容量，详见[驱动和设备能力检查](../docs/ucode-editor.md#构建和下载前的容量检查)。需要 Python 3，详见[操作步骤、样例及支持范围](../docs/ucode-editor.md)。

[UCODE v17 固件功能块](../docs/ucode-firmware.md)支持按驱动核对接口。可打开[双实例滤波工程](tests/fixtures/ucode_filter.tizi)试用。

通过[项目设置](../docs/ucode-projects.md#编辑资源任务和实例)编辑周期任务、程序实例和全局变量。SmartSim 使用独立线程运行 UCODE。下载后，在画布上选择图元或连线，按 F9 设置[图形断点](../docs/ucode-online.md#图形断点)，按 Shift+F9 设置条件断点。参见 [FBD 滤波样例](tests/fixtures/ucode_filter_fbd.tizi)。

## 功能特性

- **项目路径**　状态栏左侧显示当前项目的绝对路径。路径过长时悬停可查看全文。临时消息结束后自动恢复，未保存的新项目留空。
- **多语言编辑器**：梯形图（LD）图形编辑、ST/IL 文本编辑（含语法高亮）、FBD/SFC 图形编辑（支持边界见 docs）
- **PLCopen XML 兼容**：可直接打开 Beremiz 导出的 `.xml` 项目文件
- **NCC 和 XCODE 编译流程**：PLCopen → ST → matiec iec2c → C 代码 → NCC/XCODE 目标产物
- **编译模式**：UCODE（通用字节码）/ NCC（原生机器码）/ XCODE（WebAssembly 字节码）
- **SmartSim 的 NCC 和 XCODE 仿真**：NCC 原生执行，XCODE 通过 WAMR 执行字节码；支持 20 种标量、多资源/实例监视、扫描内强制、暂停/单步、条件暂停、趋势和 LD/FBD/SFC 在线显示；真实 Serial/TCP 调试、程序身份校验及设备升级要求见 [Debug 说明](../docs/editor-debug.md)。XCODE 依赖本机 WASI-SDK 和 WAMR，见 [工具说明](tools/README.md)
- **Driver 架构**：通过 `driver.json` 描述目标硬件，一个文件配置编译器、链接脚本、模板
- **下载支持**：通过串口 / TCP 将编译产物下载到 PLC 设备的 B 区
- **Undo/Redo**：图形编辑器支持完整的撤销/重做历史
- **MVC 架构**：`ProjectModel` / `PouModel` 数据层 + Qt Widgets 视图层

---

## 目录结构

```
editor/
├── src/
│   ├── app/            主窗口 (MainWindow)
│   ├── core/
│   │   ├── models/     数据模型 (ProjectModel, PouModel, VariableDecl)
│   │   └── compiler/   代码生成（StGenerator，旧 CodeGenerator 仅供兼容性测试）
│   ├── editor/
│   │   ├── items/      图形元件 (ContactItem, CoilItem, FunctionBlockItem, VarBoxItem, WireItem)
│   │   └── scene/      画布 (PlcOpenViewer, LadderScene, LadderView)
│   ├── comm/           通信层 (串口/TCP 传输, 下载协议)
│   ├── utils/          工具 (StHighlighter, UndoStack)
│   └── conf/           配置文件 (library.xml — IEC 标准函数库定义)
├── resources/          QSS 主题, 图标资源
├── translations/       Qt Linguist 翻译目录和提取脚本
├── tests/
│   ├── drivers/        目标平台 Driver 配置
│   │   ├── linux/      Linux x86_64 (NCC + XCODE)
│   │   ├── macos/      macOS (NCC + XCODE)
│   │   └── lpc824/     NXP LPC824 Cortex-M0+ (仅 NCC)
│   └── first_steps/    示例项目 (Beremiz First Steps demo)
└── tools/
    ├── matiec_mac/     matiec 工具 (iec2iec, iec2c, lib/)
    ├── matiec_linux/   matiec 工具 Linux 版本
    └── wasm/           WASI-SDK (用户自行准备, 放于 wasm/wasi-sdk/)
```

---

## 构建

```bash
# 在 editor/ 目录下
cmake -B build -S .
cmake --build build --parallel

# macOS
open build/TiZi.app

# Linux
./build/TiZi
```

**依赖**：Qt6（Widgets / Core / Gui / Xml / Svg / SerialPort / Network / PrintSupport / LinguistTools）、CMake 3.16+

---

## 界面语言

在 **显示 → 语言**（**Display → Language**）中选择 **简体中文** 或 **English**。首次启动时，中文系统使用简体中文，其他系统使用英文。切换立即生效，偏好通过 QSettings 的 `ui/language` 保存。项目文件、IEC 标识符、用户注释和设备协议字段保持原值。

元件库可按名称、分类、说明、端口和类型搜索。中文界面可以搜索“定时器”“接通延时”，也保留英文原文搜索。搜索框空间不足时会缩短提示，鼠标悬停可查看完整说明。

界面以英文为源文案。修改 `tr()`、`QT_TR_NOOP()` 或 `src/conf/library.xml` 后，在 `editor` 目录执行以下命令更新翻译。脚本需要 Python 3，可传入 Qt 的 `lupdate` 路径。

```bash
python3 translations/update.py
linguist translations/tizi_zh_CN.ts
cmake --build build --parallel
```

CMake 调用 `lrelease` 并将生成的 QM 文件嵌入程序。Qt 安装目录中存在 `qtbase_zh_CN.qm` 时也会一起嵌入，用于标准对话框和按钮。

## 编译流水线

点击 Build 后，UCODE 在前两步完成后直接调用 `tools/tizi_ucode.py`，生成 `plc_program.tzr` 和 `plc_program.map.json`。NCC 和 XCODE 继续执行第 3～5 步。

```
1. StGenerator::fromXml()   PLCopen XML → IEC 61131-3 ST 文本
2. iec2iec -p -i            ST 语法校验
3. iec2c   -p -i -T <out>   ST → C 代码 (POUS.c / config.c / resource*.c)
4. 读取 driver 模板          生成 wrapper 入口文件 (plc_main.c / plc_wasm_main.c)
5a. [NCC]  gcc / arm-none-eabi-gcc → 可执行文件 / .elf → 可选 objcopy → .bin
5b. [XCODE] wasi-clang → .wasm 字节码
```

构建产物保存在 `<app>/output/<工程文件名主干>-<路径哈希>/<模式>/`。工具栏的 Clean Build 清理当前工程、当前模式的产物，PLC 菜单的 Rebuild Active Resource 清理后重新编译。详见[清理与重建](../docs/ucode-editor.md#选择模式清理与重建)。

---

## Driver 系统

每个目标平台对应 `tests/drivers/<name>/` 目录，包含：

```
driver.json          硬件描述 + 编译配置
templates/           wrapper 模板 C 文件
linker/              链接脚本 (嵌入式平台)
include/             平台专用头文件 (嵌入式平台)
```

**driver.json 结构**：

```json
{
  "name": "Linux x86_64",
  "mode": ["UCODE", "NCC", "XCODE"],
  "compiler": {
    "ucode": {"max_instruction_version": 16, "max_image_bytes": 65536, "max_state_bytes": 8192, "di_count": 4, "do_count": 4},
    "ncc": {
      "cc": "gcc",
      "cflags": ["-w"],
      "ldflags": ["-lm"],
      "template": "templates/plc_main.c",
      "output_suffix": ""
    },
    "xcode": {
      "cflags": ["--target=wasm32-wasi", "-Os"],
      "ldflags": ["-Wl,--no-entry", "-Wl,--export=plc_init", "-Wl,--export=plc_run"],
      "template": "templates/plc_wasm_main.c",
      "output_suffix": ".wasm"
    }
  }
}
```

`mode` 字段决定硬件能力约束：若为单一字符串（如 `"NCC"`），Project Settings 中 Mode 下拉框自动禁用，提示用户该硬件的限制。

---

## XCODE 模式 — WASI-SDK 准备

XCODE 模式需要 WASI-SDK（WebAssembly System Interface 交叉编译工具链）：

从仓库根目录执行 `python3 editor/tools/install_wasi_sdk.py`，安装器会下载与本机匹配的 WASI-SDK 30 并校验 SHA-256；已有归档可传 `--archive`。也可设置 `WASI_SDK_DIR` 指向自己的 SDK。SDK 文件被 Git 忽略，仓库不再保存开发者机器的绝对路径链接。

XCODE 编译生成 `.wasm` 和封装后的 `.xcode.bin`；下载在擦除前查询设备支持的模式、地址、容量和页大小。LPC824 仅支持 NCC。Linux/macOS driver 的默认镜像上限为 1 MiB，实际下载还受设备报告值限制。

当前 XCODE I/O 绑定支持 BOOL `%IX0.n`、`%QX0.n`，由 `tizi.get_di/set_do` 对接宿主 `SystemAPI_t`；不支持的类型/地址在编译时明确报错。

目录结构应为：
```
editor/tools/wasm/wasi-sdk/
├── bin/
│   └── clang        ← wasi-clang 编译器
└── share/
    └── wasi-sysroot/
```

---

## 文件格式

| 扩展名 | 说明 |
|--------|------|
| `.tizi` | TiZi 原生格式（XML），也兼容 PLCopen XML |
| `.xml` | PLCopen XML（Beremiz 兼容） |

两种格式均可通过 File → Open 直接打开。

### Runtime v2 在线连接

Linux NCC Build 现在生成 `.so` 模块，由通用 Runtime 加载；XCODE 生成 `.xcode.bin`。连接默认使用 v2 协议，旧固件需显式在 URI 添加 `protocol=legacy`。真实 Runtime 的 TCP/串口、下载、快照与故障恢复用法见 [Runtime README](../runtime/readme.md) 和 [协议文档](../docs/runtime-v2.md)。
