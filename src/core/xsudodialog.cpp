// =============================================================================
//  SlexionTools - XSudo 对话框 (xsudodialog.cpp)
// =============================================================================

#include "xsudodialog.h"

#include <FluentQt/FluentQt.h>

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QVBoxLayout>

XSudoDialog::XSudoDialog(QWidget* parent)
    : fluent::dialogs_flyouts::ContentDialog(parent)
{
    // ---- 浮层对话框壳（WinUI ContentDialog 模型）----
    // 它是 owning top-level 的子控件，不是独立窗口：没有系统标题栏、不能拖动，
    // 显示时自带遮罩，并且随主窗口一起缩放/居中。
    setTitle(QStringLiteral("XSudo"));
    setDragEnabled(false);
    setModal(true);
    setClosePolicy(fluent::dialogs_flyouts::Dialog::CloseOnEscape);

    setPrimaryButtonText(QStringLiteral("运行"));
    setCloseButtonText(QStringLiteral("关闭"));
    setDefaultButton(ContentDialog::Primary);

    // 任务栏 / Alt+Tab 里仍然显示一个名字（浮层对话框本身没有标题栏）
    setWindowTitle(QStringLiteral("XSudo - 身份切换启动器"));

    // ---- 内容容器（透明：底色与圆角由 ContentDialog 表面自己画）----
    auto* central = new QWidget;
    central->setObjectName(QStringLiteral("XSudoRoot"));
    central->setAutoFillBackground(false);
    central->setMinimumWidth(640);

    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(14);

    auto* subtitle = new QLabel(
        QStringLiteral("以指定身份启动程序。SYSTEM / TI 会在普通权限下请求一次 UAC 确认，"
                       "无需先手动以管理员身份运行 SlexionTools。"), central);
    subtitle->setWordWrap(true);
    subtitle->setObjectName(QStringLiteral("XSudoSubtitle"));
    root->addWidget(subtitle);

    // ---------------- 输入区 ----------------
    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(10);

    m_path = new fluent::textfields::LineEdit(central);
    m_path->setPlaceholderText(
        QStringLiteral("例如 C:\\Windows\\System32\\cmd.exe（支持引号、%VAR%、相对路径）"));
    auto* browse = new fluent::basicinput::Button(QStringLiteral("浏览…"), central);
    browse->setObjectName(QStringLiteral("XSudoBrowse"));
    browse->setFluentSize(fluent::basicinput::Button::Small);
    browse->setMaximumWidth(80);
    connect(browse, &fluent::basicinput::Button::clicked, this, &XSudoDialog::browse);

    auto* pathRow = new QHBoxLayout();
    pathRow->setSpacing(8);
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(browse);
    form->addRow(QStringLiteral("程序路径"), pathRow);

    m_args = new fluent::textfields::LineEdit(central);
    m_args->setPlaceholderText(QStringLiteral("例如 /c dir C:\\  （路径含空格请自行加引号）"));
    form->addRow(QStringLiteral("参数"), m_args);

    m_identity = new fluent::basicinput::ComboBox(central);
    for (int i = 0; i <= static_cast<int>(XSudo::Identity::TrustedInstallerFull); ++i) {
        m_identity->addItem(XSudo::identityName(static_cast<XSudo::Identity>(i)));
    }
    form->addRow(QStringLiteral("运行身份"), m_identity);

    m_hint = new QLabel(central);
    m_hint->setWordWrap(true);
    m_hint->setObjectName(QStringLiteral("XSudoHint"));
    form->addRow(QString(), m_hint);

    root->addLayout(form);

    // ---------------- 选项 ----------------
    auto* options = new QHBoxLayout();
    options->setSpacing(28);
    m_interactive = new fluent::basicinput::CheckBox(
        QStringLiteral("交互模式（显示窗口；控制台程序退出后保持窗口）"), central);
    m_interactive->setChecked(true);
    m_pause = new fluent::basicinput::CheckBox(
        QStringLiteral("完成后暂停（显示退出码并等待确认）"), central);
    options->addWidget(m_interactive);
    options->addWidget(m_pause);
    root->addLayout(options);

    // ---------------- 结果 ----------------
    auto* line = new fluent::layout::Divider(Qt::Horizontal, central);
    line->setObjectName(QStringLiteral("XSudoSeparator"));
    root->addWidget(line);

    m_result = new QLabel(QStringLiteral("尚未执行。"), central);
    m_result->setWordWrap(true);
    m_result->setObjectName(QStringLiteral("XSudoResult"));
    m_result->setMinimumHeight(56);
    m_result->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    root->addWidget(m_result, 1);

    setContent(central);

    // ---- 命令按钮：运行 / 关闭 全部交给 ContentDialog 的命令栏 ----
    const auto dialogButtons = findChildren<fluent::basicinput::Button*>();
    for (fluent::basicinput::Button* b : dialogButtons) {
        if (b->text() == QStringLiteral("运行"))
            m_run = b;
    }
    connect(this, &ContentDialog::primaryButtonClicked, this, &XSudoDialog::run);
    connect(this, &ContentDialog::closeButtonClicked, this,
            [this] { reject(); });

    connect(m_identity, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &XSudoDialog::onIdentityChanged);

    onIdentityChanged(0);
}

void XSudoDialog::onThemeUpdated()
{
    fluent::dialogs_flyouts::ContentDialog::onThemeUpdated();

    // 内容区透明，底色由 ContentDialog 表面绘制，这里只需要刷结果文字这类局部颜色。
    if (m_result) {
        const auto& c =
            fluent::ThemeRegistry::instance().colors(fluent::FluentElement::currentTheme());
        QPalette p = m_result->palette();
        p.setColor(QPalette::WindowText, c.textSecondary);
        m_result->setPalette(p);
    }
}

void XSudoDialog::browse()
{
    const QString start = m_path->text().isEmpty()
                              ? QDir::homePath()
                              : QFileInfo(m_path->text()).absolutePath();
    const QString picked = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要启动的程序"), start,
        QStringLiteral("可执行文件 (*.exe *.bat *.cmd);;所有文件 (*.*)"));
    if (!picked.isEmpty())
        m_path->setText(QDir::toNativeSeparators(picked));
}

void XSudoDialog::onIdentityChanged(int index)
{
    const auto id = static_cast<XSudo::Identity>(index);
    m_hint->setText(XSudo::identityHint(id));
    // 降权本身就是非交互语义有限，但保留开关，让用户自己决定窗口是否可见。
    m_pause->setEnabled(true);
}

void XSudoDialog::run()
{
    XSudo::Options o;
    o.exe         = XSudo::normalizeExePath(m_path->text());
    o.args        = m_args->text();
    o.identity    = static_cast<XSudo::Identity>(m_identity->currentIndex());
    o.interactive = m_interactive->isChecked();
    o.pauseAfterFinish = m_pause->isChecked();

    if (o.exe.isEmpty()) {
        m_result->setText(QStringLiteral("请先填写程序路径。"));
        return;
    }
    if (!QFileInfo(o.exe).isFile()) {
        m_result->setText(QStringLiteral("程序不存在或不是文件：%1").arg(o.exe));
        return;
    }

    m_result->setText(QStringLiteral("正在启动…"));
    if (m_run)
        m_run->setEnabled(false);
    const XSudo::Result r = XSudo::launch(o);
    if (m_run)
        m_run->setEnabled(true);

    if (r.cancelled) {
        m_result->setText(r.message);
        return;
    }
    if (!r.ok) {
        m_result->setText(QStringLiteral("失败：%1").arg(r.message));
        return;
    }
    m_result->setText(r.message);
}
