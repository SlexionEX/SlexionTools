// =============================================================================
//  SlexionTools - 磁盘清理面板实现 (diskcleanupdialog.cpp)
// =============================================================================

#include "diskcleanupdialog.h"

#include <FluentQt/FluentQt.h>

#include "ui/fluentmessage.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QEventLoop>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPalette>
#include <QScrollArea>
#include <QVBoxLayout>

namespace {

QFont smallBodyFont(int px)
{
    QFont f = Typography::fontStyle(Typography::FontRole::Body).toQFont();
    f.setPixelSize(px);
    return f;
}

QString groupTitle(DiskCleanup::Group group)
{
    switch (group) {
    case DiskCleanup::Group::Expired:     return QStringLiteral("过期文件");
    case DiskCleanup::Group::System:      return QStringLiteral("系统相关");
    case DiskCleanup::Group::Cache:       return QStringLiteral("缓存文件");
    case DiskCleanup::Group::Application: return QStringLiteral("应用程序");
    case DiskCleanup::Group::Temp:        return QStringLiteral("临时文件");
    }
    return QString();
}

QString groupHint(DiskCleanup::Group group)
{
    switch (group) {
    case DiskCleanup::Group::Expired:
        return QStringLiteral("已被新版本取代的旧组件。WinSxS 由硬链接组成，只能走 DISM，不能按目录删除。");
    case DiskCleanup::Group::System:
        return QStringLiteral("系统日志、报告与失效注册。标红的项会丢失排障依据，默认不勾选。");
    case DiskCleanup::Group::Cache:
        return QStringLiteral("可再生成的缓存。默认只勾选不影响登录状态与安装源的项目。");
    case DiskCleanup::Group::Application:
        return QStringLiteral("安装源与安全软件缓存。删除可能影响修复/卸载，默认不勾选。");
    case DiskCleanup::Group::Temp:
        return QStringLiteral("临时文件与崩溃转储。被占用的文件会自动跳过，不会假装清理成功。");
    }
    return QString();
}

} // namespace

// =============================================================================
DiskCleanupDialog::DiskCleanupDialog(QWidget* parent)
    : fluent::dialogs_flyouts::ContentDialog(parent)
{
    // ---- 浮层对话框壳（WinUI ContentDialog 模型）----
    setTitle(QStringLiteral("磁盘清理"));
    setDragEnabled(false);
    setModal(true);
    setClosePolicy(fluent::dialogs_flyouts::Dialog::CloseOnEscape);

    setPrimaryButtonText(QStringLiteral("清理选中项"));
    setSecondaryButtonText(QStringLiteral("开始扫描"));
    setCloseButtonText(QStringLiteral("关闭"));
    setDefaultButton(ContentDialog::Primary);

    setWindowTitle(QStringLiteral("磁盘清理 - SlexionTools"));

    m_targets = DiskCleanup::targetTemplates();

    buildUi();
}

