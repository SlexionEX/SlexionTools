# =============================================================================
#  SlexionTools - CMake 构建脚本
# =============================================================================
#
#  【项目简介】
#    Windows 10 / 11 调优工具，Qt6 Widgets (C++) + 原生 Win32 API。
#    - 界面：Fluent Design 深色（FluentQt 静态库，MIT；Mica 背景）
#    - 注册表：RegUtil（纯 advapi32 封装，含 .reg 备份 / 恢复）
#    - 后续可逐步扩展 WinAero Tweaker 功能：新增一条 TweakItem 即可自动出界面
#
#  【环境要求】
#    1. CMake          >= 3.21
#    2. Qt 6           >= 6.5       （需要模块：Core / Gui / Widgets）
#    3. 编译器（二选一）
#       · MSVC 2022（推荐，配合 Qt 的 msvc2022_64 套件）
#       · MinGW 13.1.0（配合 Qt 的 mingw_64 套件，Qt 安装器自带）
#    4. 仅支持 Windows 平台（大量 Win32 / DWM API 调用）
#
#    下文命令里的 <qt> 代表 Qt 6 套件根目录，例如
#      <qt> = C:/Qt/6.12.0/msvc2022_64      （MSVC 套件）
#      <qt> = C:/Qt/6.12.0/mingw_64        （MinGW 套件）
#    仓库自带 toolchain.ps1，可自动定位 Qt / MSVC / Windows SDK。
#
#  【编译步骤】========================== 命令行（PowerShell / CMD）==========================
#
#   方式一：Visual Studio 生成器（最省事）
#   -------------------------------------------------------------------------
#     cd /d <repo>
#     cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
#           -DCMAKE_PREFIX_PATH="<qt>"
#     cmake --build build --config Release --parallel
#     :: 产物：build\bin\Release\SlexionTools.exe
#     :: （VS 2026 用户把生成器名换成 "Visual Studio 18 2026" 即可）
#
#   方式二：Ninja + MSVC（增量最快；必须先进 Developer Command Prompt）
#   -------------------------------------------------------------------------
#     :: vcvars64.bat 内部靠 reg.exe 探测 Windows SDK，部分环境下 reg.exe 会被拦截导致
#     :: INCLUDE / LIB / rc.exe 缺失，配置直接失败
#     call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
#     set PATH=<qt>/../../Tools/Ninja;%PATH%
#     cmake -S . -B build-msvc -G Ninja -DCMAKE_BUILD_TYPE=Release ^
#           -DCMAKE_PREFIX_PATH="<qt>"
#     cmake --build build-msvc
#
#   方式三：MinGW 13.1.0 + Ninja（无需装 Visual Studio）
#   -------------------------------------------------------------------------
#     set PATH=<qt>/../../Tools/mingw1310_64/bin;<qt>/../../Tools/Ninja;%PATH%
#     cmake -S . -B build-mingw -G Ninja -DCMAKE_BUILD_TYPE=Release ^
#           -DCMAKE_PREFIX_PATH="<qt>"
#     cmake --build build-mingw
#
#   方式四：Qt Creator
#   -------------------------------------------------------------------------
#     直接「打开文件或项目」→ 选择本 CMakeLists.txt → 选择 Qt 6 套件 → 构建。
#
#  【应用清单 (.manifest) 的处理 —— 改动前务必阅读】
#     见本文件下方「清单嵌入的工具链分流」注释块。两条工具链的嵌入机制完全不同，
#     且 MinGW 出错时**不会报错**（只是清单静默丢失，DPI 感知失效），极易漏检。
#     自检命令：
#       strings build-msvc/bin/Release/SlexionTools.exe | grep PerMonitorV2
#     另外 resources/app.manifest 的 XML 注释里禁止出现连续两个减号，否则
#     mt.exe 报 c1010070（详见该文件内注释）。
#
#  【运行前准备（重要）】
#    Qt 动态库不在系统 PATH 中时，exe 无法启动，需要先部署依赖：
#     · Qt 官方工具： windeployqt --release --no-translations <exe路径>
#       例：<qt>/bin/windeployqt.exe build\bin\Release\SlexionTools.exe
#     · 或者把 <qt>/bin 加入 PATH 后再运行。
#
#  ！！风险警告！！
#    本程序会修改 Windows 注册表。修改注册表存在系统风险，高危操作可能导致
#    系统异常，修改前务必备份。开发调试时请优先在虚拟机/快照中测试。
# =============================================================================

cmake_minimum_required(VERSION 3.21)

