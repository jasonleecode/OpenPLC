# P1-04：类型声明保存与生成

2026-11-04：已修复模型、变量表、PLCopen/原生保存与 ST 生成的类型声明丢失问题。

## 支持范围

- 变量 Type 列可编辑完整 IEC 类型，例如 `ARRAY [-2..2, 0..3] OF INT`；PLCopen 导入显示维度，修改后按结构化 XML 保存。单维、多维及负下界保留，非法或缺失维度报错。
- 新增 AT Address 与 Qualifier 列，保存两种格式的地址及 `CONSTANT`、`RETAIN`、`NON_RETAIN`。生成器读取全部同类变量分组，配置/资源全局变量也保留限定符。定位变量与普通变量拆分声明块，符合随仓库提供的 matiec 语法。
- FUNCTION 增加 Return Type 字段；两种格式保存并生成声明的返回类型。旧原生文件缺少返回类型时保持历史 BOOL 默认；PLCopen 函数缺失返回类型时明确报错。
- 临时变量使用 `Temp` / `VAR_TEMP`。STRING 长度可以保存与生成；类型名称的最终兼容性仍由 matiec 检查。
- 不再静默忽略：未支持的复合初始值、内联结构/枚举、自定义数据类型定义、冲突限定符、PERSISTENT、通配 AT 地址、原生 POU 内 Global 声明、函数内保持状态或 AT、内联数组返回类型。转换失败返回错误并中止编译。
- 当前 matiec 不支持 `VAR_GLOBAL NON_RETAIN`，生成器直接报错；本地变量的 `NON_RETAIN` 已编译验证。无效或未支持的导入 XML 在未修改时保留，不能经过一次保存就丢掉限定符并“编译成功”。

## 自动化验证

```bash
QT_ROOT=/path/to/Qt/6/gcc_64 editor/tests/verify_persistence.sh
# 或在已启用 TIZI_BUILD_TESTS 的构建目录：
cmake --build editor/build --parallel 4
ctest --test-dir editor/build --output-on-failure
```

`editor_type_semantics` 使用生产 ProjectModel/StGenerator，覆盖两种格式的编辑、重复保存、重开和错误返回。对生成 ST 调用仓库 matiec，链接 C 测试程序并执行多个扫描周期，验证多维数组寻址、INT 函数返回 42、AT 输入/输出/内存位置、变量初值以及 RETAIN/NON_RETAIN 标志。

`editor_persistence` 增加窗口测试，验证 Return Type、可编辑 Type、AT Address、Qualifier 修改标脏并保存重开。已有 10 个项目往返、完整编译流水线、FBD 仿真与 traffic 仿真均通过。

## 运行时边界

测试中的 AT 地址由专用 C 测试桩提供真实内存指针，证明生成代码使用了地址，而不是证明 MCU I/O 已映射。现有默认驱动/SmartSim 尚未提供完整定位变量绑定，相关项目仍可能在目标链接阶段失败；物理映射和能力诊断继续由 P2-02 跟踪。

RETAIN 生成保留声明与 matiec 标志；本次验证不包含断电、进程退出或设备重启后的值恢复。当前运行时还需要保存/恢复策略与验收，不能将本机多扫描周期结果解释为已实现断电保持。这部分并入运行时及在线调试重点设计。
