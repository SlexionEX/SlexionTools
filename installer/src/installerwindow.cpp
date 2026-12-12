#include "installerwindow.h"

#include "installthread.h"
#include "neonwidgets.h"
#include "sxpackage.h"
#include "sysutil.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QIcon>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRadialGradient>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <QStyle>

#include <cstdlib>

namespace {

const QColor kCyan    (0x00, 0xF0, 0xFF);
const QColor kMagenta (0xFF, 0x2D, 0x95);

const int kWindowWidth  = 880;
const int kWindowHeight = 566;
const int kChromeHeight = 46;
const int kFooterHeight = 64;
const int kRailWidth    = 212;

QString mbText(quint64 bytes)
{
    return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
}

// 切换样式类（objectName 变了之后必须重新 polish，否则 QSS 不生效）
void setStyleClass(QWidget* w, const char* name)
{
    w->setObjectName(QString::fromLatin1(name));
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

// 完成页的发光对勾：QSS 画不出外发光，这里自绘一个
class GlowCheck : public QWidget
{
public:
    explicit GlowCheck(QWidget* parent = nullptr) : QWidget(parent)
    {
        setFixedSize(62, 62);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QPointF c(width() / 2.0, height() / 2.0);

        QRadialGradient halo(c, 30);
        halo.setColorAt(0.0, QColor(0, 240, 255, 90));
        halo.setColorAt(1.0, QColor(0, 240, 255, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(c, 30, 30);

        p.setPen(QPen(QColor(0, 240, 255, 120), 1.2));
        p.setBrush(QColor(0, 240, 255, 26));
        p.drawEllipse(c, 21, 21);

        QPainterPath path;
        path.moveTo(c.x() - 9, c.y() + 1);
        path.lineTo(c.x() - 2, c.y() + 8);
        path.lineTo(c.x() + 10, c.y() - 7);

        p.setPen(QPen(QColor(255, 255, 255, 60), 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);

        p.setPen(QPen(kCyan, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
};

// 欢迎页的信息小卡
QFrame* makeInfoCard(const QString& key, const QString& value, QWidget* parent)
{
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("InfoCard"));
    card->setMinimumHeight(58);

    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(12, 9, 12, 9);
    v->setSpacing(3);

    auto* k = new QLabel(key, card);
    k->setObjectName(QStringLiteral("InfoKey"));
    auto* val = new QLabel(value, card);
    val->setObjectName(QStringLiteral("InfoValue"));

    v->addWidget(k);
    v->addWidget(val);
    return card;
}

} // namespace

// =============================================================================
//  构造
// =============================================================================
InstallerWindow::InstallerWindow(Mode mode,
                                 const QString& presetDir,
                                 bool presetAllUsers,
                                 QWidget* parent)
    : QWidget(parent)
    , m_mode(mode)
    , m_presetDir(presetDir)
    , m_presetAllUsers(presetAllUsers)
    , m_scopeAllUsers(presetAllUsers)
{
    setWindowTitle(m_mode == InstallMode ? QStringLiteral("SlexionTools 安装程序")
                                         : QStringLiteral("SlexionTools 卸载"));
    setWindowIcon(QIcon(QStringLiteral(":/img/logo_256.png")));
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setFixedSize(kWindowWidth, kWindowHeight);
    setObjectName(QStringLiteral("SetupRoot"));

    // 安装包自检：只读，用于在欢迎页显示真实的文件数与体积
    if (m_mode == InstallMode) {
        SxPackage pkg;
        QString err;
        m_pkgOk = pkg.open(SxSys::exePath(), &err);
        if (m_pkgOk) {
            m_pkgFiles = pkg.fileCount();
            m_pkgBytes = pkg.totalRawBytes();
        } else {
            m_pkgError = err;
        }
    }

    buildUi();

    // 已安装检测
    if (m_mode == InstallMode) {
        bool previousAllUsers = false;
        const QString previous = SxSys::installedDir(&previousAllUsers);
        if (!previous.isEmpty()) {
            m_welcomeWarning->setText(
                QStringLiteral("检测到已安装的版本：%1\n"
                               "继续安装会覆盖同名文件，用户设置（界面字号等）会保留。")
                    .arg(QDir::toNativeSeparators(previous)));
            m_welcomeWarning->setVisible(true);
            if (m_presetDir.isEmpty()) {
                m_pathEdit->setText(previous);
                m_scopeAllUsers = previousAllUsers;
            }
        }
    } else {
        bool previousAllUsers = false;
        QString dir = m_presetDir;
        if (dir.isEmpty())
            dir = SxSys::installedDir(&previousAllUsers);
        m_uninstallDir = dir;
        if (dir.isEmpty()) {
            m_uninstallNote->setText(
                QStringLiteral("未在系统中找到 SlexionTools 的安装登记。\n"
                               "如果程序是绿色版（未通过安装程序安装），请直接删除其目录。"));
            // 留空会让「安装目录」标题下面出现一块不明所以的空白，明确写出来更好
            m_uninstallPath->setText(QStringLiteral("（未登记）"));
        } else {
            m_uninstallPath->setText(QDir::toNativeSeparators(dir));
        }
    }

    if (m_pathEdit && m_pathEdit->text().isEmpty())
        m_pathEdit->setText(defaultDirFor(m_scopeAllUsers));

    updateScopeUi();
    updateSpaceHint();
    setPage(0);
}

InstallerWindow::~InstallerWindow()
{
    if (m_installThread) {
        m_installThread->cancel();
        m_installThread->wait(5000);
    }
    if (m_uninstallThread) {
        m_uninstallThread->cancel();
        m_uninstallThread->wait(5000);
    }
}

// =============================================================================
//  外观：底色 / 网格 / 角标
// =============================================================================
void InstallerWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    QLinearGradient bg(0, 0, width() * 0.45, height());
    bg.setColorAt(0.0, QColor(0x07, 0x0C, 0x18));
    bg.setColorAt(0.55, QColor(0x05, 0x07, 0x0F));
    bg.setColorAt(1.0, QColor(0x0A, 0x06, 0x16));
    p.fillRect(rect(), bg);

    // 细网格（赛博朋克底纹）
    p.setPen(QPen(QColor(0, 240, 255, 9), 1));
    for (int x = 0; x < width(); x += 32)
        p.drawLine(x, 0, x, height());
    for (int y = 0; y < height(); y += 32)
        p.drawLine(0, y, width(), y);

    // 两团辉光：左上青、右下洋红
    QRadialGradient cyanGlow(QPointF(140, 30), 420);
    cyanGlow.setColorAt(0.0, QColor(0, 240, 255, 26));
    cyanGlow.setColorAt(1.0, QColor(0, 240, 255, 0));
    p.fillRect(rect(), cyanGlow);

    QRadialGradient magentaGlow(QPointF(width() - 40.0, height() - 20.0), 360);
    magentaGlow.setColorAt(0.0, QColor(255, 45, 149, 20));
    magentaGlow.setColorAt(1.0, QColor(255, 45, 149, 0));
    p.fillRect(rect(), magentaGlow);

    // 外描边
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 240, 255, 60), 1));
    p.drawRect(QRectF(0.5, 0.5, width() - 1.0, height() - 1.0));

    // 四角 L 形角标
    const qreal L = 26.0;
    const qreal m = 3.0;
    QPen cornerPen(QColor(0, 240, 255, 190), 1.6);
    cornerPen.setCapStyle(Qt::FlatCap);
    p.setPen(cornerPen);
    // 左上
    p.drawLine(QPointF(m, m + L), QPointF(m, m));
    p.drawLine(QPointF(m, m), QPointF(m + L, m));
    // 右上
    p.drawLine(QPointF(width() - m - L, m), QPointF(width() - m, m));
    p.drawLine(QPointF(width() - m, m), QPointF(width() - m, m + L));
    // 右下
    p.drawLine(QPointF(width() - m, height() - m - L), QPointF(width() - m, height() - m));
    p.drawLine(QPointF(width() - m, height() - m), QPointF(width() - m - L, height() - m));
    // 左下
    p.drawLine(QPointF(m + L, height() - m), QPointF(m, height() - m));
    p.drawLine(QPointF(m, height() - m), QPointF(m, height() - m - L));

    // 标题栏下方的霓虹分隔线（左浓右淡）
    QLinearGradient line(0, 0, width(), 0);
    line.setColorAt(0.0, QColor(0, 240, 255, 150));
    line.setColorAt(0.45, QColor(0, 240, 255, 30));
    line.setColorAt(1.0, QColor(255, 45, 149, 60));
    p.setPen(QPen(QBrush(line), 1));
    p.drawLine(0, kChromeHeight, width(), kChromeHeight);
}

// =============================================================================
//  无边框拖动
// =============================================================================
void InstallerWindow::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && event->position().y() < kChromeHeight) {
        m_dragging   = true;
        m_dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void InstallerWindow::mouseMoveEvent(QMouseEvent* event)
{
    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - m_dragOffset);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void InstallerWindow::mouseReleaseEvent(QMouseEvent* event)
{
    m_dragging = false;
    QWidget::mouseReleaseEvent(event);
}

void InstallerWindow::closeEvent(QCloseEvent* event)
{
    if (m_busy) {
        // 安装/卸载进行中：先请求取消，等任务在文件边界退出后由完成回调关窗。
        // 直接退出会留下"写了一半"的目录，比明确报错更难收拾。
        if (m_installThread)
            m_installThread->cancel();
        if (m_uninstallThread)
            m_uninstallThread->cancel();
        m_footerStatus->setText(QStringLiteral("SYS // 正在取消…"));
        event->ignore();
        return;
    }
    event->accept();
}

// =============================================================================
//  界面构建
// =============================================================================
void InstallerWindow::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addWidget(buildChromeBar());

    auto* body = new QWidget(this);
    auto* bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    m_rail = new StepRail(body);
    if (m_mode == InstallMode) {
        m_rail->setSteps({
            { QStringLiteral("01"), QStringLiteral("欢迎"),   QStringLiteral("安装前须知") },
            { QStringLiteral("02"), QStringLiteral("安装选项"), QStringLiteral("位置与快捷方式") },
            { QStringLiteral("03"), QStringLiteral("正在安装"), QStringLiteral("释放文件") },
            { QStringLiteral("04"), QStringLiteral("完成"),   QStringLiteral("可以开始使用") },
        });
    } else {
        m_rail->setSteps({
            { QStringLiteral("01"), QStringLiteral("确认"),   QStringLiteral("选择要移除的内容") },
            { QStringLiteral("02"), QStringLiteral("正在卸载"), QStringLiteral("删除文件与登记") },
            { QStringLiteral("03"), QStringLiteral("完成"),   QStringLiteral("已清理") },
        });
    }

    auto* railWrap = new QWidget(body);
    railWrap->setFixedWidth(kRailWidth);
    auto* railLayout = new QVBoxLayout(railWrap);
    railLayout->setContentsMargins(18, 26, 0, 18);
    railLayout->setSpacing(0);
    railLayout->addWidget(m_rail);
    railLayout->addStretch(1);

    m_stack = new QStackedWidget(body);
    m_stack->setContentsMargins(0, 0, 0, 0);

    if (m_mode == InstallMode) {
        m_stack->addWidget(buildWelcomePage());     // 0
        m_stack->addWidget(buildOptionsPage());     // 1
        m_stack->addWidget(buildProgressPage());    // 2
        m_stack->addWidget(buildFinishPage());      // 3
    } else {
        m_stack->addWidget(buildUninstallConfirmPage());   // 0
        m_stack->addWidget(buildProgressPage());           // 1
        m_stack->addWidget(buildFinishPage());             // 2
    }

    bodyLayout->addWidget(railWrap);
    bodyLayout->addWidget(m_stack, 1);

    root->addWidget(body, 1);
    root->addWidget(buildFooter());
}

QWidget* InstallerWindow::buildChromeBar()
{
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("ChromeBar"));
    bar->setFixedHeight(kChromeHeight);

    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(16, 8, 8, 8);
    h->setSpacing(10);