project(SlexionTools
    VERSION     0.4.0
    DESCRIPTION "Windows 10/11 Tuning Tool (Qt6 Widgets + Fluent UI)"
    LANGUAGES   CXX)

# -----------------------------------------------------------------------------
# 平台检查：本工程大量使用 Win32 / DWM API，仅支持 Windows
# -----------------------------------------------------------------------------
if(NOT WIN32)
    message(FATAL_ERROR "SlexionTools 仅支持 Windows 平台（使用 Win32 / DWM 原生 API）。")
endif()

# -----------------------------------------------------------------------------
# 基础构建设置
# -----------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Qt 的元对象编译器 / 资源编译器（Q_OBJECT、.qrc 必须开启）
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

# .rc 资源脚本（嵌入 app.manifest 与版本信息）需要启用 RC 语言
enable_language(RC)

# 可选：需要控制台输出（调试时方便看 qInfo/qWarning）时打开
option(SLEXIONTOOLS_CONSOLE "构建为控制台程序（便于查看调试输出）" OFF)

# -----------------------------------------------------------------------------
# 查找 Qt6（只需要 Core / Gui / Widgets，禁止 Qt Quick / QML）
#
# Qt 的定位顺序：
#   1. -DCMAKE_PREFIX_PATH=...（命令行显式指定）
#   2. 环境变量 QT_ROOT_DIR
#   3. toolchain.ps1 自动探测（仅 Windows；它会扫描常见的 Qt 安装位置）
# 都不行时 find_package 会给出明确报错。
# -----------------------------------------------------------------------------
if(WIN32 AND NOT DEFINED CMAKE_PREFIX_PATH)
    if(DEFINED ENV{QT_ROOT_DIR})
        set(CMAKE_PREFIX_PATH "$ENV{QT_ROOT_DIR}" CACHE PATH "Qt 6 kit" FORCE)
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/toolchain.ps1")
        # toolchain.ps1 只做探测，不改任何全局状态
        find_program(SLEXION_PWSH NAMES pwsh powershell)
        if(SLEXION_PWSH)
            execute_process(
                COMMAND "${SLEXION_PWSH}" -NoProfile -ExecutionPolicy Bypass
                        -Command ". '${CMAKE_CURRENT_SOURCE_DIR}/toolchain.ps1'; Resolve-QtKit"
                OUTPUT_VARIABLE _slexion_qt
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
            if(_slexion_qt AND EXISTS "${_slexion_qt}/lib/cmake/Qt6/Qt6Config.cmake")
                set(CMAKE_PREFIX_PATH "${_slexion_qt}" CACHE PATH "Qt 6 kit" FORCE)
                message(STATUS "Qt 6 kit auto-detected: ${_slexion_qt}")
            endif()
        endif()
    endif()
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)

# 关闭不需要的 Qt 附加模块，确保不会误引入 Quick/QML
set(QT_NO_CREATE_VERSIONLESS_TARGETS ON)

# -----------------------------------------------------------------------------
# FluentQt：MIT 授权的 C++ Widgets Fluent Design 组件库（静态库，仅依赖 Qt Widgets）
#   · 必须与主程序使用同一套 Qt / 编译器，故以 add_subdirectory 源码方式接入
#   · 关掉示例 / Gallery / 测试 / 安装规则，只编译库本体
#   · 以 git submodule 方式引入，版本固定在 tag v1.9.1
#     （上游：https://github.com/calvinhxx/Fluent-Qt）
#   · 首次克隆后需要初始化子模块：
#         git submodule update --init --recursive
# -----------------------------------------------------------------------------
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/Fluent-Qt/CMakeLists.txt")
    message(FATAL_ERROR
        "third_party/Fluent-Qt is missing or empty.\n"
        "Run: git submodule update --init --recursive")
endif()
set(FLUENT_QT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FLUENT_QT_BUILD_GALLERY OFF CACHE BOOL "" FORCE)
set(FLUENT_QT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FLUENT_QT_INSTALL OFF CACHE BOOL "" FORCE)
set(FLUENT_QT_ENABLE_WARNINGS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/Fluent-Qt "${CMAKE_BINARY_DIR}/fluentqt-build")

# Qt 官方推荐的工程初始化（设置 AUTOMOC 等、WinMain 入口等）
qt_standard_project_setup()

