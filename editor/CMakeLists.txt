cmake_minimum_required(VERSION 3.16)

# 项目名称：TiZi
# 版本：0.1.0
# 语言：C++
project(TiZi VERSION 0.1.0 LANGUAGES C CXX)

# ==========================================
# 1. 基础配置
# ==========================================
# Share the controller's exact UCODE verifier with Build and Download.
add_library(tizi_resource STATIC ../runtime/core/resource.c)
target_compile_definitions(tizi_resource PRIVATE TZ_EXECUTION_DEBUG)
target_include_directories(tizi_resource PRIVATE ../runtime/include)
if(UNIX)
    target_link_libraries(tizi_resource PUBLIC m)
endif()
set_target_properties(tizi_resource PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 自动处理 Qt 的 MOC (元对象编译器), UIC (UI文件), RCC (资源文件)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# ==========================================
# 2. 查找 Qt6 组件
# ==========================================
# Widgets: 基础窗口控件
# Core: 核心非GUI功能
# Gui: 绘图基础
# Svg: 用于渲染矢量电气符号 (关键)
# Xml: 用于保存/加载 PLC 项目文件
# PrintSupport: 用于打印梯形图
find_package(Qt6 COMPONENTS
    Widgets
    LinguistTools
    Core
    Gui
    Svg
    Xml
    PrintSupport
    SerialPort
    Network
    REQUIRED
)

# ==========================================
# 3. 源文件管理
# ==========================================
# 这里我们显式列出文件，而不是用 GLOB，这样工程结构更清晰，改名更安全。
# 随着项目开发，你需要不断往这里添加新的 .cpp 和 .h 文件。

set(PROJECT_SOURCES
    # 入口
    src/main.cpp
    
    # App 层 (主窗口 + 项目管理)
    src/app/UiLanguage.cpp
    src/app/UiLanguage.h
    src/app/ProjectScheduleDialog.cpp
    src/app/ProjectScheduleDialog.h
    src/app/TypeEditor.h
    src/plugins/plugins.cpp
    src/plugins/LibraryPlugins.h
    src/app/LibraryPanel.cpp
    src/app/LibraryPanel.h
    src/app/MainWindow.cpp
    src/app/DebugTools.cpp
    src/app/ProjectTools.cpp
    src/app/PlcConnection.cpp
    src/app/PlcConnectionDialogs.cpp
    src/app/DeploymentDialog.cpp
    src/app/MainWindow.h
    src/app/ProjectManager.cpp
    src/app/ProjectManager.h
    src/app/DriverModes.h
    src/app/BuildProject.cpp
    src/core/compiler/UcodeBuild.cpp src/core/compiler/UcodeBuild.h
    src/app/DriverManager.cpp
    src/app/UcodeDiagnostics.h
    src/app/UcodeDiagnostics.cpp
    src/app/BlockPropertiesDialog.h
    src/app/BlockPropertiesDialog.cpp

    # Editor 层 (我们先预留这些位置，后续会填入具体代码)
    src/editor/scene/LadderScene.cpp
    src/editor/scene/LadderScene.h
    src/editor/scene/LadderView.cpp
    src/editor/scene/LadderView.h
    src/editor/scene/PlcOpenViewer.h
    src/editor/scene/WireGeometry.h
    src/editor/scene/CanvasGrid.h
    src/editor/scene/WireRouter.h
    src/editor/scene/WireRouter.cpp
    src/editor/scene/PlcOpenViewer.cpp
    src/editor/scene/Networks.cpp
    src/editor/scene/PlcOpenSerialization.cpp
    src/editor/items/SfcItem.h
    src/editor/items/SfcItem.cpp
    src/core/models/SfcGraph.h
    src/editor/items/BaseItem.h
    src/editor/items/ContactItem.h
    src/editor/items/ContactItem.cpp
    src/editor/items/CoilItem.h
    src/editor/items/CoilItem.cpp
    src/editor/items/WireItem.h
    src/editor/items/WireItem.cpp
    src/core/compiler/StGenerator.h
    src/core/compiler/BuildOutput.h
    src/core/compiler/StGenerator.cpp
    src/core/compiler/GraphTypes.h
    src/comm/DeviceDebugSession.h
    src/comm/DeviceDebugSession.cpp
    src/sim/simdebugsession.h
    src/sim/simdebugsession.cpp
    src/sim/smartsim.h
    src/sim/DebugTraceView.h
    src/sim/smartsim.cpp
    src/sim/UcodeDebug.cpp

    # Editor 元件（新增）
    src/editor/items/FunctionBlockItem.h
    src/editor/items/FunctionBlockItem.cpp
    src/editor/items/VarBoxItem.h
    src/editor/items/ConnectorItem.cpp
    src/editor/items/ConnectorItem.h
    
    # Core 层 — 数据模型
    src/core/models/VariableDecl.h
    src/core/models/IecType.h
    src/core/models/BlockLibrary.h
    src/core/models/PouModel.h
    src/core/models/PouModel.cpp
    src/core/models/ProjectModel.h
    src/core/models/ProjectModel.cpp
    src/core/models/ProjectEdits.cpp

    # 工具类
    src/utils/StHighlighter.h
    src/utils/StHighlighter.cpp
    src/utils/UndoStack.h
    src/utils/UndoStack.cpp

    # 通信 / 下载
    src/comm/IPlcTransport.h
    src/comm/SerialTransport.h
    src/comm/SerialTransport.cpp
    src/comm/TcpTransport.h
    src/comm/TcpTransport.cpp
    src/comm/PlcProtocol.h
    src/comm/UcodeTarget.h
    src/comm/PlcProtocol.cpp
    src/comm/DownloadDialog.h
    src/comm/DownloadDialog.cpp

    # 资源文件
    resources/tizi.qrc
)

# ==========================================
# 4. 定义可执行文件
# ==========================================
# 在 Windows 上开启 WIN32 选项，避免运行时弹出黑色控制台窗口
if(WIN32)
    add_executable(TiZi WIN32 ${PROJECT_SOURCES})
else()
    add_executable(TiZi ${PROJECT_SOURCES})
endif()

# English is the source language. Embed the compiled Chinese catalog so
# installed applications do not depend on the source/build directory.
qt6_add_lrelease(TiZi TS_FILES translations/tizi_zh_CN.ts QM_FILES_OUTPUT_VARIABLE TIZI_QM)
get_target_property(QMAKE_EXECUTABLE Qt6::qmake IMPORTED_LOCATION)
execute_process(COMMAND "${QMAKE_EXECUTABLE}" -query QT_INSTALL_TRANSLATIONS
    OUTPUT_VARIABLE QT_TRANSLATIONS_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)
set(QTBASE_ZH "${QT_TRANSLATIONS_DIR}/qtbase_zh_CN.qm")
if(EXISTS "${QTBASE_ZH}")
    list(APPEND TIZI_QM "${QTBASE_ZH}")
endif()
foreach(qm IN LISTS TIZI_QM)
    get_filename_component(filename "${qm}" NAME)
    set_source_files_properties("${qm}" PROPERTIES QT_RESOURCE_ALIAS "${filename}")
endforeach()
qt6_add_resources(TiZi editor_translations PREFIX "/i18n" FILES ${TIZI_QM})

# ==========================================
# 4b. 编译时宏：工具路径（源码目录绝对路径，仅开发时使用）
# ==========================================
if(APPLE)
    set(TIZI_MATIEC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tools/matiec_mac")
else()
    set(TIZI_MATIEC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tools/matiec_linux")
endif()

target_compile_definitions(TiZi PRIVATE
    LIBRARY_XML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/conf/library.xml"
    UCODE_TOOLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tools"
    MATIEC_DIR="${TIZI_MATIEC_DIR}"
    SIM_RUNTIME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tools/sim_runtime"
    XCODE_RUNTIME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../runtime"
    WAMR_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tools/wasm_linux"
    DRIVERS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/drivers"
    WASI_SDK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tools/wasm/wasi-sdk"
)

# ==========================================
# 5. 链接库
# ==========================================
target_link_libraries(TiZi PRIVATE
    tizi_resource
    Qt6::Widgets
    Qt6::Core
    Qt6::Gui
    Qt6::Svg
    Qt6::Xml
    Qt6::PrintSupport
    Qt6::SerialPort
    Qt6::Network
)

# ==========================================
# 6. 编译选项优化
# ==========================================
if(MSVC)
    target_compile_options(TiZi PRIVATE /W3 /MP) # MSVC: 3级警告，多核编译
else()
    target_compile_options(TiZi PRIVATE -Wall -Wextra) # GCC/Clang: 开启大部分警告
endif()

# ==========================================
# 7. 安装部署 (可选)
# ==========================================
install(FILES ../runtime/include/tizi_firmware.def ../tools/tizi_resource.py ../tools/tizi_ucode.py ../tools/tizi_link.py ../tools/tizi_ir.py ../tools/tizi_image.py ../tools/tizi_values.py ../tools/tizi_control.py DESTINATION bin/ucode)
install(DIRECTORY tests/drivers/linux tests/drivers/lpc824 tests/drivers/macos DESTINATION bin/drivers)
install(TARGETS TiZi
    BUNDLE DESTINATION .
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES resources/org.openplcx.TiZi.desktop DESTINATION share/applications)
    install(FILES resources/images/tizi.svg DESTINATION share/icons/hicolor/scalable/apps
            RENAME org.openplcx.TiZi.svg)
endif()

option(TIZI_BUILD_TESTS "Build editor persistence regression tests" OFF)
if(TIZI_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    set(TEST_SOURCES ${PROJECT_SOURCES})
    list(REMOVE_ITEM TEST_SOURCES src/main.cpp)
    # Only the compatibility test exercises the old scene-to-C prototype.
    # The editor and SmartSim both compile the saved model via StGenerator.
    add_executable(TiZiPersistenceTests tests/editor_persistence_test.cpp
        tests/legacy/CodeGenerator.cpp tests/legacy/CodeGenerator.h ${TEST_SOURCES})
    add_dependencies(TiZiPersistenceTests TiZi_lrelease)
    qt6_add_resources(TiZiPersistenceTests test_translations PREFIX "/i18n" FILES ${TIZI_QM})
    get_target_property(EDITOR_DEFINITIONS TiZi COMPILE_DEFINITIONS)
    get_target_property(EDITOR_LIBRARIES TiZi LINK_LIBRARIES)
    target_compile_definitions(TiZiPersistenceTests PRIVATE ${EDITOR_DEFINITIONS}
        TIZI_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(TiZiPersistenceTests PRIVATE ${EDITOR_LIBRARIES} Qt6::Test)
    add_executable(TiZiProtocolTests tests/protocol_test.cpp src/sim/UcodeDebug.cpp src/comm/DeviceDebugSession.cpp src/comm/SerialTransport.cpp src/sim/simdebugsession.cpp src/comm/PlcProtocol.cpp src/comm/TcpTransport.cpp src/comm/IPlcTransport.h)
    target_compile_definitions(TiZiProtocolTests PRIVATE TIZI_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(TiZiProtocolTests PRIVATE tizi_resource Qt6::Core Qt6::Network Qt6::SerialPort Qt6::Test)
    add_test(NAME editor_protocol COMMAND TiZiProtocolTests)
    set_tests_properties(editor_protocol PROPERTIES TIMEOUT 60)
    add_test(NAME editor_persistence COMMAND TiZiPersistenceTests)
    set_tests_properties(editor_persistence PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    add_executable(TiZiTypeSemanticsTests tests/type_semantics_test.cpp
        src/core/models/ProjectModel.cpp src/core/models/PouModel.cpp src/core/compiler/StGenerator.cpp)
    target_compile_definitions(TiZiTypeSemanticsTests PRIVATE MATIEC_DIR="${TIZI_MATIEC_DIR}")
    target_link_libraries(TiZiTypeSemanticsTests PRIVATE Qt6::Core Qt6::Xml Qt6::Test)
    add_test(NAME editor_type_semantics COMMAND TiZiTypeSemanticsTests)
    set_tests_properties(editor_type_semantics PROPERTIES TIMEOUT 120)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME editor_ucode_compiler COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/ucode_compiler.py)
    add_executable(TiZiStgen tests/stgen_cli.cpp src/core/compiler/StGenerator.cpp)
    target_include_directories(TiZiStgen PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(TiZiStgen PRIVATE Qt6::Core Qt6::Xml)
    target_compile_definitions(TiZiStgen PRIVATE LIBRARY_XML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/src/conf/library.xml")
    add_test(NAME editor_graph_semantics COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/audit_graph_compiler.py
        --stgen $<TARGET_FILE:TiZiStgen> --output ${CMAKE_CURRENT_BINARY_DIR}/graph-semantics
        --matiec ${TIZI_MATIEC_DIR})
    set_tests_properties(editor_graph_semantics PROPERTIES TIMEOUT 240)
    add_test(NAME editor_library COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/audit_graph_compiler.py --library
        --stgen $<TARGET_FILE:TiZiStgen> --output ${CMAKE_CURRENT_BINARY_DIR}/library-check
        --matiec ${TIZI_MATIEC_DIR})
    set_tests_properties(editor_library PROPERTIES TIMEOUT 240)
    add_test(NAME editor_xcode COMMAND ${CMAKE_COMMAND} -E env
        "TIZI_TEST_BIN=$<TARGET_FILE:TiZiPersistenceTests>"
        ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/verify_xcode_pipeline.py)
    set_tests_properties(editor_xcode PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
endif()
