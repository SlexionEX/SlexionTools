// =============================================================================
//  SlexionSetup - 安装 / 卸载的纯逻辑层
//  ----------------------------------------------------------------------------
//  刻意与界面解耦：静默安装（--silent）与图形界面走**同一段代码**，
//  这样"界面上能装、命令行装不了"这类不一致就不会出现。
//  进度通过 std::function 回调上报，由界面转成信号，或者直接打到 stderr。
// =============================================================================
#pragma once

#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

class InstallTask
{
public:
    struct Options
    {
        QString packagePath;                 // 安装包自身（含附加数据）
        QString targetDir;                   // 安装目标目录
        bool    desktopShortcut   = true;
        bool    startMenuShortcut = true;
        bool    allUsers          = false;   // true → HKLM 卸载登记（需管理员）
        bool    writeRegistry     = true;
        bool    launchAfterFinish = false;
        QString uninstallerName   = QStringLiteral("SlexionUninstall.exe");
    };

    struct Result
    {
        bool        ok = false;
        QString     error;
        int         files = 0;
        qint64      bytes = 0;
        QStringList shortcuts;
        QStringList warnings;   // 非致命问题（如快捷方式创建失败），需如实展示
        bool        launched = false;
    };

    using ProgressFn = std::function<void(int done, int total, const QString& detail)>;

    // 总步数 = 解包文件数 + 收尾步骤数（写清单 / 快捷方式 / 卸载登记）
    static int plannedSteps(const Options& options);

    static Result run(const Options& options,
                      const ProgressFn& progress,
                      const std::atomic_bool* cancel = nullptr);
};

class UninstallTask
{
public:
    struct Options
    {
        QString installDir;
        bool    allUsers = false;
        bool    removeUserSettings = true;   // 删 HKCU\Software\Slexion
    };

    struct Result
    {
        bool    ok = false;
        QString error;
        int     files = 0;
        int     leftovers = 0;
    };

    using ProgressFn = std::function<void(int done, int total, const QString& detail)>;

    static Result run(const Options& options,
                      const ProgressFn& progress,
                      const std::atomic_bool* cancel = nullptr);
};