# -----------------------------------------------------------------------------
# 源文件清单
#   · src/core  —— 平台能力封装（注册表、数据模型）
#   · src        —— 界面与入口
#   · resources  —— QSS 皮肤、资源清单、Win32 资源脚本
# -----------------------------------------------------------------------------
set(SLEXIONTOOLS_SOURCES
    # ---- 入口与主窗口 ----
    src/main.cpp
    src/mainwindow.h
    src/mainwindow.cpp

    # ---- Fluent 风格消息框（替代原生 QMessageBox）----
    src/ui/fluentmessage.h
    src/ui/fluentmessage.cpp

    # ---- Fluent 图标工厂（内置 Fluent UI System Icons 字体，无外部图标资源）----
    src/ui/fluenticons.h
    src/ui/fluenticons.cpp

    # ---- 核心工具类 ----
    src/core/regutil.h            # 注册表读写 / .reg 备份与恢复 / 管理员检测
    src/core/regutil.cpp
    src/core/tweakitem.h          # 调优项数据结构（显示名/描述/风险/三态注册表值）
    src/core/tweakcatalog.h       # 全部功能的**数据总表**（15 分类 / 41 子页 / 138 项）
    src/core/tweakcatalog.cpp
    src/core/tweakmanager.h       # 调优引擎：读取 / 写入 / 恢复默认 / 状态文案
    src/core/tweakmanager.cpp
    src/core/tweakactions.h       # 动作分发：打开系统对话框 / 重置 / 创建快捷方式
    src/core/tweakactions.cpp
    src/core/xsudo.h              # XSudo：多身份启动引擎 + UAC 就地提权助手
    src/core/xsudo.cpp
    src/core/xsudodialog.h        # XSudo 输入表单（路径/参数/身份/交互/暂停）
    src/core/xsudodialog.cpp
    src/core/diskcleanup.h        # 磁盘清理引擎：扫描 + 清理（后台线程）
    src/core/diskcleanup.cpp
    src/ui/diskcleanupdialog.h    # 磁盘清理面板（扫描→勾选→清理→报告）
    src/ui/diskcleanupdialog.cpp

    # ---- 资源 ----
    # 资源文件必须叫 slexiontools.qrc，不能叫 resources.qrc：
    # Qt 的 AUTORCC 按文件名生成符号 qInitResources_<name>，FluentQt 静态库内部的
    # 资源文件也叫 resources.qrc（同样的符号）。同名时链接器只保留主程序那一份，
    # 库里 qrc_resources.cpp.obj 永远不会被拉进来 —— 表现就是 FluentQt 内置
    # 图标字体/图标目录全部加载失败（图标变豆腐块/字母），且没有任何报错。
    resources/slexiontools.qrc   # :/qss/cyberpunk.qss、:/icons/*.ico
    resources/app.rc              # 版本信息（VERSIONINFO）
    # app.manifest 必须列在 SOURCES 中（而不是写进 app.rc）：
    #   · Qt 的 qt_standard_project_setup() 会检测 SOURCES 里的 *.manifest，
    #     一旦发现就不再生成自己那份自动清单（<target>.exe.manifest），
    #     避免"两份 ID=1 MANIFEST"冲突（MSVC 报 CVT1100，windres 会留下重复资源）；
    #   · 实际嵌入由各工具链各自完成，见下面的 MINGW 分支。
    resources/app.manifest        # 清单：PerMonitorV2 / longPathAware / asInvoker
)

# -----------------------------------------------------------------------------
# 清单嵌入的**工具链分流**（这是本项目最容易踩坑的地方，改动前请读完）
#
#   · MSVC  —— 链接器原生支持：CMake 会自动带 /MANIFEST:EMBED,ID=1
#              /MANIFESTINPUT:<abs>/app.manifest，无需额外 .rc。
#   · MinGW —— windres **不会**自动处理 .manifest，必须由 .rc 显式编译成
#              ID=1 / RT_MANIFEST 资源，否则 exe 里根本没有清单，
#              DPI 感知 / longPathAware 全部失效（且没有任何报错，极难发现）。
#
#   因此仅在 MinGW 下追加 manifest.rc；MSVC 下绝不能加，否则资源重复。
# -----------------------------------------------------------------------------
if(MINGW)
    list(APPEND SLEXIONTOOLS_SOURCES resources/manifest.rc)
    message(STATUS "SlexionTools: MinGW 工具链 —— 追加 resources/manifest.rc 以嵌入应用清单")
endif()

# 后续继续扩展 WinAero Tweaker 功能时：只需在 src/core/tweakcatalog.cpp 里加数据，
# 需要新动作时在 src/core/tweakactions.cpp 里加一个分支，**不必改界面代码**。