void DiskCleanupDialog::buildUi()
{
    // ---- 内容容器（透明：底色与圆角由 ContentDialog 表面自己画）----
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("CleanupRoot"));
    content->setAutoFillBackground(false);
    content->setMinimumSize(760, 360);
    m_content = content;

    auto* root = new QVBoxLayout(content);
    // 外边距交给 ContentDialog（kDialogPadding），这里不再叠加
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(10);

    // ---- 顶部说明 ----
    auto* intro = new QLabel(content);
    intro->setWordWrap(true);
    QString introText = QStringLiteral(
        "这里只清理「可再生成」的缓存、临时文件与日志。用户文件、已安装程序、"
        "MSI 安装缓存、WinSxS 目录本身都不会被删除。\n"
        "每一项都会显示真实路径与实测大小，不存在就标「不适用」，不会凑数。");
    if (!DiskCleanup::isRunningAsAdmin()) {
        introText += QStringLiteral(
            "\n\n当前以非管理员运行：Windows 临时目录、错误报告、更新缓存、"
            ".NET 预编译映像与组件存储不可用。");
    }
    intro->setText(introText);
    root->addWidget(intro);

    // ---- 状态行 ----
    m_statusLabel = new QLabel(QStringLiteral("尚未扫描。点击「开始扫描」检查可清理的内容。"), content);
    m_statusLabel->setWordWrap(true);
    root->addWidget(m_statusLabel);

    // ---- 列表 ----
    m_scroll = new QScrollArea(content);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_scrollHost = new QWidget(m_scroll);
    m_listLayout = new QVBoxLayout(m_scrollHost);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(6);
    m_scroll->setWidget(m_scrollHost);

    buildTargetRows();
    root->addWidget(m_scroll, 1);

    // ---- DISM 追加区 ----
    auto* divider = new fluent::layout::Divider(Qt::Horizontal, content);
    root->addWidget(divider);

    m_dismInfoLabel = new QLabel(content);
    m_dismInfoLabel->setWordWrap(true);
    m_dismInfoLabel->setFont(smallBodyFont(12));
    m_dismInfoLabel->setText(QStringLiteral(
        "未分析。WinSxS 的大小不能靠遍历目录统计（硬链接会重复计数，虚高数倍），"
        "必须由 DISM 统计。点击「分析组件存储」——本机实测约 7 分钟。"));
    root->addWidget(m_dismInfoLabel);

    auto* dismRow = new QHBoxLayout();
    dismRow->setSpacing(10);
    m_dismButton = new fluent::basicinput::Button(QStringLiteral("分析组件存储"), content);
    m_dismButton->setFluentSize(fluent::basicinput::Button::Small);
    m_dismButton->setMinimumWidth(120);
    connect(m_dismButton, &fluent::basicinput::Button::clicked,
            this, &DiskCleanupDialog::startDismAnalyze);
    if (!DiskCleanup::isRunningAsAdmin()) {
        m_dismButton->setEnabled(false);
        m_dismButton->setToolTip(QStringLiteral("需要以管理员身份运行 SlexionTools"));
    }
    dismRow->addWidget(m_dismButton);
    dismRow->addStretch(1);
    root->addLayout(dismRow);

    m_resetBase = new fluent::basicinput::CheckBox(
        QStringLiteral("同时重置更新基线（DISM /ResetBase）"), content);
    m_resetBase->setChecked(false);
    connect(m_resetBase, &QCheckBox::toggled, this, [this](bool on) {
        if (m_resetBaseWarning)
            m_resetBaseWarning->setVisible(on);
    });
    root->addWidget(m_resetBase);

    m_resetBaseWarning = new QLabel(
        QStringLiteral("⚠ 勾选后已安装的 Windows 更新将无法卸载或回退，只能通过重装系统恢复。"
                       "仅在确认当前系统稳定、且不需要回滚更新时使用。"), content);
    m_resetBaseWarning->setWordWrap(true);
    m_resetBaseWarning->setFont(smallBodyFont(12));
    m_resetBaseWarning->setVisible(false);
    root->addWidget(m_resetBaseWarning);

    // ---- 底部摘要（操作按钮在 ContentDialog 的命令栏里）----
    m_summaryLabel = new QLabel(content);
    m_summaryLabel->setWordWrap(true);
    root->addWidget(m_summaryLabel);

    setContent(content);

    // ---- 命令栏按钮：清理（主）/ 开始扫描（次）/ 关闭 ----
    const auto dialogButtons = findChildren<fluent::basicinput::Button*>();
    for (fluent::basicinput::Button* b : dialogButtons) {
        if (b->text() == QStringLiteral("开始扫描"))
            m_scanButton = b;
        else if (b->text() == QStringLiteral("清理选中项"))
            m_cleanButton = b;
    }
    if (m_cleanButton)
        m_cleanButton->setEnabled(false);
    connect(this, &ContentDialog::primaryButtonClicked,
            this, &DiskCleanupDialog::startClean);
    connect(this, &ContentDialog::secondaryButtonClicked,
            this, &DiskCleanupDialog::startScan);
    connect(this, &ContentDialog::closeButtonClicked, this, [this] { reject(); });

    // 列表至少要有一屏高度，否则命令栏会把可视区压没；
    // 但也不能太大——ContentDialog 是窗口内浮层，超过窗口高度会被窗口底边裁掉。
    if (m_scroll)
        m_scroll->setMinimumHeight(200);

    updateSummary();
}

