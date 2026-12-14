# TiZi 右侧 Library

## 使用方式

- 单击条目可查看说明、输入输出和类型。双击会插入当前编辑器，也可以拖到画布或文本中的指定位置。右键选择“查看属性…”可打开完整预览。
- 搜索会忽略首尾空格和大小写，匹配名称、分类、说明、端口名和类型。分类命中时显示其全部条目。清空搜索后恢复原来的展开状态。
- “User-defined POU”显示当前项目的函数和功能块。编辑描述、变量接口或函数返回类型时，库会同步刷新。程序不列入可调用条目，不允许直接调用当前 POU 自身。已经放到画布上的块保留其端口和连线，修改接口后需检查旧调用。
- 在图形编辑器中，双击库条目会在可见区域中心附近寻找空位。拖动可自行确定位置。对 ADD、MUX、CONCAT 等可扩展函数单击右键可增加输入或删除最后一个输入。最少端口数量取自库定义，有连线或已取反的末尾输入受到保护。
- 双击画布上的功能块可以改实例名。新建实例时自动添加本地声明，改名时同步声明，撤销或重做时一起更新。多个调用可共享同类型实例。单独给共享实例中的一次调用改用新名称，会为它建立独立声明。
- 在 ST 和 IL 中，插入后请把 `arg1`、`arg2` 等替换为实际操作数。选中变量再双击会用它填入第一个参数。选中同类型功能块实例名可复用该实例，否则自动创建本地实例。文本的撤销记录与变量表独立，删除调用时保留声明。IL 的二元运算符使用累加器，标准功能块通过 `CAL` 按声明顺序传参。

## 兼容性与代码生成

- 界面、图形元件和编译器共用 `editor/src/core/models/BlockLibrary.h` 中的标准库读取逻辑。应用优先使用内嵌资源 `:/conf/library.xml`，命令行工具也支持从文件读取。
- 功能块的 EN 和 ENO 是布尔使能端口。属性界面按端口名查类型。RTC 的输入为 EN、IN、PDT，输出为 ENO、Q、CDT。旧版若将两行 EN 合并保存为一个端口，打开图形时保留原 EN 线并补回 IN。需要用信号加载预置时间时，请核对并连接 IN。
- 图中的 `*_TO_INT` 等通用转换根据输入类型生成具体函数名。文本编辑器优先读取选中变量的类型，无法确定时显示类型选择框。TRUNC 根据直接连接的目标推断整数类型，缺少约束时采用 DINT。若同时接到多种整数类型，需显式转换。
- 随软件分发的 Linux 和 macOS matiec 库补充了 ATAN2、SUB_DT、SUB_DATE、SUB_TOD、ADD_DATE_TIME 的声明及实现，修正了 XOR 和 BOOL_TO_BOOL 的 C 实现。部署或替换工具链时，需同时带上对应的 `lib/ieclib.txt` 和 `lib/C/iec_std_functions.h`。

## 回归检查

从仓库根目录运行以下命令。需要 Qt 6、Python 3、C 编译器和当前平台配套的 matiec。

```sh
cmake -S editor -B editor/build -DTIZI_BUILD_TESTS=ON
cmake --build editor/build --parallel
QT_QPA_PLATFORM=offscreen editor/build/TiZiPersistenceTests libraryPanel libraryTemplates libraryBlockEditing blockDeclarations
ctest --test-dir editor/build -R '^editor_library$' --output-on-failure
```

`libraryTemplates` 使用编辑器实际插入的模板，填充有类型的操作数后，分别编译 ST 和 IL。图形测试由 `editor/tests/library_cases.py` 构造，结果写入构建目录的 `library-check/compiler-results.json`。

| 检查项 | 数量 | 覆盖内容 |
| --- | ---: | --- |
| 标准条目 | 111 | 82 个函数和 29 个功能块，从 FBD 生成 ST，编译成 C 并链接 |
| 扩展输入 | 14 | 每个可扩展函数增加一个输入，再生成、编译和链接 |
| 运行断言 | 18 | 转换、截断、反正切、位运算、日期时间、RTC、自定义函数的输出和 IN_OUT 回写 |

编译链接检查不会对任意默认输入执行程序扫描，避免除零等无效输入。运行断言使用指定的输入值和预期结果。当前验证环境为 Linux，未覆盖每个泛型重载、macOS 实机或实体 PLC。

另做了一次组合检查，将类型选择器允许的 389 组具体转换写入同一个 ST 程序。Linux 下通过了 iec2iec 校验、iec2c 生成和 C 链接。该检查不计入上表，也没有逐组验证转换数值。
