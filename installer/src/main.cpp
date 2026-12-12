// =============================================================================
//  SlexionSetup - 入口
//  ----------------------------------------------------------------------------
//  同一个二进制承担两种角色：
//    · 安装：SlexionToolsSetup.exe（**带**附加数据，由 tools/make_installer_package.py 追加）
//    · 卸载：SlexionUninstall.exe（同一份 exe 的副本，**不带**附加数据）
//  角色由「程序文件名里含 uninstall」或 `--uninstall` 决定。
//
//  命令行（自动化测试与静默部署都用得上，和界面走同一段安装逻辑）：
//    --dir <路径>      指定安装/卸载目录
//    --all-users       安装范围 = 所有用户（需管理员）
//    --no-desktop      不建桌面快捷方式
//    --no-startmenu    不建开始菜单快捷方式
//    --uninstall       进入卸载流程
//    --silent          无界面执行，进度打到 stderr，退出码 0/1
//    --shot <png>      渲染窗口后截图并退出（给文档 / 回归比对用）
// =============================================================================
#include "installerwindow.h"
#include "installtask.h"
#include "sysutil.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QProcess>
#include <QTextStream>
#include <QTimer>

#include <cstdio>

namespace {

// 卸载器"已经搬到临时目录"的标记，防止无限自我复制
const char* kFromTempFlag = "--from-temp";

QTextStream& err()
{
    static QTextStream s(stderr);
    return s;
}

void applyTheme(QApplication& app)
{
    QFile f(QStringLiteral(":/qss/setup.qss"));
    if (f.open(QIODevice::ReadOnly))
        app.setStyleSheet(QString::fromUtf8(f.readAll()));
    else
        err() << "[SlexionSetup] 样式表加载失败：:/qss/setup.qss\n";

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(13);
    app.setFont(font);
}

int runSilentInstall(const QString& dir, bool allUsers, bool desktop, bool startMenu,
                     bool writeRegistry)
{
    InstallTask::Options o;
    o.packagePath       = SxSys::exePath();
    o.targetDir         = dir;
    o.allUsers          = allUsers;
    o.desktopShortcut   = desktop;
    o.startMenuShortcut = startMenu;
    o.writeRegistry     = writeRegistry;
    o.launchAfterFinish = false;

    const InstallTask::Result r = InstallTask::run(
        o, [](int done, int total, const QString& detail) {
            err() << QStringLiteral("[%1/%2] %3\n").arg(done).arg(total).arg(detail);
            err().flush();
        });

    if (r.ok) {
        err() << QStringLiteral("OK files=%1 bytes=%2\n").arg(r.files).arg(r.bytes);
        for (const QString& w : r.warnings)
            err() << QStringLiteral("WARN %1\n").arg(w);
        return 0;
    }
    err() << QStringLiteral("FAIL %1\n").arg(r.error);
    return 1;
}

int runSilentUninstall(const QString& dir)
{
    UninstallTask::Options o;
    o.installDir         = dir;
    o.removeUserSettings = true;

    const UninstallTask::Result r = UninstallTask::run(
        o, [](int done, int total, const QString& detail) {
            err() << QStringLiteral("[%1/%2] %3\n").arg(done).arg(total).arg(detail);
            err().flush();
        });

    if (r.ok) {
        err() << QStringLiteral("OK removed=%1 leftovers=%2\n").arg(r.files).arg(r.leftovers);
        return 0;
    }
    err() << QStringLiteral("FAIL\n");
    return 1;
}

// 路径 p 是否等于 base 或位于 base 之下（大小写不敏感，用 / 比较）
bool isInsideDir(const QString& p, const QString& base)
{
    if (base.isEmpty())
        return false;
    const QString a = QDir::cleanPath(QDir::fromNativeSeparators(p));
    const QString b = QDir::cleanPath(QDir::fromNativeSeparators(base));
    return a.compare(b, Qt::CaseInsensitive) == 0
           || a.startsWith(b + QLatin1Char('/'), Qt::CaseInsensitive);
}

// 把自己（连同自己需要的 Qt 运行时）搬到 %TEMP% 再启动，然后由调用方退出。
// ---------------------------------------------------------------------------
// 【为什么必须这么做】
//   卸载程序默认就装在安装目录里，和 Qt6Core/Gui/Widgets.dll、platforms/qwindows.dll
//   放在一起。它一启动，这些 DLL 就被**映射进这个进程**，而 Windows 不允许删除已映射
//   的文件 —— 于是卸载永远删不掉自己的运行时，留下一堆 dll 只能等重启。
//   这不是权限问题，也不是"文件被占用"能靠重试解决的，只能让进程从安装目录之外运行。
// 【为什么连 DLL 一起搬，而不是把安装目录塞进 PATH】
//   PATH 那种做法试过了：副本确实能跑起来，但它**又从安装目录加载了一遍 DLL**，
//   等于换个进程继续锁着同一批文件，卸载残留一个没少。
//   所以副本必须是一份自包含的小副本：顶层 *.dll + platforms/ + styles/ + 自己。
bool relocateToTempAndRun(const QString& installDir, const QStringList& argv)
{
    const QString base = QDir(QDir::tempPath())
                             .filePath(QStringLiteral("SlexionUninst-%1")
                                           .arg(QCoreApplication::applicationPid()));
    QDir().mkpath(base);

    // 顺手清掉历史遗留的临时副本（别的 PID 留下的，多半是没重启的机器攒下来的）
    const QFileInfoList stale = QDir(QDir::tempPath())
                                    .entryInfoList({ QStringLiteral("SlexionUninst-*") },
                                                   QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : stale) {
        if (QDir::cleanPath(fi.absoluteFilePath()) != QDir::cleanPath(base))
            QDir(fi.absoluteFilePath()).removeRecursively();   // 尽力而为，失败不管
    }

    const QDir src(installDir);
    const QDir dst(base);

    int copied = 0;
    auto copyGroup = [&](const QString& sub) {
        const QDir from(sub.isEmpty() ? installDir : src.filePath(sub));
        if (!from.exists())
            return;
        const QDir to(sub.isEmpty() ? base : dst.filePath(sub));
        if (!sub.isEmpty() && !QDir().mkpath(to.absolutePath()))
            return;
        const QFileInfoList dlls =
            from.entryInfoList({ QStringLiteral("*.dll") }, QDir::Files);
        for (const QFileInfo& fi : dlls) {
            if (QFile::copy(fi.absoluteFilePath(), to.filePath(fi.fileName())))
                ++copied;
        }
    };
    copyGroup(QString());
    copyGroup(QStringLiteral("platforms"));
    copyGroup(QStringLiteral("styles"));

    const QString tempExe = dst.filePath(QStringLiteral("SlexionUninstall.exe"));
    QFile::remove(tempExe);
    if (!QFile::copy(SxSys::exePath(), tempExe)) {
        err() << "[SlexionSetup] 无法把卸载程序复制到临时目录，将就地执行"
                 "（部分 DLL 会留到重启后）\n";
        QDir(base).removeRecursively();
        return false;
    }
    if (copied == 0) {
        // 一个 DLL 都没搬到 → 副本起来也是缺 Qt，不如老实就地卸载
        err() << "[SlexionSetup] 安装目录里没有可用的 Qt 运行时，将就地执行\n";
        QDir(base).removeRecursively();
        return false;
    }

    QStringList args = argv.mid(1);          // 去掉 argv[0]
    args << QString::fromLatin1(kFromTempFlag);

    if (!QProcess::startDetached(tempExe, args)) {
        err() << "[SlexionSetup] 启动临时卸载程序失败，将就地执行\n";
        QDir(base).removeRecursively();
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);

    QCoreApplication::setOrganizationName(QStringLiteral("Slexion"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("slexion.local"));
    QCoreApplication::setApplicationName(QStringLiteral("SlexionSetup"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.3.0"));
    app.setWindowIcon(QIcon(QStringLiteral(":/img/logo_256.png")));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("SlexionTools 安装 / 卸载程序"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption optDir(QStringList{ QStringLiteral("d"), QStringLiteral("dir") },
                                    QStringLiteral("安装或卸载目录"), QStringLiteral("path"));
    const QCommandLineOption optAllUsers(QStringLiteral("all-users"),
                                         QStringLiteral("安装给所有用户（需要管理员）"));
    const QCommandLineOption optNoDesktop(QStringLiteral("no-desktop"),
                                          QStringLiteral("不创建桌面快捷方式"));
    const QCommandLineOption optNoStartMenu(QStringLiteral("no-startmenu"),
                                            QStringLiteral("不创建开始菜单快捷方式"));
    const QCommandLineOption optUninstall(QStringLiteral("uninstall"),
                                          QStringLiteral("卸载模式"));
    const QCommandLineOption optSilent(QStringLiteral("silent"),
                                       QStringLiteral("无界面执行"));
    const QCommandLineOption optNoRegistry(QStringLiteral("no-registry"),
                                           QStringLiteral("不写卸载登记（自检 / 绿色安装用）"));
    const QCommandLineOption optShot(QStringLiteral("shot"),
                                     QStringLiteral("渲染窗口并截图到指定文件"),
                                     QStringLiteral("png"));
    // 内部用：标记"当前进程是从 %TEMP% 里的副本启动的"，不对外宣传
    const QCommandLineOption optFromTemp(QStringLiteral("from-temp"));
    parser.addOption(optDir);
    parser.addOption(optAllUsers);
    parser.addOption(optNoDesktop);
    parser.addOption(optNoStartMenu);
    parser.addOption(optUninstall);
    parser.addOption(optSilent);
    parser.addOption(optNoRegistry);
    parser.addOption(optShot);
    parser.addOption(optFromTemp);
    parser.process(app);

    // 角色判定：文件名含 uninstall 即视为卸载程序（安装时会被复制成这个名字）
    const QString baseName = QFileInfo(app.applicationFilePath()).completeBaseName().toLower();
    const bool uninstallMode = parser.isSet(optUninstall)
                               || baseName.contains(QStringLiteral("uninstall"));

    QString dir = parser.value(optDir);
    if (dir.isEmpty()) {
        bool allUsers = false;
        const QString installed = SxSys::installedDir(allUsers ? &allUsers : nullptr);
        if (!installed.isEmpty())
            dir = installed;
    }

    // 卸载器通常就装在目标目录里：先把自己搬到 %TEMP% 再执行，否则它自己映射的
    // Qt DLL 永远删不掉（详见 relocateToTempAndRun 的注释）。
    const bool fromTemp = parser.isSet(optFromTemp);
    if (uninstallMode && !fromTemp && !dir.isEmpty()
        && isInsideDir(QFileInfo(app.applicationFilePath()).absolutePath(), dir)) {
        if (relocateToTempAndRun(dir, QCoreApplication::arguments()))
            return 0;
    }

    // 临时副本跑完后自己没法删自己（执行中的映像），只能登记重启后删除；
    // 非管理员时这条注册表写入会失败，那时它就留在 %TEMP% 里 —— 由系统清理负责。
    if (fromTemp) {
        QObject::connect(&app, &QCoreApplication::aboutToQuit, []() {
            SxSys::scheduleSelfDelete(SxSys::exePath());
        });
    }

    // ---------------- 静默模式 ----------------
    if (parser.isSet(optSilent)) {
        if (dir.isEmpty()) {
            err() << "FAIL 缺少 --dir\n";
            return 2;
        }
        const int rc = uninstallMode
                           ? runSilentUninstall(dir)
                           : runSilentInstall(dir,
                                              parser.isSet(optAllUsers),
                                              !parser.isSet(optNoDesktop),
                                              !parser.isSet(optNoStartMenu),
                                              !parser.isSet(optNoRegistry));
        // 静默模式不进事件循环，aboutToQuit 不会触发，这里得自己收尾
        if (fromTemp)
            SxSys::scheduleSelfDelete(SxSys::exePath());
        return rc;
    }

    // ---------------- 图形界面 ----------------
    applyTheme(app);

    InstallerWindow window(uninstallMode ? InstallerWindow::UninstallMode
                                         : InstallerWindow::InstallMode,
                           dir,
                           parser.isSet(optAllUsers));
    window.show();

    // 截图模式：等一帧布局稳定后再抓，否则拿到的是未完成布局的画面
    if (parser.isSet(optShot)) {
        const QString target = parser.value(optShot);
        QTimer::singleShot(700, &window, [&window, target]() {
            const QPixmap shot = window.grab();
            const bool ok = shot.save(target);
            err() << (ok ? "SHOT OK " : "SHOT FAIL ") << target << "\n";
            err().flush();
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