void DiskCleanupDialog::buildTargetRows()
{
    DiskCleanup::Group currentGroup = DiskCleanup::Group::Expired;
    bool firstSection = true;

    for (int i = 0; i < m_targets.size(); ++i) {
        const DiskCleanup::Target& t = m_targets[i];

        if (firstSection || t.group != currentGroup) {
            currentGroup = t.group;
            firstSection = false;

            auto* section = new QLabel(groupTitle(t.group), m_scrollHost);
            section->setContentsMargins(4, 10, 0, 0);
            section->setFont(smallBodyFont(13));
            QFont bold = section->font();
            bold.setBold(true);
            section->setFont(bold);
            m_listLayout->addWidget(section);

            auto* hint = new QLabel(groupHint(t.group), m_scrollHost);
            hint->setWordWrap(true);
            hint->setContentsMargins(4, 0, 0, 4);
            hint->setFont(smallBodyFont(12));
            m_listLayout->addWidget(hint);
        }

        auto* rowWidget = new QWidget(m_scrollHost);
        auto* rowLayout = new QVBoxLayout(rowWidget);
        rowLayout->setContentsMargins(16, 4, 10, 4);
        rowLayout->setSpacing(2);

        auto* topLine = new QHBoxLayout();
        topLine->setSpacing(10);

        auto* check = new fluent::basicinput::CheckBox(t.name, rowWidget);
        check->setChecked(t.selected);
        topLine->addWidget(check, 1);

        auto* sizeLabel = new QLabel(QStringLiteral("等待扫描"), rowWidget);
        sizeLabel->setFont(smallBodyFont(13));
        sizeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        sizeLabel->setMinimumWidth(130);
        topLine->addWidget(sizeLabel, 0);

        rowLayout->addLayout(topLine);

        auto* detail = new QLabel(rowWidget);
        detail->setWordWrap(true);
        detail->setFont(smallBodyFont(12));
        detail->setText(t.detail);
        rowLayout->addWidget(detail);

        // 风险提示常驻显示：不做「点开才看到」的折叠，也不默认勾选
        QLabel* warnLabel = nullptr;
        if (!t.warn.isEmpty()) {
            warnLabel = new QLabel(rowWidget);
            warnLabel->setWordWrap(true);
            warnLabel->setFont(smallBodyFont(12));
            warnLabel->setText(QStringLiteral("⚠ ") + t.warn);
            rowLayout->addWidget(warnLabel);
        }

        connect(check, &QCheckBox::toggled, this, [this] { updateSummary(); });

        m_listLayout->addWidget(rowWidget);

        Row row;
        row.container = rowWidget;
        row.check = check;
        row.sizeLabel = sizeLabel;
        row.detailLabel = detail;
        row.warnLabel = warnLabel;
        m_rows << row;
    }

    m_listLayout->addStretch(1);
}

// -----------------------------------------------------------------------------
void DiskCleanupDialog::startScan()
{
    if (m_scan)
        return;

    m_scanned = false;
    m_totalFreed = 0;
    setBusy(true, QStringLiteral("正在扫描…（临时目录文件较多时可能需要几十秒）"));

    for (Row& row : m_rows)
        row.sizeLabel->setText(QStringLiteral("扫描中…"));

    auto* worker = new DiskCleanup::ScanWorker(DiskCleanup::ScanWorker::Mode::TargetsOnly, nullptr);
    m_scan = worker;

    connect(worker, &DiskCleanup::ScanWorker::targetScanned,
            this, &DiskCleanupDialog::onTargetScanned);
    connect(worker, &DiskCleanup::ScanWorker::dismFinished,
            this, &DiskCleanupDialog::onDismFinished);
    connect(worker, &DiskCleanup::ScanWorker::finishedAll,
            this, &DiskCleanupDialog::onScanFinished);
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);

    worker->start();
}

// DISM 分析单独触发：本机实测 7 分钟，跟着面板打开自动跑会让人以为程序卡死
void DiskCleanupDialog::startDismAnalyze()
{
    if (m_scan || m_dismAnalyzing)
        return;

    m_dismAnalyzing = true;
    if (m_dismButton)
        m_dismButton->setEnabled(false);
    m_dismInfoLabel->setText(QStringLiteral(
        "正在分析组件存储…这一步可能持续数分钟，DISM 会先遍历整个 WinSxS。"
        "期间可以继续查看其它项，但请勿关闭窗口。"));

    auto* worker = new DiskCleanup::ScanWorker(DiskCleanup::ScanWorker::Mode::DismOnly, nullptr);
    m_scan = worker;

    connect(worker, &DiskCleanup::ScanWorker::dismFinished,
            this, &DiskCleanupDialog::onDismFinished);
    connect(worker, &DiskCleanup::ScanWorker::finishedAll, this, [this] {
        m_dismAnalyzing = false;
        if (m_dismButton)
            m_dismButton->setEnabled(true);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this] { m_scan = nullptr; });

    worker->start();
}

