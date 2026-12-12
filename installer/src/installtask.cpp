#include "installtask.h"

#include "sxpackage.h"
#include "sysutil.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QThread>

#include <string>

#include <windows.h>

namespace {

const char* kAppName    = "SlexionTools";
const char* kAppVersion = "0.3.0";
const char* kPublisher  = "Slexion";

QString appExePath(const QString& dir)        { return QDir(dir).filePath(QStringLiteral("SlexionTools.exe")); }
QString desktopLnk(const QString& dir)        { Q_UNUSED(dir); return QDir(SxSys::desktopDir()).filePath(QStringLiteral("SlexionTools.lnk")); }
QString startMenuLnk(const QString& dir)      { Q_UNUSED(dir); return QDir(SxSys::startMenuProgramsDir()).filePath(QStringLiteral("SlexionTools.lnk")); }

// 安装清单：卸载时即便注册表被清理/损坏，也能凭它找回安装目录与快捷方式。
bool writeInstallManifest(const QString& dir, const InstallTask::Options& o,
                          const QStringList& shortcuts, QString* error)
{
    QJsonObject root;
    root.insert(QStringLiteral("product"),   QString::fromLatin1(kAppName));
    root.insert(QStringLiteral("version"),   QString::fromLatin1(kAppVersion));
    root.insert(QStringLiteral("scope"),     o.allUsers ? QStringLiteral("machine")
                                                        : QStringLiteral("user"));
    root.insert(QStringLiteral("installDir"), QDir::toNativeSeparators(dir));
    root.insert(QStringLiteral("installedAt"),
                QDateTime::currentDateTime().toString(Qt::ISODate));
    QJsonArray arr;
    for (const QString& s : shortcuts)
        arr.append(QDir::toNativeSeparators(s));
    root.insert(QStringLiteral("shortcuts"), arr);

    QFile f(QDir(dir).filePath(QStringLiteral("install.json")));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("写入 install.json 失败：%1").arg(f.errorString());
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    f.close();
    return true;
}

} // namespace

// =============================================================================
//  安装
// =============================================================================
int InstallTask::plannedSteps(const Options& options)
{
    Q_UNUSED(options);
    // 解包条目数 + 3（清单 / 快捷方式 / 卸载登记），由 run() 里按实际情况收敛
    return 4;
}

InstallTask::Result InstallTask::run(const Options& o,
                                     const ProgressFn& progress,
                                     const std::atomic_bool* cancel)
{
    Result r;

    auto report = [&progress](int done, int total, const QString& detail) {
        if (progress)
            progress(done, total, detail);
    };
    auto cancelled = [cancel]() { return cancel && cancel->load(); };
    auto abort = [&r](const QString& text) {
        r.ok = false;
        r.error = text;
        return r;
    };

    // ---------------- 1. 打开安装包 ----------------
    if (o.targetDir.trimmed().isEmpty())
        return abort(QStringLiteral("安装目录不能为空。"));

    const QString targetDir = QDir::cleanPath(QDir::fromNativeSeparators(o.targetDir));

    SxPackage pkg;
    QString pkgError;
    if (!pkg.open(o.packagePath, &pkgError))
        return abort(pkgError);

    if (!SxSys::pathWritable(targetDir)) {
        return abort(QStringLiteral(
            "没有写入权限：%1\n\n"
            "· 若安装到 C:\\Program Files，请点「以管理员身份安装」后重试；\n"
            "· 或改选当前用户目录（默认已给出）。")
                         .arg(QDir::toNativeSeparators(targetDir)));
    }

    // 磁盘空间：留 15% 余量，避免"装到一半盘满"
    const quint64 need = pkg.totalRawBytes();
    const qint64  free = SxSys::freeBytes(targetDir);
    if (free >= 0 && static_cast<quint64>(free) < need + need / 6) {
        return abort(QStringLiteral("目标磁盘可用空间不足：需要约 %1 MB，当前 %2 MB。")
                         .arg(need / (1024 * 1024))
                         .arg(static_cast<quint64>(free) / (1024 * 1024)));
    }

    // ---------------- 2. 解包 ----------------
    const int total = pkg.fileCount() + 3;
    int       done  = 0;

    for (const SxEntry& e : pkg.entries()) {
        if (cancelled())
            return abort(QStringLiteral("已取消。"));

        QString err;
        if (!pkg.extract(e, targetDir, &err))
            return abort(err);

        ++done;
        r.files++;
        r.bytes += static_cast<qint64>(e.raw);
        report(done, total, QStringLiteral("释放 %1").arg(e.path));
    }

    if (cancelled())
        return abort(QStringLiteral("已取消。"));

    // ---------------- 3. 快捷方式 ----------------
    report(++done, total, QStringLiteral("创建快捷方式"));

    const QString exe = appExePath(targetDir);
    if (o.desktopShortcut) {
        QString err;
        const QString lnk = desktopLnk(targetDir);
        if (SxSys::createShortcut(lnk, exe, QString(), targetDir,
                                  QStringLiteral("SlexionTools - Windows 10/11 调优工具"),
                                  exe, &err)) {
            r.shortcuts << lnk;
        } else {
            // 快捷方式是"锦上添花"：失败不让整个安装失败，但必须如实告知，
            // 否则用户会以为装完了、却在桌面上找不到图标。
            r.warnings << QStringLiteral("桌面快捷方式创建失败：%1").arg(err);
        }
    }
    if (o.startMenuShortcut) {
        QString err;
        const QString lnk = startMenuLnk(targetDir);
        if (SxSys::createShortcut(lnk, exe, QString(), targetDir,
                                  QStringLiteral("SlexionTools"), exe, &err)) {
            r.shortcuts << lnk;
        } else {
            r.warnings << QStringLiteral("开始菜单快捷方式创建失败：%1").arg(err);
        }
    }

    // ---------------- 4. 安装清单 ----------------
    report(++done, total, QStringLiteral("写入安装清单"));
    QString manifestError;
    if (!writeInstallManifest(targetDir, o, r.shortcuts, &manifestError))
        return abort(manifestError);

    // ---------------- 5. 卸载登记 ----------------
    report(++done, total, QStringLiteral("登记卸载信息"));
    if (o.writeRegistry) {
        SxSys::UninstallInfo info;
        info.allUsers       = o.allUsers;
        info.displayName    = QStringLiteral("SlexionTools");
        info.version        = QString::fromLatin1(kAppVersion);
        info.publisher      = QString::fromLatin1(kPublisher);
        info.installDir     = QDir::toNativeSeparators(targetDir);
        info.uninstaller    = QDir(targetDir).filePath(o.uninstallerName);
        info.displayIcon    = exe;
        info.estimatedBytes = static_cast<quint64>(r.bytes);

        QString err;
        if (!SxSys::writeUninstallEntry(info, &err))
            return abort(err);
    }

    // ---------------- 6. 启动 ----------------
    if (o.launchAfterFinish && QFileInfo::exists(exe)) {
        QProcess::startDetached(exe, QStringList(), targetDir);
        r.launched = true;
    }

    report(total, total, QStringLiteral("完成"));
    r.ok = true;
    return r;
}

