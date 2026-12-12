// =============================================================================
//  SlexionTools - 磁盘清理引擎实现 (diskcleanup.cpp)
// -----------------------------------------------------------------------------
//  【这里的每个路径都必须能解释「为什么可删」】
//    · 缓存 / 临时 / 日志 → 删了系统会自己重建
//    · 用户文件、已安装程序、MSI 缓存、WinSxS 目录本身 → 一律不碰
//
//  【两个必须走命令而不能删目录的地方】
//    · WinSxS：全是硬链接，按目录遍历删除会直接损坏系统，只能 DISM
//    · NuGet：官方清理入口是 dotnet nuget locals，直接删目录会留下索引不一致
// =============================================================================

#include "diskcleanup.h"

#include "regutil.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

#ifdef Q_OS_WIN
// 回收站必须走 Shell API（SHEmptyRecycleBin / SHQueryRecycleBin），
// 不能按目录删 $Recycle.Bin —— 多用户 SID 子目录与元数据文件会被破坏。
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <shellapi.h>
#endif

namespace DiskCleanup {

// =============================================================================
//  小工具
// =============================================================================

QString formatBytes(quint64 bytes)
{
    if (bytes == 0)
        return QStringLiteral("0 B");

    static const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0)
        return QStringLiteral("%1 B").arg(bytes);
    return QStringLiteral("%1 %2").arg(QString::number(value, 'f', value < 10.0 ? 2 : 1), units[unit]);
}

bool isRunningAsAdmin()
{
    return RegUtil::isRunningAsAdmin();
}

bool dismAvailable()
{
    return QFileInfo::exists(QStringLiteral("C:\\Windows\\System32\\Dism.exe"));
}

// 展开 %LOCALAPPDATA% 这类环境变量并统一为本地分隔符
static QString expand(const QString& path)
{
    QString s = path;
    static const QRegularExpression re(QStringLiteral("%([A-Za-z0-9_]+)%"));
    QRegularExpressionMatch match;
    int offset = 0;
    while ((match = re.match(s, offset)).hasMatch()) {
        const QString value = qEnvironmentVariable(match.captured(1).toUtf8().constData());
        if (!value.isEmpty()) {
            s.replace(match.capturedStart(), match.capturedLength(), value);
            offset = match.capturedStart() + value.length();
        } else {
            offset = match.capturedEnd();
        }
    }
    return QDir::toNativeSeparators(QDir::cleanPath(s));
}

// -----------------------------------------------------------------------------
// PowerShell：还原点 / Appx 残留这类只能通过系统接口处理，删目录做不到
// -----------------------------------------------------------------------------
static QString powerShellExe()
{
    const QString sysRoot = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"));
    const QString p =
        sysRoot + QStringLiteral("\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");
    if (QFileInfo::exists(p))
        return p;
    return QStandardPaths::findExecutable(QStringLiteral("powershell"));
}

// 返回是否执行成功；out 收集合并后的输出。
// 统一把 Console.OutputEncoding 设为 UTF-8，否则中文系统下输出是 936 代码页。
static bool runPowerShell(const QString& script, QString* out, QProcess* proc,
                          int timeoutMs = 45000)
{
    if (!proc || script.isEmpty())
        return false;

    const QString exe = powerShellExe();
    if (exe.isEmpty())
        return false;

    const QString full = QStringLiteral("[Console]::OutputEncoding=[Text.Encoding]::UTF8;")
                         + script;

    proc->setProcessChannelMode(QProcess::MergedChannels);
    proc->start(exe, {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                      QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                      QStringLiteral("-Command"), full});
    if (!proc->waitForStarted(10000))
        return false;

    // cancel() 会直接 kill，waitForFinished 随即返回 false
    if (!proc->waitForFinished(timeoutMs)) {
        proc->kill();
        proc->waitForFinished(2000);
        return false;
    }

    if (out)
        *out = QString::fromUtf8(proc->readAll());
    return proc->exitCode() == 0;
}

// -----------------------------------------------------------------------------
// 统计目录占用（递归，跳过符号链接/junction，避免重复计数与死循环）
// -----------------------------------------------------------------------------
static void measureDirectory(const QString& root, quint64* bytes, int* files,
                            QAtomicInt* cancel)
{
    if (!bytes || !files)
        return;

    QDirIterator it(root,
                    QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        if (cancel && cancel->loadRelaxed())
            return;
        it.next();
        *bytes += static_cast<quint64>(it.fileInfo().size());
        ++(*files);
    }
}

// -----------------------------------------------------------------------------
// 清空目录内容（保留目录本身）；返回释放字节数与跳过数
// -----------------------------------------------------------------------------
static void clearDirectoryContents(const QString& root, quint64* freed, int* skipped,
                                   QAtomicInt* cancel)
{
    if (!freed || !skipped)
        return;

    QDir dir(root);
    if (!dir.exists())
        return;

    // 先收集再删除：边遍历边删会让迭代器失效、漏删大量文件
    QStringList files;
    QStringList directories;
    QDirIterator it(root,
                    QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        if (cancel && cancel->loadRelaxed())
            return;
        it.next();
        const QFileInfo fi = it.fileInfo();
        files << fi.absoluteFilePath();
        if (const QString p = fi.absolutePath(); p.compare(root, Qt::CaseInsensitive) != 0)
            directories << p;
    }

    for (const QString& f : files) {
        if (cancel && cancel->loadRelaxed())
            return;
        const qint64 size = QFileInfo(f).size();
        if (QFile::remove(f))
            *freed += static_cast<quint64>(size < 0 ? 0 : size);
        else
            ++(*skipped);
    }

    // 目录去重后按路径长度倒序删（深的先删）
    directories.removeDuplicates();
    std::sort(directories.begin(), directories.end(),
              [](const QString& a, const QString& b) { return a.length() > b.length(); });
    for (const QString& d : directories)
        QDir().rmdir(d);   // 空目录才删得掉，被占用就留着
}

