# SlexionTools

Windows 10 / 11 调优工具（Qt6 Widgets + C++ + 原生 Win32 API），界面使用 **赛博朋克（Neon Noir）深色皮肤**，
UI 控件层使用 [Fluent-Qt](https://github.com/calvinhxx/Fluent-Qt)（MIT，以 git submodule 引入，固定 v1.9.1）。
**不使用 Qt Quick / QML**。

> ⚠️ **风险警告**
> 本程序会修改 Windows 注册表。**修改注册表存在系统风险，高危操作可能导致系统异常**
> （系统无法启动、登录失败、资源管理器崩溃、Windows 更新异常、安全防护失效等）。
> **修改前务必备份！** 首次使用请先点击主界面的「备份注册表」生成 `.reg` 文件。
> 建议先在虚拟机或系统还原点保护下测试。

## 安装器预览

| 安装首屏 | 卸载确认 |
|---|---|
| ![安装首屏](docs/screenshot_install.png) | ![卸载确认](docs/screenshot_uninstall.png) |

---

## 〇、开源速览

| 项 | 值 |
|---|---|
| 许可 | **MIT**（见 `LICENSE`） |
| 界面 | Qt 6 Widgets（不使用 Qt Quick / QML） |
| UI 组件库 | [Fluent-Qt](https://github.com/calvinhxx/Fluent-Qt) v1.9.1，MIT，**git submodule** |
| 平台 | 仅 Windows（大量 Win32 / DWM API 调用） |
| 编译器 | MSVC 2022 或 MinGW 13.1.0 |

**克隆后先初始化子模块**（Fluent-Qt 以 submodule 方式引入）：

```bash
git clone https://github.com/<you>/SlexionTools.git
cd SlexionTools
git submodule update --init --recursive
```

**编译**（`<qt>` = Qt 6 套件根目录，如 `C:/Qt/6.12.0/msvc2022_64`）：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="<qt>"
cmake --build build
```

仓库自带 `toolchain.ps1`，可自动定位 Qt / MSVC / Windows SDK：

```powershell
. .\toolchain.ps1
Resolve-QtKit        # -> C:\Qt\6.12.0\msvc2022_64
Resolve-MsvcToolchain # -> @{ Msvc = ...; Sdk = 10.0.28000.0 }
```

> 完整说明见下文「二、编译与运行」。

---

## 一、项目目录结构

```
<repo>\
│
├─ CMakeLists.txt                  ← CMake 构建脚本（文件头部注释内含完整编译步骤）
├─ README.md                       ← 本文件
├─ .gitignore
│
├─ resources\                      ← 资源（QSS 皮肤 / 图标 / 资源清单 / Win32 资源）
│   ├─ resources.qrc               ← Qt 资源清单：qss 与图标打包进 exe
│   ├─ qss\
│   │   └─ cyberpunk.qss           ← 赛博朋克皮肤（含 @TOKEN@ 主题变量）
│   ├─ icons\
│   │   ├─ blank.ico               ← 全透明图标（14 种尺寸 1→256）：去掉快捷方式箭头 / NTFS 蓝箭头
│   │   ├─ slexion.ico             ← 应用图标（10 种尺寸 16→256，由 tools/make_app_icon.py 导出）
│   │   ├─ slexion_1024.png        ← 图标母版（1024，便于重新裁切）
│   │   ├─ slexion_256.png         ← 文档 / 预览用
│   │   └─ src\                    ← AI 原始生成图（带水印，仅作溯源，不参与构建）
│   ├─ app.rc                      ← Win32 资源脚本：ICON + 版本信息（VERSIONINFO）
│   ├─ manifest.rc                 ← **仅 MinGW 使用**：把 app.manifest 编成 RT_MANIFEST 资源
│   └─ app.manifest                ← 应用清单：DPI 感知 / longPathAware / asInvoker
│                                     （列在 CMake target SOURCES 中，由 CMake/链接器嵌入）
│
├─ installer\                      ← 安装 / 卸载程序（**独立 CMake 工程**，不属于主 target）
│   ├─ CMakeLists.txt              ← 单独构建：-S installer -B build-installer
│   ├─ resources\
│   │   ├─ setup.qss               ← 安装程序皮肤（与主程序同源配色）
│   │   ├─ setup.qrc               ← 皮肤 + logo + 勾选指示图
│   │   ├─ setup.rc                ← ICON + VERSIONINFO
│   │   ├─ app.manifest            ← 与主程序同一份清单（asInvoker / PerMonitorV2）
│   │   ├─ manifest.rc             ← 仅 MinGW：显式嵌入清单
│   │   ├─ slexion.ico             ← 图标
│   │   ├─ logo_256/128/64.png     ← 透明底 logo（叠在深色渐变上）
│   │   └─ check.png               ← QCheckBox 勾选指示图
│   └─ src\
│       ├─ main.cpp                ← 入口：安装 / 卸载 / 静默 / 截图 四种命令行模式
│       ├─ installerwindow.h/.cpp  ← 无边框赛博朋克界面（步骤导轨 / 选项 / 进度 / 完成）
│       ├─ neonwidgets.h/.cpp      ← 自绘：霓虹进度条、步骤导轨（QSS 画不出外发光）
│       ├─ installtask.h/.cpp      ← 安装 / 卸载的**纯逻辑**（界面与静默模式共用）
│       ├─ installthread.h/.cpp    ← 把上述逻辑放进 QThread，进度回主线程
│       ├─ sxpackage.h/.cpp        ← 读 exe 末尾附加数据的自解包归档
│       └─ sysutil.h/.cpp          ← 提权 / IShellLink 快捷方式 / 卸载登记 / 自删除
│
├─ tools\
│   ├─ make_blank_ico.py           ← 重新生成上述透明图标（自带 XOR/AND 掩码自检）
│   ├─ verify_blank_ico.py         ← 用 Win32 真实渲染路径验证图标不会被画成黑块
│   ├─ make_app_icon.py            ← AI 主图 → 去水印裁切 → 多尺寸 ICO + 透明 logo
│   └─ make_installer_package.py   ← 把 exe + 文件目录打成单文件安装包（追加归档）
│
└─ src\
    ├─ main.cpp                    ← 程序入口：主题初始化 + 数据自检 + 权限检测 + 弹窗警告
    ├─ mainwindow.h                ← 主窗口声明
    ├─ mainwindow.cpp              ← 主窗口实现（分类树 / 卡片 / 状态栏 / 写入流程）
    │
    └─ core\                       ← 平台能力封装层（与界面解耦）
        ├─ regutil.h               ← 注册表工具类声明
        ├─ regutil.cpp             ← 注册表读写 / .reg 导出备份 / .reg 恢复 / 管理员检测
        ├─ tweakitem.h             ← 调优项数据结构（显示名/描述/风险/三态注册表值）
        ├─ tweakcatalog.h/.cpp     ← **功能总表**：15 个分类 / 42 个子页 / 155 条功能，全部是数据
        ├─ tweakmanager.h/.cpp     ← 调优引擎：读取当前值 / 写入 / 恢复默认 / 状态文案
        └─ tweakactions.h/.cpp     ← 动作分发：打开系统对话框 / 重置 / 创建快捷方式 / 说明
```

> 早期版本用 DWM 做过 Win11 Mica 云母材质（`core/micahelper.*`），现已整体移除。
> 当前窗口壳由 FluentQt 提供：标题栏与左侧分类栏使用 Acrylic 材质，
> 右侧内容区使用不透明 Fluent 深色。标题栏走 Windows 原生窗口，
> 以保留最大化 / 最小化动画；详见「八、Fluent 界面（FluentQt）」。

### 扩展方式（加功能**不需要**改界面代码）

整条链路是数据驱动的，各司其职：

```
tweakcatalog.cpp   ──►   TweakItem（数据）
      │                     │
      │                     ├─► MainWindow      按 widgetHint 自动生成控件（勾选/单选/数值/颜色/按钮）
      │                     ├─► TweakManager    按 regRoot/regSubKey 读写、比对、恢复默认
      │                     └─► TweakActions    button 型条目执行具体动作
      ▼
  界面 / 引擎 / 动作三者都不认识"具体某个功能"，只认识 TweakItem 的字段
```

- **加一个注册表类功能**：在 `tweakcatalog.cpp` 里追加一条 `ItemBuilder(...)....build()`。
- **加一个动作类功能**：目录里写 `.button("动作ID", "按钮文字", "参数")`，
  再到 `tweakactions.cpp` 的 `run()` 里补一个分支，并把 ID 加进 `buildKnownIds()`。
  忘了实现也不会静默失败 —— 启动时的数据自检会打出告警。
- **换配色**：只改 `MainWindow::cyberpunkTokens()` 里的色值。

---

## 二、编译步骤

### 环境要求

| 项目 | 要求 |
| --- | --- |
| 平台 | Windows 10 / 11（x64） |
| CMake | ≥ 3.21 |
| Qt | ≥ 6.5，需包含 **Core / Gui / Widgets**（不需要 Quick/QML） |
| 编译器 | MSVC 2022（推荐）或 MinGW 13.1.0 |

本机已验证可用的环境（下列路线均已实测编译通过）：

- Qt：**`<qt>`**（2026-11-10 装回；下面所有命令都按它写）
- MinGW：`<qt>\..\Tools\mingw1310_64`（**GCC 13.1.0**，`windres.exe` 必须进 PATH）
- Ninja：**不在 Qt 套件里**，用 pip 装的 `ninja.exe`（`<python>\Scripts\ninja.exe`）；
  ⚠ 本机 `ninja` 不是可执行文件，CMake 调它会报
  `inappropriate file type or format` 然后莫名其妙地说 `CMAKE_CXX_COMPILER not set`，
  所以配置时必须显式给 `-DCMAKE_MAKE_PROGRAM=<ninja.exe 全路径>`
- CMake：`C:\Program Files\CMake\bin\cmake.exe`（4.4.3）
- ⚠ **MSVC 套件当前未安装**：文中 `msvc2022_64` 相关命令是保留的能力说明，
  要跑 MSVC 链得先用 Qt 维护工具补装该套件。MinGW 链是当前唯一实测可用的。
- Visual Studio：`18 Community`（VS 2026，MSVC 14.51），路径
  `C:\Program Files\Microsoft Visual Studio\18\Community`
- Windows SDK：`10.0.28000.0`

### 方式一：Visual Studio 生成器（最省事，已在 VS 18 2026 实测）

```bat
cd /d <repo>
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 ^
      -DCMAKE_PREFIX_PATH="<qt>"
cmake --build build --config Release --parallel
:: 产物：build\bin\Release\SlexionTools.exe
```

> 若装的是 VS 2022，把生成器名换成 `"Visual Studio 17 2022"` 即可，其余不变。

### 方式二：Ninja + MSVC（增量编译最快，**需先执行 vcvars64.bat**，已实测）

```bat
:: 注意：vcvars64.bat 内部会调用 reg.exe 探测 Windows SDK 版本，
::       若 reg.exe 被安全策略/沙箱拦截，INCLUDE/LIB/rc.exe 会缺失，配置直接失败。
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"

set PATH=<qt>\..\..\Tools\Ninja;%PATH%
cd /d <repo>
cmake -S . -B build-msvc -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_PREFIX_PATH="<qt>"
cmake --build build-msvc
:: 产物：build-msvc\bin\Release\SlexionTools.exe
```

> **没有 `cmd.exe` 时**（沙箱 / 受限终端禁止调用 `cmd.exe`）：用 VS 自带的
> Developer PowerShell 模块代替 `vcvars64.bat`，纯 PowerShell 也能完成同样的构建：
>
> ```powershell
> $vs = "C:\Program Files\Microsoft Visual Studio\18\Community"
> Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
> Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation `
>                   -DevCmdArguments "-arch=x64 -host_arch=x64 -no_logo"
> $env:PATH = "<qt>\..\..\Tools\Ninja;" + $env:PATH
> & "C:\Program Files\CMake\bin\cmake.exe" --fresh -S <repo> `
>       -B <repo>\build-msvc -G Ninja -DCMAKE_BUILD_TYPE=Release `
>       -DCMAKE_PREFIX_PATH=<qt>
> & "C:\Program Files\CMake\bin\cmake.exe" --build <repo>\build-msvc
> ```
>
> 注意 PowerShell 5.1 不支持 `&&`，多条命令用 `;` 或换行分隔；
> 且每条命令的变量不跨调用保留，`Import-Module` 与 `Enter-VsDevShell` 必须和
> 后续 cmake 写在**同一次调用**里。

### 方式三：MinGW 13.1.0 + Ninja（无需装 Visual Studio，已实测）

```bash
set PATH=<qt>\..\Tools\mingw1310_64\bin;<qt>\..\..\Tools\Ninja;%PATH%
cmake -S . -B build-mingw -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_PREFIX_PATH="<qt>"
cmake --build build-mingw
# 产物：build-mingw\bin\Release\SlexionTools.exe
```

### 方式四：Qt Creator

`文件 → 打开文件或项目 → 选择 CMakeLists.txt → 选择 Qt 6.9.3 套件 → 构建`。

### 运行前：部署 Qt 运行时（否则双击 exe 会报缺少 DLL）

```bat
:: MSVC 套件
<qt>\bin\windeployqt.exe --release build-msvc\bin\Release\SlexionTools.exe
:: MinGW 套件
<qt>\bin\windeployqt.exe --release build-mingw\bin\Release\SlexionTools.exe
```

> ⚠️ **必须写全路径，不要只敲 `windeployqt`！**
> 本机历史上 `PATH` 上排过前面的是 **Qt 5.15.2 自带的 windeployqt**。
> Qt5 的 windeployqt 找的是 `Qt5Core.dll`，而本工程的 exe 导入的是 `Qt6Core.dll`，
> 于是它只会吐一句 `<路径> does not seem to be a Qt executable.`
> —— 这是**工具版本不匹配**，不是 exe 有问题。
> 用 `where windeployqt` 确认，若不是 6.9.3 的就改用上面的全路径。
>
> 💡 windeployqt 需要能拉起同目录下的 `qtpaths.exe` 来查询路径；某些受限终端
> （AppContainer / 安全软件拦截子进程管道）下会报
> `Unable to query qtpaths: Error running binary qtpaths: pipe:`。
> 此时换一个普通 cmd / PowerShell 窗口执行即可。

手动部署的最小集合（windeployqt 不可用时的兜底，实测可用）：

```
bin\Release\
├─ SlexionTools.exe
├─ Qt6Core.dll  Qt6Gui.dll  Qt6Widgets.dll
├─ msvcp140.dll  vcruntime140.dll  vcruntime140_1.dll   (MSVC 版)
│  或 libgcc_s_seh-1.dll  libstdc++-6.dll  libwinpthread-1.dll  (MinGW 版)
├─ platforms\qwindows.dll              ← 必需，缺了会报找不到平台插件
└─ styles\qmodernwindowsstyle.dll      ← Win11 原生风格（Qt 6.7+）
```

### 调试提示


构建时加 `-DSLEXIONTOOLS_CONSOLE=ON` 可以把程序编成控制台程序，
这样 `qInfo()/qWarning()` 的日志（系统版本、主题、管理员状态）会直接打印出来。

---

## 三、关键实现说明

### 1. 赛博朋克主题（`resources/qss/cyberpunk.qss` + `MainWindow::cyberpunkTokens()`）

配色语言（Neon Noir）：

| 语义 | 色值 | 用途 |
| --- | --- | --- |
| 底色 | `#070C18 → #05070F → #0A0616` | 窗口斜向渐变（深蓝黑 → 近黑 → 深紫黑） |
| 主霓虹 · 电子青 | `#00F0FF` | 焦点、选中、主操作按钮、注册表数值 |
| 副霓虹 · 洋红 | `#FF2D95` | 「需管理员 / 重启生效」标签、危险按钮描边 |
| 正文 | `#D6F5FF` | 淡青白，保证在近黑底上长时间阅读不刺眼 |
| 风险阶梯 | 绿 `#00FF9C` → 青 → 黄 `#FFE600` → 橙 `#FF7A00` → 赤 `#FF2D55` | 风险徽章 0~4 级 |

实现要点：

- QSS 里写 `@TOKEN@` 占位符，运行时由 `MainWindow::buildCyberpunkStyleSheet()` 注入具体色值；
  **只有一套配色**，因为赛博朋克本身就是"深色 + 霓虹"，不存在浅色版本。
- 换一套霓虹色（例如荧光绿 + 紫）只需改 `cyberpunkTokens()` 里的数值，QSS 一行都不用动。
- 窗口是**不透明**的，背景由 QSS 直接绘制，不依赖任何 DWM 背景材质。
- Qt 样式表不支持 `box-shadow` / `text-shadow`，所以"发光感"是靠**亮色描边 + 半透明同色填充**
  模拟的；勾选框的实心霓虹块、单选按钮的径向渐变圆点、微调按钮用 border 拼出的三角箭头，
  都是在不用任何图片资源的前提下做出的效果。
- 窗口使用**系统标题栏**，唯一的 Win32 外观调用是 `applyDarkTitleBar()`
  （在 `showEvent` 里把系统标题栏刷成深色，避免浅色系统下"亮标题栏 + 暗内容区"）。
  QSS 里**不再**为窗口画额外的描边 —— 那道霓虹线属于已回退的无边框方案，
  详见下面「10. 窗口边框与标题栏」。

### 2. 系统版本描述（`MainWindow::systemDescription()`）

刻意走注册表读 `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion` 的
`ProductName` / `DisplayVersion` / `CurrentBuildNumber`，而不是 `RtlGetVersion`：
不依赖未公开 API，也不用额外链接项。
注意 Win11 的 `ProductName` 仍写着 "Windows 10"，代码里用 build ≥ 22000 做了纠正。

### 3. 管理员权限（`RegUtil::isRunningAsAdmin()`）

令牌 `TokenElevation` 检测（不用已废弃的 `IsUserAnAdmin()`）。
非管理员时：`MainWindow::applyAdminPolicy()` 禁用全部高危项与「恢复系统默认」，
启动时弹窗警告，并可一键「以管理员身份重启」（`ShellExecuteExW` + `runas`）。
`app.manifest` 使用 `asInvoker`，不强制提权，便于只读浏览。

### 4. 注册表工具类（`regutil.h/.cpp`）

- 读写：DWORD / QWORD / SZ / EXPAND_SZ / MULTI_SZ / BINARY，支持 `View::Force32|Force64`
- 备份：自己序列化 `.reg`（UTF-16LE + BOM，与 regedit 导出格式一致），支持递归子键
- 恢复：自写 `.reg` 解析器，支持 `[-Key]`、`@=`、`dword:`、`hex:`、`hex(2)`、`hex(7)`、`hex(b)`、续行符
- 全程只依赖 `advapi32.dll`，**不调用 `reg.exe`**，不需要额外 DLL
- **写失败时自证 + 自愈**（见踩坑 #17）：`describeKeyAccess()` 逐项探测
  「读 / 写值 / 建子键 / 改权限」并把结果与键所有者附在错误信息里；
  `repairKeyDacl()` 在 `ERROR_ACCESS_DENIED` 时把缺失的 ACE **追加**回 DACL 后重试一次
  （只追加不替换，保留继承，读权限一条不丢）

### 5. 调优项数据结构（`tweakitem.h`）

每条目包含：显示名称、描述、风险等级（安全/低/中/高/极高）、注册表根键与路径、值类型、
是否需要管理员、是否需要重启、**Win10 / Win11 差异说明**，以及最关键的**三态取值**：

| 字段 | 含义 |
| --- | --- |
| `onValue` | 控件勾选 / 选中时写入的值（`present=false` 表示**删除**该值） |
| `offValue` | 控件取消 / 未选中时写入的值 |
| `defaultState` | Windows 默认状态，用于「恢复系统默认」与"是否已改动"判断 |

`present=false` 是刻意设计的：Windows 上大量调优项"关闭"的正确做法不是写 `0`，
而是**删除该值**让系统回到"未设置即默认"（快捷方式箭头、NTFS 蓝箭头、各种策略键都是如此）。

控件形态由 `widgetHint` 决定：`check`(勾选) / `radio`(单选) / `spin`(数值) /
`color`(颜色，按 DWM 的 `0x00BBGGRR` 存储) / `button`(动作)。

### 6. 调优引擎（`tweakmanager.h/.cpp`）

- `query()` 读取注册表真实状态（类型 + 解码后的值）
- `matches()` 判断"当前状态是否已经等于期望值"。
  这里有个容易忽略的细节：**注册表里没有这个值时，系统正在使用默认状态**，
  所以当期望值恰好等于 `defaultState` 时视为"未改动" —— 否则会出现
  "刚打开页面就显示 1 项待写入"的假报警。
- `apply()` 写入；`present=false` 时按 `removeKeyWhenAbsent` 分流：
  删除单个值，或删除**整个键**（Win11 经典右键菜单的 CLSID 键就必须删整个键才算还原）
- `applyDefault()` 恢复系统默认

### 7. 功能总表（`tweakcatalog.cpp`）

按 WinAero Tweaker 的功能版图组织成 **15 个分类 / 42 个子页 / 155 条功能**
（**149 条静态书写 + 6 条由 `knownFolders[]` 循环生成的「此电脑」项** ——
只用正则数 `ItemBuilder(` 会漏掉循环那 6 条）：

| 分类 | 子页 | 覆盖内容 |
| --- | --- | --- |
| Windows 11 专属 | 5 | 经典右键菜单、Copilot 入口、任务栏**屏幕位置**/对齐/尺寸/后台应用/强调色、开始菜单推荐区域（组策略）、最近添加的应用、推荐的文件、各类建议、**Ribbon（屏蔽命令栏扩展回退旧版功能区）**、**轻松设置（16 项常用开关，见 7.1）** |
| 外观 | 5 | 活动/非活动标题栏颜色、强调色范围、**Aero Lite 主题（立即生效，含白字变体与还原）**、重置高级外观、时钟秒数、透明度、闪烁次数、菜单延迟、Aero Shake、图标缓存、快捷方式箭头（含修复变黑）、快捷方式后缀、NTFS 蓝箭头、动画 |
| 文件资源管理器 | 2 | 经典搜索、自动补全/建议、跳转列表、搜索历史、文件夹视图重置、导航窗格、「此电脑」六项显示控制、快速访问、库 |
| 右键菜单 | 3 | 被屏蔽扩展、打开方式列表、以管理员身份运行、取得所有权、UEFI 重启、Win+X |
| 快捷方式与快捷工具 | 2 | 免 UAC 说明、控制面板/设置/系统文件夹直达、调优页快捷方式、安全模式启停 |
| 用户账户与 UAC | 3 | EnableLUA、提权提示行为、安全桌面、上次登录信息、详细状态、唤醒密码、内置管理员 |
| 隐私、遥测与广告 | 4 | AllowTelemetry、DiagTrack、活动历史、静默安装、开始菜单推荐、锁屏广告、广告 ID、Cortana、云搜索、商店自动更新、自动驱动更新 |
| Windows 应用与经典组件 | 2 | 经典照片查看器、旧版音量滑块、已安装应用、Windows 功能 |
| 电源、启动与登录 | 3 | chkdsk 超时、自动维护、启动声音、启动延迟、USB 写保护、禁用锁屏、网络图标、电源按钮、休眠、隐藏电源选项、电池报告 |
| 通知与操作中心 | 2 | 禁用操作中心、气泡提示、电池弹出面板 |
| 网络 | 3 | RDP 端口、提权访问映射盘、管理共享、Nagle/延迟确认、计量连接 |
| Windows 更新与安全 | 2 | 禁用自动更新、阻止更新节点、延迟功能更新、禁止自动重启、Defender、注册表自动备份 |
| 行为与鼠标输入 | 1 | **XMouse 焦点跟随 / 悬停置顶（走系统 API，立即生效）**、拖放灵敏度阈值 |
| 系统维护工具 | 4 | 重置图标缓存、重置组策略、锁定/睡眠/休眠/关机快捷方式、高级启动、UEFI 快捷方式、备份与恢复 |
| 杂项 | 1 | 界面字号、全局恢复默认、主题说明 |

其中 **64 个动作项**（`widgetHint == "button"` 的条目，共用 **52 个不同的 actionId**）
由 `tweakactions.cpp` 实现，分三类：

> **计数口径**（2026-10-15 用控制台版实测校正）：
> `allItems().size()` = **155** 条功能；其中 `isAction()` 为真的 **64 条**是动作项，
> 它们引用 **52 个**不同的 actionId（`open.regedit.key`、`open.uri`、`tool.shortcut.*`
> 等被多个条目复用）。**另有 4 个 actionId 挂在扩展单选的档位上**（BBR2 / DEP 各两个），
> 所以动作 ID 总数 = 52 + 4 = **56**，与 `TweakActions::knownActionIds()` 的长度**必须完全一致**；
> 另有 **2 个探测器 ID**（`probe.tcp.congestion` / `probe.dep`）。
> 启动时的自检会把这几个数一起打出来：
> `调优数据自检：155 项（动作项 64 个 / 档位动作 4 个 / 探测器 2 个；已实现动作 56 个、探测器 2 个）`

1. **打开类**：性能选项、注册表定位（写 `regedit\LastKey` 后启动，直接落到目标键）、
   系统文件夹 / 设置页 / 资源管理器位置
2. **工具类**：同步强调色、重置外观 / 文件夹视图 / 图标缓存 / 组策略、
   增删右键菜单项（runas / 取得所有权 / UEFI）、注册经典照片查看器、
   解锁全部电源选项、TCP Nagle 开关、电池报告、创建桌面快捷方式（原生 `IShellLinkW`）、
   **Shell 覆盖图标**（释放内嵌透明 `.ico` 再去掉快捷方式箭头 / NTFS 蓝箭头）、
   **Aero Lite 主题**（生成 `.theme` 并交给 `themecpl.dll,OpenThemeAction` 立即应用）、
   **XMouse 与悬停置顶**（`SystemParametersInfo` 改用户偏好位图，立即生效、无需注销）
3. **说明类**：系统确实无法通过注册表实现的功能（经典任务栏、
   公文包、免 UAC 启动、操作中心默认展开）**如实说明**，不假装能改

### 7.1 「轻松设置」页与单选组的扩展形态（`TweakOption`）

`win11.easysettings` 是照着一屏 16 个开关的样子做的。**16 项里有 6 项无法**
用「往一个注册表值写一个 DWORD」表达，于是新增了单选组的扩展形态
（`tweakitem.h` 的 `TweakOption` / `RegWrite`）：

| 能力 | 解决什么 | 用在哪些条目 |
| --- | --- | --- |
| 一个档位写**一串值**（可跨键） | 暂停更新要写 5 个 `REG_SZ` 日期值 | 暂停更新到 2042 年 |
| 一个档位必须**同时写多个值**才生效 | Spectre 缓解要同时写 `FeatureSettingsOverride` **和** `FeatureSettingsOverrideMask`（掩码为 0 时 Override 会被内核直接忽略） | Meltdown 与 Spectre 保护 |
| 一个档位 = **删值** | 「由系统决定 / 系统默认」的语义是删除，不是写某个数 | 系统还原、暂停更新、内存完整、VBS、Spectre |
| 一个档位 = **执行动作** | BBR2 与 DEP 根本没有注册表值，只能跑 `netsh` / `bcdedit` | TCP 拥塞控制、数据执行保护 DEP |

老字段 `radioLabels` / `radioValues` **原封不动**：`options` 为空时一切照旧。
`radioDefaultIndex` 在扩展形态下含义变为「没有任何档位匹配时默认选中第几档」，
同时被「恢复系统默认」复用（恢复默认 = 落回这一档，而不是只写主值）。

**动作型档位的"当前值"从哪来**：它们的状态不在注册表里，`TweakManager` 查不到，
所以每个这类条目挂一个探测器（`TweakItem::probeId` → `TweakActions::probe()`），
由它跑 `netsh int tcp show supplemental` / `bcdedit /enum {current}` 去问系统，
返回档位下标；读不出来返回 -1，界面如实显示「读不出来」而不是拿默认档冒充。
探测要起进程，所以在 `MainWindow::m_probeCache` 里按 probeId 缓存，
执行完动作后 `invalidateProbe()` 主动失效。

⚠ **两个必须记住的点**：
- 有探测器的条目，界面判定档位时**必须以探测结果为准**，不能走 `optionIndex()`。
  它们每个档位的 `state` 都是「删除该值」而主值本来就不存在，于是**每一档都匹配**，
  `optionIndex()` 会稳定返回 0，把探测结果彻底架空（这个坑实际踩过一次，见踩坑 #16）。
- 动作型档位**点击即执行**（有确认弹窗），不参与页面下方的「应用」流程 ——
  它们没有注册表值可以"待写入"，硬塞进去会变成永远消不掉的假待写入计数。

### 7.2 「轻松设置」16 项一览（真实机制都已逐项查证）

| # | 项目 | 真实机制 |
| --- | --- | --- |
| 1 | 系统还原 | `HKLM\...\Windows NT\CurrentVersion\SystemRestore\DisableSR`（不写=开 / 1=禁用） |
| 2 | 显示搜索热点 | `HKCU\...\SearchSettings\IsDynamicSearchBoxEnabled`（1/0） |
| 3 | 小组件 | 策略 `HKLM\SOFTWARE\Policies\Microsoft\Dsh\AllowNewsAndInterests`（1/0） |
| 4 | 自动更新硬件驱动 | `HKLM\...\CurrentVersion\DriverSearching\SearchOrderConfig`（1/0） |
| 5 | 微软客户体验改善计划 | `HKLM\SOFTWARE\SQMClient\Windows\CEIPEnable`（1/0，Win10/11 出厂就是 0） |
| 6 | Windows 更新 | 5 个 `REG_SZ` 日期值（`PauseUpdatesExpiryTime` 等），暂停到 2042-01-01 |
| 7 | 程序兼容性助手 | 策略 `HKLM\SOFTWARE\Policies\Microsoft\Windows\AppCompat\DisablePcaUI`（0/1） |
| 8 | 诊断策略服务 | `HKLM\SYSTEM\...\Services\DPS\Start`（2=自动 / 4=禁用，需重启） |
| 9 | Meltdown 与 Spectre | `Memory Management` 的 `FeatureSettingsOverride`(0/3) + `FeatureSettingsOverrideMask`(0/3)，**两个一起写** |
| 10 | 内存完整 | `...\DeviceGuard\Scenarios\HypervisorEnforcedCodeIntegrity\Enabled`（删值=由系统决定 / 0=禁用） |
| 11 | WD 应用程序控制 | `HKLM\SYSTEM\...\Control\CI\Policy\VerifiedAndReputablePolicyState`（1=启用 / 0=禁用）。**这实际是"智能应用控制"，完整 WDAC 要策略文件，注册表里没有对应开关** |
| 12 | 启用基于虚拟化的安全性 | `HKLM\SYSTEM\...\Control\DeviceGuard\EnableVirtualizationBasedSecurity`（删值=由系统决定 / 0=强制禁用） |
| 13 | TCP 拥塞控制 BBR2 | **无注册表值** → `netsh int tcp set supplemental template=internet congestionprovider=bbr2`，改完回读确认 |
| 14 | 数据执行保护 DEP | **不在注册表，在 BCD** → `bcdedit /set {current} nx OptIn` / `AlwaysOff`，重启生效 |
| 15 | 用户账户控制 UAC | `HKLM\...\Policies\System\EnableLUA`（1/0）—— 与「用户账户与 UAC」页写的是同一个值 |
| 16 | Windows 系统保留的存储 | `HKLM\...\CurrentVersion\ReserveManager\ShippedWithReserves`（1/0） |

> 查证方法：`System32` + `SysWOW64` 下 **9553 个** dll/exe/cpl/ocx，
> ASCII 与 UTF-16 两种编码全量搜值名字符串（脚本见踩坑 #14 的判据）。
> 本次凭这个方法纠正了两个流传很广的**假键名**，并确认 BBR2 真的不在注册表里。

### 8. 写入流程与安全约束

`应用更改` 的完整链路：

```
收集改动项 → 高风险二次确认 → 自动导出 .reg 备份（失败即中止）→ 逐条写入
→ 刷新界面 → 汇总成功/失败，并提示哪些项需要重启 / 注销 / 重启资源管理器
```

- 备份默认写到 `文档\SlexionTools-backups\SlexionTools_backup_<时间戳>.reg`
- **备份失败就不写**：绝不在没有退路的情况下动系统
- 写注册表**全程只用 `advapi32`**，不调用 `reg.exe`
- 只有确实只能靠系统命令完成的动作（`bcdedit` / `net user` / `powercfg` / `shutdown`）
  才用 `QProcess` 调系统自带 exe，并在结果里说明"执行了什么"

### 9. Shell 覆盖图标：`shell32.dll,-50` 与"黑块"的真正原因

"隐藏快捷方式箭头"流传最广的写法是把覆盖图标指向系统自带资源：

```
[HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\Shell Icons]
"29" = "%SystemRoot%\System32\shell32.dll,-50"
```

**这个写法在 Win10 / Win11 上会出问题**：该资源并不会被渲染成"透明"，
实际表现是箭头位置变成一块黑，严重时连**整个图标**都变成黑色。

但"换成自己造的全透明 ico"并不自动解决问题 —— 本工程的第一版就是这么踩坑的。
真正的根因在 ICO 的内部结构：

#### 9.1 ICO 的 AND 掩码语义是**反的**

`.ico` 里每个图像 = 一张 32bpp 的 XOR 彩色位图 **+ 一张 1bpp 的 AND 掩码**：

| AND 掩码该位 | 含义 |
| --- | --- |
| `1` | 该像素**透明**（保留底下的原图标） |
| `0` | 该像素**不透明**，用 XOR 彩色位图覆盖过去 |

第一版 `blank.ico` 把 XOR 位图刷成全 `0x00`（纯黑）之后，**AND 掩码也留在了全 `0x00`**。
于是走 `DrawIconEx(DI_NORMAL)` / `MaskBlt` 这条掩码合成路径时，等价于
"拿一张纯黑位图整块盖住原图标" —— 这就是黑块。

用 Win32 真实渲染路径实测复现过（`tools/verify_blank_ico.py`，白底 + `DrawIconEx`）：

```bat
python tools\verify_blank_ico.py resources\icons\blank.ico 16 32
```

| 图标 | AND 掩码透明位占比 | 白底绘制结果 |
| --- | --- | --- |
| 修复前 | **0.0%** | 16×16 → 黑 256 / 白 0；32×32 → 黑 1024 / 白 0 |
| 修复后 | **100.0%** | 16×16 → 黑 0 / 白 256；32×32 → 黑 0 / 白 1024 |

**结论**：XOR 必须全 `0x00`，AND 掩码必须**全 `0xFF`**。少改一处就是黑块。

#### 9.2 尺寸要齐

图标选择器会挑"最接近请求尺寸"的条目；缺尺寸时它去缩放相邻尺寸，某些缩放路径会产生伪影。
所以 `blank.ico` 里放齐了 **14 种尺寸**：

```
1 / 2 / 4 / 8 / 16 / 20 / 24 / 32 / 40 / 48 / 64 / 96 / 128 / 256
```

其中 `20 / 24 / 40 / 48 / 96` 是 Windows 标准的 shell 小图标尺寸，
对应 125% / 150% / 250% / 300% 等 DPI 缩放。
生成器是 `tools/make_blank_ico.py`（自带"XOR 全 0 / AND 全 1 / 结构自洽"三项自检）：

```bat
python tools\make_blank_ico.py            :: 默认写 resources\icons\blank.ico
```

全部使用未压缩 DIB（不采用 256×256 常见的 PNG 内嵌）以兼容所有加载路径；
文件 410 KB，但内容全是零和 `0xFF`，`rcc` 压缩后只占 exe 里几百字节。

#### 9.3 本工具怎么交付

- `resources/icons/blank.ico` —— 编译进 exe（`:/icons/blank.ico`，见 `resources.qrc`）；
- 动作 `tool.shellicon.blank` / `tool.shellicon.restore`（`arg` = 图标编号）：
  应用时把内嵌图标释放到 `%ProgramData%\SlexionTools\blank.ico`，再写
  `Shell Icons\<编号> = <路径>,0`；还原时删除该值；
  **释放后会回读校验**（大小 + `ICONDIR` 头）—— 因为指向坏文件/不存在的路径同样是黑块，
  宁可报错也不能让注册表指过去；
- 编号：`29` = 快捷方式箭头，`179` = NTFS 压缩文件的蓝色双箭头；
- 条目因此从"勾选项"改成了"动作按钮对"（移除 / 恢复）。

#### 9.4 生效顺序（顺序写反 = 白干）

覆盖图标改完后必须重建缓存，否则屏幕上一直是旧图案。正确顺序是：

```
取 shell 用户令牌 → 结束资源管理器 → 删缓存 → 降权重启资源管理器 → 通知外壳
```

两个容易写错的点：

- **必须先杀资源管理器再删缓存**。`iconcache_*.db` / `thumbcache_*.db` 被 explorer.exe
  **独占打开**，它没退出之前一个文件都删不掉；旧版本写成"先删后重启"，等于白删。
- **重启资源管理器必须降权**。本程序以管理员身份运行，直接 `QProcess` 起 explorer
  会让子进程**继承提权令牌**，桌面/任务栏变成"以管理员身份运行"，
  后果是拖放到普通程序失效、部分 shell 扩展不加载、右键菜单缺项。
  正确做法是趁 shell 还活着复制它的**用户令牌**，杀完用 `CreateProcessAsUserW` 起回来
  （`duplicateShellUserToken()` / `startExplorerWithToken()`）；拿不到令牌时退化直接启动，
  保证桌面一定会回来。

对外通知用 `SHCNE_UPDATEIMAGE`（"图标图像已变"的专用通知）+
`SHCNE_ASSOCCHANGED`，比只发后者更对症。

### 10. 窗口边框与标题栏（无边框方案已回退）

窗口使用**系统标题栏**，本工程不接管任何窗口消息。拖动 / 双击最大化 / 右键系统菜单 /
拖到屏幕边缘自动分屏（Aero Snap）/ 四边四角缩放 / Win+方向键 / 高 DPI 缩放
全部是 Windows 原生行为，**一行自定义代码都不用写**。

唯一保留的 Win32 外观调用是 `applyDarkTitleBar()`（在 `showEvent` 里跑一次）：

```
DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE /*Win11=20,旧版回退 19*/,
                      &TRUE, sizeof(BOOL));
```

内容区是纯深色的赛博朋克皮肤，若系统处于「浅色 Windows 模式」，不刷就会出现
"亮标题栏 + 暗内容区"的割裂感。该调用只改标题栏的绘制颜色，与背景材质无关。

#### （留档）曾经做过、又回退的方案：无边框窗口 + 自绘标题栏

2026-10-14 实现、2026-10-15 回退。当时的做法是 `src/titlebar.h/.cpp` 自绘一条标题栏
（霓虹标识 + 等宽标题 + 最小化/最大化-还原/关闭，字形取 Windows 自带的
**Segoe MDL2 Assets** 图标字体 `U+E921/E922/E923/E8BB`），配合
`Qt::FramelessWindowHint` + 下面两条消息维持系统行为：

| 消息 | 处理 | 效果 |
| --- | --- | --- |
| `WM_NCCALCSIZE` | 先让系统算一遍，再令 `rgrc[0] = rgrc[1]`（最大化时**不**撑满） | 客户区撑满窗口矩形，系统边框被"抹平"（看不见） |
| `WM_NCHITTEST` | 标题栏按钮 → 交回 Qt；边缘 6 逻辑像素 → `HTLEFT` 等；标题栏空白 → `HTCAPTION` | 缩放、拖动、双击最大化、右键系统菜单、分屏全部由 Windows 原生提供 |

**回退原因：收益不抵成本。** 自绘标题栏只换来视觉上的一点点提升，代价是窗口的全部
原生行为都要靠自己处理窗口消息来维持 —— 该方案还引入过一次"启动即死递归"的严重缺陷
（见踩坑记录 #13），直角 / 阴影 / 高 DPI 缩放也都得逐个手工对齐。改回系统标题栏后
这些都归 Windows，代码量为零。

**如果将来想重新实现**，需要恢复的东西（可从 git 历史取）：

- `src/titlebar.h` / `src/titlebar.cpp`，以及 `CMakeLists.txt` 里的源文件登记
- `MainWindow::nativeEvent()` / `applyFramelessWindowStyle()` / `updateTitleBarHitRects()`
- `Qt::FramelessWindowHint`、命中测试矩形缓存（`m_hitTitleBarRect` / `m_hitButtonRects`）、
  `dpiOfWindow()`
- QSS 里的 `#TitleBar*` 规则与 `WINDOW_EDGE` 描边 token

⚠ 若恢复，请**务必先读踩坑记录 #13**：`nativeEvent()` 里一个 Qt 接口都不能调。

---

## 四、当前进度

- ✅ **功能总表**：15 分类 / 42 子页 / **155 条功能**（149 静态 + 6 循环），覆盖 WinAero Tweaker 的全部版图
- ✅ **「轻松设置」页**（2026-10-15 新增）：16 项常用开关；为此给单选组加了扩展形态
  （一个档位可写一串值 / 可删值 / 可绑动作），老数据零改动。详见 **7.1 / 7.2**
- ✅ **调优引擎**：读注册表当前值 → 与控件比对 → 备份 → 写入 → 恢复默认，全部可用
- ✅ **动作分发**：**64 个动作项 + 4 个档位动作**（动作 ID 共 **56 个**，与
  `knownActionIds()` 长度完全一致）已实现（打开系统对话框 / 重置 / 创建快捷方式 /
  Shell 覆盖图标 / Aero Lite 主题 / XMouse / BBR2 / DEP / 如实说明）；
  另有 **2 个探测器**用于读取"状态不在注册表里"的档位
- ✅ **UI**：分类树 + 自动生成卡片 + 当前值显示 + 待写入项计数 + 权限策略 + 赛博朋克皮肤
- ✅ **窗口外观**：使用**系统标题栏**（拖动 / 双击最大化 / 右键系统菜单 / 边缘分屏 /
  四边缩放全部为 Windows 原生行为，零自定义代码）+ `applyDarkTitleBar()` 把标题栏刷深色。
  曾经实现过的「无边框 + 自绘标题栏」已于 2026-10-15 整体回退，见「10. 窗口边框与标题栏」
- ✅ **已验证**：MinGW-Ninja / MSVC-Ninja 两条路线均从零全量编译通过（**0 error / 0 warning**），
  且两份 exe 的应用清单（PerMonitorV2 / longPathAware / Slexion.SlexionTools）均正确嵌入
- ✅ **本轮（2026-10-15「轻松设置」）额外做了三项实跑验证**，全部通过：
  1. **控制台版读自检**：`allItems()` = 155、动作项 64、档位动作 4、探测器 2、
     未知动作 **0**、未知探测器 **0**；
  2. **只读展开测试**：把 16 条的"档位 → 写入集"逐条打印核对（据此发现并修掉了踩坑 #16）；
  3. **GUI 冒烟测试**：程序化选中「轻松设置」页，页面渲染出 **32 个单选按钮、
     恰好 16 个被选中**（16 条 × 2 档），输出 `SMOKE-OK`；
  4. 两份 exe 实际启动：窗口标题 `SlexionTools - Windows 10/11 调优工具`（无重复），
     Application 日志**零崩溃 / 零错误**
- ✅ **数据自检**：启动时校验"目录引用的动作是否都已实现"，不通过会打 warn 日志
- ✅ **Aero Lite 还原修复**（2026-10-15 晚，**第四次认知纠错**）：用户实测"恢复默认主题点了几乎
  没反应、弹窗却报成功"。修掉三处独立缺陷 —— 补发 `WM_THEMECHANGED`/`WM_SYSCOLORCHANGE`、
  改为**回读 `ThemeManager\DllName` 确认后再报成功**、**不再删除正在被 `CurrentTheme` 引用的还原点**；
  并顺带修好两处启用/还原不对称（还原分支缺 `[VisualStyles]` 校验、标题文字色写在应用主题之前导致
  「白字」变体一直不生效）。详见 **「Aero Lite 为什么能立即生效」** 一节。
  双链 `--fresh` 全量重编 **MinGW 13/13、MSVC 12/12，0 error / 0 warning**；两份 exe 实跑
  标题正确、自检 155 项无告警、Application 日志零崩溃。

### 已知取舍（明确不做的部分）

以下几项系统层面确实做不到"纯注册表实现"，工具里以**说明**形式呈现，不假装能改：

| 功能 | 为什么不做 |
| --- | --- |
| Win11 恢复经典任务栏 | 旧任务栏代码已被移除，只能靠第三方注入式工具 |
| 公文包（Briefcase） | 需注册多个 CLSID / ShellNew / NameSpace 键，新版系统已不维护 |
| 免 UAC 提权启动 | 需创建"最高权限"计划任务，等于放开 UAC，安全上不可接受 |
| 自定义系统字体 | 是 `WindowMetrics` 里的 LOGFONT **二进制**结构，手改风险高 |
| 卸载预装 UWP | 属 AppX 包管理范畴，工具改为打开「已安装的应用」由用户选择 |

> 注：**Win11 任务栏位置**原本也在上面这张表里。Win11 从 build 26100.9278（24H2）/
> 26200.9278（25H2）/ 2800.3086（26H1）起已原生支持，注册表项为
> `HKCU\...\Explorer\Advanced\TaskbarLocation`（0=左 1=顶 2=右 3=底），
> 因此本工具已把它改成真正可写的控件。低于上述 build 的系统写入无效。
>
> 注：**Aero Lite 主题**原本也在上面这张表里（当时的判断是"必须往 `C:\Windows` 写系统文件"）。
> 该判断是错的 —— 详见下面「Aero Lite 为什么能立即生效」。

### Aero Lite 为什么能立即生效（一次认知纠错）

这是本项目踩过的一个认知错误，值得记下来。

**旧判断（错误）**：以为需要把 `aero.msstyles` 复制成 `aerolite.msstyles`，
也就是要往受保护的 `C:\Windows\Resources\Themes` 写文件、还要取得文件所有权，
所以当初只做了个「查看说明」按钮 —— 结果用户点了以后**什么都没发生**（连重启也没用）。

**实际情况**：

1. `Aerolite.msstyles` **本来就随系统提供**，位置是
   `C:\Windows\Resources\Themes\Aero\Aerolite.msstyles`，不需要复制任何文件。
2. 真正要做的是生成一个 `.theme` 文件，把 `[VisualStyles]` 段指向它，然后**应用**这个主题文件。
   与系统自带的 `aero.theme` 相比，全部差异只有三行：

   ```ini
   [Theme]
   DisplayName=Aero Lite                        ; 原为 @%SystemRoot%\System32\themeui.dll,-2060

   [VisualStyles]
   Path=%ResourceDir%\Themes\Aero\Aerolite.msstyles   ; 原为 Aero.msstyles
   AutoColorization=1                                 ; 原为 0
   ```

3. **"应用主题"这个动作本身就是即时生效的**，所以不需要重启、也不需要注销。
   系统注册的 `.theme` 关联就是应用入口：

   ```
   HKCR\.theme → themefile\shell\open\command
     = rundll32.exe %SystemRoot%\System32\themecpl.dll,OpenThemeAction %1
   ```

4. `.theme` 文件放在**用户目录**即可生效：
   `%LocalAppData%\Microsoft\Windows\Themes\`
   —— Windows 保存"自定义主题"就是放在这里（注册表 `CurrentTheme` 通常指向该目录下的
   `Custom.theme`）。因此本功能**不需要管理员权限**，也完全不碰 `C:\Windows`。

**本工具的做法**：

| 步骤 | 说明 |
| --- | --- |
| 1 | 以"当前主题文件"（`HKCU\...\Themes\CurrentTheme`，读不到就用 `aero.theme`）为模板，这样壁纸 / 光标 / 声音 / 配色都能保留 |
| 2 | 把当前主题另存为还原点 `SlexionAeroLite.backup.theme`（若当前主题本就是 Aero Lite 则不覆盖） |
| 3 | 只改上面那三行，写为 `SlexionAeroLite.theme`，**保持原文件的编码**（单字节 / UTF-16LE 都能处理，否则系统可能解析失败） |
| 4 | 用 `rundll32 themecpl.dll,OpenThemeAction` 应用 |
| 5 | **回读 `HKCU\...\CurrentVersion\ThemeManager\DllName` 确认样式真的切过去了**（没切过去就把该值直接写回 + 广播；仍不行就如实报错）。之后再写 `HKCU\Control Panel\Colors` 的 `TitleText`/`InactiveTitleText`（**必须在应用之后写**，否则会被 `.theme` 自带的配色段覆盖），最后依次广播 `WM_THEMECHANGED` + `WM_SYSCOLORCHANGE` + `WM_SETTINGCHANGE("WindowMetrics")` |
| 6 | 还原：选定还原点（没有还原点、**或还原点缺 `[VisualStyles]` 段**时改用系统 `aero.theme`）→ 应用 → **回读校验**：没切回就换 `aero.theme` 再试一次，还不行就把 `DllName` 直接写回 → 标题文字色回 `0 0 0` → **只删 `SlexionAeroLite.theme`，保留还原点** |

> 如果系统里缺少 `Aerolite.msstyles`（极少数精简版），工具会**明确报错**，不会假装成功。
> 启用与还原都以**系统实际加载的样式**（`ThemeManager\DllName`）为准，
> 不把"命令发出去了"当成成功。

### Aero Lite「恢复默认主题」为什么点了没反应（第四次认知纠错）

用户报的问题：虚拟机（Win11 25H2）里点〔恢复默认主题〕，弹窗写着
**「已恢复为启用 Aero Lite 之前的主题」，桌面却几乎没变化**。
查下来是三个互相独立的缺陷，任意一个都够造成这个观感：

| # | 缺陷 | 后果 |
| --- | --- | --- |
| 1 | 只发了 `WM_SETTINGCHANGE("WindowMetrics")` | 这条只让窗口重新量尺寸。**已经画出来的窗口边框 / 任务栏不会因此重新加载视觉样式** —— 要让每个进程重新 `OpenThemeData`，必须发 `WM_THEMECHANGED`；改经典配色则要补 `WM_SYSCOLORCHANGE`。少了这两条，界面看起来就是"几乎没反应"，非注销不可。 |
| 2 | 把 `applyThemeFile()` 的返回值当成"应用成功" | `rundll32 themecpl.dll,OpenThemeAction` **返回成功只代表命令发出去了**，系统主题处理器有可能静默不生效。旧代码据此弹出"已恢复"提示，属于典型的**假装成功**。真实判据是回读 `HKCU\...\CurrentVersion\ThemeManager\DllName` —— `uxtheme` 就是按它加载视觉样式的。 |
| 3 | 应用完还原点后把还原点删掉了 | 还原点在被应用之后**正是系统 `CurrentTheme` 指向的文件**。删掉会让 `CurrentTheme` 变成悬空路径，Windows 随后可能回退到上一次可用的视觉样式 —— 表现就是"恢复了又弹回 Aero Lite"。 |

另外顺带修掉两处**启用/还原不对称**的缺失：

- **还原分支漏了 `[VisualStyles]` 校验**（启用分支一直有）。Windows 自动生成的
  `Custom.theme` 有可能整段缺 `[VisualStyles]`，应用它等于"什么都没发生"。
- **标题文字颜色写在了应用主题之前**，而应用 `.theme` 会把它自带的
  `[Control Panel\Colors]` 整段刷进注册表 → 写在前面会被直接覆盖。
  也就是说**「白字」变体此前一直不生效**，只是没被测到。

> 可复用判据：凡是"交给系统组件替我们干活"的动作，
> **返回值只能证明调用成功，不能证明结果生效**。
> 只要能从系统回读到状态（`ThemeManager\DllName`、`netsh` 的拥塞算法、
> `FeatureSettingsOverrideMask` 的配对），就必须回读确认之后再报成功。

### XMouse 为什么"写注册表没用"（第二次认知纠错）

又是同一个套路：**以为该项是"写一个注册表值"，其实那个值根本没人读**。

**旧判断（错误）**：条目写成
```
HKCU\Control Panel\Desktop\ActiveWindowTracking = 1
```
并标注"需要注销"。用户反馈**点了没用、注销重启也没用**。

**实测结论（Windows 11 build 26300，用一个小探针程序逐项验证）**：

1. `Control Panel\Desktop\ActiveWindowTracking` **写进去也不会被读取**。
   实测：用系统 API 打开该功能后，这个值甚至**根本没被创建**，变化的只有
   `Control Panel\Desktop\UserPreferencesMask` 的第 0 字节 `9E → 9F`。
2. `UserPreferencesMask` 是一个 **12 字节的二进制"用户偏好位图"**，里面塞着几十个
   互不相干的偏好（菜单动画、字体平滑、光标闪烁……）。与鼠标相关的两位是：

   | 位 | 含义 |
   | --- | --- |
   | 第 0 字节 `bit0`（`0x01`） | 焦点跟随鼠标（XMouse） |
   | 第 0 字节 `bit6`（`0x40`） | 悬停时把窗口提到最前（ZOrder） |

   整块覆盖会误伤其他设置，所以**不能直接写这个值**，必须让系统自己改那一位。

3. 正确做法是调用 `SystemParametersInfo`，但它的**调用约定与几乎所有的网络教程都相反**：

   ```c
   SystemParametersInfoW(SPI_SETACTIVEWINDOWTRACKING /* 0x1001 */,
                         /* uiParam */ 0,
                         /* pvParam */ <非 NULL = 开启 / NULL = 关闭>,
                         SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
   ```

   - `uiParam` **必须是 0**：传 `1` / `2` 会直接返回 `FALSE` 且
     `GetLastError() == ERROR_INVALID_PARAMETER(87)`。
     （很多教程写 `uiParam=1, pvParam=NULL`，在本机实测是**必然失败**的。）
   - `pvParam` **只判断"是不是 NULL"，完全不读它指向的内容** ——
     所以 `pvParam = &BOOL(FALSE)` 的效果是「**开启**」而不是「关闭」。
     这是整件事最反直觉的一处。
   - 带 `SPIF_SENDCHANGE` 时**立即生效**，既不需要注销，也不需要重启资源管理器。
     带 `SPIF_UPDATEINIFILE` 才会落盘到 `UserPreferencesMask`。

   ZOrder 走 `SPI_SETACTIVEWNDTRKZORDER`（`0x100D`），约定完全相同。

**本工具的做法**：条目从"勾选框"改成**动作按钮对**（开启 / 关闭 × 焦点跟随 / 悬停置顶）。
勾选框只能写注册表值，对这项而言等于假装成功；走 API 才能既正确又即时。
执行后还会**回读确认**（`SPI_GET*`），避免出现"API 说成功、状态其实没变"。

**刻意不做的部分**：`SPI_SETACTIVEWNDTRKTIMEOUT`（`0x2003`，悬停多久才激活）落盘到
`Desktop\ActiveWndTrkTimeout` 时**会附带一个 `0x80000000` 标志位**
（实测写 `200` 读回 `0x800000C8`），语义不够确定，因此不提供该项 ——
宁可不做，也不给一个"看起来能改、其实不准"的控件。

---

### Ribbon 为什么"启用没用"（第三次认知纠错）

前两次是"值写错了地方"，这一次更直接：**那个值在系统里根本不存在，没有任何程序读它。**

**旧判断（错误）**：条目写成
```
HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Ribbon\IsRibbonPresent = 1
```
并标注"仅 Win11 早期版本有效"。用户反馈**勾了、重启资源管理器、注销重启都没用**。

**实测结论（Windows 11 build 26300，26H2）**：

1. **全量扫描 `C:\Windows\System32` 下的 4260 个 `dll` / `exe`，没有任何一个文件含有
   `IsRibbonPresent` 字符串**（ASCII 与 UTF-16 两种编码都查了）。
   没有读它的程序，写进去自然什么都不会发生 —— 这就叫"键不存在"，
   而不是"版本不支持"。（`IsRibbonPresent` 这个名字来自一堆互相抄的
   网络教程，同类伪造值还有 `EnableRibbon`、`UseClassicRibbon`、
   `ExplorerRibbonIsPinnedToMenu`，全部查无实据。）

2. 系统里**仍在处理 Ribbon 状态**的是 `ExplorerFrame.dll`：它含有
   `QatItems`、`MinimizedStateTabletModeOn`、`MinimizedStateTabletModeOff`、
   `Windows.ModernShare`、`CommandBar` 等 UTF-16 字符串。
   也就是说 **26H2 依旧保留着旧版 Ribbon 的实现，只是默认不加载**。
   同理，`HKCU\...\Explorer\Ribbon` 下那三个值（`QatItems` /
   `MinimizedStateTabletModeOn` / `MinimizedStateTabletModeOff`）
   是**给已加载的 Ribbon 记状态用的**，单独改它们不会把 Ribbon 变出来。

3. **唯一有效的注册表做法**是"把 Win11 的命令栏模块屏蔽掉，逼资源管理器回退"：

   | 项 | 值 |
   | --- | --- |
   | 键 | `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Shell Extensions\Blocked` |
   | 值名（REG_SZ） | `{e2bf9676-5f8f-435c-97eb-11607a5bedf7}` |
   | 数据 | 任意（系统只枚举值名，数据只当备注；系统自带条目的数据就是一句说明文字） |
   | 删除本值 | 即还原 Win11 命令栏 |

   该 CLSID 在这台机器上确实存在：注册名 **`Ribbon Modern Share Verb`**，
   `InProcServer32 = C:\WINDOWS\system32\ntshrui.dll`。
   它同时提供「共享」动词 —— **屏蔽它之所以能生效，正是因为它把这条命令栏
   一起带走了**，代价是资源管理器的共享功能一并失效。

**本工具的做法**：条目改成写上面那个 Blocked 名单（`Medium` 风险 + 需管理员 +
需注销），并在同页加一个〔查看说明〕按钮讲清原理与副作用。
**没有**改用 `HKCU` 捷径 —— 这项设置是机器级的，`HKLM` 才对。

**仍然存在的风险（已在界面与说明里写明）**：24H2 之后微软把资源管理器顶部逐步
改为 WinUI 实现，部分内部版本可能已经强制使用新命令栏、不再回退旧 Ribbon。
**注册表这条路并不是万能的**，届时只能靠 ExplorerPatcher / StartAllBack 这类
在内存中替换外壳组件的工具。

---

## 五、踩坑记录（改代码前请先看这里）

这几个坑的共同点是：**MinGW 下一切正常，切到 MSVC 才暴露**，而且报错信息与真实原因距离很远。

> 其中 **#7 / #9 / #13** 属于 2026-10-15 已回退的「无边框窗口 + 自绘标题栏」方案。
> 相关代码已删除，这几条**保留作为历史参考**（如果将来重新做无边框窗口，它们仍然成立）。

### 1. 参数名不要叫 `small`

Windows SDK 的 `<rpcndr.h>` 里有历史遗留宏 `#define small char`。
所以 `bool small` 会被展开成 `bool char`，MSVC 直接报：

```
error C2632: "bool" 后面的 "char" 非法
error C2062: 意外的类型 "char"
```

→ 这是本项目早期写 Mica 圆角代码（`applyRoundedCorners`）时踩到的，该类已移除，
但**规则依然有效**：不要用 `small` / `near` / `far` / `hyper` / `interface` 当参数名。
（讽刺的是 `interface` 本身在 `<objbase.h>` 里是个宏。）

### 2. `.manifest` 的 XML 注释里**绝不能**出现连续两个减号

XML 规范禁止注释内容包含 `--`。`windres` 不解析 XML 所以毫无反应，
但 `mt.exe`（MSVC 链接期）会严格解析并报：

```
app.manifest : general error c1010070: Failed to load and parse the manifest.
LINK : fatal error LNK1327: 运行 mt.exe 期间出错
```

→ 本项目所有 `.manifest` 的分隔线一律用 `=`，**不要用减号画分界线**。

### 3. 应用清单的嵌入方式两条工具链完全不同（最隐蔽的坑）

Qt 的 `qt_standard_project_setup()` 会调用 `_qt_internal_finalize_windows_app()`：

- 若 target 的 `SOURCES` 里**已存在** `*.manifest` → 它完全撒手，由项目自己管；
- 否则 → 生成 `<target>.exe.manifest` 并注入（内容只含 longPathAware / supportedOS，
  **不含 dpiAwareness**，会丢掉 DPI 感知）。

因此本项目把 `resources/app.manifest` 放进 target SOURCES 来"夺回控制权"。
但嵌入动作本身两条工具链不一样：

| 工具链 | 嵌入方式 |
| --- | --- |
| MSVC | 链接器原生支持：CMake 自动带 `/MANIFEST:EMBED,ID=1 /MANIFESTINPUT:<abs>/app.manifest` |
| MinGW | `windres` **不会**自动处理 `.manifest`，必须由 `.rc` 显式编成 `ID=1 / RT_MANIFEST` |

→ 所以 `CMakeLists.txt` 里对 MinGW 额外追加了 `resources/manifest.rc`。
**不要在 `app.rc` 里再写 `1 24 "app.manifest"`**：那会和 CMake 注入的清单撞车，
MSVC 报 `CVTRES : fatal error CVT1100: 资源重复 MANIFEST`；
MinGW 更阴险 —— 它不报错，只是安静地在 exe 里留下两份重复资源。

**快速自检**（确认清单真的嵌进去了，而不是"编译过了但其实没有"）：

```bash
strings build-msvc/bin/Release/SlexionTools.exe | grep -E "PerMonitorV2|Slexion.SlexionTools"
# 应输出 PerMonitorV2 与 name="Slexion.SlexionTools"；无输出 = 清单没嵌入，DPI 感知失效
```

### 4. MSVC 命令行构建必须先进 Developer Command Prompt

`vcvars64.bat` 内部用 `reg.exe` 查询注册表来探测 Windows SDK 版本。
若 `reg.exe` 被安全策略/沙箱拦截，`INCLUDE`/`LIB`/`rc.exe` 全部缺失，
CMake 配置阶段就会失败（报找不到编译器或 SDK）。
→ 在普通终端里执行 vcvars64.bat，或直接用「方式一」的 VS 生成器（无需 vcvars）。

### 5. 生成的 `.reg` 备份文件用 UTF-16LE + BOM

与 regedit 导出格式保持一致，Windows 才能双击直接还原。
写 BOM 时用 `static const char kUtf16LeBom[2] = { '\xFF', '\xFE' }`，
不要用 `char(0xFF)` 强转 —— MSVC 下 `char` 默认有符号，会报 C4310 截断警告。

### 6. MinGW 构建时 `windres` 必须在 PATH 上

配置阶段会顺利通过，**但编译 RC 资源时会报**
`CreateProcess failed: The system cannot find the file specified.` —— 看起来像工程问题，
其实只是 `windres.exe` 不在 PATH。构建前先把它加上：

```bat
set PATH=<qt>\..\Tools\mingw1310_64\bin;<qt>\..\..\Tools\Ninja;%PATH%
```

### 7. Qt 对 frameless 窗口的 `WM_NCHITTEST` 一律返回 `HTCLIENT`（已回退方案）

Qt 的 `QWindowsWindow::windowHitTest()` 一看到 `Qt::FramelessWindowHint` 就直接返回
`HTCLIENT`，**不会**落到 `DefWindowProc` 的边缘判断。所以"去掉边框之后就拖不动、
也缩放不了"是必然结果，不是配置写错了 —— 必须在 `QWidget::nativeEvent()` 里
自己处理 `WM_NCHITTEST` 并返回 `HTLEFT` / `HTCAPTION` 等。

另外，`QWidget::nativeEvent()` 的 `lParam` 在 64 位下是 `qintptr`，取屏幕坐标要写成
`static_cast<short>(LOWORD(lParam))`（低 16 位 x、高 16 位 y），**必须转 `short`**：
多显示器时鼠标坐标可能为负，不转就会得到一个巨大的正整数。

### 8. QSS 类型选择器会匹配子类 —— 别在 `QWidget#Name` 上写只该属于主窗口的属性

Qt 样式表的类型选择器（如 `QWidget`）匹配该类**及其所有子类**。
于是 `QWidget#MainWindowRoot, QMainWindow#MainWindowRoot, QDialog { ... }` 这种联合写法里，
`QWidget#MainWindowRoot` 既命中了主窗口、也命中了它的 central widget（两者同名）。
给窗口加边框 / 圆角时若挂在 `QWidget#MainWindowRoot` 上，就会画出一内一外**两圈**线。
结论：只该出现在主窗口上的属性（边框、圆角…），选择器一定要写成 `QMainWindow#MainWindowRoot`。

### 9. 无边框窗口的 `WM_NCCALCSIZE` 不能在最大化状态下撑满客户区（已回退方案）

见「10. 窗口边框与标题栏」的留档部分。结论：`rgrc[0] = rgrc[1]` 必须**只在非最大化、
非最小化时**执行，否则最大化窗口会**盖住任务栏**。

### 10. 「全透明图标」不是把颜色涂没了就行 —— AND 掩码语义是反的

`.ico` 里每个图像 = 32bpp 的 XOR 彩色位图 + 1bpp 的 AND 掩码，
而 AND 掩码的语义是 **`1` = 透明 / `0` = 不透明**（跟直觉相反）。

第一版 `blank.ico` 只把 XOR 刷成全 `0x00`，AND 掩码忘了填、留在全 `0x00`，
结果走掩码合成路径时等价于"拿纯黑位图整块盖住原图标"，
症状就是**快捷方式箭头位置一块黑、严重时整个图标变黑**。

用 `LoadImageW` + `DrawIconEx(DI_NORMAL)` 在白底上实测：
修复前 16×16 全部 256 像素变黑；修复后黑 = 0。
**结论：XOR 全 `0x00`，AND 必须全 `0xFF`；尺寸要放齐（缺尺寸时系统缩放相邻尺寸会出伪影）。**
生成器见 `tools/make_blank_ico.py`。

### 11. 用 `QProcess` 重启 `explorer.exe` 会让桌面变成"以管理员身份运行"

本程序以管理员身份运行（写 HKLM 必须提权），子进程会**继承提权令牌**。
于是新起的 `explorer.exe` 也带管理员令牌 —— 桌面/任务栏的完整性级别被抬高，
后果是拖放到普通程序失效、部分 shell 扩展不加载、右键菜单缺项。
症状隐蔽，容易误判成"系统坏了"。

正确做法：趁 shell 还活着，用 `GetShellWindow` → `GetWindowThreadProcessId` →
`OpenProcessToken` → `DuplicateTokenEx` 复制出它的**主令牌**，
杀完进程后用 `CreateProcessAsUserW` 以原始用户身份起回来；
拿不到令牌时退化为直接启动，**保证桌面一定会回来**（宁可提权也不能没桌面）。

### 12. `iconcache*.db` 被 explorer 独占打开 —— 删缓存必须排在杀进程之后

旧实现写成"先删缓存 → 再重启资源管理器"，顺序反了：文件当时还被锁着，
`QFile::remove` 全部失败（而且是**静默失败**，不看返回值根本发现不了），
等于白删。正确顺序：

```
取 shell 用户令牌 → 结束资源管理器（同步等它退干净）→ 删缓存 → 降权重启 → 通知外壳
```

### 13. `nativeEvent()` 里**绝对不能**调用 Qt 接口 —— 会让程序启动即崩（已回退方案）

> 本条的**代码已随无边框方案一起删除**（本工程现在使用系统标题栏，不再接管任何窗口消息）。
> 保留在这里是因为它是一条代价很高、也很容易重犯的 Win32/Qt 交互教训。

本工程最凶的一次事故（2026-10-14）：exe 双击后**直接闪退 / 打不开**，
事件日志里是 `Application Error`，出错模块 `ntdll.dll`、`Qt6Core.dll`，
异常码 `0xc000041d`（用户回调中的致命异常）与 `0xc0000005`（访问冲突）。

**根因**：`MainWindow::nativeEvent()` 的第一行顺手取了窗口句柄 ——

```cpp
const HWND hwnd = reinterpret_cast<HWND>(winId());   // ← 元凶
```

看起来天经地义（"窗口句柄当然要用 `winId()` 拿"），但实际发生的是：

- `WM_NCCALCSIZE` 由 **`CreateWindowEx` 内部同步派发**，所以 `nativeEvent()`
  会在**窗口创建尚未结束**时就被调用；
- 此刻 Qt 内部记录的窗口句柄还是空的，`winId()` 认为"窗口不存在"，
  于是**又走了一遍 `QWidget::create()`**；
- 第二次 `CreateWindowEx` 因为窗口已存在而**失败**（调试器里能看到
  `create: CreateWindowEx failed`），但 Qt 不认为创建成功，于是再次进入
  `nativeEvent()`……

→ **无限递归 → 栈溢出 → 崩溃**。gdb 抓到的调用栈是一圈圈重复的
`nativeEvent → winId → QWidget::create → QWindowPrivate::create → … → nativeEvent`。

**规则：`nativeEvent()` 内只允许出现 Win32 原语。** 对照表：

| 想做的事 | ❌ 不能这样（Qt） | ✅ 应该这样（Win32 / 预算缓存） |
| --- | --- | --- |
| 拿窗口句柄 | `winId()` | 直接用消息里的 `msg->hwnd` |
| 拿 DPI / 缩放比 | `devicePixelRatioF()` | `GetDpiForWindow(hwnd)`（动态解析，避免依赖 SDK 头文件版本） |
| 屏幕坐标 → 窗口坐标 | `mapToGlobal()` | `ScreenToClient()` |
| 判断鼠标是否在标题栏 / 按钮上 | `isVisible()` + `mapToGlobal()` | 几何在 showEvent / resizeEvent 里**预先算好并缓存**，`nativeEvent()` 只做纯数值比较（只读 `QWidget::geometry()` 这类纯内存字段是安全的） |

配套做法：标题栏与三个按钮的矩形在 **showEvent / resizeEvent**（窗口已就绪、布局稳定）
时算好，统一换算成「以**客户区左上角**为原点的逻辑像素矩形」存起来。

另外当时还加了一道**防御性重入保护**（函数内 `thread_local` 深度计数）：万一将来
又有人在 `nativeEvent()` 里误调了会再次派发窗口消息的接口，最坏结果只是
"这一条消息不处理"，而不再是"程序崩溃"。

> **复盘**：这个 bug 在编译与静态检查阶段**完全看不出来** —— 两次增量构建都是
> 0 error / 0 warning，`objdump` 查依赖也全绿。它只在真正运行、窗口第一次
> 创建时爆发。所以 **"构建通过"绝不等于"能跑"，交付前必须实际启动一次。**

### 14. 加功能前先做「值名存在性」全量扫描 —— 又抓到两个假键名

**判据**（本工程第二次用它，第一次是 Ribbon，见第三节）：

> 遇到"某项写了没用"，先**全量 grep 系统二进制**找这个值名 / 键名。
> 找不到就说明**键名是假的**，而不是"版本不支持"。

扫描范围与姿势：`C:\Windows\System32` + `SysWOW64` 下 **9553 个** `dll/exe/cpl/ocx`，
每个文件同时按 **ASCII** 和 **UTF-16LE** 两种编码搜。**不要漏掉 UTF-16** ——
MSVC 的 `L"..."` 宽字符串在文件里是 `X\0x\0x\0`，纯 ASCII 搜索一律搜不到。

本次结果：

| 名字 | 结论 |
| --- | --- |
| `DisablePCA` | ❌ **假键名**。`pcasvc.dll` 里真实存在的是 **`DisablePcaUI`** |
| `FlightSettingsMaxPauseDays` | ❌ **假键名**，全量扫描查无此字符串（暂停更新只需要那 5 个日期值） |
| `bbr2` | ⚠ 只存在于 `netiohlp.dll`（netsh helper）与 `tcpip.sys`，`Tcpip\Parameters` 下**没有任何对应注册表值** |
| `FeatureSettingsOverride` / `Mask` | ✅ 真（`ntoskrnl.exe` / `winload.exe`，必须成对写） |
| `HypervisorEnforcedCodeIntegrity` | ✅ 真 |
| `EnableVirtualizationBasedSecurity` | ✅ 真 |
| `VerifiedAndReputablePolicyState` | ✅ 真，但它其实是**智能应用控制（SAC）**，不是完整的 WDAC |
| `ShippedWithReserves` | ✅ 真 |
| `PauseUpdatesExpiryTime` / `PauseFeatureUpdates*` / `PauseQualityUpdates*` | ✅ 真 |

**教训**：中文技术圈的"注册表技巧"里有相当比例的键名是编出来的，
照抄就会得到一个"看起来能勾、勾了没反应"的功能。**先扫二进制，再写代码。**

> ⚠ 小陷阱：扫描脚本里对短字符串（如 `bbr2`）设了最小长度过滤，
> 第一次跑时 `len < 5` 被跳过，误判成"不存在"。**短名字要单独放行。**

### 15. 同一个 Win32 常量，MinGW 与 MSVC 的**枚举成员名不一样**

写 `probeDep()` 时想用 `GetSystemDEPPolicy()` 的返回值判断 DEP 策略，顺手写了：

```cpp
return (p == AlwaysOff) ? 1 : 0;
```

MinGW 报错 `'AlwaysOff' was not declared in this scope` —— 查头文件发现：

| 工具链 | 头文件 | 枚举成员 |
| --- | --- | --- |
| MSVC | `winnt.h` | `AlwaysOff` / `AlwaysOn` / `OptIn` / `OptOut` |
| MinGW-w64 | `winbase.h` | `DEPPolicyAlwaysOff` / `DEPPolicyAlwaysOn` / `DEPPolicyOptIn` / `DEPPolicyOptOut` |

**本工程要同时保证两条工具链都能编**，所以这种时候**不要写枚举名，只写数值 +
注释说明取值**：

```cpp
// DEP_SYSTEM_POLICY_TYPE: 0=AlwaysOff 1=AlwaysOn 2=OptIn 3=OptOut
const int kDepPolicyAlwaysOff = 0;
return (static_cast<int>(GetSystemDEPPolicy()) == kDepPolicyAlwaysOff) ? 1 : 0;
```

> **结论**：一条链编过 ≠ 两条链都编过。改完必须**两条都从零全量重编**。

### 16. 动作型档位的"判定用 state"会让 `optionIndex()` **永远命中第 0 档**

给 BBR2 / DEP 这种"没有注册表值、只能跑命令"的档位，`TweakOption::state`
是占位用的空值（`present == false`）。而它们的主值本来就不存在，于是：

```
matches(状态不存在, 期望"删除该值")  →  true
```

**每一个档位都匹配**，`TweakManager::optionIndex()` 只返回第一个命中的下标，
即**恒为 0**。如果界面照旧写成"先 `optionIndex()`，失败了再问探测器"，
探测器**永远不会被调用** —— 界面就死死停在第 0 档，
用户点了"开启 BBR2"、命令也确实执行了，可界面还是显示"不开启"，像坏了一样。

**正确写法：有探测器就以探测器为准，根本不走 `optionIndex()`。**

```cpp
int idx = -1;
if (!item.probeId.isEmpty())
    idx = probedOption(item);              // 动作型：问系统
else
    idx = TweakManager::optionIndex(item, state);   // 注册表型：比主值
```

配套：`TweakManager::stateText()` 也要把判定顺序改掉 —— 先判 `hasActionOption()`
返回一句笼统的"当前：由系统状态决定"，交给界面用探测结果覆盖，
而不是拿 `optionIndex()` 的 0 冒充答案。

> 这个是靠**只读展开测试**抓出来的（把 16 条数据的"档位 → 写入集"打出来逐条核对），
> 编译器与静态检查一点提示都没有。

### 17. 「键建得出来，值却写不进去」—— 不是没提权，是 DACL 被设成了不继承

VM 里实测：**以管理员身份**运行，把「小组件」改成「禁用」→

```
写入第 1 个值（HKLM\SOFTWARE\Policies\Microsoft\Dsh\AllowNewsAndInterests）失败：
写入值 [AllowNewsAndInterests] 失败：拒绝访问。(错误码 0x00000005)
```

关键在于**失败发生的位置**，它把可能性缩到了一种：

| 谁失败 | 说明 |
|---|---|
| `RegCreateKeyExW` 返回 `0x5` | 真的没权限 —— 非提权时必然是这一支（实测确认） |
| `RegSetValueExW` 返回 `0x5` | 键**已经用 `KEY_SET_VALUE` 打开成功了**，却写不进去 |

后者的成因：父键 `HKLM\SOFTWARE\Policies\Microsoft` 上 `Administrators` 的
**完全控制 ACE 被设成了不向下继承**（加固/精简脚本常见做法）。于是新建出来的
`Dsh` 子键只继承了"`Authenticated Users`: 只读"，进程对父键有 `KEY_CREATE_SUB_KEY`
可以建键，建出来的键却没有写权限 —— 建键成功、写值被拒。

**修法（`RegUtil::writeRaw`）**：写入做成"最多两轮"。第二轮开始前调用
`repairKeyDacl()` —— 以 `READ_CONTROL | WRITE_DAC` 打开该键（创建者/所有者对这两项
有隐含权限），把 ACE **追加**回 DACL，然后重试一次写入：

| 受托人 | 权限 | 为什么不能省 |
|---|---|---|
| `SYSTEM` | 完全控制 | 系统自己也要读策略 |
| `BUILTIN\Administrators` | 完全控制 | 下次任何提权进程都能写 |
| 当前进程用户 | 完全控制 | 降权后仍可用 |
| `Authenticated Users` | 只读 | 普通用户进程读策略 |
| `ALL APPLICATION PACKAGES` | 只读 | **小组件是 UWP**，读不到策略就等于"写了没用" |

⚠ 这里必须遵循两条纪律：

1. **只追加 ACE，绝不替换整条 DACL**。用 `SetEntriesInAclW` 把新 ACE 合并进现有
   DACL，原有条目一条不删。若图省事在 `RegCreateKeyExW` 里传一个自带 DACL 的
   `SECURITY_ATTRIBUTES`，就会**切断继承**，把上面后两条读权限弄丢 —— 策略写进去了
   也没人读得到，症状是"改了没效果"，比写不进去更难查。
2. **失败必须自证**。同一个错误如果只报"拒绝访问"，使用者和开发者都无从判断卡在
   哪一层。现在失败信息里会带一行权限探针：

```
权限诊断：提权=是；读=可、写值=否(0x00000005)、建子键=可、改权限=否(0x00000005)；所有者=BUILTIN\Administrators
```

> 这一行是靠 `RegUtil::describeKeyAccess()` 逐项 `RegOpenKeyExW` 试出来，不要靠猜。

### 18. 同一个错误的两副面孔：`打开键` 被拒 ≠ `写值` 被拒

VM 里第二次复现时，弹窗变成了这样（关键在**最后一行**）：

```
写入值失败：拒绝访问。(错误码 0x00000005)
   目标：HKEY_LOCAL_MACHINE\SOFTWARE\Policies\Microsoft\Dsh → AllowNewsAndInterests
   权限诊断：提权=是；读=可、写值=可、建子键=可、改权限=可；所有者=BUILTIN\Administrators
```

**`写值=可`** —— 也就是说这把键已经能用 `KEY_SET_VALUE` 打开。这一条把整个排查方向掉了个头：

> 句柄既然是用 `KEY_SET_VALUE` 拿到的，说明**打开时的访问检查已经通过**；
> 之后对同一个句柄调用 `RegSetValueExW` **不会**再走一遍键的 DACL。
> 所以此时仍返回"拒绝访问"，只可能是**有东西在驱动层拦截写入**
> （安全软件的"系统加固"/策略保护、EDR 的注册表回调等），而不是权限配置。

于是 `writeRaw()` 现在分三级，每一级都由**证据**触发，绝不瞎猜：

| 级 | 触发条件 | 动作 |
|---|---|---|
| ① | 直写 | — |
| ② | 键**打不开**（`opened == false`） | `repairKeyDacl()`：**追加**允许 ACE（不动原有条目）→ 重试 |
| ③ | ②之后键**仍打不开**，但 `WRITE_DAC` 可用 | `rebuildKeyDacl()`：按系统默认形态**重建**整条 DACL（受保护，切断父键继承），重建前把原 DACL 的 **SDDL 存到 `文档\SlexionTools-backups\*_dacl_*.txt`** |
| 诊断 | 键能打开、值仍被拒 | `probeValueWritable()`：往同一把键写个临时值再删 —— 分清"整个路径被拦"与"按值名拦截"，然后**如实报告，不尝试绕过** |

两个必须遵守的点：

- **第 ③ 级会覆盖原有 ACE**，所以只在"键连开都开不了、且我们拥有它、且 `WRITE_DAC` 可用"时才走；
  并且重建前一定先把原 SDDL 落盘。实测（`_probe/test_dacl2.cpp`）：制造"拒绝 `KEY_SET_VALUE`"的键 →
  直接打开 `0x5` → 第②级合并允许 ACE **无效**（拒绝 ACE 优先）→ 第③级重建 → 写入成功、回读 `7`、
  `lastError` 干净、SDDL 备份文件生成。
- **第 ③ 级不该被用来越过安全产品**。如果诊断显示 `写值=可` 却写不进去，那就是安全软件在拦，
  正确做法是告诉使用者，而不是去动它的规则。

DACL 原文现在也直接印在失败信息里，不用再猜"到底是谁挡的"：

```
键 DACL（已保护，不继承父键）：BUILTIN\Administrators 拒绝 写值；SYSTEM 允许 全权；… ← 含 1 条拒绝 ACE
```

---

## 六、图标与安装程序（SlexionSetup）

### 6.1 应用图标：从 AI 图到多尺寸 ICO

图标先用图像模型生成主图（1024×1024，深底 + 电子青霓虹 "S" + 洋红收尾 + 芯片外框），
再交由 `tools/make_app_icon.py` 做**几何处理**——生成器只做"裁切 / 居中 / 缩放"，
不重绘，所以图标风格与 AI 原图一致：

| 步骤 | 做法 | 为什么 |
|---|---|---|
| 去水印 | 先用左上角背景色盖住右下角水印区域，**再**算包围盒 | 水印亮度高，会把内容包围盒撑到画布边缘 |
| 定位 | 亮度阈值 **14** 求 `getbbox()` | 外框是暗线（峰值约 20、边缘 12~16）：阈值 26 只剩发光本体，8 会把背景噪点算进来 |
| 构图 | 取正方形 + 9% 留白，按包围盒中心对齐 | 图标在任务栏 / 资源管理器里不会"贴边" |
| 小尺寸 | <48 px 先**去光晕**（低于 46 的像素压成背景）+ UnsharpMask | 霓虹外发光降采样后会糊成一团青色，16/24 px 就认不出是 "S" |
| 输出 | 10 帧 ICO（16/20/24/32/40/48/64/96/128/256）+ 透明底 logo_256/128/64 | Windows 按 DPI 与场景自己挑最合适那帧 |

透明底 logo 的 alpha 取亮度（`v<10 → 0`，其余 `min(255, 1.9v)`）。对"亮色发光体 + 近黑底"
这类图，合成到任意深色背景上与母版观感几乎一致，而图标自带的方块底不会与安装程序的渐变打架。

**两处图标资源，缺一不可**：

- `resources/app.rc` 里的 `1 ICON` → 资源管理器 / 文件属性页 / 快捷方式（取自 **exe 资源**）
- `QApplication::setWindowIcon(":/icons/slexion.ico")` → 任务栏 / Alt-Tab / 窗口左上角（取自**窗口对象**）

只做前者，任务栏显示默认 Qt 图标；只做后者，exe 文件本身没图标。

换源图后重新生成：

```
python tools/make_app_icon.py resources\icons\src\<新主图>.png
```

### 6.2 安装程序设计要点

**为什么不用 .qrc 装内容**：把 70 MB 编进 `.qrc` 会让每次改内容都重链，exe 的只读段也膨胀。
改为**打包时把归档追加到 exe 末尾**——Windows 加载器忽略 PE 映像之后的附加数据，
运行时读自己就能解包，不引第三方压缩库。

```
SlexionToolsSetup.exe = [SlexionSetup.exe 的 PE 映像][归档头][TOC][数据区][文件尾 32B]
```

| 结构 | 内容 |
|---|---|
| 归档头 32B | `"SXPKG01\0"` + u32 版本 + u32 条目数 + u64 TOC 长度 + u64 数据长度 |
| TOC 条目 | u32 路径长 + 路径(UTF-8) + u64 偏移 + u64 压缩后长 + u64 原始长 + u32 CRC32 |
| 数据区 | 逐文件 `qCompress` 格式（**4 字节大端原长** + zlib 流），Python 用 `struct.pack(">I")` 直接产出 |
| 文件尾 32B | u64 归档偏移 + u64 归档长度 + u32 条目数 + u32 TOC-CRC32 + `"SXPKGE1\0"` |

读取端（`sxpackage.cpp`）**四项校验全过才解包**：文件尾魔数 → TOC 的 CRC32 →
每条的长度与 CRC32 → 路径合法性（拒绝绝对路径与 `..`，避免被篡改的包往系统目录写文件）。

**安装逻辑与界面解耦**：`InstallTask::run()` 是不带窗口、不带信号、不带全局状态的纯逻辑，
界面用 `QThread` 跑它并把进度转成信号；`--silent` 用同一段代码把进度打到 stderr。
这样"界面上装得进去、命令行装不进去"这类不一致从结构上就不可能出现。

**权限模型**（不强制管理员）：

| 范围 | 默认目录 | 卸载登记 | 需要管理员 |
|---|---|---|---|
| 仅当前用户（默认） | `%LOCALAPPDATA%\Programs\SlexionTools` | `HKCU\...\Uninstall\SlexionTools` | 否 |
| 所有用户 | `%ProgramFiles%\SlexionTools` | `HKLM\...\Uninstall\SlexionTools` | 是（界面出现「以管理员身份重新启动」） |

选「所有用户」但当前未提权时，按钮走 `ShellExecuteExW(verb=runas)` 重新拉起自身，
并把已选目录 / 快捷方式选项一并带过去。

**卸载**：安装时把**不带附加数据的同一份 exe** 复制到目标目录，命名为 `SlexionUninstall.exe`；
它按"文件名含 uninstall"或 `--uninstall` 进入卸载模式，因此不需要第二套代码。
删不完的文件（正在运行的主程序）交给 `MoveFileExW(MOVEFILE_DELAY_UNTIL_REBOOT)`，
并**如实显示**"已登记为重启后删除"，不假装删干净。

### 6.3 构建、打包、部署

**一条命令跑完**（推荐；含最后的「装 → 逐文件比对 → 卸 → 查清空」自检）：

```bat
python tools\build_installer.py --qt "<qt>"
:: 结尾会打印  自检 : PASS
```

拆开手动做则是：

```bat
:: 1) 主程序（产物 build-mingw\bin\Release\SlexionTools.exe）
cmake --fresh -S . -B build-mingw -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_PREFIX_PATH="<qt>"
cmake --build build-mingw -- -j 1
<qt>\bin\windeployqt.exe --release build-mingw\bin\Release\SlexionTools.exe

:: 2) 安装程序（独立工程，产物 build-installer\SlexionSetup.exe，约 1 MB）
cmake --fresh -S installer -B build-installer -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_PREFIX_PATH="<qt>"
cmake --build build-installer

:: 3) 打包：把主程序目录压进安装包 exe 末尾（dist\setup\SlexionToolsSetup.exe）
python tools\make_installer_package.py ^
       --exe build-installer\SlexionSetup.exe ^
       --payload build-mingw\bin\Release ^
       --out dist\setup\SlexionToolsSetup.exe ^
       --uninstaller build-installer\SlexionSetup.exe ^
       --exclude translations

:: 4) 安装程序**自己**的 Qt 运行时，必须铺在成品同目录（顺序不能反：先有 exe 才有得部署）
<qt>\bin\windeployqt.exe --release --no-translations ^
      --dir dist\setup dist\setup\SlexionToolsSetup.exe
```

> ⚠️ **为什么不是"真·单文件"**：被安装的内容确实压在 exe 末尾（63.4 MB → 25.8 MB），
> 但**安装程序自己也依赖 Qt 动态库**，没有 `Qt6Core/Gui/Widgets.dll` 它连窗口都开不出来
> （实测：只拷 exe 运行直接 `0xC0000135` DLL 未找到）。所以 `dist\setup\` 是一个**目录**，
> 分发时整个目录一起拷。要真正单文件只能改成静态链接 Qt，不在当前工程范围内。
>
> ⚠️ **`windeployqt` 必须写全路径**：本机 PATH 上排第一的是 **Qt 5.15.2** 自带的那份，
> 它找 `Qt5Core.dll`，对 Qt6 程序只会报 `does not seem to be a Qt executable.`

### 6.3.1 卸载为什么会"先把自己搬到 %TEMP%"

卸载器（`SlexionUninstall.exe`）就装在安装目录里，和它的 Qt DLL 待在一起。它一启动，
`Qt6Core/Gui/Widgets.dll`、`platforms/qwindows.dll` 就被**映射进这个进程**，
而 Windows **不允许删除已映射的文件** —— 于是卸载永远删不掉自己那套运行时，
留下十来个 dll 只能等重启（这不是权限问题，重试多少次都一样）。

实测三条路的差别：

| 做法 | 卸载结果 |
|---|---|
| 就地卸载 | `removed=20 leftovers=20`，目录里剩一堆 dll |
| 复制到 %TEMP% 但用 PATH 指向安装目录找 Qt | `removed=21 leftovers=19` —— 换个进程继续锁住同一批 dll，**白搬** |
| 复制到 %TEMP% 且**连 dll + platforms + styles 一起搬**（自包含） | **`removed=29 leftovers=0`，目录清空** |

所以现在的实现是第三种：`main.cpp` 的 `relocateToTempAndRun()` 把「顶层 `*.dll` +
`platforms/` + `styles/` + 自己」复制到 `%TEMP%\SlexionUninst-<pid>\` 再启动，
原进程立即退出。临时副本用 `--from-temp` 标记防止自我复制，结束时登记重启后自删，
下次卸载时会顺手清掉历史遗留的临时目录。

> 顺带一个坑：临时副本若找不到 `platforms/qwindows.dll`，Qt 会弹一个
> **致命错误对话框并一直挂着**，表现成"卸载点了没反应"。自包含复制天然避免了这一点；
> `tools/build_installer.py` 另外给子进程加了 `timeout=300`，避免这种挂起把整个脚本也拖死。


### 6.4 命令行（自动化与静默部署）

| 参数 | 作用 |
|---|---|
| `--dir <路径>` | 指定安装 / 卸载目录 |
| `--all-users` | 所有用户（HKLM 登记，需管理员） |
| `--no-desktop` / `--no-startmenu` | 跳过对应快捷方式 |
| `--uninstall` | 卸载模式 |
| `--silent` | 无界面执行，进度打到 stderr，退出码 0/1 |
| `--shot <png>` | 渲染窗口后截图（文档 / 视觉回归用） |

```
:: 无人值守装到临时目录并核对（本地验证用的方式，不碰桌面快捷方式）
dist\setup\SlexionToolsSetup.exe --silent --dir "%TEMP%\sx-install" --no-desktop --no-startmenu
:: 退出码 0，目标目录 28 个文件（27 个程序文件 + SlexionUninstall.exe）
```

---

## 七、XSudo：身份切换启动器

入口：**用户账户与 UAC → XSudo 身份切换启动器**。这是一个表单式条目，不写注册表，
点击后打开独立对话框，填写程序路径与参数，选择身份与运行方式后执行。

### 7.1 五种身份

| 身份 | 实际令牌 | 实测回读身份 |
|---|---|---|
| Users（真正降权） | 普通权限：直接用当前非提升令牌；已提升管理员：取同用户 medium IL 进程（explorer.exe）的主令牌 | `S-1-5-21-…-1001 · IL=Medium` |
| Administrator（内置管理员） | 优先取 RID 500 进程令牌，否则用当前提升管理员令牌 | `S-1-5-21-…-1001 · IL=High` |
| SYSTEM | 从持有完整特权的 SYSTEM 进程复制主令牌 | `S-1-5-18 · IL=System` |
| TI | 启动 TrustedInstaller 服务并取其令牌 | `S-1-5-18 · IL=System`，组含 `S-1-5-80-956008885-…` |
| TI 特权全开 | 同上，并把令牌里全部 28 项现存特权置为 `SE_PRIVILEGE_ENABLED` | 同上 |

「交互模式」会把令牌会话号改到当前用户会话并指定 `winsta0\default`；
控制台程序（`.exe` 的 PE Subsystem 为 CUI，或 `.bat` / `.cmd`）会生成一个临时
`.cmd` 包装脚本（`cmd /d /c call <脚本>`），进程退出后 `pause` 保持窗口，不会“黑框一闪而过”；
包装时加 `CREATE_NEW_CONSOLE` 保证 stdin 是有效控制台句柄（否则 pause 会立刻失败并返回 1）。
退出码在脚本里按行 `set / echo` 写入临时文件再回读，不依赖单行命令的 `%VAR%` / `!VAR!` 展开。
排查日志：`%TEMP%\SlexionXSudo.log`。
关闭交互模式时用 `CREATE_NO_WINDOW` 在后台运行。
「完成后暂停」会在目标进程退出后弹窗显示退出码并等待确认。

### 7.2 普通权限下如何拿到 SYSTEM / TI

Medium IL 进程按设计拿不到 SYSTEM/TI 令牌（没有 `SeDebugPrivilege`），XSudo 不寻求绕过 UAC：

1. 主进程把参数写进 `%TEMP%`，用 `ShellExecuteExW(verb="runas")` 启动**本 exe 自己**的助手模式
   `--xsudo-run <参数文件>` —— 普通权限用户只需确认这一次 UAC，不需要先手动以管理员身份运行主程序；
2. 助手在高完整性管理员令牌里取 SYSTEM/TI 令牌并创建进程；
3. 助手把结果（含**回读的子进程真实身份**）写回状态文件，主进程读取后显示。

标准用户会要求输入管理员凭据，这是 Windows 的安全边界，不是工具缺陷。

### 7.3 三个必须记住的实现坑

1. **管理员令牌没有 `SeAssignPrimaryTokenPrivilege`**。实测 `AdjustTokenPrivileges` 返回
   1300（ERROR_NOT_ALL_ASSIGNED）。解决办法是短暂 `SetThreadToken` 模拟 SYSTEM/TI 令牌，
   借它的特权调用 `CreateProcessAsUserW`，随后立即 `RevertToSelf`。
   另外有些 SYSTEM 进程令牌被裁剪过、根本不含该特权，选令牌时要逐项检查。

2. **TrustedInstaller.exe 是 PPL**。提升管理员即使有 `SeDebugPrivilege`，
   `OpenProcessToken` 仍是 0x5。必须两级：管理员 → SYSTEM 助手 → 取 TI 令牌。

3. **UAC 链接令牌不能直接用来创建进程**。它能查到，但属于模拟级别不足的令牌，
   `DuplicateTokenEx(..., TokenPrimary)` 报 0x542；拿它直接建 cmd.exe 会 0xC0000142。
   现在改为从同用户 medium IL 进程取主令牌。

> 状态文件采用原子替换写回，主进程轮询时不会读到半截内容；等待上限 10 分钟，
> 期间持续处理 Qt 事件，因此「完成后暂停」不会把界面卡死。

### 7.4 验证结论

用 MinGW 13.1 + Qt 6.12.0 全量重编 15/15、零警告。五种身份均实机执行 `cmd.exe /c whoami /all`
并回读子进程令牌确认；交互模式与 SYSTEM/TI 两级路径也已验证。

---

## 八、Fluent 界面（FluentQt）

界面已从赛博朋克 QSS 换为 **Fluent Design 深色**，底层是 MIT 授权的
[FluentQt](https://github.com/calvinhxx/Fluent-Qt)（v1.9.1，静态库，源码在
`third_party/Fluent-Qt`）。

- **窗口壳**：`MainWindow` 继承 `fluent::windowing::Window`，使用 FluentQt **自绘
  chrome / 自绘标题栏**。Acrylic 材质只用于标题栏和左侧分类栏；右侧内容区、
  底部操作栏与状态栏铺不透明 Fluent 深色。
  - 自绘 chrome 必须开启：只有这个模式下 FluentQt 才把客户区做成透明合成，
    Acrylic 才能透到标题栏与侧边栏；关掉后原生标题栏会盖住材质，侧边栏的
    `WA_TranslucentBackground` 在无分层合成时退化为纯黑（曾踩过，已回退）。
  - **最大化 / 最小化 / 还原动画**：DWM 的窗口缩放动画依赖 `WS_CAPTION` 样式位。
    FluentQt 自绘模式下设置了 `Qt::CustomizeWindowHint` 并清掉 `WindowTitleHint`，
    Qt 建窗时**原本就不会带** `WS_CAPTION`（实测样式 `0x9e0f0000`）。
    因此在 `third_party/Fluent-Qt/src/compatibility/WindowChromeCompat_win.cpp`
    的 `ensureDwmChromeStyle()` 打**版本受控补丁**：Win11（支持 DWM system
    backdrop）**主动置回** `WS_CAPTION`（`desiredStyle |= WS_CAPTION`，实测样式
    变为 `0x9ecf0000`；自绘 chrome 已在 `WM_NCCALCSIZE` 把非客户区高度置零，
    故不会画出原生标题栏），Win10 仍移除以规避旧 DWM 路径的黑边。
    - 踩坑记录：最初写成"Win11 时**不主动移除** `WS_CAPTION`"，但 Qt 本就没加
      这个位，"不移除"等于空操作，动画依旧缺失；必须显式 `|=` 置位才生效。
    - 动画是 DWM 合成层视觉插值，`GetWindowRect` / `DwmGetWindowAttribute(
      DWMWA_EXTENDED_FRAME_BOUNDS)` 在动画全程都返回终点逻辑矩形，**无法**用
      矩形采样判断动画有无（连标准资源管理器窗口对照也只有 2 个值）。
- **标题栏高度**：`MainWindow` 构造函数里 `titleBar()->setTitleBarHeight(48)`，
  由 FluentQt 默认 36px 提到 48px；高度变化经 `titleBarHeightChanged` 自动
  同步三个窗口按钮的尺寸。
- **动效**：`MotionPolicy` 设为 Full；切换分类页时内容容器淡入并轻微下落，
  时长与缓动取 FluentQt 的 `Animation::Duration::Normal` / `Decelerate`。
- **列表间距**：左侧分类树行高 38/34px、缩进 18px；右侧调优卡片间距 18px。
- **控件**：按钮、复选框、单选、数值框、卡片、下拉框、输入框、分隔线全部换成
  FluentQt 同名控件；它们大多直接继承 Qt 标准控件，所以原有写入/权限/探测器逻辑未改。
- **主题**：`MainWindow::applyApplicationTheme()` 现在把 Fluent 深色 token 同时映射到
  Fluent 控件和 Qt 原生部件；`cyberpunk.qss` 不再加载，只作为历史参考保留。
- **数值框**：`spin` 型条目改用 `fluent::textfields::NumberBox`，
  `desiredValueFor()` 里新增了对应分支，写入语义不变。
- **XSudo 对话框**也已换成 Fluent 控件。

### 8.1 构建注意

1. 库必须用**同一套 Qt / 编译器**编译。`add_subdirectory` 后 CMake 会自动构建，
   不必单独跑 `third_party/Fluent-Qt` 的构建。
2. 主工程的 `QT_NO_CAST_FROM_ASCII` / `QT_NO_CAST_TO_ASCII` 已移除：
   FluentQt 公开头文件使用 `QString s = "..."` 形式，这两个宏会导致第三方头文件
   `QString(const char*)` 被 delete 而编译失败。
3. FluentQt 是静态库且字体/图标走内置 qrc，**不需要额外 DLL**；
   `windeployqt` 流程与以前完全一致。
4. 若 MSVC 工具链接入，需要重新用 MSVC 编一遍 FluentQt，不能混用 MinGW 静态库。