    auto* logo = new QLabel(bar);
    const QPixmap mark(QStringLiteral(":/img/logo_64.png"));
    logo->setPixmap(mark.scaled(24, 24, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    logo->setFixedSize(24, 24);

    auto* title = new QLabel(QStringLiteral("SLEXION // SETUP"), bar);
    title->setObjectName(QStringLiteral("BrandTitle"));

    auto* meta = new QLabel(m_mode == InstallMode
                                ? QStringLiteral("v0.3.0  ·  NEON NOIR")
                                : QStringLiteral("UNINSTALL  ·  v0.3.0"),
                            bar);
    meta->setObjectName(QStringLiteral("BrandMeta"));

    auto* minimize = new QPushButton(QStringLiteral("—"), bar);
    minimize->setObjectName(QStringLiteral("ChromeButton"));
    minimize->setCursor(Qt::PointingHandCursor);
    connect(minimize, &QPushButton::clicked, this, &QWidget::showMinimized);

    auto* close = new QPushButton(QStringLiteral("✕"), bar);
    close->setObjectName(QStringLiteral("ChromeClose"));
    close->setCursor(Qt::PointingHandCursor);
    connect(close, &QPushButton::clicked, this, &QWidget::close);

    h->addWidget(logo);
    h->addWidget(title);
    h->addSpacing(6);
    h->addWidget(meta);
    h->addStretch(1);
    h->addWidget(minimize);
    h->addWidget(close);
    return bar;
}

QWidget* InstallerWindow::buildFooter()
{
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("FooterBar"));
    bar->setFixedHeight(kFooterHeight);

    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(20, 0, 18, 0);
    h->setSpacing(10);

    m_footerStatus = new QLabel(QStringLiteral("SYS // READY"), bar);
    m_footerStatus->setObjectName(QStringLiteral("FooterStatus"));

    m_btnCancel = new QPushButton(QStringLiteral("取消"), bar);
    m_btnCancel->setObjectName(QStringLiteral("Ghost"));
    m_btnCancel->setCursor(Qt::PointingHandCursor);
    connect(m_btnCancel, &QPushButton::clicked, this, &InstallerWindow::onCancelOrClose);

    m_btnBack = new QPushButton(QStringLiteral("上一步"), bar);
    m_btnBack->setObjectName(QStringLiteral("Ghost"));
    m_btnBack->setCursor(Qt::PointingHandCursor);
    connect(m_btnBack, &QPushButton::clicked, this, &InstallerWindow::onBack);

    m_btnNext = new QPushButton(QStringLiteral("下一步"), bar);
    m_btnNext->setObjectName(QStringLiteral("Primary"));
    m_btnNext->setCursor(Qt::PointingHandCursor);
    m_btnNext->setDefault(true);
    connect(m_btnNext, &QPushButton::clicked, this, &InstallerWindow::onNext);

    h->addWidget(m_footerStatus);
    h->addStretch(1);
    h->addWidget(m_btnCancel);
    h->addWidget(m_btnBack);
    h->addWidget(m_btnNext);
    return bar;
}

QWidget* InstallerWindow::buildWelcomePage()
{
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(30, 26, 34, 18);
    v->setSpacing(14);

    // ---- 标题行：图标 + 名称 ----
    auto* head = new QHBoxLayout;
    head->setSpacing(16);

    auto* big = new QLabel(page);
    const QPixmap logo(QStringLiteral(":/img/logo_256.png"));
    big->setPixmap(logo.scaled(76, 76, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    big->setFixedSize(76, 76);

    auto* textCol = new QVBoxLayout;
    textCol->setSpacing(4);
    auto* title = new QLabel(QStringLiteral("安装 SlexionTools"), page);
    title->setObjectName(QStringLiteral("PageTitle"));
    auto* sub = new QLabel(QStringLiteral("Windows 10 / 11 调优工具  ·  赛博朋克界面  ·  v0.3.0"), page);
    sub->setObjectName(QStringLiteral("PageSubtitle"));
    textCol->addStretch(1);
    textCol->addWidget(title);
    textCol->addWidget(sub);
    textCol->addStretch(1);

    head->addWidget(big);
    head->addLayout(textCol, 1);

    auto* divider = new QFrame(page);
    divider->setObjectName(QStringLiteral("Divider"));
    divider->setFrameShape(QFrame::HLine);

    // ---- 规格卡 ----
    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    cards->addWidget(makeInfoCard(QStringLiteral("FILES"),
                                  m_pkgOk ? QString::number(m_pkgFiles) : QStringLiteral("—"),
                                  page));
    cards->addWidget(makeInfoCard(QStringLiteral("SIZE"),
                                  m_pkgOk ? mbText(m_pkgBytes) : QStringLiteral("—"),
                                  page));
    cards->addWidget(makeInfoCard(QStringLiteral("SCOPE"),
                                  m_scopeAllUsers ? QStringLiteral("所有用户") : QStringLiteral("当前用户"),
                                  page));

    auto* body = new QLabel(page);
    body->setObjectName(QStringLiteral("Body"));
    body->setWordWrap(true);
    body->setText(QStringLiteral(
        "安装包内已包含完整的 Qt 运行库，装完即可运行，不需要额外安装任何组件。\n"
        "主程序会修改 Windows 注册表并提供「还原默认」，但任何高风险写入都会先自动导出 "
        ".reg 备份到「文档\\SlexionTools-backups」。"));

    auto* note = new QLabel(page);
    note->setObjectName(QStringLiteral("Note"));
    note->setWordWrap(true);
    note->setText(QStringLiteral(
        "建议：首次使用前创建系统还原点。若在虚拟机中测试，先打完快照再操作。"));

    v->addLayout(head);
    v->addWidget(divider);
    v->addLayout(cards);
    v->addWidget(body);
    v->addStretch(1);

    if (!m_pkgOk) {
        auto* err = new QLabel(QStringLiteral("安装数据不可用：%1").arg(m_pkgError), page);
        err->setObjectName(QStringLiteral("Warning"));
        err->setWordWrap(true);
        v->addWidget(err);
    }

    m_welcomeWarning = new QLabel(page);
    m_welcomeWarning->setObjectName(QStringLiteral("Warning"));
    m_welcomeWarning->setWordWrap(true);
    m_welcomeWarning->setVisible(false);
    v->addWidget(m_welcomeWarning);

    v->addWidget(note);
    return page;
}

QWidget* InstallerWindow::buildOptionsPage()
{
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(30, 26, 34, 18);
    v->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("选择安装选项"), page);
    title->setObjectName(QStringLiteral("PageTitle"));
    auto* sub = new QLabel(QStringLiteral("默认安装到当前用户目录，无需管理员权限。"), page);
    sub->setObjectName(QStringLiteral("PageSubtitle"));

    // ---- 路径 ----
    auto* pathLabel = new QLabel(QStringLiteral("安装位置"), page);
    pathLabel->setObjectName(QStringLiteral("Muted"));

    auto* pathRow = new QHBoxLayout;
    pathRow->setSpacing(8);
    m_pathEdit = new QLineEdit(page);
    m_pathEdit->setObjectName(QStringLiteral("PathEdit"));
    m_pathEdit->setMinimumHeight(36);
    auto* browse = new QPushButton(QStringLiteral("浏览…"), page);
    browse->setObjectName(QStringLiteral("Ghost"));
    browse->setCursor(Qt::PointingHandCursor);
    browse->setMinimumHeight(36);
    connect(browse, &QPushButton::clicked, this, &InstallerWindow::onBrowse);
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browse);

    // ---- 范围 ----
    auto* scopeLabel = new QLabel(QStringLiteral("安装范围"), page);
    scopeLabel->setObjectName(QStringLiteral("Muted"));

    m_scopeUser = new QPushButton(QStringLiteral("仅当前用户  ·  无需管理员"), page);
    m_scopeUser->setObjectName(QStringLiteral("ScopeButton"));
    m_scopeUser->setCheckable(true);
    m_scopeUser->setCursor(Qt::PointingHandCursor);
    m_scopeUser->setMinimumHeight(36);

    m_scopeAll = new QPushButton(QStringLiteral("所有用户  ·  需要管理员"), page);
    m_scopeAll->setObjectName(QStringLiteral("ScopeButton"));
    m_scopeAll->setCheckable(true);
    m_scopeAll->setCursor(Qt::PointingHandCursor);
    m_scopeAll->setMinimumHeight(36);

    auto* scopeRow = new QHBoxLayout;
    scopeRow->setSpacing(8);
    scopeRow->addWidget(m_scopeUser, 1);
    scopeRow->addWidget(m_scopeAll, 1);

    m_btnElevate = new QPushButton(QStringLiteral("以管理员身份重新启动"), page);
    m_btnElevate->setObjectName(QStringLiteral("Ghost"));
    m_btnElevate->setCursor(Qt::PointingHandCursor);
    m_btnElevate->setMinimumHeight(32);
    connect(m_btnElevate, &QPushButton::clicked, this, &InstallerWindow::onElevate);

    connect(m_scopeUser, &QPushButton::clicked, this, &InstallerWindow::onScopeChanged);
    connect(m_scopeAll, &QPushButton::clicked, this, &InstallerWindow::onScopeChanged);

    // ---- 附加任务 ----
    auto* taskLabel = new QLabel(QStringLiteral("附加任务"), page);
    taskLabel->setObjectName(QStringLiteral("Muted"));

    m_chkDesktop = new QCheckBox(QStringLiteral("创建桌面快捷方式"), page);
    m_chkDesktop->setChecked(true);
    m_chkStartMenu = new QCheckBox(QStringLiteral("创建开始菜单快捷方式"), page);
    m_chkStartMenu->setChecked(true);
    m_chkLaunch = new QCheckBox(QStringLiteral("安装完成后启动 SlexionTools"), page);
    m_chkLaunch->setChecked(true);

    // ---- 提示与错误 ----
    m_spaceHint = new QLabel(page);
    m_spaceHint->setObjectName(QStringLiteral("Mono"));

    m_errorLabel = new QLabel(page);
    m_errorLabel->setObjectName(QStringLiteral("Warning"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setVisible(false);

    v->addWidget(title);
    v->addWidget(sub);
    v->addSpacing(4);
    v->addWidget(pathLabel);
    v->addLayout(pathRow);
    v->addWidget(scopeLabel);
    v->addLayout(scopeRow);
    v->addWidget(m_btnElevate);
    v->addWidget(taskLabel);
    v->addWidget(m_chkDesktop);
    v->addWidget(m_chkStartMenu);
    v->addWidget(m_chkLaunch);
    v->addStretch(1);
    v->addWidget(m_spaceHint);
    v->addWidget(m_errorLabel);
    return page;
}

QWidget* InstallerWindow::buildProgressPage()
{
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(30, 26, 34, 18);
    v->setSpacing(10);

    m_progressTitle = new QLabel(m_mode == InstallMode ? QStringLiteral("正在安装")
                                                       : QStringLiteral("正在卸载"), page);
    m_progressTitle->setObjectName(QStringLiteral("PageTitle"));

    auto* sub = new QLabel(QStringLiteral("请保持窗口开启。解包全部离线完成，不会访问网络。"), page);
    sub->setObjectName(QStringLiteral("PageSubtitle"));

    auto* row = new QHBoxLayout;
    m_percent = new QLabel(QStringLiteral("0%"), page);
    m_percent->setObjectName(QStringLiteral("Percent"));
    m_currentFile = new QLabel(QStringLiteral("准备中…"), page);
    m_currentFile->setObjectName(QStringLiteral("CurrentFile"));
    m_currentFile->setAlignment(Qt::AlignRight | Qt::AlignBottom);
    row->addWidget(m_percent);
    row->addStretch(1);
    row->addWidget(m_currentFile, 1);

    m_bar = new NeonProgressBar(page);

    m_log = new QPlainTextEdit(page);
    m_log->setObjectName(QStringLiteral("LogView"));
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(600);
    m_log->setLineWrapMode(QPlainTextEdit::NoWrap);

    v->addWidget(m_progressTitle);
    v->addWidget(sub);
    v->addSpacing(6);
    v->addLayout(row);
    v->addWidget(m_bar);
    v->addSpacing(6);
    v->addWidget(m_log, 1);
    return page;
}

QWidget* InstallerWindow::buildFinishPage()
{
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(30, 26, 34, 18);
    v->setSpacing(12);

    auto* mark = new GlowCheck(page);
    m_finishTitle = new QLabel(page);
    m_finishTitle->setObjectName(QStringLiteral("PageTitle"));
    m_finishBody = new QLabel(page);
    m_finishBody->setObjectName(QStringLiteral("Body"));
    m_finishBody->setWordWrap(true);

    m_btnOpenDir = new QPushButton(QStringLiteral("打开安装目录"), page);
    m_btnOpenDir->setObjectName(QStringLiteral("Ghost"));
    m_btnOpenDir->setCursor(Qt::PointingHandCursor);
    m_btnOpenDir->setMinimumWidth(120);
    connect(m_btnOpenDir, &QPushButton::clicked, this, [this]() {
        const QString dir = m_installDir.isEmpty() ? targetDir() : m_installDir;
        if (!dir.isEmpty())
            QProcess::startDetached(QStringLiteral("explorer.exe"),
                                    { QDir::toNativeSeparators(dir) });
    });

    auto* code = new QLabel(page);
    code->setObjectName(QStringLiteral("Mono"));
    code->setText(QStringLiteral("// SLEXIONTOOLS · WINDOWS 10 / 11 TUNING TOOL"));

    v->addStretch(1);
    v->addWidget(mark, 0, Qt::AlignLeft);
    v->addWidget(m_finishTitle);
    v->addWidget(m_finishBody);
    v->addSpacing(6);
    v->addWidget(m_btnOpenDir, 0, Qt::AlignLeft);
    v->addStretch(2);
    v->addWidget(code);
    return page;
}

QWidget* InstallerWindow::buildUninstallConfirmPage()
{
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(30, 26, 34, 18);
    v->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("卸载 SlexionTools"), page);
    title->setObjectName(QStringLiteral("PageTitle"));
    auto* sub = new QLabel(QStringLiteral("将删除程序文件、快捷方式与卸载登记。"), page);
    sub->setObjectName(QStringLiteral("PageSubtitle"));

    auto* pathLabel = new QLabel(QStringLiteral("安装目录"), page);
    pathLabel->setObjectName(QStringLiteral("Muted"));

    m_uninstallPath = new QLabel(page);
    m_uninstallPath->setObjectName(QStringLiteral("Mono"));
    m_uninstallPath->setWordWrap(true);

    m_chkRemoveSettings = new QCheckBox(QStringLiteral("同时删除用户设置（界面字号等）"), page);
    m_chkRemoveSettings->setChecked(true);

    m_uninstallNote = new QLabel(page);
    m_uninstallNote->setObjectName(QStringLiteral("Note"));
    m_uninstallNote->setWordWrap(true);
    m_uninstallNote->setText(QStringLiteral(
        "已修改的注册表调优项不会自动还原 —— 如需还原，请在卸载前先用主程序的"
        "「还原默认」逐项恢复，或导入「文档\\SlexionTools-backups」里的 .reg 备份。"));

    v->addWidget(title);
    v->addWidget(sub);
    v->addSpacing(6);
    v->addWidget(pathLabel);
    v->addWidget(m_uninstallPath);
    v->addSpacing(4);
    v->addWidget(m_chkRemoveSettings);
    v->addWidget(m_uninstallNote);
    v->addStretch(1);
    return page;
}

// =============================================================================
//  页面与状态
// =============================================================================
void InstallerWindow::setPage(int page)
{
    m_page = page;
    m_stack->setCurrentIndex(page);
    m_rail->setActive(page);
    updateFooter();
    updateSpaceHint();
}

void InstallerWindow::updateFooter()
{
    const bool install = (m_mode == InstallMode);

    m_btnBack->setVisible(!m_busy && m_page == 1 && install);
    m_btnCancel->setVisible(m_page != (install ? 3 : 2));

    // 每次重算都先恢复成"可用"，再由具体分支按需禁用 ——
    // 否则从进度页失败返回上一步后，按钮会永久停在禁用态。
    m_btnNext->setEnabled(!m_busy);
    setStyleClass(m_btnNext, "Primary");

    if (install) {
        switch (m_page) {
        case 0: m_btnNext->setText(QStringLiteral("下一步")); break;
        case 1: m_btnNext->setText(QStringLiteral("开始安装")); break;
        case 2:
            m_btnNext->setText(m_busy ? QStringLiteral("安装中…") : QStringLiteral("已中止"));
            m_btnNext->setEnabled(false);
            break;
        default: m_btnNext->setText(QStringLiteral("完成")); break;
        }
    } else {
        switch (m_page) {
        case 0:
            m_btnNext->setText(QStringLiteral("卸载"));
            setStyleClass(m_btnNext, "Danger");
            // 没找到安装目录时直接禁用：否则点下去什么都不发生，
            // 而卸载模式又没有就地错误标签可以把原因写出来。
            m_btnNext->setEnabled(!m_uninstallDir.isEmpty() && QFileInfo(m_uninstallDir).isDir());
            break;
        case 1:
            m_btnNext->setText(QStringLiteral("卸载中…"));
            m_btnNext->setEnabled(false);
            setStyleClass(m_btnNext, "Primary");
            break;
        default:
            m_btnNext->setText(QStringLiteral("关闭"));
            break;
        }
    }

    if (!m_busy && m_footerStatus)
        m_footerStatus->setText(elevated() ? QStringLiteral("SYS // ADMIN")
                                           : QStringLiteral("SYS // USER"));
}

void InstallerWindow::updateScopeUi()
{
    if (!m_scopeUser)
        return;

    m_scopeUser->setChecked(!m_scopeAllUsers);
    m_scopeAll->setChecked(m_scopeAllUsers);

    const bool needAdmin = m_scopeAllUsers && !elevated();
    m_btnElevate->setVisible(needAdmin);

    if (needAdmin) {
        m_btnElevate->setText(QStringLiteral("以管理员身份重新启动  ▸"));
        showInlineError(QStringLiteral(
            "安装到 Program Files 需要管理员权限。点上面的按钮重启后会自动带过来已选的选项。"));
    } else if (m_errorLabel) {
        m_errorLabel->setVisible(false);
    }
}

void InstallerWindow::updateSpaceHint()
{
    if (!m_spaceHint || !m_pathEdit)
        return;

    const QString dir = m_pathEdit->text().trimmed();
    if (dir.isEmpty()) {
        m_spaceHint->clear();
        return;
    }

    const qint64 free = SxSys::freeBytes(QDir::fromNativeSeparators(dir));
    if (free < 0) {
        m_spaceHint->setText(QStringLiteral("SPACE // 无法读取目标磁盘剩余空间"));
        return;
    }

    const quint64 need = m_pkgOk ? m_pkgBytes : 0;
    m_spaceHint->setText(QStringLiteral("SPACE // 目标磁盘可用 %1  ·  需要 %2")
                             .arg(mbText(static_cast<quint64>(free)),
                                  need ? mbText(need) : QStringLiteral("—")));
}

void InstallerWindow::showInlineError(const QString& text)
{
    if (!m_errorLabel)
        return;
    m_errorLabel->setText(text);
    m_errorLabel->setVisible(!text.isEmpty());
}

QString InstallerWindow::defaultDirFor(bool allUsers) const
{
    if (allUsers)
        return QDir::toNativeSeparators(
            QDir(SxSys::programFilesDir()).filePath(QStringLiteral("SlexionTools")));
    return QDir::toNativeSeparators(
        QDir(SxSys::localAppDataDir())
            .filePath(QStringLiteral("Programs/SlexionTools")));
}

QString InstallerWindow::targetDir() const
{
    return m_pathEdit ? QDir::cleanPath(QDir::fromNativeSeparators(m_pathEdit->text().trimmed()))
                      : QString();
}

bool InstallerWindow::allUsersSelected() const
{
    return m_scopeAllUsers;
}

bool InstallerWindow::elevated()
{
    return SxSys::isElevated();
}

// =============================================================================
//  交互
// =============================================================================
void InstallerWindow::onScopeChanged()
{
    const bool all = m_scopeAll->isChecked();
    if (all == m_scopeAllUsers)
        return;

    // 只有当前路径还是"上一个范围的默认值"时才替换，
    // 用户手工填过的路径不去覆盖。
    const QString oldDefault = defaultDirFor(m_scopeAllUsers);
    if (QDir::cleanPath(QDir::fromNativeSeparators(m_pathEdit->text().trimmed()))
        == QDir::cleanPath(QDir::fromNativeSeparators(oldDefault))) {
        m_pathEdit->setText(defaultDirFor(all));
    }

    m_scopeAllUsers = all;
    updateScopeUi();
    updateSpaceHint();
}

void InstallerWindow::onBrowse()
{
    const QString start = QDir::fromNativeSeparators(m_pathEdit->text().trimmed());
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择安装位置"), start,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!dir.isEmpty()) {
        m_pathEdit->setText(QDir::toNativeSeparators(dir));
        updateSpaceHint();
        showInlineError(QString());
    }
}

void InstallerWindow::onElevate()
{
    QStringList args;
    args << QStringLiteral("--dir") << m_pathEdit->text().trimmed()
         << QStringLiteral("--all-users");
    if (m_chkDesktop && !m_chkDesktop->isChecked())
        args << QStringLiteral("--no-desktop");
    if (m_chkStartMenu && !m_chkStartMenu->isChecked())
        args << QStringLiteral("--no-startmenu");

    QString error;
    if (SxSys::relaunchElevated(args, &error))
        ::exit(0);          // 新进程已起来，当前实例立即退出
    showInlineError(error);
}

void InstallerWindow::onNext()
{
    if (m_mode == InstallMode) {
        switch (m_page) {
        case 0:
            if (!m_pkgOk) {
                QMessageBox::warning(this, QStringLiteral("安装数据不可用"), m_pkgError);
                return;
            }
            setPage(1);
            if (m_pathEdit->text().trimmed().isEmpty())
                m_pathEdit->setText(defaultDirFor(m_scopeAllUsers));
            updateSpaceHint();
            return;

        case 1: startInstall(); return;

        case 3: close(); return;
        default: return;
        }
    } else {
        switch (m_page) {
        case 0: startUninstall(); return;
        default: close(); return;
        }
    }
}

void InstallerWindow::onBack()
{
    if (m_busy)
        return;
    if (m_mode == InstallMode && m_page == 1)
        setPage(0);
}

void InstallerWindow::onCancelOrClose()
{
    if (m_busy) {
        if (m_installThread)
            m_installThread->cancel();
        if (m_uninstallThread)
            m_uninstallThread->cancel();
        m_btnCancel->setEnabled(false);
        m_btnCancel->setText(QStringLiteral("正在取消…"));
        return;
    }
    close();
}

// =============================================================================
//  安装
// =============================================================================
void InstallerWindow::startInstall()
{
    const QString dir = targetDir();
    if (dir.isEmpty()) {
        showInlineError(QStringLiteral("安装位置不能为空。"));
        return;
    }

    if (m_scopeAllUsers && !elevated()) {
        showInlineError(QStringLiteral(
            "安装到 Program Files 需要管理员权限。请点「以管理员身份重新启动」，"
            "或把范围改为「仅当前用户」。"));
        return;
    }

    m_log->clear();
    m_percent->setText(QStringLiteral("0%"));
    m_currentFile->setText(QStringLiteral("准备中…"));
    m_bar->setValueImmediate(0.0);
    m_progressTitle->setText(QStringLiteral("正在安装"));

    InstallTask::Options o;
    o.packagePath       = SxSys::exePath();
    o.targetDir         = dir;
    o.desktopShortcut   = m_chkDesktop->isChecked();
    o.startMenuShortcut = m_chkStartMenu->isChecked();
    o.allUsers          = m_scopeAllUsers;
    o.writeRegistry     = true;
    o.launchAfterFinish = m_chkLaunch->isChecked();

    // 卸载程序与主程序同目录：安装时把"裸安装包"（无附加数据的那份）复制过去，
    // 由打包脚本预先放进 payload，这里只负责命名。
    o.uninstallerName = QStringLiteral("SlexionUninstall.exe");

    setBusy(true);
    setPage(2);
    appendLog(QStringLiteral("TARGET  %1").arg(QDir::toNativeSeparators(dir)));
    appendLog(QStringLiteral("SCOPE   %1").arg(m_scopeAllUsers ? QStringLiteral("machine")
                                                              : QStringLiteral("user")));

    m_installThread = new InstallThread(o, this);
    connect(m_installThread, &InstallThread::tick, this, &InstallerWindow::onTick);
    connect(m_installThread, &InstallThread::completed,
            this, &InstallerWindow::onInstallCompleted);
    m_installThread->start();
}

void InstallerWindow::onTick(int done, int total, const QString& detail)
{
    if (total <= 0)
        return;

    const qreal ratio = qBound(0.0, static_cast<qreal>(done) / total, 1.0);
    m_bar->setValue(ratio);
    m_percent->setText(QStringLiteral("%1%").arg(static_cast<int>(ratio * 100)));
    m_currentFile->setText(detail);

    if (detail.startsWith(QStringLiteral("释放 ")))
        appendLog(QStringLiteral("  + %1").arg(detail.mid(3)));
    else
        appendLog(QStringLiteral(">> %1").arg(detail));
}

void InstallerWindow::onInstallCompleted(bool ok, const QString& error,
                                         const QStringList& warnings,
                                         int files, qint64 bytes)
{
    m_installedFiles = files;
    m_installedBytes = bytes;

    if (m_installThread) {
        m_installThread->wait(2000);
        m_installThread->deleteLater();
        m_installThread = nullptr;
    }

    setBusy(false);

    if (!ok) {
        appendLog(QStringLiteral("!! 失败：%1").arg(error));
        m_currentFile->setText(QStringLiteral("已停止"));
        m_progressTitle->setText(QStringLiteral("安装未完成"));
        m_btnCancel->setEnabled(true);
        m_btnCancel->setText(QStringLiteral("取消"));
        // 回到选项页，把错误就地显示，用户可以直接改了再试
        setPage(1);
        showInlineError(QStringLiteral("安装未完成：%1").arg(error));
        return;
    }

    m_installDir = targetDir();
    m_installedFiles = files;

    // 完成页文案
    m_finishTitle->setText(QStringLiteral("安装完成"));
    QString body = QStringLiteral("SlexionTools 已安装到：\n%1\n\n共 %2 个文件，%3。")
                       .arg(QDir::toNativeSeparators(m_installDir))
                       .arg(files)
                       .arg(mbText(static_cast<quint64>(bytes)));

    if (!warnings.isEmpty())
        body += QStringLiteral("\n\n⚠ %1").arg(warnings.join(QStringLiteral("\n⚠ ")));

    if (m_chkLaunch->isChecked())
        body += QStringLiteral("\n\n程序已启动。首次使用建议先在「Windows 11 专属 → 轻松设置」里逐项试用。");

    m_finishBody->setText(body);
    m_btnOpenDir->setVisible(true);
    m_bar->setValueImmediate(1.0);
    m_percent->setText(QStringLiteral("100%"));
    appendLog(QStringLiteral("== 安装完成：%1 个文件").arg(files));

    m_finished = true;
    setPage(3);
    if (m_btnCancel)
        m_btnCancel->setText(QStringLiteral("取消"));
}

// =============================================================================
//  卸载
// =============================================================================
void InstallerWindow::startUninstall()
{
    if (m_uninstallDir.trimmed().isEmpty()) {
        // 按道理按钮已经被 updateFooter() 禁用了，这里只是兜底。
        // 卸载模式没有就地错误标签，而且此时还停在确认页（日志区不可见），
        // 所以必须弹一个能看见的提示，否则就是"点了没反应"。
        QMessageBox::information(this, QStringLiteral("未找到安装目录"),
                                 QStringLiteral("系统中没有 SlexionTools 的安装登记。\n"
                                                "如果这是绿色版，直接删除程序目录即可。"));
        return;
    }

    m_log->clear();
    m_percent->setText(QStringLiteral("0%"));
    m_currentFile->setText(QStringLiteral("准备中…"));
    m_bar->setValueImmediate(0.0);
    m_progressTitle->setText(QStringLiteral("正在卸载"));

    UninstallTask::Options o;
    o.installDir         = QDir::fromNativeSeparators(m_uninstallDir.trimmed());
    o.removeUserSettings = m_chkRemoveSettings->isChecked();

    setBusy(true);
    setPage(1);
    appendLog(QStringLiteral("TARGET  %1").arg(m_uninstallDir));

    m_uninstallThread = new UninstallThread(o, this);
    connect(m_uninstallThread, &UninstallThread::tick, this, &InstallerWindow::onTick);
    connect(m_uninstallThread, &UninstallThread::completed,
            this, &InstallerWindow::onUninstallCompleted);
    m_uninstallThread->start();
}

void InstallerWindow::onUninstallCompleted(bool ok, int files, int leftovers)
{
    if (m_uninstallThread) {
        m_uninstallThread->wait(2000);
        m_uninstallThread->deleteLater();
        m_uninstallThread = nullptr;
    }

    setBusy(false);
    m_finished = true;

    m_finishTitle->setText(ok ? QStringLiteral("卸载完成") : QStringLiteral("卸载未完全完成"));
    QString body = QStringLiteral("已删除 %1 个文件。").arg(files);
    if (leftovers > 0) {
        body += QStringLiteral(
            "\n\n有 %1 个文件正被占用（程序或资源管理器），已登记为「重启后删除」。")
                    .arg(leftovers);
    }
    body += QStringLiteral(
        "\n\n提示：主程序改过的注册表项不会自动还原。如需彻底恢复，"
        "请导入「文档\\SlexionTools-backups」里的 .reg 备份。");
    m_finishBody->setText(body);
    m_btnOpenDir->setVisible(false);

    m_bar->setValueImmediate(1.0);
    m_percent->setText(QStringLiteral("100%"));
    setPage(2);
}

// =============================================================================
//  杂项
// =============================================================================
void InstallerWindow::setBusy(bool busy)
{
    m_busy = busy;
    if (m_btnBack)
        m_btnBack->setEnabled(!busy);
    if (m_btnCancel) {
        m_btnCancel->setEnabled(true);
        m_btnCancel->setText(QStringLiteral("取消"));
    }
    if (m_btnNext)
        m_btnNext->setEnabled(!busy);
    updateFooter();
}

void InstallerWindow::appendLog(const QString& line, const QString& color)
{
    Q_UNUSED(color);   // 日志区是纯文本控件，颜色由 QSS 统一决定
    if (!m_log)
        return;
    m_log->appendPlainText(line);
}
