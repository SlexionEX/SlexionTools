# =============================================================================
#  SlexionSetup - 安装程序构建脚本
# =============================================================================
#
#  【定位】
#    这是与主程序**独立**的 CMake 工程（不是 add_subdirectory）：
#    安装程序要能单独构建、单独发布，且不能因为主程序加功能而牵连重编。
#
#  【为什么要单独链接一份 Qt】
#    安装程序是 Qt Widgets 程序，自身就需要 Qt6Core/Gui/Widgets。
#    构建产物 SlexionSetup.exe 本身只有约 300 KB，运行时依赖同目录下的 Qt DLL
#    （由 windeployqt 部署）。**安装内容不在 exe 里**，而是打包时追加到 exe 末尾，
#    见 tools/make_installer_package.py。
#
#  【编译步骤】
#    set PATH=D:\Programs\Qt\Tools\mingw1310_64\bin;D:\Programs\Qt\Tools\Ninja;%PATH%
#    cmake -S installer -B build-installer -G Ninja -DCMAKE_BUILD_TYPE=Release ^
#          -DCMAKE_PREFIX_PATH="D:/Programs/Qt/6.11.1/mingw_64"
#    cmake --build build-installer
#    :: 产物：build-installer/SlexionSetup.exe
# =============================================================================

cmake_minimum_required(VERSION 3.21)

project(SlexionSetup
    VERSION     0.4.0
    DESCRIPTION "SlexionTools Installer (Qt6 Widgets, Cyberpunk UI)"
    LANGUAGES   CXX)

if(NOT WIN32)
    message(FATAL_ERROR "SlexionSetup 仅支持 Windows 平台（使用 Shell / 注册表 / COM API）。")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

enable_language(RC)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

# -----------------------------------------------------------------------------
# 源文件
# -----------------------------------------------------------------------------
set(SETUP_SOURCES
    src/main.cpp
    src/installerwindow.h
    src/installerwindow.cpp
    src/installthread.h
    src/installthread.cpp
    src/installtask.h
    src/installtask.cpp
    src/sxpackage.h
    src/sxpackage.cpp
    src/sysutil.h
    src/sysutil.cpp
    src/neonwidgets.h
    src/neonwidgets.cpp

    resources/setup.qrc
    resources/setup.rc
    # 清单必须列在 SOURCES 里：Qt 的 _qt_internal_finalize_windows_app() 一旦
    # 发现 *.manifest 就不再生成自己那份（否则会覆盖掉 dpiAwareness）
    resources/app.manifest
)

# MinGW：清单要靠 .rc 显式嵌入；MSVC：链接器自动嵌入，绝不能重复
if(MINGW)
    list(APPEND SETUP_SOURCES resources/manifest.rc)
endif()

qt_add_executable(SlexionSetup ${SETUP_SOURCES})

set_target_properties(SlexionSetup PROPERTIES
    WIN32_EXECUTABLE TRUE
    OUTPUT_NAME      "SlexionSetup"
    RUNTIME_OUTPUT_DIRECTORY         "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG   "${CMAKE_BINARY_DIR}"
)

target_include_directories(SlexionSetup PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_link_libraries(SlexionSetup PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    advapi32    # 卸载登记
    shell32     # ShellExecuteExW（提权）/ SHGetKnownFolderPath
    ole32       # COM（IShellLink）
    uuid        # CLSID_ShellLink / IID_IShellLinkW / FOLDERID_*
    user32
)

target_compile_definitions(SlexionSetup PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    QT_NO_CAST_FROM_ASCII
    QT_NO_CAST_TO_ASCII
)

if(MSVC)
    target_compile_options(SlexionSetup PRIVATE /utf-8 /W4 /permissive- /MP /Zc:__cplusplus)
    target_compile_definitions(SlexionSetup PRIVATE _CRT_SECURE_NO_WARNINGS)
elseif(MINGW)
    target_compile_options(SlexionSetup PRIVATE
        -Wall -Wextra
        -finput-charset=UTF-8 -fexec-charset=UTF-8
        -Wno-unused-parameter
        -Wno-missing-field-initializers
    )
endif()