# -----------------------------------------------------------------------------
# 目标定义
# -----------------------------------------------------------------------------
qt_add_executable(SlexionTools ${SLEXIONTOOLS_SOURCES})

# GUI 子系统（无控制台窗口）。若需要调试输出，可加 -DSLEXIONTOOLS_CONSOLE=ON
set_target_properties(SlexionTools PROPERTIES
    WIN32_EXECUTABLE $<NOT:$<BOOL:${SLEXIONTOOLS_CONSOLE}>>
    OUTPUT_NAME      "SlexionTools"
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}/bin/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release"
)

# -----------------------------------------------------------------------------
# 头文件搜索路径
#   core 内的头文件以 "regutil.h" / "tweakitem.h" 直接引用，因此把 core 也加入
# -----------------------------------------------------------------------------
target_include_directories(SlexionTools PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core"
)

# -----------------------------------------------------------------------------
# 依赖库
#   dwmapi   —— DwmSetWindowAttribute（DWMWA_USE_IMMERSIVE_DARK_MODE：
#                把系统标题栏刷成深色）
#   advapi32 —— 注册表 API（RegOpenKeyExW / RegSetValueExW / ...）
#   shell32  —— ShellExecuteExW（runas 提权重启）
#   user32   —— 窗口消息 / Windows 自绘控件（Qt 间接依赖，显式列出更清晰）
#   ole32    —— Qt 与 Shell API 依赖的 COM 基础库
# -----------------------------------------------------------------------------
target_link_libraries(SlexionTools PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    FluentQt::FluentQt
    dwmapi
    user32
    advapi32
    shell32
    ole32
)

# -----------------------------------------------------------------------------
# 编译宏与选项
# -----------------------------------------------------------------------------
target_compile_definitions(SlexionTools PRIVATE
    UNICODE                      # 使用 Unicode 版 API（注册表宽字符接口必需）
    _UNICODE
    WIN32_LEAN_AND_MEAN          # 精简 windows.h，避免与 Qt 头文件冲突
    NOMINMAX                     # 禁止 windows.h 定义 min/max 宏
    WINVER=0x0A00                # Windows 10
    _WIN32_WINNT=0x0A00
    # QT_NO_CAST_FROM_ASCII / QT_NO_CAST_TO_ASCII 已移除：
    #   FluentQt 的公开头文件使用 `QString s = "..."` 的默认构造形式，
    #   这两个宏会让第三方头文件直接编译失败（QString(const char*) 被 delete）。
    #   本项目自身仍统一使用 QStringLiteral，不受影响。
)

if(MSVC)
    # /utf-8   ：源码按 UTF-8 解析（本项目源码含中文注释，必须有）
    # /W4      ：较高警告等级
    # /permissive- ：更严格的标准符合性
    target_compile_options(SlexionTools PRIVATE
        /utf-8
        /W4
        /permissive-
        /MP
        /Zc:__cplusplus
    )
    target_compile_definitions(SlexionTools PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(MINGW)
    target_compile_options(SlexionTools PRIVATE
        -Wall
        -Wextra
        -finput-charset=UTF-8
        -fexec-charset=UTF-8
        -Wno-unused-parameter
        # 分类表使用聚合初始化并依赖默认成员初值，此警告无实际意义
        -Wno-missing-field-initializers
        # GetProcAddress 取未公开 API（SetWindowCompositionAttribute / RtlGetVersion）
        # 时必然要把 FARPROC 转成具体函数指针，属标准做法
        -Wno-cast-function-type
    )
    # MinGW 下链接 DWM/Shell 库需要显式声明
    target_link_libraries(SlexionTools PRIVATE m)
endif()

# -----------------------------------------------------------------------------
# 可选：Debug 构建时自动执行 windeployqt（把 Qt DLL 复制到输出目录）
#   需要 Qt 提供的 windeployqt 目标，部分安装不包含，故默认关闭。
#   手动部署方法见文件开头的「运行前准备」。
# -----------------------------------------------------------------------------
option(SLEXIONTOOLS_RUN_WINDEPLOYQT "构建后自动运行 windeployqt" OFF)
if(SLEXIONTOOLS_RUN_WINDEPLOYQT AND TARGET Qt6::windeployqt)
    add_custom_command(TARGET SlexionTools POST_BUILD
        COMMAND Qt6::windeployqt
                --no-translations
                --no-compiler-runtime
                "$<TARGET_FILE:SlexionTools>"
        COMMENT "运行 windeployqt 部署 Qt 运行时")
endif()
