// =============================================================================
//  SlexionSetup - 安装程序主窗口
//  ----------------------------------------------------------------------------
//  【刻意无边框】
//    主程序曾经做过"无边框 + 自绘标题栏"，最后因为要接管全部原生窗口行为而回退。
//    这里不同：安装程序是**固定尺寸、无缩放**的对话框式窗口，只需要"能拖动"，
//    用 Qt 自己的鼠标事件改 geometry 即可，完全不碰 nativeEvent / WM_NCCALCSIZE，
//    因此不会重蹈覆辙（详见主程序 README 第 12 条）。
// =============================================================================
#pragma once

#include <QPoint>
#include <QString>
#include <QStringList>
#include <QWidget>

class QCheckBox;
class QCloseEvent;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QPaintEvent;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class StepRail;
class NeonProgressBar;
class InstallThread;
class UninstallThread;

class InstallerWindow : public QWidget
{
    Q_OBJECT

public:
    enum Mode
    {
        InstallMode,
        UninstallMode
    };

    explicit InstallerWindow(Mode mode,
                             const QString& presetDir = QString(),
                             bool presetAllUsers = false,
                             QWidget* parent = nullptr);
    ~InstallerWindow() override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onNext();
    void onBack();
    void onCancelOrClose();
    void onBrowse();
    void onElevate();
    void onScopeChanged();
    void onTick(int done, int total, const QString& detail);
    void onInstallCompleted(bool ok, const QString& error,
                            const QStringList& warnings, int files, qint64 bytes);
    void onUninstallCompleted(bool ok, int files, int leftovers);

private:
    // ---- 构建 ----
    void     buildUi();
    QWidget* buildChromeBar();
    QWidget* buildFooter();
    QWidget* buildWelcomePage();
    QWidget* buildOptionsPage();
    QWidget* buildProgressPage();
    QWidget* buildFinishPage();
    QWidget* buildUninstallConfirmPage();

    // ---- 逻辑 ----
    void    setPage(int page);
    void    updateFooter();
    void    updateScopeUi();
    void    updateSpaceHint();
    void    setBusy(bool busy);
    void    appendLog(const QString& line, const QString& color = QString());
    void    startInstall();
    void    startUninstall();
    void    showInlineError(const QString& text);
    QString defaultDirFor(bool allUsers) const;
    QString targetDir() const;
    bool    allUsersSelected() const;
    static bool elevated();

    // ---- 数据 ----
    Mode    m_mode;
    QString m_presetDir;
    bool    m_presetAllUsers;
    bool    m_scopeAllUsers;
    bool    m_busy = false;
    bool    m_finished = false;
    int     m_page = 0;

    bool   m_dragging = false;
    QPoint m_dragOffset;

    StepRail*       m_rail = nullptr;
    QStackedWidget* m_stack = nullptr;

    // 欢迎页
    QLabel* m_welcomeWarning = nullptr;

    // 选项页
    QLineEdit*   m_pathEdit = nullptr;
    QPushButton* m_scopeUser = nullptr;
    QPushButton* m_scopeAll = nullptr;
    QPushButton* m_btnElevate = nullptr;
    QCheckBox*   m_chkDesktop = nullptr;
    QCheckBox*   m_chkStartMenu = nullptr;
    QCheckBox*   m_chkLaunch = nullptr;
    QLabel*      m_spaceHint = nullptr;
    QLabel*      m_errorLabel = nullptr;

    // 进度页
    QLabel*          m_progressTitle = nullptr;
    QLabel*          m_percent = nullptr;
    QLabel*          m_currentFile = nullptr;
    NeonProgressBar* m_bar = nullptr;
    QPlainTextEdit*  m_log = nullptr;

    // 完成页
    QLabel*      m_finishTitle = nullptr;
    QLabel*      m_finishBody = nullptr;
    QPushButton* m_btnOpenDir = nullptr;

    // 卸载确认页
    QLabel*    m_uninstallPath = nullptr;
    QCheckBox* m_chkRemoveSettings = nullptr;
    QLabel*    m_uninstallNote = nullptr;
    QString    m_uninstallDir;      // 已登记的安装目录；空 = 没找到，按钮直接禁用

    // 底栏
    QPushButton* m_btnBack = nullptr;
    QPushButton* m_btnNext = nullptr;
    QPushButton* m_btnCancel = nullptr;
    QLabel*      m_footerStatus = nullptr;

    // 线程
    InstallThread*   m_installThread = nullptr;
    UninstallThread* m_uninstallThread = nullptr;

    int    m_installedFiles = 0;
    qint64 m_installedBytes = 0;
    QString m_installDir;          // 安装成功后的实际目录（完成页「打开目录」用）

    // 安装包自检结果（欢迎页展示真实文件数 / 体积）
    bool    m_pkgOk = false;
    QString m_pkgError;
    int     m_pkgFiles = 0;
    quint64 m_pkgBytes = 0;
};
