# 在 TiZi 中构建和运行 UCODE

Linux 驱动支持把单个 ST 或 LD 程序编译为 Resource v1 镜像。SmartSim 和启用了 UCODE 的 Linux Runtime 都使用 [同一份 C 虚拟机](../runtime/core/resource.c)。编辑器仍为旧工程保留原始模式，新工程默认 NCC，Linux 的模式列表将 UCODE 放在首位。

## 从自保持样例开始

1. 打开 [LD 工程](../editor/tests/fixtures/ucode_latch_ld.tizi) 或 [ST 工程](../editor/tests/fixtures/ucode_latch_st.tizi)。建议先复制一份，Build 会保存工程。自建工程请在 Project Settings 中选择 Linux 驱动和 UCODE 模式。
2. 执行 Build。控制台显示镜像和状态区的使用量、上限及任务周期。默认开发目录为 `editor/build/output/<工程名>/`。
3. 通过 Connect to PLC 选择 SmartSim，点击 Download。成功后程序处于停止状态。使用 Step 单扫描，或用 Run 连续运行。打开 Monitor / Edit 可在梯形图中观察布尔信号。
4. 点击 SmartSim 的 I0 和 I1 指示灯切换输入。复位后按下表逐次单步。复位保留面板输入，重新下载会清空虚拟输入。

| 扫描 | I0 启动 | I1 停止 | Hold | Q0 电机 | Q1 延时输出 |
|---:|---:|---:|---:|---:|---:|
| 1 | 1 | 0 | 1 | 1 | 0 |
| 2 | 0 | 0 | 1 | 1 | 0 |
| 3 | 0 | 0 | 1 | 1 | 1 |
| 4 | 1 | 1 | 0 | 0 | 0 |
| 5 | 0 | 0 | 0 | 0 | 0 |

从连续运行切到暂停或停止时，外部输出清零，内部状态保留。单扫描会更新输出。输入灯可在暂停时切换，画布保留上一次扫描的结果。自保持触点读的是本次线圈赋值前的 Hold，线圈显示本次写入的值。TON 从第 1 次扫描开始计时，经过 20 ms 后在第 3 次扫描接通。连续运行使用 Qt 定时器，每次触发推进一个逻辑周期，不能据此评估硬件最坏执行时间。

本轮两个样例的 ST 镜像为 56 B，LD 镜像为 64 B，状态区均为 8 B。LD 中的中间变量用于保存梯级信号，图形监视数据保存在 PC。

## 将同一份镜像交给 Linux Runtime

在仓库根目录构建并启动支持 UCODE 的运行时。以下命令只为本次演示关闭 XCODE。

```sh
cmake -S runtime -B /tmp/tizi-ucode -DTIZI_ENABLE_UCODE=ON -DTIZI_ENABLE_XCODE=OFF
cmake --build /tmp/tizi-ucode -j4
/tmp/tizi-ucode/tizi-runtime --port 6699 --store /tmp/tizi-ucode/store --inputs 1
```

在编辑器中断开 SmartSim，连接 `127.0.0.1:6699`，使用 Runtime v2 下载构建出的 `plc_program.tzr`。无需重新构建。示例运行时固定 I0 为 1，连续单步三次，输出掩码依次为 1、1、3。未启用模式位 `0x08`、使用旧协议或 I/O 数量不足时，编辑器在开始传输前拒绝该文件。Linux Runtime 目前不提供 UCODE 符号监视。

## 构建过程与边界

- [StGenerator](../editor/src/core/compiler/StGenerator.cpp) 从已保存工程生成 `project.st`，保留 LD 节点标记。matiec 的 `iec2iec` 执行检查。[Python 3 编译器](../tools/tizi_ucode.py) 解析限定语法、分配槽位并生成带类型的表达式和语句，再由[汇编器](../tools/tizi_resource.py)编码。需要 PATH 中的 Python 3.8 或更新版本，无第三方 Python 依赖。
- `plc_program.tzr` 是唯一需要下载的文件。`plc_program.map.json` 留在 PC，记录镜像 SHA-256、变量、周期、状态区、语句的指令字节范围和 LD 布尔监视点。指令范围相对代码起点，包含起点、不含终点。行列号指向生成的 `project.st`，部分错误还会给出 LD 的 localId。
- 编辑器比较当前工程指纹及镜像哈希。构建失败、工程改变或镜像被覆盖后，不再自动使用旧构建。重新打开工程后请重新 Build。修改已下载的工程会停止 SmartSim 的旧程序监视。
- 单个 PROGRAM、单个周期任务，周期 1～65535 ms。TiZi 原生工程使用默认 10 ms。支持局部 BOOL、INT、DINT、TIME，BOOL 的 `%IX0.n`、`%QX0.n`、`%MX0.n` 映射，布尔运算、整数四则运算、比较、IF/ELSE、TON/TOF/TP 和 R_TRIG/F_TRIG。定时器的 PT 需为单一单位的整数字面量，例如 `T#20ms`。功能块只开放 Q，每个实例仅允许一个调用点。
- [Linux 驱动](../editor/tests/drivers/linux/driver.json)配置 4 路输入和 4 路输出，镜像最多 4096 B，状态区最多 134 B。M 位仅 8 个，局部 BOOL、图形临时变量、功能块 Q 和表达式中间结果共用该空间。容量不足会拒绝构建。
- SmartSim 支持变量只读监视及简单的 LD 布尔通断。无法从扫描前后状态还原的中间信号不显示。写值、强制、趋势、条件暂停、跨设备符号比对仍待实现。多 POU、FBD、IL、SFC、循环、用户函数、计数器调用和复杂类型仍需使用其他模式。

## 回归

```sh
cmake -S editor -B editor/build -DTIZI_BUILD_TESTS=ON
cmake --build editor/build -j4
python3 -B editor/tests/ucode_compiler.py
QT_QPA_PLATFORM=offscreen editor/build/TiZiPersistenceTests ucodeBuild
```

完整集成测试还需要 Linux 的 WASI SDK、WAMR、本机 TCP 和伪串口。测试会构建 NCC、XCODE 和两份 UCODE 工程，分别将 ST 和 LD 的原始构建产物交给真实 Runtime。

```sh
cmake -S runtime -B /tmp/tizi-all -DTIZI_ENABLE_UCODE=ON -DTIZI_ENABLE_XCODE=ON
python3 runtime/tests/verify_runtime.py --runtime-build /tmp/tizi-all
```

后续任务见 [UCODE 路线图](ucode-roadmap.md)。
