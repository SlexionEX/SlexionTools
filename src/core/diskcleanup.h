// =============================================================================
//  SlexionTools - 磁盘清理引擎 (diskcleanup.h)
// -----------------------------------------------------------------------------
//  设计原则（与「360 式清理」的分界线）：
//    1. 只处理「可再生成」的缓存 / 临时 / 日志，绝不触碰用户文件
//       （文档、下载、桌面、图片、已安装程序、MSI 缓存一律不动）。
//    2. 每一项都要能报出真实路径与真实大小；不存在就标「不适用」，
//       不聚合、不夸大、不编造。
//    3. 有副作用的项（重建成本 / 不可逆）单独分层，默认不勾选。
//
//  三个层级：
//    Safe     —— 零风险，默认勾选
//    Rebuild  —— 可再生但有重建成本（下次要重新下载 / 重新编译），默认不勾
//    Advanced —— 有副作用或不可逆（DISM 组件存储、还原点、安装缓存），
//                默认不勾 + 红色提示 + 执行前二次确认
//
//  扫描与清理都必须在后台线程执行（Temp 目录常有数十万小文件）。
// =============================================================================

#pragma once

#include <QAtomicInt>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QThread>

namespace DiskCleanup {

// -----------------------------------------------------------------------------
// 清理层级
// -----------------------------------------------------------------------------
enum class Tier : int {
    Safe     = 0,
    Rebuild  = 1,
    Advanced = 2
};

// -----------------------------------------------------------------------------
// 目标类型：决定「怎么算大小」「怎么清」
// -----------------------------------------------------------------------------
enum class Kind : int {
    Directory,     // 清空目录内容，保留目录本身（path + extraPaths 都清）
    Glob,          // 只删匹配 patterns 的文件（缩略图缓存 / 日志 / dmp）
    BrowserCache,  // 浏览器多 profile 的 Cache / Code Cache / GPUCache
    File,          // 单个大文件（MEMORY.DMP 之类）
    Command,       // NuGet：dotnet nuget locals all --clear
    Exec,          // 跑一条外部命令（vssadmin / sc 等），args 见 commandArgs
    PowerShell,    // 跑一段 PowerShell 脚本（Appx 检测与移除）
    RecycleBin,    // 回收站（Shell API，不能按目录删）
    Dism           // DISM 组件存储（不能按目录删）
};

// -----------------------------------------------------------------------------
// 分组：只影响 UI 分节顺序，与风险等级（Tier）无关
// -----------------------------------------------------------------------------
enum class Group : int {
    Expired     = 0,   // 过期文件
    System      = 1,   // 系统相关
    Cache       = 2,   // 缓存文件
    Application = 3,   // 应用程序
    Temp        = 4    // 临时文件
};

// -----------------------------------------------------------------------------
// 一个可清理目标
// -----------------------------------------------------------------------------
struct Target
{
    QString id;            // 稳定标识，如 "temp.user"
    QString name;          // 显示名
    QString detail;        // 一行说明（为什么要清 / 清了会怎样）
    QString warn;          // 红字风险提示（空 = 无额外风险）
    QString path;          // 主路径（Directory/Glob/File 用；可为空）
    QStringList extraPaths;// 附加路径（多目录 / BrowserCache / dmp）
    QStringList patterns;  // Glob 用文件通配符
    QString command;       // Exec / PowerShell 的执行程序或清理脚本
    QString scanScript;    // PowerShell 扫描脚本（只统计数量，不修改系统）
    QStringList commandArgs; // Exec 的参数
    Kind    kind      = Kind::Directory;
    Group   group     = Group::Temp;
    Tier    tier      = Tier::Safe;
    bool    needsAdmin = false;
    bool    destructive = false; // 执行前需要二次确认
    bool    selected  = false;   // 扫描后按 tier 给默认值

    // ---- 扫描结果 ----
    bool    available = false;   // 路径存在 / 命令可用
    QString unavailableReason;   // 不可用的原因（用于 UI 说明）
    quint64 bytes     = 0;
    int     fileCount = 0;
    bool    countOnly = false;   // 该项只能报数量（还原点），bytes 无意义
};

// -----------------------------------------------------------------------------
// DISM 组件存储分析结果
// -----------------------------------------------------------------------------
struct DismInfo
{
    bool    analyzed            = false;
    QString error;                    // 分析失败原因
    quint64 actualSize          = 0;  // 组件存储实际大小
    quint64 reclaimableCached   = 0;  // 缓存与临时数据
    int     reclaimablePackages = 0;  // 可回收的程序包数
    bool    cleanupRecommended  = false;
};

// -----------------------------------------------------------------------------
// 目标模板（不含扫描结果）
// -----------------------------------------------------------------------------
QList<Target> targetTemplates();

// -----------------------------------------------------------------------------
// 扫描线程
// -----------------------------------------------------------------------------
class ScanWorker : public QThread
{
    Q_OBJECT

public:
    // DISM 分析在本机实测耗时 7 分钟（16.9 GB 组件存储），
    // 绝不能跟着普通扫描自动跑，必须由用户显式触发。
    enum class Mode {
        TargetsOnly,   // 只扫目录（秒级～几十秒）
        DismOnly       // 只分析组件存储（数分钟）
    };

    explicit ScanWorker(Mode mode = Mode::TargetsOnly, QObject* parent = nullptr);
    void cancel();

signals:
    // 单项扫描完成（index 对应 targets() 的下标）
    void targetScanned(int index, bool available, quint64 bytes, int fileCount,
                       const QString& unavailableReason);
    // DISM 分析完成（可能失败 / 可能未执行）
    void dismFinished(const DiskCleanup::DismInfo& info);
    // 全部完成
    void finishedAll();

protected:
    void run() override;

private:
    Mode       m_mode = Mode::TargetsOnly;
    QAtomicInt m_cancel{0};
    // 当前正在跑的外部进程（DISM）。窗口关闭时 cancel() 会直接 kill，
    // 否则线程会卡在 waitForFinished 里最长 5 分钟，析构必然出问题。
    QProcess   m_proc;
};

// -----------------------------------------------------------------------------
// 清理线程
// -----------------------------------------------------------------------------
struct CleanOutcome
{
    QString id;
    bool    ok      = true;
    quint64 freed   = 0;
    int     skipped = 0;     // 被占用 / 无权限而跳过的文件数
    QString note;            // 额外说明（如「已停止 Windows 更新服务」）
};

class CleanWorker : public QThread
{
    Q_OBJECT

public:
    explicit CleanWorker(QObject* parent = nullptr);
    void configure(const QList<Target>& targets, bool resetBase);
    void cancel();

signals:
    void targetStarted(int index, const QString& name);
    void targetFinished(int index, const DiskCleanup::CleanOutcome& outcome);
    void finishedAll();

protected:
    void run() override;

private:
    QList<Target> m_targets;
    bool          m_resetBase = false;
    QAtomicInt    m_cancel{0};
    QProcess      m_proc;   // 当前外部进程（DISM / dotnet），cancel() 时 kill
};

// -----------------------------------------------------------------------------
// 工具函数（UI 与引擎共用）
// -----------------------------------------------------------------------------
QString formatBytes(quint64 bytes);
bool    isRunningAsAdmin();
bool    dismAvailable();

} // namespace DiskCleanup
