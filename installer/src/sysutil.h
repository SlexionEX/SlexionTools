// =============================================================================
//  SlexionSetup - 系统集成（提权 / 快捷方式 / 卸载登记 / 自删除）
//  ----------------------------------------------------------------------------
//  与主程序一样只用 Win32 原生 API：
//    · 提权      ShellExecuteExW + runas
//    · 快捷方式  IShellLinkW + IPersistFile（COM，非 .url 文本文件）
//    · 卸载登记  直接写 HKLM/HKCU 的 Uninstall 键（不用 reg.exe）
//    · 自删除    MoveFileExW + MOVEFILE_DELAY_UNTIL_REBOOT
// =============================================================================
#pragma once

#include <QString>
#include <QStringList>

namespace SxSys {

// ---- 权限 ----
bool    isElevated();
QString exePath();

// 以管理员身份重新启动自身（参数 = args）。返回 true 表示新进程已拉起，
// 调用方应立即退出。返回 false 表示用户取消了 UAC 或调用失败。
bool relaunchElevated(const QStringList& args, QString* error = nullptr);

// ---- 路径 ----
QString desktopDir();
QString startMenuProgramsDir();
QString localAppDataDir();
QString programFilesDir();
QString documentsDir();

// ---- 快捷方式 ----
bool createShortcut(const QString& lnkPath,
                    const QString& targetPath,
                    const QString& arguments,
                    const QString& workingDir,
                    const QString& description,
                    const QString& iconPath,
                    QString* error = nullptr);

// ---- 卸载登记 ----
struct UninstallInfo
{
    bool    allUsers = false;      // true → HKLM，false → HKCU（无需管理员）
    QString displayName;
    QString version;
    QString publisher;
    QString installDir;
    QString uninstaller;           // <installDir>\SlexionUninstall.exe
    QString displayIcon;           // <installDir>\SlexionTools.exe
    quint64 estimatedBytes = 0;
};

bool writeUninstallEntry(const UninstallInfo& info, QString* error = nullptr);
bool removeUninstallEntry(bool allUsers);
// 读回已登记的安装目录；未安装返回空串
QString installedDir(bool* allUsersOut = nullptr);

// ---- 文件系统 ----
quint64 dirSize(const QString& dir);
qint64  freeBytes(const QString& dir);
bool    removeDirRecursive(const QString& dir, QStringList* failed = nullptr);
// 重启后删除（用于删除正在运行的卸载程序自身）
bool    scheduleSelfDelete(const QString& filePath);
bool    pathWritable(const QString& dir);

} // namespace SxSys