void DiskCleanupDialog::onTargetScanned(int index, bool available, quint64 bytes,
                                        int fileCount, const QString& reason)
{
    if (index < 0 || index >= m_targets.size() || index >= m_rows.size())
        return;

    DiskCleanup::Target& t = m_targets[index];
    t.available = available;
    t.bytes = bytes;
    t.fileCount = fileCount;
    if (!available)
        t.unavailableReason = reason;

    refreshRow(index);
    updateSummary();
}

void DiskCleanupDialog::onDismFinished(const DiskCleanup::DismInfo& info)
{
    m_dism = info;

    // 只更新显示。组件存储的可用性由扫描阶段的权限判断决定，
    // 分析失败（如超时）不应该把它变成「不可清理」——清理本身不需要先分析。
    for (int i = 0; i < m_targets.size(); ++i) {
        if (m_targets[i].kind != DiskCleanup::Kind::Dism)
            continue;
        refreshRow(i);
        break;
    }

    refreshDismLabels();
    updateSummary();
}

void DiskCleanupDialog::onScanFinished()
{
    m_scan = nullptr;
    m_scanned = true;

    int usable = 0;
    quint64 totalBytes = 0;
    for (const DiskCleanup::Target& t : m_targets) {
        if (!t.available)
            continue;
        ++usable;
        totalBytes += t.bytes;
    }

    setBusy(false,
            QStringLiteral("扫描完成：%1 项可用，合计 %2（仅统计可测得的目录大小）")
                .arg(usable)
                .arg(DiskCleanup::formatBytes(totalBytes)));
    updateSummary();
}

// -----------------------------------------------------------------------------
void DiskCleanupDialog::startClean()
{
    if (m_clean || !m_scanned)
        return;

    QList<DiskCleanup::Target> selected;
    bool hasRebuild = false;
    bool hasDism = false;
    QStringList destructiveNames;

    for (int i = 0; i < m_targets.size(); ++i) {
        if (i >= m_rows.size() || !m_rows[i].check->isChecked())
            continue;
        const DiskCleanup::Target& t = m_targets[i];
        if (!t.available)
            continue;
        selected << t;
        if (t.tier == DiskCleanup::Tier::Rebuild) hasRebuild = true;
        if (t.kind == DiskCleanup::Kind::Dism)    hasDism = true;
        if (t.destructive)                        destructiveNames << t.name;
    }

    if (selected.isEmpty()) {
        FluentMessage::info(this, QStringLiteral("没有可清理的项"),
                            QStringLiteral("选中的项目都不可用（目录不存在或无权限）。"));
        return;
    }

    const bool resetBase = m_resetBase && m_resetBase->isChecked();

    // ---- 确认 ----
    QString detail;
    if (resetBase) {
        detail += QStringLiteral("⚠ 已勾选 /ResetBase：执行后已安装的 Windows 更新将无法卸载。\n\n");
    }
    if (hasDism) {
        detail += QStringLiteral(
            "组件存储清理（DISM）通常需要 5-15 分钟，期间窗口会保持响应但请勿关闭。\n\n");
    }
    if (hasRebuild) {
        detail += QStringLiteral(
            "包含「可重建」项：清理后下次使用需要重新下载或编译，首次会变慢。\n\n");
    }
    if (!destructiveNames.isEmpty()) {
        detail += QStringLiteral("⚠ 以下项目不可逆，也不会进回收站：%1\n\n")
                      .arg(destructiveNames.join(QStringLiteral("、")));
    }
    detail += QStringLiteral("共 %1 项。确定开始清理吗？").arg(selected.size());

    if (!FluentMessage::confirm(this, QStringLiteral("确认清理"), detail,
                               QStringLiteral("开始清理"), QStringLiteral("取消"), true)) {
        return;
    }

    // 不可逆项目再来一次：这一步存在的意义就是让人有机会停手
    if (!destructiveNames.isEmpty()) {
        if (!FluentMessage::confirm(
                this, QStringLiteral("再次确认：不可逆操作"),
                QStringLiteral("将要执行：%1\n\n"
                               "这些内容不会进回收站，执行后只能重新下载安装包或重装系统恢复。")
                    .arg(destructiveNames.join(QStringLiteral("、"))),
                QStringLiteral("我已了解，继续"), QStringLiteral("取消"), true)) {
            return;
        }
    }

    // ---- 启动 ----
    m_cleaning = true;
    m_totalFreed = 0;
    setBusy(true, QStringLiteral("准备清理…"));

    for (int i = 0; i < m_targets.size(); ++i) {
        if (i < m_rows.size() && m_rows[i].check->isChecked() && m_targets[i].available)
            m_rows[i].sizeLabel->setText(QStringLiteral("待清理"));
    }

    auto* worker = new DiskCleanup::CleanWorker(nullptr);
    m_clean = worker;
    worker->configure(selected, resetBase);

    connect(worker, &DiskCleanup::CleanWorker::targetStarted,
            this, &DiskCleanupDialog::onTargetStarted);
    connect(worker, &DiskCleanup::CleanWorker::targetFinished,
            this, &DiskCleanupDialog::onTargetFinished);
    connect(worker, &DiskCleanup::CleanWorker::finishedAll,
            this, &DiskCleanupDialog::onCleanFinished);
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);

    worker->start();
}