// -----------------------------------------------------------------------------
// 按通配符删除文件（缩略图 / 图标缓存）
// -----------------------------------------------------------------------------
static void clearByPattern(const QString& root, const QStringList& patterns,
                           quint64* freed, int* skipped, QAtomicInt* cancel)
{
    QDir dir(root);
    if (!dir.exists())
        return;

    const QStringList entries = dir.entryList(patterns, QDir::Files | QDir::Hidden | QDir::System);
    for (const QString& name : entries) {
        if (cancel && cancel->loadRelaxed())
            return;
        const QString path = dir.absoluteFilePath(name);
        const qint64 size = QFileInfo(path).size();
        if (QFile::remove(path))
            *freed += static_cast<quint64>(size < 0 ? 0 : size);
        else
            ++(*skipped);
    }
}

// =============================================================================
//  目标清单
// =============================================================================

QList<Target> targetTemplates()
{
    QList<Target> list;

    // 统一构造：默认勾选规则只有一条 —— 只有 Safe 档才默认勾。
    // 每一项都必须能报出真实路径与真实大小；路径不存在就标「不适用」，
    // 不为了凑数把无关目录塞进来。
    auto addDir = [&list](const QString& id, Group group, Tier tier, const QString& name,
                          const QString& detail, const QString& path,
                          bool admin = false, const QStringList& extra = QStringList(),
                          const QString& warn = QString(), bool destructive = false) {
        Target t;
        t.id = id; t.group = group; t.tier = tier; t.kind = Kind::Directory;
        t.name = name; t.detail = detail; t.path = path; t.extraPaths = extra;
        t.needsAdmin = admin; t.warn = warn; t.destructive = destructive;
        t.selected = (tier == Tier::Safe);
        list << t;
    };

    auto addGlob = [&list](const QString& id, Group group, Tier tier, const QString& name,
                           const QString& detail, const QString& path,
                           const QStringList& patterns, bool admin = false,
                           const QStringList& extra = QStringList(),
                           const QString& warn = QString(), bool destructive = false) {
        Target t;
        t.id = id; t.group = group; t.tier = tier; t.kind = Kind::Glob;
        t.name = name; t.detail = detail; t.path = path; t.patterns = patterns;
        t.extraPaths = extra;
        t.needsAdmin = admin; t.warn = warn; t.destructive = destructive;
        t.selected = (tier == Tier::Safe);
        list << t;
    };

    auto addFile = [&list](const QString& id, Group group, Tier tier, const QString& name,
                           const QString& detail, const QStringList& files,
                           bool admin = false, const QString& warn = QString()) {
        Target t;
        t.id = id; t.group = group; t.tier = tier; t.kind = Kind::File;
        t.name = name; t.detail = detail; t.extraPaths = files;
        t.needsAdmin = admin; t.warn = warn;
        t.selected = (tier == Tier::Safe);
        list << t;
    };

    auto addPs = [&list](const QString& id, Group group, Tier tier, const QString& name,
                         const QString& detail, const QString& scanScript,
                         const QString& cleanScript, bool admin,
                         const QString& warn, bool destructive, bool countOnly) {
        Target t;
        t.id = id; t.group = group; t.tier = tier; t.kind = Kind::PowerShell;
        t.name = name; t.detail = detail;
        t.scanScript = scanScript; t.command = cleanScript;
        t.needsAdmin = admin; t.warn = warn; t.destructive = destructive;
        t.countOnly = countOnly;
        t.selected = (tier == Tier::Safe);
        list << t;
    };

    // =========================================================================
    //  1. 过期文件
    // =========================================================================

    {
        Target t;
        t.id = QStringLiteral("dism.superseded");
        t.group = Group::Expired;
        t.kind = Kind::Dism;
        t.tier = Tier::Advanced;
        t.name = QStringLiteral("被取代的 WinSxS 组件");
        t.detail = QStringLiteral(
            "通过 DISM 删除被新版本取代的旧组件。WinSxS 由硬链接组成，不能按目录删除，"
            "必须走 DISM。不勾选底部 /ResetBase 时，已安装的更新仍可卸载。");
        t.needsAdmin = true;
        t.selected = false;
        list << t;
    }

    addDir(QStringLiteral("dismpp.cache"), Group::Expired, Tier::Safe,
           QStringLiteral("以前的 Dism++ 组件缓存"),
           QStringLiteral("Dism++ 处理组件时留下的工作缓存。未安装 Dism++ 时显示「不适用」，不会凑数。"),
           QStringLiteral("C:\\Program Files\\Dism++\\Config"), false,
           {QStringLiteral("C:\\Program Files (x86)\\Dism++\\Config")});

    // =========================================================================
    //  2. 系统相关
    // =========================================================================

    addDir(QStringLiteral("wer.reports"), Group::System, Tier::Safe,
           QStringLiteral("Windows 报告"),
           QStringLiteral("错误报告队列与归档（系统级 + 当前用户）。删除后不影响系统稳定性，"
                          "只是丢失崩溃报告的原始文件。"),
           QStringLiteral("C:\\ProgramData\\Microsoft\\Windows\\WER"), true,
           {QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\WER")});

    addGlob(QStringLiteral("event.logs"), Group::System, Tier::Rebuild,
            QStringLiteral("Windows 事件日志"),
            QStringLiteral("事件查看器中的 .evtx 日志文件。正在写入的日志会被跳过；"
                           "清空后系统仍会继续记录新事件。"),
            QStringLiteral("C:\\Windows\\System32\\winevt\\Logs"),
            {QStringLiteral("*.evtx")}, true, {},
            QStringLiteral("清除后「事件查看器」中的历史记录全部消失，出问题将无法回溯取证。"),
            false);

    addDir(QStringLiteral("update.records"), Group::System, Tier::Safe,
           QStringLiteral("Windows 更新安装记录"),
           QStringLiteral("更新服务的安装历史与 CBS/DISM 日志，不影响已安装的更新本身。"),
           QStringLiteral("C:\\Windows\\SoftwareDistribution\\DataStore\\Logs"), true,
           {QStringLiteral("C:\\Windows\\Logs\\WindowsUpdate"),
            QStringLiteral("C:\\Windows\\Logs\\DISM")});

    addPs(QStringLiteral("appx.broken"), Group::System, Tier::Advanced,
          QStringLiteral("损坏的 Appx 应用包"),
          QStringLiteral("检测注册表里仍有登记、但安装目录已经不存在的 Store 应用残留，"
                         "只移除这些残留项，正常应用不受影响。"),
          QStringLiteral(
              "$p=@(Get-AppxPackage -AllUsers | Where-Object { $_.InstallLocation -and "
              "-not (Test-Path -LiteralPath $_.InstallLocation) });"
              "Write-Output ('COUNT=' + $p.Count)"),
          QStringLiteral(
              "Get-AppxPackage -AllUsers | Where-Object { $_.InstallLocation -and "
              "-not (Test-Path -LiteralPath $_.InstallLocation) } | "
              "ForEach-Object { Remove-AppxPackage -Package $_.PackageFullName -AllUsers "
              "-ErrorAction SilentlyContinue }; Write-Output 'DONE'"),
          true,
          QStringLiteral("只会移除安装目录已不存在的残留包；但 Appx 移除后需从商店重新安装才能恢复。"),
          false, true);

    addPs(QStringLiteral("restore.points"), Group::System, Tier::Advanced,
          QStringLiteral("系统还原点"),
          QStringLiteral("系统保护创建的还原点快照。删除后无法再用「系统还原」回滚驱动/更新造成的故障。"),
          QStringLiteral(
              "$s=@(Get-CimInstance -ClassName Win32_ShadowCopy -ErrorAction SilentlyContinue);"
              "Write-Output ('COUNT=' + $s.Count)"),
          QStringLiteral(
              "Get-CimInstance -ClassName Win32_ShadowCopy -ErrorAction SilentlyContinue | "
              "Remove-CimInstance -ErrorAction SilentlyContinue; Write-Output 'DONE'"),
          true,
          QStringLiteral("删除后所有还原点消失，系统出问题时无法回滚到之前的状态。此操作不可逆。"),
          true, true);

    // =========================================================================
    //  3. 缓存文件
    // =========================================================================

    addDir(QStringLiteral("nuget.cache"), Group::Cache, Tier::Rebuild,
           QStringLiteral("NuGet 包缓存"),
           QStringLiteral("通过 dotnet nuget locals all --clear 清理；命令不可用时回退为直接清目录。"
                          "下次 dotnet restore 需要重新下载依赖。"),
           QStringLiteral("%USERPROFILE%\\.nuget\\packages"), false, {},
           QString(), false);
    list.last().kind = Kind::Command;

    addDir(QStringLiteral("update.download"), Group::Cache, Tier::Safe,
           QStringLiteral("Windows 下载缓存"),
           QStringLiteral("已下载并安装完成的更新安装包。清理时会临时停止 Windows Update 服务。"),
           QStringLiteral("C:\\Windows\\SoftwareDistribution\\Download"), true);

    addDir(QStringLiteral("delivery.opt"), Group::Cache, Tier::Safe,
           QStringLiteral("传递优化缓存"),
           QStringLiteral("Windows 更新与商店的 P2P 分发缓存，不影响已安装内容。"),
           QStringLiteral("C:\\Windows\\SoftwareDistribution\\DeliveryOptimization"), true);

    addDir(QStringLiteral("tsclient.cache"), Group::Cache, Tier::Safe,
           QStringLiteral("Terminal Server Client 缓存"),
           QStringLiteral("远程桌面连接留下的位图与剪贴板缓存，重新连接时会自动重建。"),
           QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Terminal Server Client\\Cache"));

    addDir(QStringLiteral("pdb.cache"), Group::Cache, Tier::Rebuild,
           QStringLiteral("PDB 符号缓存"),
           QStringLiteral("调试器下载的符号文件缓存。删除后下次调试需要重新下载符号，耗时较长。"),
           QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Symbols"), false,
           {QStringLiteral("%LOCALAPPDATA%\\Temp\\SymbolCache")});

    addDir(QStringLiteral("net.nativeimages"), Group::Cache, Tier::Rebuild,
           QStringLiteral(".NET 程序集缓存（NGEN）"),
           QStringLiteral(".NET Framework 的原生预编译映像。删除后 .NET 程序首次启动会慢一些，"
                          "随后由运行时回退到即时编译并逐步重建。"),
           QStringLiteral("C:\\Windows\\assembly\\NativeImages_v4.0.30319_64"), true);

    addDir(QStringLiteral("net.aspnet"), Group::Cache, Tier::Rebuild,
           QStringLiteral("ASP.NET 临时编译"),
           QStringLiteral("IIS / ASP.NET 的临时编译产物，删除后首次请求会重新编译。"
                          "未安装 IIS 时该项不适用。"),
           QStringLiteral("C:\\Windows\\Microsoft.NET\\Framework64\\v4.0.30319\\Temporary ASP.NET Files"),
           true);

    addGlob(QStringLiteral("prefetch"), Group::Cache, Tier::Rebuild,
            QStringLiteral("Windows 预读文件"),
            QStringLiteral("系统为加速程序启动生成的 .pf 预读文件。删除后前几次启动会变慢，"
                           "系统会自动重建。"),
            QStringLiteral("C:\\Windows\\Prefetch"), {QStringLiteral("*.pf")}, true);

    addGlob(QStringLiteral("cache.thumb"), Group::Cache, Tier::Safe,
            QStringLiteral("缩略图缓存（需重启资源管理器）"),
            QStringLiteral("资源管理器为图片/视频生成的预览缓存，会自动重建；"
                           "被 explorer 占用的文件会跳过，需要完全清掉可先运行「重置图标缓存」。"),
            QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\Explorer"),
            {QStringLiteral("thumbcache_*.db"), QStringLiteral("iconcache_*.db")});

    addDir(QStringLiteral("wininet.cache"), Group::Cache, Tier::Safe,
           QStringLiteral("WinINet 网页缓存"),
           QStringLiteral("系统内嵌浏览器（IE 模式、商店、Office 帮助等）的网页缓存，"
                          "删除后这些页面首次加载稍慢。"),
           QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\INetCache"));

    addDir(QStringLiteral("wininet.cookies"), Group::Cache, Tier::Rebuild,
           QStringLiteral("WinINet Cookies"),
           QStringLiteral("系统内嵌浏览器的登录凭据。删除后相关站点需要重新登录。"),
           QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\INetCookies"), false, {},
           QStringLiteral("清除后所有依赖系统内嵌浏览器的登录状态失效（含商店、Office、部分桌面客户端），"
                          "需要逐个重新登录。默认不勾选。"),
           false);

    addDir(QStringLiteral("cache.browser"), Group::Cache, Tier::Safe,
           QStringLiteral("浏览器缓存（Edge / Chrome）"),
           QStringLiteral("Edge / Chrome 各 profile 的网页缓存与着色器缓存，删除后首次打开网页稍慢。"
                          "不影响书签、密码与登录状态。"),
           QString(), false);
    list.last().kind = Kind::BrowserCache;

    // =========================================================================
    //  4. 应用程序
    // =========================================================================

    addDir(QStringLiteral("pkgcache"), Group::Application, Tier::Advanced,
           QStringLiteral("Package Cache 目录"),
           QStringLiteral("Visual Studio / VC++ 运行库等安装程序的本地安装源缓存。"
                          "用于修复、修改、卸载时复用安装包。"),
           QStringLiteral("C:\\ProgramData\\Package Cache"), true, {},
           QStringLiteral("删除后 Visual Studio 与 VC++ 运行库将无法修复、修改或卸载（提示找不到安装源），"
                          "只能重新下载安装程序。默认不勾选。"),
           true);

    addDir(QStringLiteral("vs.packages"), Group::Application, Tier::Advanced,
           QStringLiteral("新版 Visual Studio 安装源缓存"),
           QStringLiteral("Visual Studio 2022 的安装源缓存（Packages 目录）。"),
           QStringLiteral("C:\\ProgramData\\Microsoft\\VisualStudio\\Packages"), true, {},
           QStringLiteral("删除后 Visual Studio 无法离线修复或修改安装，需要联网重新下载数 GB 内容。"
                          "默认不勾选。"),
           true);

    addDir(QStringLiteral("defender.history"), Group::Application, Tier::Rebuild,
           QStringLiteral("Windows Defender 保护历史记录"),
           QStringLiteral("安全中心的检测与处理历史缓存。不影响实时防护与病毒定义。"),
           QStringLiteral("C:\\ProgramData\\Microsoft\\Windows Defender\\Scans\\History\\Service"),
           true,
           {QStringLiteral("C:\\ProgramData\\Microsoft\\Windows Defender\\Scans\\History\\Results")},
           QStringLiteral("清除后「保护历史记录」页面变空，之前拦截过的威胁记录无法查看。"),
           false);

    addDir(QStringLiteral("defender.support"), Group::Application, Tier::Rebuild,
           QStringLiteral("Windows Defender 支持日志"),
           QStringLiteral("Defender 排障用的 ETL 日志与支持文件，不影响防护功能。"),
           QStringLiteral("C:\\ProgramData\\Microsoft\\Windows Defender\\Support"), true);

    // =========================================================================
    //  5. 临时文件
    // =========================================================================

    addDir(QStringLiteral("temp.user"), Group::Temp, Tier::Safe,
           QStringLiteral("临时文件（用户）"),
           QStringLiteral("程序运行时的临时文件，删除后由各方自行重建；被占用的会自动跳过。"),
           QStringLiteral("%LOCALAPPDATA%\\Temp"));

    addDir(QStringLiteral("temp.system"), Group::Temp, Tier::Safe,
           QStringLiteral("临时文件（系统）"),
           QStringLiteral("系统级临时目录，与用户临时目录互不重叠；被占用的会自动跳过。"),
           QStringLiteral("C:\\Windows\\Temp"), true);

    addDir(QStringLiteral("winsxs.temp"), Group::Temp, Tier::Rebuild,
           QStringLiteral("WinSxS 临时文件"),
           QStringLiteral("组件存储操作过程中的中间文件，正常情况下会自行清理，"
                          "异常中断后会残留。"),
           QStringLiteral("C:\\Windows\\WinSxS\\Temp"), true);

    addDir(QStringLiteral("windows.logs"), Group::Temp, Tier::Safe,
           QStringLiteral("Windows 日志"),
           QStringLiteral("CBS、DISM、WMI 等系统组件的文本日志，删除后系统会继续写新日志。"),
           QStringLiteral("C:\\Windows\\Logs"), true);

    addDir(QStringLiteral("dump.crash"), Group::Temp, Tier::Safe,
           QStringLiteral("程序崩溃 dmp 文件"),
           QStringLiteral("应用程序崩溃时留下的内存转储（用户级），仅用于事后分析。"),
           QStringLiteral("%LOCALAPPDATA%\\CrashDumps"));

    addDir(QStringLiteral("dump.minidump"), Group::Temp, Tier::Safe,
           QStringLiteral("系统蓝屏 dmp 文件"),
           QStringLiteral("蓝屏时写入的小型转储与完整内存转储。删除后无法再分析上次蓝屏原因。"),
           QStringLiteral("C:\\Windows\\Minidump"), true);

    addFile(QStringLiteral("dump.memory"), Group::Temp, Tier::Safe,
            QStringLiteral("完整内存转储（MEMORY.DMP）"),
            QStringLiteral("蓝屏时写入的完整物理内存镜像，通常数百 MB 到数 GB。"),
            {QStringLiteral("C:\\Windows\\MEMORY.DMP")}, true);

    addDir(QStringLiteral("recycle.bin"), Group::Temp, Tier::Rebuild,
           QStringLiteral("回收站"),
           QStringLiteral("所有驱动器的回收站内容。清空后无法通过「还原」找回文件。"),
           QString(), false, {}, QString(), false);
    list.last().kind = Kind::RecycleBin;

    addGlob(QStringLiteral("vs.logs"), Group::Temp, Tier::Safe,
            QStringLiteral("Visual Studio 日志"),
            QStringLiteral("VS 安装程序与 IDE 留下的临时日志（dd_*.log / devenv*.log 等）。"),
            QStringLiteral("%TEMP%"),
            {QStringLiteral("dd_*.log"), QStringLiteral("dd_*.txt"),
             QStringLiteral("devenv*.log"), QStringLiteral("VSFeedbackVSRTCLogs*")});

    addDir(QStringLiteral("baidupan.log"), Group::Temp, Tier::Safe,
           QStringLiteral("百度网盘日志"),
           QStringLiteral("百度网盘的运行日志。未安装时显示「不适用」。"),
           QStringLiteral("%APPDATA%\\baidu\\BaiduNetdisk\\Log"), false,
           {QStringLiteral("%LOCALAPPDATA%\\baidu\\BaiduNetdisk\\Log")});

    return list;
}


// =============================================================================
//  浏览器缓存目录发现
// =============================================================================
static QStringList browserCacheRoots()
{
    QStringList result;
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    if (local.isEmpty())
        return result;

    const QStringList userDataDirs = {
        local + QStringLiteral("/Microsoft/Edge/User Data"),
        local + QStringLiteral("/Microsoft/Edge Beta/User Data"),
        local + QStringLiteral("/Microsoft/Edge Dev/User Data"),
        local + QStringLiteral("/Google/Chrome/User Data"),
        local + QStringLiteral("/Google/Chrome Beta/User Data"),
        local + QStringLiteral("/BraveSoftware/Brave-Browser/User Data"),
    };
    const QStringList cacheNames = {
        QStringLiteral("Cache"), QStringLiteral("Code Cache"),
        QStringLiteral("GPUCache"), QStringLiteral("ShaderCache"),
        QStringLiteral("GrShaderCache"),
    };

    for (const QString& root : userDataDirs) {
        QDir rootDir(root);
        if (!rootDir.exists())
            continue;
        const QStringList profiles =
            rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString& profile : profiles) {
            for (const QString& cacheName : cacheNames) {
                const QString dir = root + QLatin1Char('/') + profile + QLatin1Char('/') + cacheName;
                if (QDir(dir).exists())
                    result << QDir::toNativeSeparators(dir);
            }
        }
    }
    return result;
}

// =============================================================================
//  DISM
// =============================================================================

// 从一行里取出「6.32 GB」这样的容量，返回字节；解析不出返回 0
static quint64 parseSizeToken(const QString& line)
{
    static const QRegularExpression re(
        QStringLiteral("([0-9]+(?:[.,][0-9]+)?)\\s*(GB|MB|KB|TB|G|M|K)"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(line);
    if (!m.hasMatch())
        return 0;

    QString number = m.captured(1);
    number.replace(QLatin1Char(','), QLatin1Char('.'));
    double value = number.toDouble();
    const QString unit = m.captured(2).toUpper();

    if (unit.startsWith(QLatin1Char('T')))
        value *= 1024.0 * 1024.0 * 1024.0 * 1024.0;
    else if (unit.startsWith(QLatin1Char('G')))
        value *= 1024.0 * 1024.0 * 1024.0;
    else if (unit.startsWith(QLatin1Char('M')))
        value *= 1024.0 * 1024.0;
    else if (unit.startsWith(QLatin1Char('K')))
        value *= 1024.0;

    return static_cast<quint64>(value);
}

static DismInfo analyzeComponentStore(QProcess& p)
{
    DismInfo info;

    p.setProcessChannelMode(QProcess::SeparateChannels);
    p.start(QStringLiteral("C:\\Windows\\System32\\Dism.exe"),
            {QStringLiteral("/Online"), QStringLiteral("/Cleanup-Image"),
             QStringLiteral("/AnalyzeComponentStore")});

    if (!p.waitForStarted(10000)) {
        info.error = QStringLiteral("无法启动 Dism.exe");
        return info;
    }
    if (!p.waitForFinished(300000)) {
        p.kill();
        p.waitForFinished(2000);
        info.error = QStringLiteral("DISM 分析超时（超过 5 分钟）");
        return info;
    }

    const QString out = QString::fromLocal8Bit(p.readAllStandardOutput())
                        + QString::fromLocal8Bit(p.readAllStandardError());

    if (p.exitCode() != 0) {
        info.error = QStringLiteral("DISM 返回码 %1：权限不足或组件存储被占用")
                         .arg(p.exitCode());
    }

    const QStringList lines = out.split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;

        const bool isActual = line.contains(QLatin1String("Actual Size"))
                              || line.contains(QStringLiteral("组件存储的实际大小"));
        const bool isCache = line.contains(QLatin1String("Cache and Temporary Data"))
                             || line.contains(QStringLiteral("缓存和临时数据"));
        const bool isPackages = line.contains(QLatin1String("Reclaimable Packages"))
                                || line.contains(QStringLiteral("可回收的程序包"));
        const bool isRecommended = line.contains(QLatin1String("Cleanup Recommended"))
                                   || line.contains(QStringLiteral("推荐使用组件存储清理"))
                                   || line.contains(QStringLiteral("建议进行组件存储清理"));

        if (isActual && info.actualSize == 0) {
            info.actualSize = parseSizeToken(line);
        } else if (isCache && info.reclaimableCached == 0) {
            info.reclaimableCached = parseSizeToken(line);
        } else if (isPackages) {
            static const QRegularExpression numRe(QStringLiteral("(\\d+)"));
            const auto m = numRe.match(line);
            if (m.hasMatch())
                info.reclaimablePackages = m.captured(1).toInt();
        } else if (isRecommended) {
            info.cleanupRecommended = line.contains(QStringLiteral("是"))
                                      || line.contains(QLatin1String("Yes"), Qt::CaseInsensitive);
        }
    }

    info.analyzed = (info.actualSize > 0) && info.error.isEmpty();
    if (!info.analyzed && info.error.isEmpty())
        info.error = QStringLiteral("无法从 DISM 输出中解析出组件存储大小");
    return info;
}

static bool runDismCleanup(QProcess& p, bool resetBase, QString* note)
{
    QStringList args = {QStringLiteral("/Online"), QStringLiteral("/Cleanup-Image"),
                        QStringLiteral("/StartComponentCleanup")};
    if (resetBase)
        args << QStringLiteral("/ResetBase");

    p.setProcessChannelMode(QProcess::SeparateChannels);
    p.start(QStringLiteral("C:\\Windows\\System32\\Dism.exe"), args);
    if (!p.waitForStarted(10000)) {
        if (note)
            *note = QStringLiteral("无法启动 Dism.exe");
        return false;
    }
    if (!p.waitForFinished(900000)) {   // 15 分钟上限
        p.kill();
        p.waitForFinished(2000);
        if (note)
            *note = QStringLiteral("DISM 清理超时");
        return false;
    }

    if (p.exitCode() != 0) {
        if (note)
            *note = QStringLiteral("DISM 清理返回码 %1").arg(p.exitCode());
        return false;
    }
    if (note)
        *note = resetBase ? QStringLiteral("已执行组件清理（含 /ResetBase）")
                          : QStringLiteral("已执行组件清理");
    return true;
}

// =============================================================================
//  ScanWorker
// =============================================================================

ScanWorker::ScanWorker(Mode mode, QObject* parent)
    : QThread(parent), m_mode(mode)
{
}

void ScanWorker::cancel()
{
    m_cancel.storeRelaxed(1);
    if (m_proc.state() != QProcess::NotRunning)
        m_proc.kill();
}

void ScanWorker::run()
{
    const bool admin = isRunningAsAdmin();

    // ---- DismOnly：只分析组件存储（数分钟），供「分析组件存储」按钮单独调用 ----
    if (m_mode == Mode::DismOnly) {
        DismInfo info;
        if (m_cancel.loadRelaxed()) {
            info.error = QStringLiteral("已取消");
        } else if (!admin) {
            info.error = QStringLiteral("需要管理员权限才能分析组件存储");
        } else if (!dismAvailable()) {
            info.error = QStringLiteral("系统缺少 Dism.exe");
        } else {
            info = analyzeComponentStore(m_proc);
        }
        emit dismFinished(info);
        emit finishedAll();
        return;
    }

    // ---- TargetsOnly：只扫目录，不碰 DISM（分析动辄数分钟，不能拖住面板打开）----
    QList<Target> list = targetTemplates();

    for (int i = 0; i < list.size(); ++i) {
        if (m_cancel.loadRelaxed())
            break;

        Target& t = list[i];

        // ---- DISM：不走路径扫描；可用性只看权限与 DISM 是否存在 ----
        // 组件存储清理（StartComponentCleanup）本身不需要先 Analyze，
        // 所以没分析也允许勾选执行，分析只用于展示占用大小。
        if (t.kind == Kind::Dism) {
            if (!admin) {
                emit targetScanned(i, false, 0, 0, QStringLiteral("需要管理员权限"));
            } else if (!dismAvailable()) {
                emit targetScanned(i, false, 0, 0, QStringLiteral("系统缺少 Dism.exe"));
            } else {
                emit targetScanned(i, true, 0, 0, QString());
            }
            continue;
        }

        // ---- 需要管理员但没有 ----
        if (t.needsAdmin && !admin) {
            emit targetScanned(i, false, 0, 0, QStringLiteral("需要管理员权限"));
            continue;
        }

        quint64 bytes = 0;
        int files = 0;
        bool available = false;
        QString reason;

        switch (t.kind) {
        case Kind::Directory: {
            QStringList dirs;
            if (!t.path.isEmpty())
                dirs << expand(t.path);
            for (const QString& extra : t.extraPaths) {
                const QString p = expand(extra);
                if (!p.isEmpty() && !dirs.contains(p))
                    dirs << p;
            }

            for (const QString& path : dirs) {
                if (m_cancel.loadRelaxed())
                    break;
                if (!QDir(path).exists())
                    continue;
                available = true;
                measureDirectory(path, &bytes, &files, &m_cancel);
            }
            if (!available)
                reason = QStringLiteral("目录不存在");
            break;
        }
        case Kind::Glob: {
            QStringList dirs;
            if (!t.path.isEmpty())
                dirs << expand(t.path);
            for (const QString& extra : t.extraPaths) {
                const QString p = expand(extra);
                if (!p.isEmpty() && !dirs.contains(p))
                    dirs << p;
            }

            for (const QString& path : dirs) {
                if (m_cancel.loadRelaxed())
                    break;
                if (!QDir(path).exists())
                    continue;
                available = true;
                const QStringList entries =
                    QDir(path).entryList(t.patterns, QDir::Files | QDir::Hidden | QDir::System);
                for (const QString& name : entries) {
                    const QFileInfo fi(QDir(path).absoluteFilePath(name));
                    bytes += static_cast<quint64>(fi.size() < 0 ? 0 : fi.size());
                    ++files;
                }
            }
            if (!available)
                reason = QStringLiteral("目录不存在");
            break;
        }
        case Kind::File: {
            for (const QString& entry : t.extraPaths) {
                const QFileInfo fi(expand(entry));
                if (!fi.exists() || !fi.isFile())
                    continue;
                available = true;
                bytes += static_cast<quint64>(fi.size() < 0 ? 0 : fi.size());
                ++files;
            }
            if (!available)
                reason = QStringLiteral("文件不存在");
            break;
        }
        case Kind::RecycleBin: {
            quint64 total = 0;
#ifdef Q_OS_WIN
            const DWORD drives = GetLogicalDrives();
            for (int bit = 0; bit < 26; ++bit) {
                if (!(drives & (1u << bit)))
                    continue;
                wchar_t root[4] = {static_cast<wchar_t>(L'A' + bit), L':', L'\\', L'\0'};
                SHQUERYRBINFO info = {};
                info.cbSize = sizeof(info);
                if (SUCCEEDED(SHQueryRecycleBinW(root, &info)) && info.i64NumItems > 0) {
                    available = true;
                    total += static_cast<quint64>(info.i64Size < 0 ? 0 : info.i64Size);
                    files += static_cast<int>(info.i64NumItems);
                }
            }
#endif
            bytes = total;
            if (!available)
                reason = QStringLiteral("回收站为空");
            break;
        }
        case Kind::PowerShell: {
            QString out;
            if (runPowerShell(t.scanScript, &out, &m_proc)) {
                static const QRegularExpression countRe(QStringLiteral("COUNT=(\\d+)"));
                const QRegularExpressionMatch m = countRe.match(out);
                if (m.hasMatch()) {
                    files = m.captured(1).toInt();
                    available = true;   // 0 也算可用：确实没有残留
                } else {
                    reason = QStringLiteral("脚本输出无法解析");
                }
            } else {
                reason = QStringLiteral("PowerShell 执行失败或超时");
            }
            break;
        }
        case Kind::Exec:
            available = true;   // 预留扩展点，当前没有内置条目
            break;
        case Kind::BrowserCache: {
            const QStringList dirs = browserCacheRoots();
            if (dirs.isEmpty()) {
                reason = QStringLiteral("未发现 Edge / Chrome 缓存目录");
            } else {
                available = true;
                QStringList expanded = dirs;
                t.extraPaths = expanded;
                for (const QString& d : expanded) {
                    if (m_cancel.loadRelaxed())
                        break;
                    measureDirectory(d, &bytes, &files, &m_cancel);
                }
            }
            break;
        }
        case Kind::Command: {
            // NuGet：主目录存在即视为可用
            const QString packages = expand(t.path);
            const QString httpCache =
                expand(QStringLiteral("%LOCALAPPDATA%\\NuGet\\Cache"));
            QStringList targets;
            if (QDir(packages).exists())
                targets << packages;
            if (QDir(httpCache).exists())
                targets << httpCache;

            if (targets.isEmpty()) {
                reason = QStringLiteral("未发现 NuGet 缓存目录");
            } else {
                available = true;
                t.extraPaths = targets;
                for (const QString& d : targets) {
                    if (m_cancel.loadRelaxed())
                        break;
                    measureDirectory(d, &bytes, &files, &m_cancel);
                }
            }
            break;
        }
        case Kind::Dism:
            break;   // 上面已处理
        }

        emit targetScanned(i, available, bytes, files, reason);
    }

    emit finishedAll();
}

// =============================================================================
//  CleanWorker
// =============================================================================

CleanWorker::CleanWorker(QObject* parent) : QThread(parent) {}

void CleanWorker::configure(const QList<Target>& targets, bool resetBase)
{
    m_targets = targets;
    m_resetBase = resetBase;
}

void CleanWorker::cancel()
{
    m_cancel.storeRelaxed(1);
    if (m_proc.state() != QProcess::NotRunning)
        m_proc.kill();
}

void CleanWorker::run()
{
    for (int i = 0; i < m_targets.size(); ++i) {
        if (m_cancel.loadRelaxed())
            break;

        const Target& t = m_targets[i];
        emit targetStarted(i, t.name);

        CleanOutcome outcome;
        outcome.id = t.id;

        switch (t.kind) {
        case Kind::Dism: {
            const DismInfo before = analyzeComponentStore(m_proc);
            const bool ok = runDismCleanup(m_proc, m_resetBase, &outcome.note);
            outcome.ok = ok;
            if (ok) {
                const DismInfo after = analyzeComponentStore(m_proc);
                if (before.analyzed && after.analyzed && before.actualSize > after.actualSize)
                    outcome.freed = before.actualSize - after.actualSize;
            }
            break;
        }

        case Kind::Command: {
            // NuGet：优先走官方命令，失败再回退直接删目录
            const QString dotnet =
                QStandardPaths::findExecutable(QStringLiteral("dotnet"),
                                               {QStringLiteral("C:\\Program Files\\dotnet")});
            bool cleared = false;
            if (!dotnet.isEmpty()) {
                m_proc.setProcessChannelMode(QProcess::MergedChannels);
                m_proc.start(dotnet, {QStringLiteral("nuget"), QStringLiteral("locals"),
                                      QStringLiteral("all"), QStringLiteral("--clear")});
                if (m_proc.waitForStarted(10000) && m_proc.waitForFinished(180000))
                    cleared = (m_proc.exitCode() == 0);
            }

            quint64 freed = 0;
            int skipped = 0;
            if (!cleared) {
                // 回退：直接清目录
                for (const QString& d : t.extraPaths)
                    clearDirectoryContents(d, &freed, &skipped, &m_cancel);
                outcome.note = QStringLiteral("dotnet 命令不可用，已直接清理缓存目录");
            } else {
                // 命令清完后重新统计残留
                for (const QString& d : t.extraPaths)
                    clearDirectoryContents(d, &freed, &skipped, &m_cancel);
                outcome.note = QStringLiteral("已通过 dotnet nuget locals all --clear 清理");
            }
            outcome.freed = freed;
            outcome.skipped = skipped;
            break;
        }

        case Kind::BrowserCache: {
            quint64 freed = 0;
            int skipped = 0;
            for (const QString& d : t.extraPaths)
                clearDirectoryContents(d, &freed, &skipped, &m_cancel);
            outcome.freed = freed;
            outcome.skipped = skipped;
            break;
        }

        case Kind::Glob: {
            quint64 freed = 0;
            int skipped = 0;
            QStringList dirs;
            if (!t.path.isEmpty())
                dirs << expand(t.path);
            for (const QString& extra : t.extraPaths) {
                const QString p = expand(extra);
                if (!p.isEmpty() && !dirs.contains(p))
                    dirs << p;
            }
            for (const QString& d : dirs) {
                if (m_cancel.loadRelaxed())
                    break;
                clearByPattern(d, t.patterns, &freed, &skipped, &m_cancel);
            }
            outcome.freed = freed;
            outcome.skipped = skipped;
            if (skipped > 0)
                outcome.note = QStringLiteral("部分文件正被占用，已跳过");
            break;
        }

        case Kind::File: {
            quint64 freed = 0;
            int skipped = 0;
            for (const QString& entry : t.extraPaths) {
                const QString path = expand(entry);
                const QFileInfo fi(path);
                if (!fi.exists() || !fi.isFile())
                    continue;
                const qint64 size = fi.size();
                if (QFile::remove(path))
                    freed += static_cast<quint64>(size < 0 ? 0 : size);
                else
                    ++skipped;
            }
            outcome.freed = freed;
            outcome.skipped = skipped;
            if (skipped > 0)
                outcome.note = QStringLiteral("文件被占用，已跳过");
            break;
        }

        case Kind::RecycleBin: {
            bool ok = false;
#ifdef Q_OS_WIN
            ok = SUCCEEDED(SHEmptyRecycleBinW(
                nullptr, nullptr,
                SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND));
#endif
            outcome.ok = ok;
            if (ok)
                outcome.freed = t.bytes;   // 清空后无法再查询，用扫描时的实测值
            else
                outcome.note = QStringLiteral("清空回收站失败（可能有驱动器正处于忙碌状态）");
            break;
        }

        case Kind::PowerShell: {
            QString out;
            const bool ok = runPowerShell(t.command, &out, &m_proc, 180000);
            outcome.ok = ok;
            if (!ok) {
                outcome.note = QStringLiteral("PowerShell 执行失败或超时");
            } else if (t.countOnly) {
                outcome.note = QStringLiteral("已处理 %1 个对象").arg(t.fileCount);
            } else {
                outcome.freed = t.bytes;   // 脚本不回报字节，用扫描值作估算
            }
            break;
        }

        case Kind::Exec: {
            if (t.command.isEmpty()) {
                outcome.ok = false;
                outcome.note = QStringLiteral("未配置命令");
                break;
            }
            m_proc.setProcessChannelMode(QProcess::MergedChannels);
            m_proc.start(t.command, t.commandArgs);
            const bool ok = m_proc.waitForStarted(10000)
                            && m_proc.waitForFinished(180000)
                            && m_proc.exitCode() == 0;
            outcome.ok = ok;
            if (!ok)
                outcome.note = QStringLiteral("命令执行失败或超时");
            break;
        }

        case Kind::Directory: {
            quint64 freed = 0;
            int skipped = 0;

            QStringList dirs;
            if (!t.path.isEmpty())
                dirs << expand(t.path);
            for (const QString& extra : t.extraPaths) {
                const QString p = expand(extra);
                if (!p.isEmpty() && !dirs.contains(p))
                    dirs << p;
            }

            // Windows 更新下载缓存：先停服务，否则大量文件被占用
            bool serviceStopped = false;
            if (t.id == QLatin1String("update.download")) {
                QProcess sc;
                sc.start(QStringLiteral("sc.exe"),
                         {QStringLiteral("stop"), QStringLiteral("wuauserv")});
                if (sc.waitForStarted(5000) && sc.waitForFinished(20000))
                    serviceStopped = true;
                QThread::msleep(800);
            }

            for (const QString& path : dirs) {
                if (m_cancel.loadRelaxed())
                    break;
                clearDirectoryContents(path, &freed, &skipped, &m_cancel);
            }

            if (serviceStopped) {
                QProcess sc;
                sc.start(QStringLiteral("sc.exe"),
                         {QStringLiteral("start"), QStringLiteral("wuauserv")});
                sc.waitForStarted(5000);
                sc.waitForFinished(20000);
                outcome.note = QStringLiteral("已重启 Windows Update 服务");
            }

            outcome.freed = freed;
            outcome.skipped = skipped;
            break;
        }
        }

        emit targetFinished(i, outcome);
    }

    emit finishedAll();
}

} // namespace DiskCleanup
