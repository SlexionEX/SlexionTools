// =============================================================================
//  SlexionTools - 磁盘清理面板 (diskcleanupdialog.h)
// -----------------------------------------------------------------------------
//  交互流程：扫描 → 分档列表（勾选）→ 清理 → 逐项结果。
//  刻意不做「一键清理」：必须先看到每项的路径和大小再决定，
//  这是本工具与「360 式清理」最大的区别。
//
//  窗口壳：fluent::dialogs_flyouts::ContentDialog —— 与主窗口同窗口的浮层对话框
//  （WinUI ContentDialog 模型），没有独立标题栏、不能拖动，随主窗口居中。
// =============================================================================

#pragma once

#include <FluentQt/DialogsFlyouts.h>

#include <QList>
#include <QPointer>

#include "core/diskcleanup.h"

QT_BEGIN_NAMESPACE
class QLabel;
class QScrollArea;
class QVBoxLayout;
class QWidget;
QT_END_NAMESPACE

namespace fluent::basicinput {
class Button;
class CheckBox;
} // namespace fluent::basicinput

class DiskCleanupDialog : public fluent::dialogs_flyouts::ContentDialog
{
    Q_OBJECT

public:
    explicit DiskCleanupDialog(QWidget* parent = nullptr);

protected:
    void onThemeUpdated() override;
    void showEvent(QShowEvent* event) override;
    void done(int result) override;

private slots:
    void startScan();
    void startDismAnalyze();
    void startClean();

    void onTargetScanned(int index, bool available, quint64 bytes, int fileCount,
                         const QString& reason);
    void onDismFinished(const DiskCleanup::DismInfo& info);
    void onScanFinished();

    void onTargetStarted(int index, const QString& name);
    void onTargetFinished(int index, const DiskCleanup::CleanOutcome& outcome);
    void onCleanFinished();

private:
    void buildUi();
    void buildTargetRows();

    void setBusy(bool busy, const QString& note = QString());
    void updateSummary();
    void refreshRow(int index);
    void refreshDismLabels();

    // ---- 数据 ----
    QList<DiskCleanup::Target> m_targets;
    DiskCleanup::DismInfo      m_dism;
    bool m_scanned   = false;
    bool m_cleaning  = false;
    bool m_scanStarted = false;   // 首次显示时才自动扫描
    quint64 m_totalFreed = 0;

    QPointer<DiskCleanup::ScanWorker>  m_scan;
    QPointer<DiskCleanup::CleanWorker> m_clean;

    // ---- 每项一行 ----
    struct Row
    {
        QWidget*                      container = nullptr;
        fluent::basicinput::CheckBox* check     = nullptr;
        QLabel*                       sizeLabel = nullptr;
        QLabel*                       detailLabel = nullptr;
        QLabel*                       warnLabel = nullptr;   // 红字风险提示（可能为空）
    };
    QList<Row> m_rows;

    // ---- 控件 ----
    QWidget*                        m_content      = nullptr;
    QScrollArea*                    m_scroll       = nullptr;
    QWidget*                        m_scrollHost   = nullptr;
    QVBoxLayout*                    m_listLayout   = nullptr;
    QLabel*                         m_statusLabel  = nullptr;
    QLabel*                         m_summaryLabel = nullptr;
    QLabel*                         m_dismInfoLabel = nullptr;
    QLabel*                         m_resetBaseWarning = nullptr;
    fluent::basicinput::CheckBox*   m_resetBase    = nullptr;
    // 这两个指向 ContentDialog 命令栏里的按钮（清理 = 主按钮，扫描 = 次按钮）
    fluent::basicinput::Button*     m_scanButton   = nullptr;
    fluent::basicinput::Button*     m_cleanButton  = nullptr;
    fluent::basicinput::Button*     m_dismButton   = nullptr;
    bool m_dismAnalyzing = false;
};