void DiskCleanupDialog::onTargetStarted(int index, const QString& name)
{
    Q_UNUSED(index);
    m_statusLabel->setText(QStringLiteral("正在清理：%1").arg(name));
}

void DiskCleanupDialog::onTargetFinished(int index, const DiskCleanup::CleanOutcome& outcome)
{
    Q_UNUSED(index);

    m_totalFreed += outcome.freed;

    // 更新对应行的大小显示
    for (int i = 0; i < m_targets.size(); ++i) {
        if (m_targets[i].id != outcome.id)
            continue;

        QString text = outcome.ok
                           ? QStringLiteral("已释放 %1").arg(DiskCleanup::formatBytes(outcome.freed))
                           : QStringLiteral("失败");
        if (m_targets[i].kind == DiskCleanup::Kind::Dism && outcome.ok && outcome.freed == 0)
            text = QStringLiteral("已执行（重新扫描可查看新大小）");

        m_rows[i].sizeLabel->setText(text);

        if (outcome.skipped > 0) {
            m_rows[i].detailLabel->setText(
                QStringLiteral("%1\n本次跳过 %2 个被占用或无权限的文件。")
                    .arg(m_targets[i].detail)
                    .arg(outcome.skipped));
        }
        break;
    }
}

void DiskCleanupDialog::onCleanFinished()
{
    m_clean = nullptr;
    m_cleaning = false;
    setBusy(false, QStringLiteral("清理完成，合计释放 %1。可点击「重新扫描」核对结果。")
                      .arg(DiskCleanup::formatBytes(m_totalFreed)));
    updateSummary();

    FluentMessage::info(this, QStringLiteral("清理完成"),
                        QStringLiteral("本次共释放 %1。\n\n"
                                       "被占用或无权限的文件已跳过，不会影响系统。"
                                       "如果勾选过组件存储清理，可以重新扫描确认新的占用大小。")
                            .arg(DiskCleanup::formatBytes(m_totalFreed)));
}

// -----------------------------------------------------------------------------
void DiskCleanupDialog::refreshRow(int index)
{
    if (index < 0 || index >= m_rows.size() || index >= m_targets.size())
        return;

    const DiskCleanup::Target& t = m_targets[index];
    Row& row = m_rows[index];

    if (!t.available) {
        row.sizeLabel->setText(QStringLiteral("不适用"));
        row.check->setChecked(false);
        row.check->setEnabled(false);
        if (!t.unavailableReason.isEmpty())
            row.detailLabel->setText(
                QStringLiteral("%1\n不可用：%2").arg(t.detail, t.unavailableReason));
        return;
    }

    row.check->setEnabled(true);

    if (t.kind == DiskCleanup::Kind::Dism) {
        row.sizeLabel->setText(
            m_dism.analyzed
                ? QStringLiteral("实际 %1").arg(DiskCleanup::formatBytes(m_dism.actualSize))
                : QStringLiteral("未分析"));
        return;
    }

    row.sizeLabel->setText(t.countOnly ? QStringLiteral("%1 项").arg(t.fileCount)
                                       : DiskCleanup::formatBytes(t.bytes));

    QString detail = t.detail;
    if (t.fileCount > 0 && !t.countOnly)
        detail += QStringLiteral("\n%1 个文件").arg(t.fileCount);
    if (!t.path.isEmpty())
        detail += QStringLiteral(" · %1").arg(t.path);
    row.detailLabel->setText(detail);
}