// =============================================================================
//  卸载
// =============================================================================
UninstallTask::Result UninstallTask::run(const Options& o,
                                         const ProgressFn& progress,
                                         const std::atomic_bool* cancel)
{
    Result r;
    auto report = [&progress](int done, int total, const QString& detail) {
        if (progress)
            progress(done, total, detail);
    };
    auto cancelled = [cancel]() { return cancel && cancel->load(); };

    const QString dir = QDir::cleanPath(QDir::fromNativeSeparators(o.installDir));
    if (dir.isEmpty() || !QDir(dir).exists()) {
        r.ok = true;   // 已经不在了，视为卸载完成
        report(1, 1, QStringLiteral("目录不存在，无需清理"));
        return r;
    }

    const int total = 5;
    int       done  = 0;

    // 1) 快捷方式
    report(++done, total, QStringLiteral("删除快捷方式"));
    for (const QString& lnk : { desktopLnk(dir), startMenuLnk(dir) }) {
        if (QFileInfo::exists(lnk))
            QFile::remove(lnk);
    }

    // 2) 卸载登记（两个作用域都清，避免"用户装过又全用户装过"的残留）
    report(++done, total, QStringLiteral("清理注册表"));
    SxSys::removeUninstallEntry(true);
    SxSys::removeUninstallEntry(false);

    // 3) 用户设置
    if (o.removeUserSettings) {
        report(++done, total, QStringLiteral("删除用户设置"));
        const std::wstring sub = L"Software\\Slexion";
        ::RegDeleteTreeW(HKEY_CURRENT_USER, sub.c_str());
    } else {
        ++done;
    }

    if (cancelled())
        return r;

    // 4) 文件（跳过正在运行的自己）
    report(++done, total, QStringLiteral("删除文件"));
    const QString self = QDir::toNativeSeparators(SxSys::exePath());
    QStringList failed;

    // 有些文件会在极短窗口内仍被别的进程映射/打开（典型：刚被本程序拉起、
    // 还没退干净的前一个卸载器实例）。一次删除失败不代表删不掉，
    // 退让一小会儿再试几次，比直接报"需要重启"要好得多。
    auto removeWithRetry = [](const QString& file) {
        for (int i = 0; i < 6; ++i) {
            if (QFile::remove(file))
                return true;
            QThread::msleep(150);
        }
        return false;
    };

    QDirIterator it(dir, QDir::Files | QDir::NoSymLinks | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        if (QDir::toNativeSeparators(file).compare(self, Qt::CaseInsensitive) == 0)
            continue;                       // 自己正被占用，留到最后
        if (removeWithRetry(file))
            ++r.files;
        else
            failed.append(file);
    }

    // 5) 目录 + 自删除
    report(++done, total, QStringLiteral("清理目录"));
    QStringList dirFailures;
    SxSys::removeDirRecursive(dir, &dirFailures);

    r.leftovers = failed.size() + dirFailures.size();
    if (r.leftovers > 0) {
        // 剩下的多半是"正在运行的程序文件"，重启后再删
        const QString exe = QDir(dir).filePath(QStringLiteral("SlexionTools.exe"));
        if (QFileInfo::exists(exe))
            SxSys::scheduleSelfDelete(exe);
        SxSys::scheduleSelfDelete(QDir(dir).filePath(QStringLiteral("SlexionUninstall.exe")));
    }

    // 若卸载程序自己在安装目录里，安排重启后删除
    if (QDir(dir).exists() && self.startsWith(QDir::toNativeSeparators(dir),
                                              Qt::CaseInsensitive)) {
        SxSys::scheduleSelfDelete(self);
    }

    r.ok = true;
    report(total, total, QStringLiteral("完成"));
    return r;
}