void DiskCleanupDialog::refreshDismLabels()
{
    if (!m_dismInfoLabel)
        return;

    if (!m_dism.analyzed) {
        m_dismInfoLabel->setText(
            m_dism.error.isEmpty() ? QStringLiteral("组件存储分析未执行。")
                                   : QStringLiteral("组件存储分析失败：%1").arg(m_dism.error));
        return;
    }

    m_dismInfoLabel->setText(
        QStringLiteral("组件存储实际大小：%1　·　缓存与临时数据：%2　·　"
                       "可回收程序包：%3 个　·　建议清理：%4")
            .arg(DiskCleanup::formatBytes(m_dism.actualSize),
                 DiskCleanup::formatBytes(m_dism.reclaimableCached))
            .arg(m_dism.reclaimablePackages)
            .arg(m_dism.cleanupRecommended ? QStringLiteral("是") : QStringLiteral("否")));
}

void DiskCleanupDialog::updateSummary()
{
    int count = 0;
    quint64 bytes = 0;
    bool hasDism = false;

    for (int i = 0; i < m_targets.size() && i < m_rows.size(); ++i) {
        if (!m_rows[i].check->isChecked() || !m_targets[i].available)
            continue;
        ++count;
        if (m_targets[i].kind == DiskCleanup::Kind::Dism) {
            hasDism = true;      // 组件存储的可释放量无法预先准确计算，不计入
            continue;
        }
        if (m_targets[i].countOnly)   // 还原点 / Appx 只能报数量，没有可加总的字节
            continue;
        bytes += m_targets[i].bytes;
    }

    QString text = QStringLiteral("已选 %1 项，可测得大小合计 %2")
                       .arg(count)
                       .arg(DiskCleanup::formatBytes(bytes));
    if (hasDism)
        text += QStringLiteral("，另含组件存储清理（释放量以执行结果为准）");

    if (m_summaryLabel)
        m_summaryLabel->setText(text);

    if (m_cleanButton)
        m_cleanButton->setEnabled(m_scanned && !m_cleaning && !m_scan && count > 0);
}

void DiskCleanupDialog::setBusy(bool busy, const QString& note)
{
    if (m_scanButton)
        m_scanButton->setEnabled(!busy);
    if (m_cleanButton)
        m_cleanButton->setEnabled(!busy && m_scanned);
    if (m_resetBase)
        m_resetBase->setEnabled(!busy);

    if (m_statusLabel && !note.isEmpty())
        m_statusLabel->setText(note);

    if (!busy)
        updateSummary();
}

// -----------------------------------------------------------------------------
// 首次显示即开始扫描：用户点开这个面板就是为了看结果
void DiskCleanupDialog::showEvent(QShowEvent* event)
{
    fluent::dialogs_flyouts::ContentDialog::showEvent(event);
    if (!m_scanStarted) {
        m_scanStarted = true;
        startScan();
    }
}

void DiskCleanupDialog::done(int result)
{
    // 关闭时中断后台任务：cancel 会 kill 正在跑的 DISM 进程，
    // 否则线程会卡在 waitForFinished 里，面板析构后仍回调导致崩溃。
    if (m_scan) {
        m_scan->cancel();
        m_scan->disconnect(this);
        m_scan = nullptr;
    }
    if (m_clean) {
        m_clean->cancel();
        m_clean->disconnect(this);
        m_clean = nullptr;
    }

    fluent::dialogs_flyouts::ContentDialog::done(result);
}

void DiskCleanupDialog::onThemeUpdated()
{
    fluent::dialogs_flyouts::ContentDialog::onThemeUpdated();

    const auto& c = fluent::ThemeRegistry::instance().colors(fluent::FluentElement::currentTheme());

    if (m_resetBaseWarning) {
        QPalette p = m_resetBaseWarning->palette();
        p.setColor(QPalette::WindowText, c.systemCritical);
        m_resetBaseWarning->setPalette(p);
    }
}
