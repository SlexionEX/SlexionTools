// =============================================================================
//  SlexionTools - 主窗口实现 (mainwindow.cpp)
// -----------------------------------------------------------------------------
//  界面骨架 + 真实写入流程：
//    · 左侧 QTreeWidget 分类树（数据来自 TweakCatalog::groups()）
//    · 右侧 QScrollArea 承载卡片，控件按 TweakItem::widgetHint 自动生成
//    · 底部操作栏：重新读取 / 备份注册表 / 恢复系统默认 / 应用更改
//    · 状态栏：权限模式 · 待写入项数 · 提示信息
//
//  【写入流程（单次「应用更改」）】
//    收集改动项 → 高风险二次确认 → 自动导出 .reg 备份 → 逐条写入 → 刷新界面
//    → 汇总结果并提示哪些项需要重启 / 重启资源管理器
//
//  【窗口外观】
//    Fluent Design（深色）：窗口壳用 FluentQt 的 windowing::Window，
//    标题栏与左侧分类栏用 Acrylic 材质；右侧内容 / 操作栏 / 状态栏铺不透明
//    Fluent 色。控件用 FluentQt 的 Button / CheckBox / RadioButton /
//    NumberBox / Card / ComboBox / LineEdit。
//    旧赛博朋克 QSS 已不再应用，cyberpunk.qss 仅作历史参考保留在资源里。
//
//  ！！风险警告！！
//    修改注册表存在系统风险，高危操作可能导致系统异常（系统无法启动、
//    登录失败、资源管理器崩溃、Windows 更新异常、安全防护失效等）。
//    修改前务必备份！本工程所有写入都必须遵循：
//        备份（RegUtil::exportTargets） → 二次确认 → 写入 → 失败可回滚
// =============================================================================

#include "mainwindow.h"

#include <FluentQt/FluentQt.h>

#include "ui/fluenticons.h"
#include "ui/fluentmessage.h"

#include "core/regutil.h"
#include "core/tweakactions.h"
#include "core/tweakcatalog.h"
#include "core/tweakmanager.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QApplication>
#include <QButtonGroup>
#include <QByteArray>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColor>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEasingCurve>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QShowEvent>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleHints>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QVector>
#include <QDebug>

#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// =============================================================================
//  折叠侧边栏（rail）的条目委托
// -----------------------------------------------------------------------------
//  折叠后条目只剩图标：文字隐去、图标在整行水平居中。
//  这件事不能靠 QSS 的 padding-left 凑——条目 rect 的宽度由文字宽度决定，
//  文字一旦比 40px 的 rail 还宽，居中基准就偏了；这里把行 rect 拉平到视口宽度，
//  再用它居中，滚动条出现/消失也不会跳。
// =============================================================================
class CategoryRailDelegate : public QStyledItemDelegate
{
public:
    explicit CategoryRailDelegate(QObject* parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    void setRail(bool rail) { m_rail = rail; }
    bool rail() const { return m_rail; }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        if (m_rail) {
            s.setWidth(0);      // single-column 树下不让文字宽度撑出横向范围
            s.setHeight(34);    // 折叠态行距收紧：16 个一级项在常见窗口高度下能一次装完
        }
        return s;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        if (!m_rail) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem o(option);
        initStyleOption(&o, index);

        const QIcon icon = o.icon;

        // 只让样式画背景 / 选中 / 悬停：文字与装饰位一律清掉
        o.text.clear();
        o.icon = QIcon();
        o.features &= ~(QStyleOptionViewItem::HasDecoration | QStyleOptionViewItem::HasDisplay);

        const QRect rowRect = fullRowRect(option);
        o.rect = rowRect;

        QStyle* style = o.widget ? o.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &o, painter, o.widget);

        if (!icon.isNull()) {
            QSize iconSize = o.decorationSize.isValid() ? o.decorationSize
                                                        : icon.actualSize(QSize(20, 20));
            if (iconSize.isEmpty())
                iconSize = QSize(20, 20);
            QRect r(QPoint(0, 0), iconSize);
            r.moveCenter(rowRect.center());
            // 选中态走 QIcon::Selected，FluentIcons::themed 在这个模式下是强调色
            const QIcon::Mode mode =
                (o.state & QStyle::State_Selected) ? QIcon::Selected : QIcon::Normal;
            icon.paint(painter, r, Qt::AlignCenter, mode);
        }
    }

private:
    // 行 rect 横向铺满视口
    static QRect fullRowRect(const QStyleOptionViewItem& option)
    {
        QRect r = option.rect;
        if (const auto* view = qobject_cast<const QAbstractItemView*>(option.widget)) {
            if (const QWidget* vp = view->viewport()) {
                const QRect vr = vp->rect();
                r.setLeft(vr.left());
                r.setRight(vr.right());
            }
        }
        return r;
    }

    bool m_rail = false;
};

// =============================================================================
//  匿名命名空间：配色 token / 调色板 / 小工具
// =============================================================================
namespace {

// ---- 可折叠侧边栏：宽度与节奏 ----
// 折叠宽度 56 = 图标 20 + 左右各 18，比 WinUI 的 48 略宽一点，
// 这样 20px 图标在 40px 内容宽里居中时四周留白对称，不会被选中条（2px）压住。
constexpr int kNavExpandedWidth = 268;
constexpr int kNavRailWidth     = 56;
constexpr int kNavAnimMs        = 180;   // OutCubic，和 Fluent 的 NavigationView 收展接近
const QMargins kNavExpandedMargin(14, 16, 14, 12);
const QMargins kNavRailMargin(8, 12, 8, 10);

#ifdef Q_OS_WIN
// Windows 高对比度模式检测（含 Win11 的"对比度主题"）。
// 高对比度下 Fluent 的普通 Light/Dark token 会被系统强制配色覆盖，
// 因此单独识别出来，改用 FluentQt 的 HighContrast token。
bool isWindowsHighContrast()
{
    HIGHCONTRASTW hc = {};
    hc.cbSize = sizeof(hc);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, hc.cbSize, &hc, 0))
        return false;
    return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

// Windows 系统强调色（设置 → 个性化 → 颜色 → 强调色）。
// 来源：HKCU\Software\Microsoft\Windows\DWM\AccentColor，格式 0xAABBGGRR（ABGR），
// 实测与 ColorizationColor（0xAARRGGBB）字节序相反，不能混用。
// 未设置 / 全黑时返回无效色，调用方保留 Fluent 内置强调色。
QColor windowsAccentColor()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM",
                      0, KEY_READ, &key) != ERROR_SUCCESS) {
        return QColor();
    }

    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const LONG rc = RegQueryValueExW(key, L"AccentColor", nullptr, &type,
                                     reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);

    if (rc != ERROR_SUCCESS || type != REG_DWORD)
        return QColor();

    const int r = static_cast<int>(value & 0xFF);
    const int g = static_cast<int>((value >> 8) & 0xFF);
    const int b = static_cast<int>((value >> 16) & 0xFF);
    if (r == 0 && g == 0 && b == 0)
        return QColor();   // 全黑视为未设置

    return QColor(r, g, b);
}
#endif

// 风险徽章前景色：从当前主题的 Fluent token 取色。
// 创建徽章与系统配色切换后重刷共用同一逻辑，避免明暗两套色漂移。
// 注意：这里**只能**用语义色，不能用 textAccentPrimary ——
// 强调色会跟随用户设置变成红/绿/橙，一旦混进风险色就会和 High/Critical 撞色，
// 让「低风险」看起来像「高风险」。
QColor riskBadgeForeground(RiskLevel risk)
{
    const auto& c = fluent::ThemeRegistry::instance().colors(MainWindow::currentTheme());
    switch (risk) {
    case RiskLevel::Safe:     return c.systemSuccess;
    case RiskLevel::Low:      return c.systemInfo;      // 固定信息蓝，不随强调色变化
    case RiskLevel::Medium:   return c.systemCaution;
    case RiskLevel::High:     return QColor(0xFF, 0x9D, 0x3D);
    case RiskLevel::Critical: return c.systemCritical;
    }
    return c.textSecondary;
}

// 「颜色」控件的"未设置"哨兵值：DWM 用 0x00BBGGRR，高 8 位恒为 0，
// 因此 0xFFFFFFFF 可以安全地表示"尚未选择任何颜色"。
const quint32 kColorUnset = 0xFFFFFFFFu;

// DWM 的 0x00BBGGRR ↔ QColor
QColor dwmToColor(quint32 v)
{
    return QColor(static_cast<int>(v & 0xFF),
                  static_cast<int>((v >> 8) & 0xFF),
                  static_cast<int>((v >> 16) & 0xFF));
}
quint32 colorToDwm(const QColor& c)
{
    return quint32(c.red())
           | (quint32(c.green()) << 8)
           | (quint32(c.blue()) << 16);
}

// -----------------------------------------------------------------------------
//  赛博朋克配色 token（对应 resources/qss/cyberpunk.qss 里的 @TOKEN@）
//
//  只有一套配色 —— 赛博朋克本身就是「深色底 + 霓虹光」，没有浅色版本，
//  因此不像旧版（Mica 时代）那样维护 light/dark 两张表。
//  将来若想换一套霓虹色（例如荧光绿 + 紫），只改这里的数值，QSS 一行都不用动。
// -----------------------------------------------------------------------------
QHash<QString, QString> cyberpunkTokens()
{
    return {
        // ---- 文字 ----
        { QStringLiteral("TEXT"),             QStringLiteral("#D6F5FF") },
        { QStringLiteral("TEXT_MUTED"),       QStringLiteral("#7C93B0") },
        { QStringLiteral("TEXT_DISABLED"),    QStringLiteral("#46566E") },
        { QStringLiteral("PATH_FG"),          QStringLiteral("#5F7FA8") },

        // ---- 背景 ----
        { QStringLiteral("GRAD_A"),           QStringLiteral("#070C18") },
        { QStringLiteral("GRAD_B"),           QStringLiteral("#05070F") },
        { QStringLiteral("GRAD_C"),           QStringLiteral("#0A0616") },
        { QStringLiteral("PANEL_BG"),         QStringLiteral("rgba(9, 14, 26, 0.94)") },
        { QStringLiteral("CARD_BG"),          QStringLiteral("rgba(13, 19, 33, 0.90)") },
        { QStringLiteral("CARD_BG_HOVER"),    QStringLiteral("rgba(19, 29, 49, 0.96)") },
        { QStringLiteral("CARD_BG_DISABLED"), QStringLiteral("rgba(11, 15, 25, 0.55)") },
        { QStringLiteral("DIALOG_BG"),        QStringLiteral("#0A0E18") },
        { QStringLiteral("INPUT_BG"),         QStringLiteral("rgba(6, 10, 20, 0.92)") },

        // ---- 描边 / 交互态 ----
        { QStringLiteral("BORDER"),           QStringLiteral("rgba(0, 240, 255, 0.16)") },
        { QStringLiteral("BORDER_SOFT"),      QStringLiteral("rgba(0, 240, 255, 0.08)") },
        { QStringLiteral("BORDER_STRONG"),    QStringLiteral("rgba(0, 240, 255, 0.36)") },
        { QStringLiteral("HOVER"),            QStringLiteral("rgba(0, 240, 255, 0.07)") },
        { QStringLiteral("SELECTION"),        QStringLiteral("rgba(0, 240, 255, 0.13)") },
        { QStringLiteral("SELECTION_TEXT"),   QStringLiteral("#00F0FF") },

        // ---- 霓虹主色：电子青 ----
        { QStringLiteral("CYAN"),             QStringLiteral("#00F0FF") },
        { QStringLiteral("CYAN_HOVER"),       QStringLiteral("#63F7FF") },
        { QStringLiteral("CYAN_DEEP"),        QStringLiteral("#0FB8CC") },
        { QStringLiteral("ON_CYAN"),          QStringLiteral("#04121A") },

        // ---- 霓虹副色：洋红 ----
        { QStringLiteral("MAGENTA"),          QStringLiteral("#FF2D95") },
        { QStringLiteral("MAGENTA_HOVER"),    QStringLiteral("#FF6DB5") },

        // ---- 按钮 ----
        { QStringLiteral("BTN_BG"),           QStringLiteral("rgba(0, 240, 255, 0.06)") },
        { QStringLiteral("BTN_HOVER"),        QStringLiteral("rgba(0, 240, 255, 0.16)") },
        { QStringLiteral("BTN_PRESSED"),      QStringLiteral("rgba(0, 240, 255, 0.24)") },
        { QStringLiteral("BTN_DISABLED"),     QStringLiteral("rgba(255, 255, 255, 0.03)") },

        // ---- 滚动条 ----
        { QStringLiteral("SCROLL_HANDLE"),       QStringLiteral("rgba(0, 240, 255, 0.28)") },
        { QStringLiteral("SCROLL_HANDLE_HOVER"), QStringLiteral("rgba(0, 240, 255, 0.55)") },

        // ---- 「需管理员」/「重启生效」标签 ----
        { QStringLiteral("TAG_BG"),           QStringLiteral("rgba(255, 45, 149, 0.12)") },
        { QStringLiteral("TAG_FG"),           QStringLiteral("#FF8FC6") },
        { QStringLiteral("TAG_BORDER"),       QStringLiteral("rgba(255, 45, 149, 0.40)") },

        // ---- 风险徽章阶梯（0 安全 → 4 极高）----
        { QStringLiteral("RISK_0_BG"),        QStringLiteral("rgba(0, 255, 156, 0.12)") },
        { QStringLiteral("RISK_0_FG"),        QStringLiteral("#00FF9C") },
        { QStringLiteral("RISK_0_BD"),        QStringLiteral("rgba(0, 255, 156, 0.45)") },
        { QStringLiteral("RISK_1_BG"),        QStringLiteral("rgba(0, 240, 255, 0.12)") },
        { QStringLiteral("RISK_1_FG"),        QStringLiteral("#00F0FF") },
        { QStringLiteral("RISK_1_BD"),        QStringLiteral("rgba(0, 240, 255, 0.45)") },
        { QStringLiteral("RISK_2_BG"),        QStringLiteral("rgba(255, 230, 0, 0.12)") },
        { QStringLiteral("RISK_2_FG"),        QStringLiteral("#FFE600") },
        { QStringLiteral("RISK_2_BD"),        QStringLiteral("rgba(255, 230, 0, 0.45)") },
        { QStringLiteral("RISK_3_BG"),        QStringLiteral("rgba(255, 122, 0, 0.14)") },
        { QStringLiteral("RISK_3_FG"),        QStringLiteral("#FF9D3D") },
        { QStringLiteral("RISK_3_BD"),        QStringLiteral("rgba(255, 122, 0, 0.50)") },
        { QStringLiteral("RISK_4_BG"),        QStringLiteral("rgba(255, 45, 85, 0.92)") },
        { QStringLiteral("RISK_4_FG"),        QStringLiteral("#FFFFFF") },
        { QStringLiteral("RISK_4_BD"),        QStringLiteral("#FF2D55") },

        // ---- 「当前值」标签 ----
        { QStringLiteral("STATE_FG"),         QStringLiteral("#7CE7C4") },

        // ---- 界面字号（可由「杂项 → 界面字体大小」调整）----
        { QStringLiteral("FONT_SIZE"),        QStringLiteral("%1px").arg(MainWindow::appFontSizePx()) },
    };
}

// -----------------------------------------------------------------------------
//  Fluent 调色板（明暗随 theme）
//  FluentQt 自己的控件从 ThemeRegistry 取色；这里把同一套 token 喂给 Qt 原生
//  部件（QTreeWidget / QLabel / 标准对话框），避免它们之间的配色割裂。
// -----------------------------------------------------------------------------
QPalette buildFluentPalette(fluent::FluentElement::Theme theme)
{
    const auto& c = fluent::ThemeRegistry::instance().colors(theme);

    QPalette p;
    p.setColor(QPalette::Window,          c.bgCanvas);
    p.setColor(QPalette::WindowText,      c.textPrimary);
    p.setColor(QPalette::Base,            c.bgLayer);
    p.setColor(QPalette::AlternateBase,   c.bgLayerAlt);
    p.setColor(QPalette::Text,            c.textPrimary);
    p.setColor(QPalette::Button,          c.controlDefault);
    p.setColor(QPalette::ButtonText,      c.textPrimary);
    p.setColor(QPalette::Highlight,       c.accentDefault);
    p.setColor(QPalette::HighlightedText, c.textOnAccent);
    p.setColor(QPalette::ToolTipBase,     c.bgLayerAlt);
    p.setColor(QPalette::ToolTipText,     c.textPrimary);
    p.setColor(QPalette::PlaceholderText, c.textTertiary);
    p.setColor(QPalette::Link,            c.textAccentPrimary);
    p.setColor(QPalette::LinkVisited,     c.textAccentPrimary);
    p.setColor(QPalette::Disabled, QPalette::Text,       c.textDisabled);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, c.textDisabled);
    p.setColor(QPalette::Disabled, QPalette::WindowText, c.textDisabled);
    return p;
}

// -----------------------------------------------------------------------------
//  构造一个"等效状态"：
//  注册表里没有这个值时，Windows 实际表现的是默认状态，因此用 defaultState
//  合成一个状态，供控件初始化与状态判断使用。
// -----------------------------------------------------------------------------
TweakManager::State effectiveState(const TweakItem& item, const TweakManager::State& state)
{
    if (state.exists)
        return state;

    TweakManager::State s;
    s.exists = item.defaultState.present;
    s.type   = TweakManager::win32Type(item.valueType);
    s.value  = item.defaultState;
    return s;
}

// 注册表路径展示文案
QString registryText(const TweakItem& item)
{
    // 扩展形态的单选里有"完全靠系统命令实现"的档位（BBR2 / DEP），
    // 这类条目没有注册表目标，不能给用户显示一行空的注册表路径。
    if (item.isAction() || !item.hasRegistryTarget()) {
        if (item.hasActionOption())
            return QStringLiteral("动作项 · 不修改注册表（走系统命令，选择即执行）");
        return QStringLiteral("动作项 · 不修改注册表");
    }

    const QString valueName = item.regValueName.isEmpty() ? QStringLiteral("(默认值)")
                                                          : item.regValueName;
    QString text = QStringLiteral("%1\\%2  →  %3   [%4]")
                       .arg(item.regRoot, item.regSubKey, valueName,
                            valueTypeText(item.valueType));

    // 一次写多个值的档位（例如"暂停更新到 2042 年"要写 5 个日期），
    // 把联动写入的键也列出来，免得用户以为只动了上面那一个。
    QSet<QString> extra;
    for (const TweakOption& opt : item.options) {
        for (const RegWrite& w : opt.writes) {
            if (w.subKey.isEmpty() || w.subKey == item.regSubKey)
                continue;
            extra.insert(w.subKey);
        }
    }
    if (!extra.isEmpty()) {
        QStringList keys(extra.constBegin(), extra.constEnd());
        keys.sort();
        text += QStringLiteral("   ＋联动写入 %1 个键：%2")
                    .arg(keys.size())
                    .arg(keys.join(QStringLiteral("、")));
    }
    return text;
}

// 单选组的选项文字。老形态读 radioLabels，扩展形态（options）从选项里取，
// 界面层之外的代码因此不需要知道用的是哪一种。
QStringList radioLabelsOf(const TweakItem& item)
{
    if (!item.options.isEmpty()) {
        QStringList labels;
        labels.reserve(item.options.size());
        for (const TweakOption& o : item.options)
            labels << o.label;
        return labels;
    }
    return item.radioLabels;
}

// 单选组当前勾选的下标（扩展形态同样是 QButtonGroup，两种形态共用）；
// 没有勾选返回 -1。
int selectedRadioIndex(QWidget* control)
{
    if (!control)
        return -1;
    auto* group = control->findChild<QButtonGroup*>();
    return group ? group->checkedId() : -1;
}

// Win10 / Win11 差异说明
QString platformNote(const TweakItem& item)
{
    QStringList parts;
    if (!item.win10Supported)
        parts << QStringLiteral("Win10：本项不适用");
    else if (!item.win10Note.isEmpty())
        parts << QStringLiteral("Win10：%1").arg(item.win10Note);

    if (!item.win11Supported)
        parts << QStringLiteral("Win11：本项不适用");
    else if (!item.win11Note.isEmpty())
        parts << QStringLiteral("Win11：%1").arg(item.win11Note);

    return parts.join(QStringLiteral("\n"));
}

// 生效方式提示
QString applyHint(const TweakItem& item)
{
    QStringList parts;
    if (item.requiresReboot)      parts << QStringLiteral("需重启");
    if (item.needsSignOut && !item.requiresReboot) parts << QStringLiteral("需注销");
    if (item.needsExplorerRestart) parts << QStringLiteral("需重启资源管理器");
    if (parts.isEmpty())
        return QString();
    return QStringLiteral("生效方式：") + parts.join(QStringLiteral(" / "));
}

// 把一批条目去重成注册表备份目标
QVector<RegUtil::Target> backupTargetsFor(const QList<TweakItem>& items)
{
    QVector<RegUtil::Target> targets;
    QSet<QString> seen;

    auto addKey = [&targets, &seen](const QString& rootName, HKEY root, TweakRegView view,
                                    const QString& subKey) {
        if (!root || subKey.isEmpty())
            return;
        const QString keyPath = rootName + QLatin1Char('\\') + subKey;
        if (seen.contains(keyPath))
            return;
        seen.insert(keyPath);

        RegUtil::Target t;
        t.root   = root;
        t.subKey = subKey;
        t.view   = (view == TweakRegView::Force64) ? RegUtil::View::Force64
                                                   : RegUtil::View::Auto;
        targets.append(t);
    };

    for (const TweakItem& item : items) {
        if (!item.hasRegistryTarget())
            continue;
        HKEY root = RegUtil::rootFromName(item.regRoot);
        if (!root)
            continue;

        addKey(item.regRoot, root, item.regView, item.regSubKey);

        // 扩展单选的联动写入可能落在别的键上。一个都不能漏 ——
        // 漏了就等于给用户一份不完整的备份，而这份备份是写入失败时的唯一退路。
        for (const TweakOption& opt : item.options) {
            for (const RegWrite& w : opt.writes)
                addKey(item.regRoot, root, item.regView, w.subKey);
        }
    }
    return targets;
}

// 右侧内容卡片的背景：铺满不透明 Fluent 表面色，只有左上角是圆角。
// 左上角正是「标题栏 / 左侧 Acrylic 分类栏 / 内容区」三者交汇处，做成圆角后
// 内容区不再以直角硬切进材质标题栏，视觉上像一张贴在材质面板上的卡片。
// 其余三角保持方角，交给窗口本身的圆角裁切，避免边缘出现第二道弧。
class ContentSurface : public QWidget
{
public:
    explicit ContentSurface(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("ContentSurface"));
        setAutoFillBackground(false);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const qreal radius = 8.0;
        const QRectF r = QRectF(rect());

        QPainterPath rounded;
        rounded.addRoundedRect(r, radius, radius);

        // 把除左上角以外的三个角补回方角
        QPainterPath squareCorners;
        squareCorners.addRect(QRectF(r.right() - radius, r.top(), radius, radius));
        squareCorners.addRect(
            QRectF(r.right() - radius, r.bottom() - radius, radius, radius));
        squareCorners.addRect(QRectF(r.left(), r.bottom() - radius, radius, radius));

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        // 用应用级 palette 的 Window 色：与操作栏 / 状态栏铺的表面色一致。
        // 不能用自己的 palette()——它从父链继承到的是窗口 Acrylic 的底色，会和侧边栏糊成一片。
        QColor fill = QApplication::palette().color(QPalette::Window);
        if (!fill.isValid() || fill.alpha() == 0)
            fill = palette().color(QPalette::Window);
        painter.fillPath(rounded.united(squareCorners), fill);
    }
};

} // namespace

// =============================================================================
//  主题：QSS 模板装配 + 全局应用
// =============================================================================
QString MainWindow::buildCyberpunkStyleSheet()
{
    QFile file(QStringLiteral(":/qss/cyberpunk.qss"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "[MainWindow] 无法打开 QSS 资源 :/qss/cyberpunk.qss，"
                      "请确认 resources/resources.qrc 已正确加入构建。";
        return QString();
    }

    QString sheet = QString::fromUtf8(file.readAll());
    file.close();

    const QHash<QString, QString> tokens = cyberpunkTokens();
    for (auto it = tokens.constBegin(); it != tokens.constEnd(); ++it)
        sheet.replace(QStringLiteral("@%1@").arg(it.key()), it.value());

    return sheet;
}

int MainWindow::appFontSizePx()
{
    quint32 size = 13;   // 默认 13px，与旧版样式一致
    RegUtil::readDword(HKEY_CURRENT_USER,
                       QStringLiteral("Software\\Slexion\\SlexionTools\\Ui"),
                       QStringLiteral("FontSize"), &size, RegUtil::View::Auto);
    if (size < 9)
        size = 9;
    if (size > 20)
        size = 20;
    return static_cast<int>(size);
}

// 当前生效的 Fluent 主题：跟随 Windows 系统配色（浅色 / 深色 / 高对比度）。
// 每处需要按主题取色（palette、徽章、表面色）都走这里，保证切换时一致。
fluent::FluentElement::Theme MainWindow::currentTheme()
{
    // Windows 高对比度优先：Qt 的 colorScheme() 在高对比度下仍只返回 Light/Dark，
    // 但 FluentQt 有独立的 HighContrast token，需直接问系统。
#ifdef Q_OS_WIN
    if (isWindowsHighContrast())
        return fluent::FluentElement::HighContrast;
#endif
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()
                                       ? QGuiApplication::styleHints()->colorScheme()
                                       : Qt::ColorScheme::Unknown;
    switch (scheme) {
    case Qt::ColorScheme::Light:
        return fluent::FluentElement::Light;
    case Qt::ColorScheme::Dark:
        return fluent::FluentElement::Dark;
    case Qt::ColorScheme::Unknown:
    default:
        break;
    }
    // 系统没报配色（老版本 Qt / 系统未声明）：读注册表 AppsUseLightTheme 兜底。
    // 0 = 深色应用，1 = 浅色应用；读不到时保持深色。
#ifdef Q_OS_WIN
    DWORD appsUseLight = 1;
    DWORD size = sizeof(appsUseLight);
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
                         reinterpret_cast<LPBYTE>(&appsUseLight), &size);
        RegCloseKey(key);
    }
    return appsUseLight ? fluent::FluentElement::Light : fluent::FluentElement::Dark;
#else
    return fluent::FluentElement::Dark;
#endif
}

void MainWindow::applyApplicationTheme()
{
    // ---- 1. Fluent 全局主题：跟随系统配色，所有 FluentElement 控件统一取色 ----
    //  Window（含 DWM 深色标题栏与 Acrylic 明暗）会随 FluentElement 主题自动重刷。
    const fluent::FluentElement::Theme theme = currentTheme();
    fluent::FluentElement::setTheme(theme);

    // ---- 1.5 强调色：跟随 Windows 系统强调色（须在 setTheme 之后覆盖，否则会被预设 token 冲掉）----
    applySystemAccent();

    // ---- 2. 同一套 token 映射到 Qt 原生部件 ----
    QApplication::setPalette(buildFluentPalette(theme));

    // ---- 3. 同步 Qt 配色方案：让原生菜单 / 对话框也跟随系统明暗 ----
    //  刻意不调用 setColorScheme() 去锁定它——那样会切断 Qt 对系统切换的自动跟踪。
    //  Windows 上 Qt 6.8+ 默认按 AppsUseLightTheme 上报 colorScheme，这里只读取不覆盖。

    // ---- 4. 字体：跟随 Fluent Body 角色，保留用户可调字号 ----
    QFont appFont = Typography::fontStyle(Typography::FontRole::Body).toQFont();
    appFont.setPixelSize(appFontSizePx());
    QApplication::setFont(appFont);

    // ---- 5. 清空旧皮肤样式表，避免它覆盖 Fluent 控件的自绘 ----
    if (qApp)
        qApp->setStyleSheet(QString());
}

void MainWindow::refreshThemeDependentColors()
{
    // 1. 不透明表面色：这几个 widget 创建时把当时的 Window 色写进了自己的 palette，
    //    全局 QPalette 变化不会传播到它们，需按新 palette 重刷。
    const QColor surface = QApplication::palette().color(QPalette::Window);
    auto resurface = [&surface](QWidget* w) {
        if (!w)
            return;
        QPalette pal = w->palette();
        pal.setColor(QPalette::Window, surface);
        w->setPalette(pal);
        if (auto* area = qobject_cast<QScrollArea*>(w)) {
            QPalette vp = area->viewport()->palette();
            vp.setColor(QPalette::Window, surface);
            area->viewport()->setPalette(vp);
        }
    };
    resurface(m_actionBar);
    resurface(m_statusBar);

    // 右侧内容卡片由 ContentSurface 自绘底色，滚动区链路保持透明，主题切换后重绘一次。
    auto makeTransparent = [](QWidget* w) {
        if (!w)
            return;
        w->setAutoFillBackground(false);
        QPalette pal = w->palette();
        pal.setColor(QPalette::Window, Qt::transparent);
        w->setPalette(pal);
    };
    makeTransparent(m_optionScroll);
    if (m_optionScroll)
        makeTransparent(m_optionScroll->viewport());
    makeTransparent(m_optionContainer);
    if (m_contentSurface)
        m_contentSurface->update();

    // 2. 风险徽章：前景色按当前主题 token，创建时写死，切换后逐个重刷。
    if (m_optionContainer) {
        const auto badges = m_optionContainer->findChildren<QLabel*>(QStringLiteral("RiskBadge"));
        for (QLabel* badge : badges) {
            const int level = badge->property("riskLevel").toInt();
            QPalette p = badge->palette();
            p.setColor(QPalette::WindowText,
                       riskBadgeForeground(static_cast<RiskLevel>(level)));
            badge->setPalette(p);
        }
    }

    // 3. 分类树图标：位图已经按旧配色烘死，主题 / 强调色一变必须整批重生成。
    if (m_categoryTree) {
        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = m_categoryTree->topLevelItem(i);
            const QString id = item->data(0, Qt::UserRole).toString();
            item->setIcon(0, FluentIcons::themed(FluentIcons::forCategory(id), 20));
        }
    }
}

void MainWindow::onSystemColorSchemeChanged()
{
    // 先重设全局 Fluent 主题与 QPalette（Window 的 DWM 标题栏 / Acrylic 会随之自动重刷），
    // 再补刷那些不走全局 palette 传播的局部颜色。
    applyApplicationTheme();
    refreshThemeDependentColors();
}

// 把当前应生效的强调色写进 Fluent 主题。
// - 跟随系统：读 DWM\AccentColor；系统未设置（全黑）时退回内置种子色
// - 固定模式：直接用 Fluent 内置种子色（dark #60CDFF / light #005FB8）
// applyAccentOverride 只覆盖 accentDefault，其余变体（accentSecondary / accentTertiary /
// textAccentPrimary / textOnAccent）由 FluentQt 按 accentDefault 自动派生；
// 它内部改完 ThemeRegistry 会 refreshTheme()，所有 FluentElement 控件立即重绘。
void MainWindow::applySystemAccent()
{
    const bool dark =
        fluent::FluentElement::themeUsesDarkAppearance(currentTheme());

    if (followSystemAccent()) {
#ifdef Q_OS_WIN
        const QColor accent = windowsAccentColor();
        if (accent.isValid()) {
            fluent::UserTheme::applyAccentOverride(accent);
            return;
        }
#endif
    }

    // 固定模式，或系统强调色不可用
    fluent::UserTheme::applyAccentOverride(fluent::UserTheme::defaultAccent(dark));
}

bool MainWindow::followSystemAccent()
{
    quint32 value = 1;   // 默认跟随系统
    RegUtil::readDword(HKEY_CURRENT_USER,
                       QStringLiteral("Software\\Slexion\\SlexionTools\\Ui"),
                       QStringLiteral("FollowAccent"), &value, RegUtil::View::Auto);
    return value != 0;
}

void MainWindow::setFollowSystemAccent(bool on)
{
    RegUtil::writeDword(HKEY_CURRENT_USER,
                        QStringLiteral("Software\\Slexion\\SlexionTools\\Ui"),
                        QStringLiteral("FollowAccent"), on ? 1u : 0u, RegUtil::View::Auto);
}

// -----------------------------------------------------------------------------
//  系统版本描述（状态栏与启动日志使用）
//
//  走注册表而不是 RtlGetVersion / GetVersionEx：
//    · 不依赖未公开 API，也不需要额外链接项
//    · 能直接拿到 ProductName + DisplayVersion
//  Win11 的 ProductName 依然写着 "Windows 10"，因此用内部版本号纠正。
// -----------------------------------------------------------------------------
QString MainWindow::systemDescription()
{
    const QString subKey = QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion");
    const RegUtil::View view = RegUtil::View::Force64;

    QString productName, displayVersion, buildNumber;
    RegUtil::readString(HKEY_LOCAL_MACHINE, subKey, QStringLiteral("ProductName"),
                        &productName, false, view);
    RegUtil::readString(HKEY_LOCAL_MACHINE, subKey, QStringLiteral("DisplayVersion"),
                        &displayVersion, false, view);
    RegUtil::readString(HKEY_LOCAL_MACHINE, subKey, QStringLiteral("CurrentBuildNumber"),
                        &buildNumber, false, view);

    if (productName.isEmpty())
        return QStringLiteral("Windows（版本未知）");

    if (buildNumber.toInt() >= 22000)
        productName.replace(QStringLiteral("Windows 10"), QStringLiteral("Windows 11"));

    QString text = productName;
    if (!displayVersion.isEmpty())
        text += QStringLiteral(" ") + displayVersion;
    if (!buildNumber.isEmpty())
        text += QStringLiteral(" (Build ") + buildNumber + QLatin1Char(')');
    return text;
}

// =============================================================================
//  构造 / 析构
// =============================================================================
MainWindow::MainWindow(QWidget* parent)
    : fluent::windowing::Window(parent)
{
    // Fluent 窗口壳：Acrylic 材质用于标题栏和左侧分类栏；
    // 右侧内容区、操作栏、状态栏铺不透明 Fluent 色。
    // 必须启用自绘 chrome：FluentQt 只有在自绘模式下才会把客户区做成透明合成，
    // Acrylic 才能透到标题栏与侧边栏；一旦关掉，原生标题栏会盖住材质，
    // 侧边栏的 WA_TranslucentBackground 在没有分层合成时退化为纯黑。
    setBackdropEffect(fluent::windowing::BackdropEffect::Acrylic);
    setCustomWindowChromeEnabled(true);

    // 加高标题栏：FluentQt 默认 36px，这里提到 48px。
    // 高度变化通过 titleBarHeightChanged → syncCaptionButtons 自动同步三个窗口按钮的尺寸。
    if (titleBar())
        titleBar()->setTitleBarHeight(48);

    m_isAdmin = RegUtil::isRunningAsAdmin();

    buildUi();

    // 跟随系统深浅色：Windows 切换浅色/深色/高对比度时实时重刷整个界面。
    // applyApplicationTheme() 在窗口创建前已按当前系统色设好初始主题；这里接管后续变化。
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (QGuiApplication::styleHints()) {
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged,
                this, &MainWindow::onSystemColorSchemeChanged);
    }
#endif

    // 系统强调色变化去抖：Windows 改一次强调色会连发多条
    // WM_DWMCOLORIZATIONCOLORCHANGED，逐条处理会让整个界面重绘两三次、明显闪一下。
    m_accentDebounce = new QTimer(this);
    m_accentDebounce->setSingleShot(true);
    m_accentDebounce->setInterval(150);
    connect(m_accentDebounce, &QTimer::timeout, this, [this] {
        applySystemAccent();
        refreshThemeDependentColors();
    });

    // 恢复窗口大小
    QSettings settings(QStringLiteral("Slexion"), QStringLiteral("SlexionTools"));
    const QByteArray geometry = settings.value(QStringLiteral("ui/geometry")).toByteArray();
    if (!geometry.isEmpty())
        restoreGeometry(geometry);

    m_categoryTree->expandAll();

    // 优先级：命令行 --category=<id> > 上次使用的分类 > 第一个子页
    QString wanted;
    const QString prefix = QStringLiteral("--category=");
    const QStringList args = QCoreApplication::arguments();
    for (const QString& a : args) {
        if (a.startsWith(prefix))
            wanted = a.mid(prefix.size());
    }
    if (wanted.isEmpty())
        wanted = settings.value(QStringLiteral("ui/lastCategory")).toString();

    selectCategory(wanted);

    // 侧边栏折叠状态（HKCU\...\Ui\NavCollapsed）：默认展开，无动画直接落地。
    // 必须放在 selectCategory 之后——rail 形态会把选中项从二级页挪到其父级，
    // 这里读进状态后正是「先有分类、再决定显示形态」的顺序。
    loadNavCollapsedState();

    // 启动时是在窗口还没 show 之前切的形态，那时视口高度还是 0，滚动必然不准；
    // 等第一轮布局落定后再把当前分类滚进可视区（只对折叠态有必要）。
    if (m_navCollapsed)
        QTimer::singleShot(60, this, [this] { ensureCurrentCategoryVisible(); });

    applyAdminPolicy();
    updateStatusMessage(QStringLiteral("系统：%1").arg(systemDescription()));
}

MainWindow::~MainWindow() = default;

// =============================================================================
//  界面构建
// =============================================================================
void MainWindow::buildUi()
{
    setObjectName(QStringLiteral("MainWindowRoot"));
    setWindowTitle(QStringLiteral("SlexionTools - Windows 10/11 调优工具"));
    resize(1240, 800);
    setMinimumSize(980, 640);

    auto* central = new QWidget(this);
    central->setObjectName(QStringLiteral("MainWindowRoot"));
    // 根容器保持透明：让 Fluent 窗口材质只在标题栏与左侧分类栏露出。
    central->setAttribute(Qt::WA_TranslucentBackground, true);
    central->setAutoFillBackground(false);

    // 根布局是左右两列，不是「上内容 + 两条通栏」：
    //   左列 = 分类栏，从标题栏底下一直贯通到窗口底边，整列只有 Acrylic 一种材质；
    //   右列 = 内容卡片 + 操作栏 + 状态栏，全部是不透明 Fluent 表面。
    // 之前操作栏 / 状态栏是通栏的，会在侧边栏底部盖出两条白色 Fluent 色带，
    // 侧边看起来就像「上面磨砂、下面掉色」。
    auto* rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* rightColumn = new QVBoxLayout;
    rightColumn->setContentsMargins(0, 0, 0, 0);
    rightColumn->setSpacing(0);

    // Acrylic 只用在标题栏和侧边栏；其余区域一律铺不透明 Fluent 底色。
    const QColor fluentSurface = QApplication::palette().color(QPalette::Window);
    auto useOpaqueFluentSurface = [&fluentSurface](QWidget* w) {
        if (!w)
            return;
        w->setAttribute(Qt::WA_TranslucentBackground, false);
        w->setAutoFillBackground(true);
        QPalette pal = w->palette();
        pal.setColor(QPalette::Window, fluentSurface);
        w->setPalette(pal);
    };

    buildCategoryPanel();
    buildOptionPanel();

    // 右侧内容区做成一张「卡片」：只在与 Acrylic 标题栏 / 左侧分类栏相接的左上角做圆角，
    // 其余三边与窗口边缘平齐。底色由 ContentSurface 自绘，滚动区与容器保持透明。
    m_contentSurface = new ContentSurface(this);
    auto* surfaceLayout = new QVBoxLayout(m_contentSurface);
    surfaceLayout->setContentsMargins(0, 0, 0, 0);
    surfaceLayout->setSpacing(0);

    // 风险提示从「左侧 Acrylic 分类栏底部」和「操作栏左侧」收拢到这里，
    // 变成内容区顶部常驻的一条 Fluent InfoBar：
    //   · 分类栏底部那条压在磨砂玻璃上，对比度本来就差；
    //   · 操作栏那条把按钮挤到右半边，还和状态栏的提示重复。
    // 提示属于页面上下文，放到内容区顶部、与页面标题同一条竖轴上。
    surfaceLayout->addWidget(buildRiskInfoBar(m_contentSurface), 0);
    surfaceLayout->addWidget(m_optionScroll, 1);

    m_optionScroll->setAutoFillBackground(false);
    QPalette scrollPal = m_optionScroll->palette();
    scrollPal.setColor(QPalette::Window, Qt::transparent);
    m_optionScroll->setPalette(scrollPal);
    m_optionScroll->viewport()->setAutoFillBackground(false);
    QPalette viewportPal = m_optionScroll->viewport()->palette();
    viewportPal.setColor(QPalette::Window, Qt::transparent);
    m_optionScroll->viewport()->setPalette(viewportPal);
    m_optionContainer->setAutoFillBackground(false);
    QPalette containerPal = m_optionContainer->palette();
    containerPal.setColor(QPalette::Window, Qt::transparent);
    m_optionContainer->setPalette(containerPal);

    buildActionBar();
    useOpaqueFluentSurface(m_actionBar);

    buildStatusBar();
    useOpaqueFluentSurface(m_statusBar);

    rightColumn->addWidget(m_contentSurface, 1);
    rightColumn->addWidget(m_actionBar, 0);
    rightColumn->addWidget(m_statusBar, 0);

    rootLayout->addWidget(m_categoryPanel, 0);
    rootLayout->addLayout(rightColumn, 1);

    setContentWidget(central);
}

// 内容区顶部的风险提示条：Fluent InfoBar（severity = Warning）。
// 原来是两条重复文案——侧边栏底部一条（压在 Acrylic 磨砂上，对比度很差）、
// 操作栏左侧一条（把四个按钮挤到右半边）。收拢成一条后两者都删掉。
// 不给关闭入口：注册表工具的风险提示必须常驻，能关掉等于没提示。
QWidget* MainWindow::buildRiskInfoBar(QWidget* parent)
{
    auto* bar = new fluent::status_info::InfoBar(parent);
    bar->setObjectName(QStringLiteral("RiskInfoBar"));
    bar->setSeverity(fluent::status_info::InfoBar::Warning);
    bar->setTitle(QStringLiteral("修改注册表存在系统风险"));
    bar->setMessage(QStringLiteral(
        "高危操作可能导致系统异常（如无法开机、登录失败），修改前务必备份注册表。"));
    bar->setIsOpen(true);
    bar->setIsClosable(false);
    bar->setSingleLine(false);
    // 圆角与内容区左上角（ContentSurface 的 8px）对齐，避免一层套一层看着不齐
    bar->setCornerRadius(8);
    bar->setContentMargins(QMargins(15, 12, 15, 12));
    bar->setTitleMessageSpacing(4);
    // 默认多行最小高 110 会留出一大片空白；压在 60 让实际两行文本决定高度
    //（注意 setter 对 <= 0 直接 return，不能传 0）
    bar->setMultiLineMinHeight(60);
    // preferredWidth 同时用于测量换行宽度：按最小窗口（980）折出来的内容宽度取 600
    bar->setPreferredWidth(600);
    // InfoBar 默认 QSizePolicy::Fixed（宽度锁死在 preferredWidth），这里要横向撑满
    bar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    // 两侧 28 与页面内容（m_optionLayout 的左右边距）同一条竖轴
    auto* host = new QWidget(parent);
    auto* hostLayout = new QVBoxLayout(host);
    hostLayout->setContentsMargins(28, 20, 28, 0);
    hostLayout->setSpacing(0);
    hostLayout->addWidget(bar);
    return host;
}

void MainWindow::buildCategoryPanel()
{
    m_categoryPanel = new QWidget(this);
    m_categoryPanel->setObjectName(QStringLiteral("CategoryPanel"));
    m_categoryPanel->setFixedWidth(kNavExpandedWidth);
    // 侧边栏保持透明，露出窗口的 Acrylic 材质
    m_categoryPanel->setAttribute(Qt::WA_TranslucentBackground, true);
    m_categoryPanel->setAutoFillBackground(false);

    auto* layout = new QVBoxLayout(m_categoryPanel);
    layout->setContentsMargins(kNavExpandedMargin);
    layout->setSpacing(2);
    m_categoryLayout = layout;

    // ---- 头部：[汉堡按钮][品牌标题] ----
    // 折叠后品牌文字隐藏，按钮靠 m_navHeaderLayout 的对齐切到居中。
    m_brandTitle = new QLabel(QStringLiteral("SlexionTools"), m_categoryPanel);
    m_brandTitle->setObjectName(QStringLiteral("BrandTitle"));
    m_brandTitle->setFont(
        Typography::fontStyle(Typography::FontRole::Title).toQFont());

    auto* navToggle = new fluent::basicinput::Button(m_categoryPanel);
    navToggle->setFluentStyle(fluent::basicinput::Button::Subtle);
    navToggle->setFluentSize(fluent::basicinput::Button::Small);
    navToggle->setFixedSize(32, 32);
    navToggle->setIconGlyph(QStringLiteral("ic_fluent_navigation_20_regular"), 18);
    navToggle->setToolTip(QStringLiteral("折叠 / 展开侧边栏"));
    navToggle->setAccessibleName(QStringLiteral("折叠 / 展开侧边栏"));
    connect(navToggle, &QAbstractButton::clicked, this, [this] {
        setNavCollapsed(!m_navCollapsed, true);
    });
    m_navToggle = navToggle;

    m_navHeaderLayout = new QHBoxLayout;
    m_navHeaderLayout->setContentsMargins(0, 0, 0, 0);
    m_navHeaderLayout->setSpacing(8);
    m_navHeaderLayout->addWidget(m_navToggle, 0,
                                 Qt::AlignLeft | Qt::AlignVCenter);
    m_navHeaderLayout->addWidget(m_brandTitle, 1);
    layout->addLayout(m_navHeaderLayout);

    m_brandSubtitle = new QLabel(
        QStringLiteral("Windows 10 / 11 调优工具箱 · Fluent 版"), m_categoryPanel);
    m_brandSubtitle->setObjectName(QStringLiteral("BrandSubtitle"));
    m_brandSubtitle->setWordWrap(true);
    m_brandSubtitle->setFont(
        Typography::fontStyle(Typography::FontRole::Caption).toQFont());

    layout->addWidget(m_brandSubtitle);
    layout->addSpacing(18);

    m_categoryTree = new QTreeWidget(m_categoryPanel);
    m_categoryTree->setObjectName(QStringLiteral("CategoryTree"));
    m_categoryTree->setHeaderHidden(true);
    m_categoryTree->setRootIsDecorated(true);
    m_categoryTree->setAnimated(true);
    // 缩进 26：一级分类多了 20px 图标，二级文字要正好落在父级文字的左缘下方，
    // 不能比父级文字更靠左（18 时就会「顶出去」，看起来像层级断掉）。
    m_categoryTree->setIndentation(26);
    // 用 sizeHint 拉开行距，必须关掉统一行高，否则 sizeHint 会被忽略
    m_categoryTree->setUniformRowHeights(false);
    m_categoryTree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_categoryTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_categoryTree->setFrameShape(QFrame::NoFrame);
    m_categoryTree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_categoryTree->setAutoFillBackground(false);
    m_categoryTree->viewport()->setAutoFillBackground(false);
    // 图标固定 20px：折叠态委托按 option.decorationSize 居中绘制，
    // 若沿用样式的 16px 会把 20px 位图缩一遍，线条发虚。
    m_categoryTree->setIconSize(QSize(20, 20));

    // 折叠态（rail）交给委托处理：文字隐去、图标在整行居中；展开态照旧走 QSS。
    auto* railDelegate = new CategoryRailDelegate(this);
    m_categoryItemDelegate = railDelegate;
    m_categoryTree->setItemDelegate(railDelegate);

    // 分类树完全由 TweakCatalog 驱动
    const QList<TweakCategoryGroup> model = TweakCatalog::groups();
    for (const TweakCategoryGroup& group : model) {
        auto* topItem = new QTreeWidgetItem(m_categoryTree);
        topItem->setText(0, group.name);
        topItem->setData(0, Qt::UserRole, group.id);
        topItem->setData(0, Qt::UserRole + 1, group.description);
        topItem->setSizeHint(0, QSize(0, 38));
        // Fluent 图标：取自内置 Fluent UI System Icons 字体（见 ui/fluenticons.h）。
        // 只给一级分类配图标——二级页 40 多个，全配上反而糊成一排噪点。
        // 图标留白靠图标本身的光学边距，不用再套 padding。
        topItem->setIcon(0, FluentIcons::themed(FluentIcons::forCategory(group.id), 20));

        for (const TweakCategory& child : group.children) {
            auto* childItem = new QTreeWidgetItem(topItem);
            childItem->setText(0, child.name);
            childItem->setData(0, Qt::UserRole, child.id);
            childItem->setData(0, Qt::UserRole + 1, child.description);
            childItem->setSizeHint(0, QSize(0, 34));
        }
    }

    layout->addWidget(m_categoryTree, 1);

    connect(m_categoryTree, &QTreeWidget::currentItemChanged, this,
            &MainWindow::onCategoryChanged);
}

// =============================================================================
//  可折叠侧边栏（Fluent NavigationView 的 compact 档）
// =============================================================================

// 只改形态，不动宽度与状态：折叠 = 图标栏，展开 = 完整的分类树。
void MainWindow::applyNavCollapsedVisuals(bool collapsed)
{
    applyCategoryRailMode(collapsed);

    if (m_brandTitle)
        m_brandTitle->setVisible(!collapsed);
    if (m_brandSubtitle)
        m_brandSubtitle->setVisible(!collapsed);
    if (m_navToggle)
        m_navToggle->setToolTip(collapsed ? QStringLiteral("展开侧边栏")
                                          : QStringLiteral("折叠侧边栏"));

    if (m_categoryLayout)
        m_categoryLayout->setContentsMargins(collapsed ? kNavRailMargin
                                                       : kNavExpandedMargin);
    // 折叠时品牌标题让位，按钮在 40px 内容宽里居中；展开时回到标题左边
    if (m_navHeaderLayout && m_navToggle) {
        m_navHeaderLayout->setAlignment(
            m_navToggle,
            collapsed ? Qt::Alignment(Qt::AlignCenter)
                      : (Qt::AlignLeft | Qt::AlignVCenter));
    }
}

void MainWindow::applyCategoryRailMode(bool rail)
{
    if (!m_categoryTree)
        return;

    if (auto* del = static_cast<CategoryRailDelegate*>(m_categoryItemDelegate))
        del->setRail(rail);

    // 折叠那一刻记下当前分类（可能停在二级页），展开时还原；
    // 折叠期间只在一级分类之间切换，onCategoryChanged 会覆盖这个记录。
    if (rail) {
        if (QTreeWidgetItem* cur = m_categoryTree->currentItem())
            m_railSelection = cur->data(0, Qt::UserRole).toString();
    }

    {
        // 形态变化不改内容页：选择项只在树内挪动，且不广播 currentItemChanged
        const QSignalBlocker blocker(m_categoryTree);

        for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* top = m_categoryTree->topLevelItem(i);
            for (int j = 0; j < top->childCount(); ++j)
                top->child(j)->setHidden(rail);
            top->setExpanded(!rail);
        }

        m_categoryTree->setRootIsDecorated(!rail);   // 折叠态不需要展开箭头
        m_categoryTree->setIndentation(rail ? 0 : 26);
        // 竖向滚动条保持 AsNeeded：56px 宽、约 555 logical 高装不下 16 个一级分类，
        // 藏掉滚动条用户就不知道下面还有分类。图标居中按视口算，条宽固定时不抖。

        QTreeWidgetItem* cur = m_categoryTree->currentItem();
        if (rail) {
            if (cur && cur->parent())
                m_categoryTree->setCurrentItem(cur->parent());
        } else if (!m_railSelection.isEmpty()) {
            QTreeWidgetItem* target = nullptr;
            for (int i = 0; i < m_categoryTree->topLevelItemCount() && !target; ++i) {
                QTreeWidgetItem* top = m_categoryTree->topLevelItem(i);
                if (top->data(0, Qt::UserRole).toString() == m_railSelection) {
                    target = top;
                    break;
                }
                for (int j = 0; j < top->childCount(); ++j) {
                    QTreeWidgetItem* child = top->child(j);
                    if (child->data(0, Qt::UserRole).toString() == m_railSelection) {
                        target = child;
                        break;
                    }
                }
            }
            if (target) {
                m_categoryTree->setCurrentItem(target);
                m_categoryTree->doItemsLayout();
                m_categoryTree->scrollToItem(target);
            }
        }
    }

    m_categoryTree->viewport()->update();

    // 隐藏子项 / 改缩进之后 item 几何还是旧的，必须先强制重排，
    // 否则 scrollToItem 会按旧的行高算位置，滚不到位。
    m_categoryTree->doItemsLayout();
    ensureCurrentCategoryVisible();

    // 布局真正落定在下一帧（尤其展开态，父项同时展开 + 加宽），再兜一次
    QTreeWidget* tree = m_categoryTree;
    QTimer::singleShot(0, tree, [this] { ensureCurrentCategoryVisible(); });
}

void MainWindow::ensureCurrentCategoryVisible()
{
    if (!m_categoryTree)
        return;

    // rail 态行高统一（全是一级项 38），把滚动值对到行边界，避免折叠瞬间
    // 顶部露出半个图标（对齐只会减小 value，所以后面再 scrollToItem 兜一次）。
    // 展开态是一级 38 + 二级 34 混排，行对齐反而会切出半行，改用「居中」：
    // 当前项两边都有内容，不会出现贴着底边、顶上半行的扎眼构图。
    // rail 与展开态都让当前项落在视口中部：
    // 靠边对齐时视口高度不含行高的整数倍，顶部必定露出半行图标，很扎眼；
    // 居中后上下各留一半，看起来是列表自然停在那儿。
    if (QTreeWidgetItem* cur = m_categoryTree->currentItem())
        m_categoryTree->scrollToItem(cur, QAbstractItemView::PositionAtCenter);
}

void MainWindow::setNavCollapsed(bool collapsed, bool animate)
{
    if (!m_categoryPanel || m_navCollapsed == collapsed)
        return;

    m_navCollapsed = collapsed;
    saveNavCollapsedState();

    // 先切形态再动宽度：收展过程中图标已经居中，看到的只是「文字消失 / 图标左移」，
    // 不会有文字被裁成半个字的中间帧。
    applyNavCollapsedVisuals(collapsed);

    const int target = collapsed ? kNavRailWidth : kNavExpandedWidth;
    if (!animate) {
        m_categoryPanel->setFixedWidth(target);
        return;
    }

    if (!m_navAnim) {
        m_navAnim = new QVariantAnimation(this);
        m_navAnim->setDuration(kNavAnimMs);
        m_navAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_navAnim, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& v) {
                    if (m_categoryPanel)
                        m_categoryPanel->setFixedWidth(v.toInt());
                });
    }
    m_navAnim->stop();
    m_navAnim->setStartValue(m_categoryPanel->width());
    m_navAnim->setEndValue(target);
    m_navAnim->start();
}

void MainWindow::loadNavCollapsedState()
{
    quint32 value = 0;   // 默认展开
    RegUtil::readDword(HKEY_CURRENT_USER,
                       QStringLiteral("Software\\Slexion\\SlexionTools\\Ui"),
                       QStringLiteral("NavCollapsed"), &value, RegUtil::View::Auto);
    m_navCollapsed = value != 0;

    if (m_navCollapsed) {
        applyNavCollapsedVisuals(true);
        m_categoryPanel->setFixedWidth(kNavRailWidth);
    }
}

void MainWindow::saveNavCollapsedState() const
{
    RegUtil::writeDword(HKEY_CURRENT_USER,
                        QStringLiteral("Software\\Slexion\\SlexionTools\\Ui"),
                        QStringLiteral("NavCollapsed"), m_navCollapsed ? 1u : 0u,
                        RegUtil::View::Auto);
}

void MainWindow::buildOptionPanel()
{
    m_optionScroll = new QScrollArea(this);
    m_optionScroll->setObjectName(QStringLiteral("OptionScroll"));
    m_optionScroll->setWidgetResizable(true);
    m_optionScroll->setFrameShape(QFrame::NoFrame);
    m_optionScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_optionScroll->setAutoFillBackground(false);
    m_optionScroll->viewport()->setAutoFillBackground(false);

    m_optionContainer = new QWidget;
    m_optionContainer->setObjectName(QStringLiteral("OptionContainer"));
    m_optionContainer->setAutoFillBackground(false);

    m_optionLayout = new QVBoxLayout(m_optionContainer);
    m_optionLayout->setContentsMargins(28, 24, 28, 24);
    m_optionLayout->setSpacing(18);

    // 页面切换时的淡入动画挂在整个内容容器上，避免逐卡片动画造成闪烁。
    m_pageOpacity = new QGraphicsOpacityEffect(m_optionContainer);
    m_pageOpacity->setOpacity(1.0);
    m_optionContainer->setGraphicsEffect(m_pageOpacity);

    m_optionScroll->setWidget(m_optionContainer);
}

void MainWindow::buildActionBar()
{
    // [SlexionTools] 这里原本是 fluent::layout::Card：Card 画的是 bgLayer（浅色 #FFFFFF），
    // 与下面状态栏的 bgCanvas（浅色 #F3F3F3）形成两条颜色不同的横带。改成普通 QFrame，
    // 由 useOpaqueFluentSurface() 统一刷 bgCanvas，跟状态栏、内容区同一底色。
    m_actionBar = new QFrame(this);
    m_actionBar->setObjectName(QStringLiteral("ActionBar"));
    m_actionBar->setFrameShape(QFrame::NoFrame);
    m_actionBar->setContentsMargins(0, 0, 0, 0);

    auto* layout = new QHBoxLayout(m_actionBar);
    layout->setContentsMargins(20, 10, 20, 10);
    layout->setSpacing(10);

    // 原来这里有一条长文案（修改注册表风险提示）占掉整行，把按钮全推到右侧。
    // 文案已移到内容区顶部的 InfoBar，操作栏只剩按钮，靠右对齐。
    layout->addStretch(1);

    auto makeActionButton = [this](const QString& text, const QString& glyph) {
        auto* b = new fluent::basicinput::Button(text, m_actionBar);
        b->setFluentSize(fluent::basicinput::Button::Small);
        // 小按钮按 WinUI 用 16px 图标档；字形由内置 Fluent 图标字体绘制，
        // 颜色跟随按钮文字色（Accent 按钮即白字/深字），不用另外着色。
        if (!glyph.isEmpty())
            b->setIconGlyph(glyph, 16);
        return b;
    };

    m_btnReload = makeActionButton(QStringLiteral("重新读取"),
                                   QStringLiteral("ic_fluent_arrow_clockwise_20_regular"));
    m_btnReload->setToolTip(QStringLiteral("丢弃当前页面的未保存改动，重新从注册表读取真实值"));

    m_btnBackup = makeActionButton(QStringLiteral("备份注册表"),
                                   QStringLiteral("ic_fluent_save_20_regular"));
    m_btnBackup->setToolTip(QStringLiteral("把当前分类涉及的注册表键导出为 .reg 备份文件（只读操作）"));

    m_btnRestore = makeActionButton(QStringLiteral("恢复系统默认"),
                                    QStringLiteral("ic_fluent_arrow_undo_20_regular"));
    m_btnRestore->setObjectName(QStringLiteral("DangerButton"));
    static_cast<fluent::basicinput::Button*>(m_btnRestore)->setCriticalOnHover(true);
    m_btnRestore->setToolTip(QStringLiteral("把当前分类下的调优项改回 Windows 默认值（需要管理员权限）"));

    m_btnApply = makeActionButton(QStringLiteral("应用更改"),
                                 QStringLiteral("ic_fluent_checkmark_20_regular"));
    m_btnApply->setObjectName(QStringLiteral("PrimaryButton"));
    static_cast<fluent::basicinput::Button*>(m_btnApply)->setFluentStyle(
        fluent::basicinput::Button::Accent);
    m_btnApply->setToolTip(QStringLiteral("把改动写入注册表（写前自动备份，高风险项需二次确认）"));

    layout->addWidget(m_btnReload, 0);
    layout->addWidget(m_btnBackup, 0);
    layout->addWidget(m_btnRestore, 0);
    layout->addWidget(m_btnApply, 0);

    connect(m_btnReload,  &QPushButton::clicked, this, &MainWindow::onReloadPage);
    connect(m_btnBackup,  &QPushButton::clicked, this, &MainWindow::onBackupRegistry);
    connect(m_btnRestore, &QPushButton::clicked, this, &MainWindow::onRestoreDefaults);
    connect(m_btnApply,   &QPushButton::clicked, this, &MainWindow::onApplyChanges);
}

void MainWindow::buildStatusBar()
{
    m_statusBar = new QWidget(this);
    m_statusBar->setObjectName(QStringLiteral("StatusBar"));
    m_statusBar->setAutoFillBackground(false);

    auto* layout = new QHBoxLayout(m_statusBar);
    layout->setContentsMargins(20, 4, 20, 6);
    layout->setSpacing(16);

    m_statusModeLabel = new QLabel(m_statusBar);
    m_statusModeLabel->setObjectName(QStringLiteral("StatusModeLabel"));

    m_statusPendingLabel = new QLabel(m_statusBar);
    m_statusPendingLabel->setObjectName(QStringLiteral("StatusModeLabel"));

    m_statusHintLabel = new QLabel(m_statusBar);
    m_statusHintLabel->setObjectName(QStringLiteral("StatusHintLabel"));

    layout->addWidget(m_statusModeLabel);
    layout->addWidget(m_statusPendingLabel);
    layout->addWidget(m_statusHintLabel, 1);

    // 右侧：强调色来源切换（系统强调色 / Fluent 内置蓝）。
    // 放在状态栏而不是新建设置页：只有一项偏好，随手可及即可。
    auto* accentBtn = new fluent::basicinput::Button(m_statusBar);
    accentBtn->setObjectName(QStringLiteral("AccentModeButton"));
    accentBtn->setFluentSize(fluent::basicinput::Button::Small);
    accentBtn->setFluentStyle(fluent::basicinput::Button::Subtle);
    accentBtn->setIconGlyph(QStringLiteral("ic_fluent_color_20_regular"), 16);
    m_btnAccentMode = accentBtn;
    connect(m_btnAccentMode, &QPushButton::clicked, this, &MainWindow::onToggleAccentFollow);
    layout->addWidget(m_btnAccentMode, 0);

    updateAccentModeButton();
}

// 状态栏按钮文案：直接表明当前状态，点击即切换
void MainWindow::updateAccentModeButton()
{
    if (!m_btnAccentMode)
        return;

    const bool follow = followSystemAccent();
    m_btnAccentMode->setText(follow ? QStringLiteral("强调色：跟随系统")
                                    : QStringLiteral("强调色：Fluent 蓝"));
    m_btnAccentMode->setToolTip(
        follow ? QStringLiteral("当前使用 Windows 系统强调色，点击改为固定 Fluent 内置蓝色")
               : QStringLiteral("当前固定为 Fluent 内置蓝色，点击改为跟随系统强调色"));
}

void MainWindow::onToggleAccentFollow()
{
    const bool next = !followSystemAccent();
    setFollowSystemAccent(next);

    // 只重刷强调色相关部分：applySystemAccent 内部会 refreshTheme 全量重绘 Fluent 控件；
    // 风险徽章不随强调色变化（已是固定语义色），这里只需同步按钮文案。
    applySystemAccent();
    updateAccentModeButton();
    updateStatusMessage(next ? QStringLiteral("强调色已改为跟随系统")
                             : QStringLiteral("强调色已固定为 Fluent 内置蓝色"),
                       4000);
}

// =============================================================================
//  页面构建
// =============================================================================
void MainWindow::clearOptionPage()
{
    if (!m_optionLayout)
        return;

    m_controls.clear();
    m_stateLabels.clear();
    m_currentItems.clear();
    m_itemById.clear();

    while (QLayoutItem* item = m_optionLayout->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
}

void MainWindow::onCategoryChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous)
{
    Q_UNUSED(previous)
    if (!current)
        return;

    TweakCategory category;
    category.id          = current->data(0, Qt::UserRole).toString();
    category.name        = current->text(0);
    category.description = current->data(0, Qt::UserRole + 1).toString();

    // 折叠态下用户点了别的图标：记住这个一级分类，展开时回到它（而不是折叠前的旧项）
    if (m_navCollapsed)
        m_railSelection = category.id;

    showCategoryPage(category);
}

void MainWindow::selectCategory(const QString& categoryId)
{
    if (!m_categoryTree)
        return;

    QTreeWidgetItem* fallback = nullptr;
    for (int i = 0; i < m_categoryTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* top = m_categoryTree->topLevelItem(i);
        for (int j = 0; j < top->childCount(); ++j) {
            QTreeWidgetItem* child = top->child(j);
            if (!fallback)
                fallback = child;
            if (!categoryId.isEmpty() && child->data(0, Qt::UserRole).toString() == categoryId) {
                m_categoryTree->setCurrentItem(child);
                return;
            }
        }
    }
    if (fallback)
        m_categoryTree->setCurrentItem(fallback);
}

void MainWindow::showCategoryPage(const TweakCategory& category)
{
    clearOptionPage();
    m_currentCategoryId = category.id;

    // ---------------- 页面头部 ----------------
    auto* title = new QLabel(category.name, m_optionContainer);
    title->setObjectName(QStringLiteral("PageTitle"));

    auto* description = new QLabel(category.description, m_optionContainer);
    description->setObjectName(QStringLiteral("PageDescription"));
    description->setWordWrap(true);

    m_optionLayout->addWidget(title);
    m_optionLayout->addWidget(description);
    m_optionLayout->addSpacing(6);

    // ---------------- 条目卡片 ----------------
    m_currentItems = TweakCatalog::items(category.id);

    if (m_currentItems.isEmpty()) {
        auto* emptyCard = new QFrame(m_optionContainer);
        emptyCard->setObjectName(QStringLiteral("TweakCard"));
        auto* emptyLayout = new QVBoxLayout(emptyCard);
        emptyLayout->setContentsMargins(18, 16, 18, 16);

        auto* emptyTitle = new QLabel(QStringLiteral("该分类暂无调优项"), emptyCard);
        emptyTitle->setObjectName(QStringLiteral("TweakTitle"));
        auto* emptyDesc = new QLabel(
            QStringLiteral("左侧分类树中的每一个子页都对应 TweakCatalog 里的一组数据。"),
            emptyCard);
        emptyDesc->setObjectName(QStringLiteral("TweakDescription"));
        emptyDesc->setWordWrap(true);

        emptyLayout->addWidget(emptyTitle);
        emptyLayout->addWidget(emptyDesc);
        m_optionLayout->addWidget(emptyCard);
    } else {
        for (const TweakItem& item : m_currentItems) {
            m_itemById.insert(item.id, item);
            m_optionLayout->addWidget(createTweakCard(item));
        }
    }

    m_optionLayout->addStretch(1);

    applyAdminPolicy();
    updatePendingStatus();

    if (m_optionScroll->verticalScrollBar())
        m_optionScroll->verticalScrollBar()->setValue(0);

    updateStatusMessage(QStringLiteral("当前分类：%1（%2 项）")
                            .arg(category.name)
                            .arg(m_currentItems.size()));

    // Fluent 页面切换：淡入 + 轻微下落，时长 / 缓动走 Fluent token。
    auto& motion = fluent::MotionPolicy::instance();
    if (motion.shouldAnimate()) {
        const int duration = motion.resolvedDuration(::Animation::Duration::Normal);
        const QEasingCurve easing =
            ::Animation::getEasing(::Animation::EasingType::Decelerate);

        if (m_pageOpacity) {
            m_pageOpacity->setOpacity(0.0);
            auto* fade =
                new QPropertyAnimation(m_pageOpacity, QByteArrayLiteral("opacity"), this);
            fade->setDuration(duration);
            fade->setStartValue(0.0);
            fade->setEndValue(1.0);
            fade->setEasingCurve(easing);
            fade->start(QAbstractAnimation::DeleteWhenStopped);
        }

        // QMargins 没有默认的 QVariant 插值器，用 int 动画驱动上边距。
        auto* slide = new QVariantAnimation(this);
        slide->setDuration(duration);
        slide->setStartValue(16);
        slide->setEndValue(0);
        slide->setEasingCurve(easing);
        connect(slide, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& value) {
                    if (m_optionLayout)
                        m_optionLayout->setContentsMargins(28, 24 + value.toInt(), 28, 24);
                });
        connect(slide, &QVariantAnimation::finished, this, [this] {
            if (m_optionLayout)
                m_optionLayout->setContentsMargins(28, 24, 28, 24);
        });
        slide->start(QAbstractAnimation::DeleteWhenStopped);
    }
}

QWidget* MainWindow::createTweakCard(const TweakItem& item)
{
    auto* card = new fluent::layout::Card(m_optionContainer);
    card->setObjectName(QStringLiteral("TweakCard"));
    card->setAppearance(fluent::layout::Card::Layer);

    auto* layout = new QHBoxLayout(card);
    layout->setContentsMargins(18, 14, 18, 14);
    layout->setSpacing(16);

    // ---------------- 左侧：文字说明 ----------------
    auto* textLayout = new QVBoxLayout;
    textLayout->setSpacing(4);

    // ---- 标题行 ----
    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(8);

    auto* nameLabel = new QLabel(item.displayName, card);
    nameLabel->setObjectName(QStringLiteral("TweakTitle"));
    titleRow->addWidget(nameLabel);
    titleRow->addWidget(createRiskBadge(item.risk));

    if (item.needsElevation()) {
        auto* adminTag = new QLabel(QStringLiteral("需管理员"), card);
        adminTag->setObjectName(QStringLiteral("AdminTag"));
        titleRow->addWidget(adminTag);
    }
    if (item.requiresReboot) {
        auto* rebootTag = new QLabel(QStringLiteral("重启生效"), card);
        rebootTag->setObjectName(QStringLiteral("RebootTag"));
        titleRow->addWidget(rebootTag);
    }
    if (!item.win10Supported || !item.win11Supported) {
        auto* onlyTag = new QLabel(item.win11Supported ? QStringLiteral("仅 Win11")
                                                      : QStringLiteral("仅 Win10"), card);
        onlyTag->setObjectName(QStringLiteral("RebootTag"));
        titleRow->addWidget(onlyTag);
    }
    titleRow->addStretch(1);
    textLayout->addLayout(titleRow);

    // ---- 描述 ----
    auto* descLabel = new QLabel(item.description, card);
    descLabel->setObjectName(QStringLiteral("TweakDescription"));
    descLabel->setWordWrap(true);
    textLayout->addWidget(descLabel);

    // ---- 注册表路径 ----
    auto* regLabel = new QLabel(registryText(item), card);
    regLabel->setObjectName(QStringLiteral("RegPathLabel"));
    regLabel->setWordWrap(true);
    textLayout->addWidget(regLabel);

    // ---- Win10 / Win11 差异 ----
    const QString note = platformNote(item);
    if (!note.isEmpty()) {
        auto* noteLabel = new QLabel(note, card);
        noteLabel->setObjectName(QStringLiteral("PlatformNoteLabel"));
        noteLabel->setWordWrap(true);
        textLayout->addWidget(noteLabel);
    }

    // ---- 生效方式 ----
    const QString hintText = applyHint(item);
    if (!hintText.isEmpty()) {
        auto* hintLabel = new QLabel(hintText, card);
        hintLabel->setObjectName(QStringLiteral("PlatformNoteLabel"));
        textLayout->addWidget(hintLabel);
    }

    // ---- 当前值 ----
    auto* stateLabel = new QLabel(card);
    stateLabel->setObjectName(QStringLiteral("StateLabel"));
    stateLabel->setWordWrap(true);
    textLayout->addWidget(stateLabel);
    m_stateLabels.insert(item.id, stateLabel);

    layout->addLayout(textLayout, 1);

    // ---------------- 右侧：控件 ----------------
    QWidget* control = createControlForItem(item);
    control->setParent(card);
    control->setProperty("sxItemId", item.id);
    control->setProperty("sxRisk", QString::number(static_cast<int>(item.risk)));
    control->setProperty("sxRequiresAdmin", item.requiresAdmin);
    m_controls.insert(item.id, control);

    layout->addWidget(control, 0, Qt::AlignVCenter);

    updateStateLabel(item);
    return card;
}

QWidget* MainWindow::createControlForItem(const TweakItem& item)
{
    const TweakManager::State state = TweakManager::query(item);
    const TweakManager::State eff   = effectiveState(item, state);
    const QString hint = item.widgetHint;

    // ---------------- 复选框：开关 ----------------
    if (hint == QLatin1String("check")) {
        auto* box = new fluent::basicinput::CheckBox(QString(), nullptr);
        box->setChecked(TweakManager::matches(item, eff, item.onValue));
        box->setToolTip(QStringLiteral(
            "勾选 → 写入 %1\n取消 → %2\n\n%3")
            .arg(TweakManager::describe(item, item.onValue),
                 TweakManager::describe(item, item.offValue),
                 TweakManager::stateText(item, state)));
        connect(box, &QCheckBox::toggled, this, [this](bool) { onControlChanged(); });
        return box;
    }

    // ---------------- 单选组：多档位 ----------------
    if (hint == QLatin1String("radio")) {
        auto* container = new QWidget(nullptr);
        auto* layout = new QHBoxLayout(container);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);

        auto* group = new QButtonGroup(container);
        group->setExclusive(true);

        // 当前值 → 选中项；比对不出来时回落到 radioDefaultIndex。
        // 扩展形态（options）走 options 的 state 与主值比较，动作档位则问探测器。
        const QStringList labels = radioLabelsOf(item);
        const int currentIndex = currentOptionOf(item, state);

        for (int i = 0; i < labels.size(); ++i) {
            auto* radio = new fluent::basicinput::RadioButton(labels.at(i), container);
            group->addButton(radio, i);
            layout->addWidget(radio);
            if (i == currentIndex)
                radio->setChecked(true);
        }

        if (item.hasActionOption()) {
            // 动作型档位：选择即执行（与页面上的「执行」按钮同一套语义）。
            // 它们没有注册表值，进不了下面的「应用」流程，所以不能只挂 onControlChanged。
            connect(group, &QButtonGroup::idClicked, this,
                    [this, item](int id) { onOptionActionClicked(item, id); });
        } else {
            connect(group, &QButtonGroup::idClicked, this, [this](int) { onControlChanged(); });
        }
        return container;
    }

    // ---------------- 数值框 ----------------
    if (hint == QLatin1String("spin")) {
        auto* spin = new fluent::textfields::NumberBox(nullptr);
        spin->setRange(item.spinMin, item.spinMax);
        spin->setDisplayPrecision(0);
        spin->setAcceptsExpression(false);
        spin->setMinimumWidth(120);

        int value = static_cast<int>(item.spinDefault);
        if (state.exists) {
            if (state.existsAsDword())
                value = static_cast<int>(state.value.dword);
            else if (state.existsAsString())
                value = state.value.str.toInt();
        }
        if (value < item.spinMin) value = item.spinMin;
        if (value > item.spinMax) value = item.spinMax;
        spin->setValue(value);

        spin->setToolTip(QStringLiteral("系统默认：%1\n%2")
                             .arg(TweakManager::describe(item, item.defaultState),
                                  TweakManager::stateText(item, state)));
        connect(spin, &fluent::textfields::NumberBox::valueChanged, this,
                [this](double) { onControlChanged(); });
        return spin;
    }

    // ---------------- 颜色选择 ----------------
    if (hint == QLatin1String("color")) {
        auto* button = new fluent::basicinput::Button(QString(), nullptr);
        button->setMinimumWidth(140);
        button->setFluentSize(fluent::basicinput::Button::Small);

        quint32 color = kColorUnset;
        if (state.exists && state.existsAsDword())
            color = state.value.dword;

        auto refreshButton = [button](quint32 value) {
            if (value == kColorUnset) {
                button->setIcon(QIcon());
                button->setText(QStringLiteral("未设置（跟随系统）"));
            } else {
                const QColor c = dwmToColor(value);
                QPixmap swatch(14, 14);
                swatch.fill(c);
                button->setIcon(QIcon(swatch));
                button->setText(c.name().toUpper());
            }
        };
        button->setProperty("sxColor", color);
        refreshButton(color);

        connect(button, &QPushButton::clicked, this, [this, button, refreshButton]() {
            const quint32 current = button->property("sxColor").toUInt();
            const QColor initial = (current == kColorUnset) ? QColor(0x00, 0x78, 0xD4)
                                                           : dwmToColor(current);
            const QColor chosen = QColorDialog::getColor(
                initial, this, QStringLiteral("选择颜色"));
            if (!chosen.isValid())
                return;
            const quint32 value = colorToDwm(chosen);
            button->setProperty("sxColor", value);
            refreshButton(value);
            onControlChanged();
        });
        return button;
    }

    // ---------------- 动作按钮 ----------------
    auto* button = new fluent::basicinput::Button(
        item.buttonText.isEmpty() ? QStringLiteral("执行") : item.buttonText, nullptr);
    button->setMinimumWidth(120);
    button->setFluentSize(fluent::basicinput::Button::Small);
    if (!item.description.isEmpty())
        button->setToolTip(item.description);

    connect(button, &QPushButton::clicked, this, [this, item]() { runActionItem(item); });
    return button;
}

QLabel* MainWindow::createRiskBadge(RiskLevel risk)
{
    auto* badge = new QLabel(riskText(risk), this);
    badge->setObjectName(QStringLiteral("RiskBadge"));
    badge->setProperty("riskLevel", QString::number(static_cast<int>(risk)));
    badge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    // 风险色取自 Fluent token（跟随当前系统明暗），不再依赖 cyberpunk.qss
    QPalette p = badge->palette();
    p.setColor(QPalette::WindowText, riskBadgeForeground(risk));
    badge->setPalette(p);
    badge->setFont(
        Typography::fontStyle(Typography::FontRole::Caption).toQFont());
    return badge;
}

// =============================================================================
//  状态刷新
// =============================================================================
void MainWindow::updateStateLabel(const TweakItem& item)
{
    QLabel* label = m_stateLabels.value(item.id);
    if (!label)
        return;

    const TweakManager::State state = TweakManager::query(item);
    QString text = TweakManager::stateText(item, state);

    // 动作型档位（BBR2 / DEP）没有注册表主值，stateText 只能给一句笼统的话；
    // 这里向探测器要真答案。探测失败（多为没有管理员权限）就如实说读不到，
    // 不用默认档位糊弄过去。
    if (item.hasActionOption() && !item.probeId.isEmpty()) {
        const int probed = probedOption(item);
        if (probed >= 0 && probed < item.options.size()) {
            text = QStringLiteral("当前：%1").arg(item.options.at(probed).label);
        } else {
            text = QStringLiteral("当前：读不出来");
            text += QStringLiteral("   ·   该状态不在注册表里，需用系统命令查询，"
                                   "通常要有管理员权限");
        }
    }

    if (!item.win10Supported && !item.win11Supported) {
        text += QStringLiteral("   ·   本项在当前系统上可能无效");
    } else if (item.win10Supported && !item.win11Supported) {
        text += QStringLiteral("   ·   仅 Win10 有效");
    } else if (!item.win10Supported && item.win11Supported) {
        text += QStringLiteral("   ·   仅 Win11 有效");
    }

    label->setText(text);
}

void MainWindow::refreshAllStates()
{
    for (const TweakItem& item : std::as_const(m_currentItems))
        updateStateLabel(item);
}

void MainWindow::updatePendingStatus()
{
    const int pending = collectPendingItems().size();

    if (m_statusPendingLabel)
        m_statusPendingLabel->setText(pending > 0
            ? QStringLiteral("待写入 %1 项").arg(pending)
            : QStringLiteral("无待写入改动"));

    if (m_btnApply)
        m_btnApply->setEnabled(pending > 0);
}

void MainWindow::onControlChanged()
{
    updatePendingStatus();
}

// =============================================================================
//  权限策略
// =============================================================================
void MainWindow::applyAdminPolicy()
{
    m_isAdmin = RegUtil::isRunningAsAdmin();

    int disabledCount = 0;
    for (auto it = m_controls.constBegin(); it != m_controls.constEnd(); ++it) {
        QWidget* control = it.value();
        if (!control)
            continue;

        const auto itemIt = m_itemById.constFind(it.key());
        if (itemIt == m_itemById.constEnd())
            continue;

        const bool needsElevation = itemIt->needsElevation();
        const bool enabled = m_isAdmin || !needsElevation;

        control->setEnabled(enabled);
        if (!enabled) {
            ++disabledCount;
            control->setToolTip(QStringLiteral(
                "【已禁用】该选项需要管理员权限。\n"
                "请右键以管理员身份运行 SlexionTools 后重试。\n"
                "风险等级：%1").arg(riskText(itemIt->risk)));
        }
    }

    // 「恢复系统默认」可能写 HKLM，非管理员时禁用；「备份注册表」是只读操作，始终可用
    if (m_btnRestore) {
        m_btnRestore->setEnabled(m_isAdmin);
        if (!m_isAdmin) {
            m_btnRestore->setToolTip(QStringLiteral(
                "【已禁用】恢复系统默认需要写入 HKEY_LOCAL_MACHINE，请以管理员身份运行。"));
        }
    }

    if (m_statusModeLabel) {
        m_statusModeLabel->setText(m_isAdmin ? QStringLiteral("管理员模式")
                                             : QStringLiteral("受限模式（非管理员）"));
    }
    if (!m_isAdmin && disabledCount > 0) {
        updateStatusMessage(QStringLiteral(
            "已禁用 %1 个高危选项：当前进程没有管理员权限。").arg(disabledCount));
    }
}

// =============================================================================
//  单选（含扩展形态）
// -----------------------------------------------------------------------------
//  老形态：radioValues[i] 与主值比 DWORD。
//  扩展形态：每个选项自带 state，同样是"与主值比"；
//            但动作型档位（BBR2 / DEP）根本没有主值，只能问探测器。
//  探测器要起 netsh / bcdedit 进程，因此结果按 probeId 缓存，
//  执行完动作后由 invalidateProbe() 主动失效。
// =============================================================================
int MainWindow::probedOption(const TweakItem& item) const
{
    if (item.probeId.isEmpty())
        return -1;

    auto it = m_probeCache.constFind(item.probeId);
    if (it == m_probeCache.constEnd())
        it = m_probeCache.insert(item.probeId, TweakActions::probe(item.probeId));
    return it.value();
}

void MainWindow::invalidateProbe(const QString& probeId) const
{
    if (!probeId.isEmpty())
        m_probeCache.remove(probeId);
}

int MainWindow::currentOptionOf(const TweakItem& item,
                                const TweakManager::State& state) const
{
    // ---------------- 扩展形态 ----------------
    if (!item.options.isEmpty()) {
        // ⚠ 挂探测器的条目（BBR2 / DEP）**必须**以探测结果为准，不能走 optionIndex：
        //   它们的档位都没有注册表目标，判定用 state 全是"删除该值"，
        //   而主值本来就不存在，于是每个档位都"匹配"，optionIndex 会稳定返回 0，
        //   把探测结果彻底架空 —— 界面就会永远停在第一档。
        int idx = -1;
        if (!item.probeId.isEmpty()) {
            idx = probedOption(item);
        } else {
            idx = TweakManager::optionIndex(item, state);
        }

        if (idx < 0 || idx >= item.options.size())
            idx = item.radioDefaultIndex;
        if (idx < 0 || idx >= item.options.size())
            idx = 0;
        return idx;
    }

    // ---------------- 老形态 ----------------
    if (state.exists && state.existsAsDword()) {
        const int idx = item.radioValues.indexOf(state.value.dword);
        if (idx >= 0)
            return idx;
    }
    return item.radioDefaultIndex;   // 可能是 -1，表示一档都不选
}

bool MainWindow::applyOptionIndex(const TweakItem& item, int index,
                                  QString* error, QString* messageOut)
{
    if (index < 0 || index >= item.options.size()) {
        if (error)
            *error = QStringLiteral("档位下标越界：%1（共 %2 档）")
                         .arg(index).arg(item.options.size());
        return false;
    }

    const TweakOption& opt = item.options.at(index);

    // ---------------- 动作档位（BBR2 / DEP）----------------
    if (!opt.actionId.isEmpty()) {
        const TweakActions::Result r = TweakActions::run(opt.actionId, opt.actionArg, this);
        // 成败都要让缓存失效：失败时界面必须退回系统真实状态
        invalidateProbe(item.probeId);
        if (!r.ok && error)
            *error = r.message;
        if (messageOut)
            *messageOut = r.message;
        return r.ok;
    }

    // ---------------- 注册表档位 ----------------
    HKEY root = RegUtil::rootFromName(item.regRoot);
    if (!root) {
        if (error)
            *error = QStringLiteral("无法解析根键：%1").arg(item.regRoot);
        return false;
    }
    return TweakManager::applyWrites(root, item.regSubKey, item.regView, opt.writes, error);
}

void MainWindow::onOptionActionClicked(const TweakItem& item, int index)
{
    if (index < 0 || index >= item.options.size())
        return;

    const TweakOption& opt = item.options.at(index);

    // 与动作项一视同仁：高风险二次确认，中风险一次确认
    const QString detail = QStringLiteral("即将执行「%1」。\n\n%2").arg(opt.label, item.description);
    if (item.isHighRisk()) {
        if (!confirmHighRisk(item.displayName, detail))
            return;
    } else if (item.risk == RiskLevel::Medium) {
        if (!confirmNormal(item.displayName, detail))
            return;
    }

    QString error;
    QString message;
    const bool ok = applyOptionIndex(item, index, &error, &message);

    // 把界面拉回系统真实状态：动作失败时不能停留在用户点的那一档
    refreshAllStates();
    if (QWidget* control = m_controls.value(item.id)) {
        if (auto* group = control->findChild<QButtonGroup*>()) {
            const int idx = currentOptionOf(item, TweakManager::query(item));
            if (QAbstractButton* b = group->button(idx))
                b->setChecked(true);
        }
    }

    if (ok) {
        updateStatusMessage(QStringLiteral("完成：%1 / %2").arg(item.displayName, opt.label), 8000);
        FluentMessage::info(this, QStringLiteral("操作完成"), message);
    } else {
        updateStatusMessage(QStringLiteral("操作失败：%1").arg(item.displayName), 8000);
        FluentMessage::warning(this, QStringLiteral("操作失败"), error);
    }
}

// =============================================================================
//  改动收集 / 写入
// =============================================================================
RegValue MainWindow::desiredValueFor(const TweakItem& item, QWidget* control,
                                     bool* valid) const
{
    if (valid)
        *valid = true;

    if (!control) {
        if (valid)
            *valid = false;
        return RegValue();
    }

    const QString hint = item.widgetHint;

    if (hint == QLatin1String("check")) {
        auto* box = qobject_cast<QCheckBox*>(control);
        if (!box) {
            if (valid) *valid = false;
            return RegValue();
        }
        return box->isChecked() ? item.onValue : item.offValue;
    }

    if (hint == QLatin1String("radio")) {
        const int id = selectedRadioIndex(control);

        // 扩展形态：用选项自己的 state 当"期望值"，
        // 于是上层的"是否有改动"判断（TweakManager::matches）与老形态完全一致。
        if (!item.options.isEmpty()) {
            // 动作型档位没有注册表目标，由 onOptionActionClicked 即时执行；
            // 报 valid=false 让「应用更改」流程跳过它，避免出现永远消不掉的"待写入"。
            if (id < 0 || id >= item.options.size()
                || !item.options.at(id).actionId.isEmpty()) {
                if (valid) *valid = false;
                return RegValue();
            }
            return item.options.at(id).state;
        }

        if (id < 0 || id >= item.radioValues.size()) {
            if (valid) *valid = false;
            return RegValue();
        }
        return RegValue::fromDword(item.radioValues.at(id));
    }

    if (hint == QLatin1String("spin")) {
        // Fluent NumberBox（基于 QLineEdit 自绘，不是 QSpinBox）
        if (auto* numberBox = qobject_cast<fluent::textfields::NumberBox*>(control)) {
            const int v = static_cast<int>(numberBox->value());
            if (item.valueType == TweakValueType::String
                || item.valueType == TweakValueType::ExpandString) {
                return RegValue::fromString(QString::number(v));
            }
            return RegValue::fromDword(static_cast<quint32>(v));
        }
        // 兼容旧 QSpinBox（若某处仍使用）
        auto* spin = qobject_cast<QSpinBox*>(control);
        if (!spin) {
            if (valid) *valid = false;
            return RegValue();
        }
        if (item.valueType == TweakValueType::String
            || item.valueType == TweakValueType::ExpandString) {
            return RegValue::fromString(QString::number(spin->value()));
        }
        return RegValue::fromDword(static_cast<quint32>(spin->value()));
    }

    if (hint == QLatin1String("color")) {
        const quint32 value = control->property("sxColor").toUInt();
        if (value == kColorUnset)
            return RegValue::absent();
        return RegValue::fromDword(value);
    }

    if (valid)
        *valid = false;
    return RegValue();
}

QList<TweakItem> MainWindow::collectPendingItems() const
{
    QList<TweakItem> result;

    for (const TweakItem& item : m_currentItems) {
        if (item.isAction() || !item.hasRegistryTarget())
            continue;

        QWidget* control = m_controls.value(item.id);
        if (!control || !control->isEnabled())
            continue;

        bool valid = false;
        const RegValue desired = desiredValueFor(item, control, &valid);
        if (!valid)
            continue;

        const TweakManager::State state = TweakManager::query(item);
        if (!TweakManager::matches(item, state, desired))
            result << item;
    }

    return result;
}

int MainWindow::writeItems(const QList<TweakItem>& items, bool toDefault,
                           QStringList* failures)
{
    int ok = 0;

    for (const TweakItem& item : items) {
        QString error;
        bool success = false;

        if (toDefault) {
            if (item.options.isEmpty()) {
                success = TweakManager::applyDefault(item, &error);
            } else {
                // 扩展形态：恢复默认 = 落回 optionsDefault 指定的那一档
                // （它可能一次要删 5 个值，也可能要写联动键，不能只写主值）
                const int di = qBound(0, item.radioDefaultIndex, item.options.size() - 1);
                success = applyOptionIndex(item, di, &error);
            }
        } else {
            QWidget* control = m_controls.value(item.id);
            bool valid = false;
            const RegValue desired = desiredValueFor(item, control, &valid);
            if (!valid)
                continue;
            if (item.options.isEmpty()) {
                success = TweakManager::apply(item, desired, &error);
            } else {
                success = applyOptionIndex(item, selectedRadioIndex(control), &error);
            }
        }

        if (success)
            ++ok;
        else if (failures)
            *failures << QStringLiteral("· %1\n    %2").arg(item.displayName, error);
    }

    return ok;
}

bool MainWindow::autoBackup(const QList<TweakItem>& items, QString* pathOut,
                            int* keyCountOut) const
{
    const QVector<RegUtil::Target> targets = backupTargetsFor(items);
    if (keyCountOut)
        *keyCountOut = targets.size();

    if (pathOut)
        pathOut->clear();

    if (targets.isEmpty())
        return true;          // 没有注册表目标 = 无需备份

    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    dir += QStringLiteral("/SlexionTools-backups");
    QDir().mkpath(dir);

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
    const QString file = dir + QStringLiteral("/SlexionTools_backup_") + stamp
                         + QStringLiteral(".reg");

    if (!RegUtil::exportTargets(targets, file))
        return false;

    if (pathOut)
        *pathOut = file;
    return true;
}

// =============================================================================
//  全局按钮
// =============================================================================
void MainWindow::onApplyChanges()
{
    const QList<TweakItem> pending = collectPendingItems();

    if (pending.isEmpty()) {
        updateStatusMessage(QStringLiteral("当前分类没有需要应用的改动。"), 5000);
        FluentMessage::info(
            this, QStringLiteral("没有改动"),
            QStringLiteral("当前分类下的调优项与注册表实际值一致，无需写入。"));
        return;
    }

    int highRiskCount = 0;
    for (const TweakItem& item : pending) {
        if (item.isHighRisk())
            ++highRiskCount;
    }

    // ---- 二次确认 ----
    const QString detail = QStringLiteral("共 %1 项将被写入注册表，其中高风险 %2 项。\n"
                                          "写入前会自动生成一份 .reg 备份。")
                               .arg(pending.size())
                               .arg(highRiskCount);
    const bool confirmed = (highRiskCount > 0)
                               ? confirmHighRisk(
                                     QStringLiteral("将 %1 个高风险项写入注册表").arg(highRiskCount),
                                     detail)
                               : confirmNormal(QStringLiteral("确认应用更改"), detail);
    if (!confirmed) {
        updateStatusMessage(QStringLiteral("已取消应用更改。"), 4000);
        return;
    }

    // ---- 自动备份（失败即中止，绝不在没有退路的情况下写系统）----
    QString backupPath;
    int keyCount = 0;
    if (!autoBackup(pending, &backupPath, &keyCount)) {
        FluentMessage::warning(
            this, QStringLiteral("备份失败，已取消写入"),
            QStringLiteral("无法生成注册表备份：\n%1\n\n"
                           "出于安全考虑，本次写入已中止。"
                           "可以先用「备份注册表」按钮手动导出到其它位置。")
                .arg(RegUtil::lastError()));
        return;
    }

    // ---- 写入 ----
    QStringList failures;
    const int written = writeItems(pending, false, &failures);

    refreshAllStates();
    updatePendingStatus();

    // ---- 汇总 ----
    bool needReboot = false;
    bool needSignOut = false;
    bool needExplorer = false;
    bool fontChanged = false;
    for (const TweakItem& item : pending) {
        needReboot = needReboot || item.requiresReboot;
        needSignOut = needSignOut || item.needsSignOut;
        needExplorer = needExplorer || item.needsExplorerRestart;
        fontChanged = fontChanged || (item.id == QLatin1String("misc.app.fontsize"));
    }

    QStringList notes;
    if (needReboot)   notes << QStringLiteral("其中包含需要重启的项，重启后生效。");
    else if (needSignOut) notes << QStringLiteral("其中包含需要注销的项，注销后生效。");
    if (needExplorer) notes << QStringLiteral("其中包含需要重启资源管理器的项，可在“系统维护工具”中操作。");
    if (!backupPath.isEmpty())
        notes << QStringLiteral("备份文件：\n%1").arg(backupPath);

    if (failures.isEmpty()) {
        updateStatusMessage(QStringLiteral("已写入 %1 项。").arg(written), 8000);
        FluentMessage::info(
            this, QStringLiteral("应用更改完成"),
            QStringLiteral("成功写入 %1 项注册表值。\n\n%2")
                .arg(written)
                .arg(notes.join(QStringLiteral("\n"))));
    } else {
        updateStatusMessage(QStringLiteral("写入 %1 项，%2 项失败。")
                                .arg(written).arg(failures.size()), 10000);
        FluentMessage::warning(
            this, QStringLiteral("部分项目写入失败"),
            QStringLiteral("成功 %1 项，失败 %2 项：\n\n%3\n\n%4\n\n"
                           "如需回滚，双击备份文件即可合并还原。")
                .arg(written)
                .arg(failures.size())
                .arg(failures.join(QStringLiteral("\n")))
                .arg(notes.join(QStringLiteral("\n"))));
    }

    // 界面字号改动后立即刷新皮肤
    if (fontChanged)
        applyApplicationTheme();
}

void MainWindow::onRestoreDefaults()
{
    QList<TweakItem> items;
    for (const TweakItem& item : std::as_const(m_currentItems)) {
        if (!item.isAction() && item.hasRegistryTarget())
            items << item;
    }

    if (items.isEmpty()) {
        FluentMessage::info(this, QStringLiteral("无可恢复项"),
                                 QStringLiteral("当前分类下没有关联注册表的调优项。"));
        return;
    }

    const bool ok = confirmHighRisk(
        QStringLiteral("把当前分类的 %1 项恢复为 Windows 默认值").arg(items.size()),
        QStringLiteral(
            "该操作会删除本工具写入的值，或把它们改写回系统默认值。\n"
            "部分项（UAC、Defender、锁屏、更新相关）恢复后需要重启才能生效。"));
    if (!ok) {
        updateStatusMessage(QStringLiteral("已取消恢复系统默认。"), 4000);
        return;
    }

    QString backupPath;
    int keyCount = 0;
    if (!autoBackup(items, &backupPath, &keyCount)) {
        FluentMessage::warning(this, QStringLiteral("备份失败，已取消"),
                             QStringLiteral("无法生成注册表备份：\n%1\n\n本次操作已中止。")
                                 .arg(RegUtil::lastError()));
        return;
    }

    QStringList failures;
    const int restored = writeItems(items, true, &failures);

    refreshAllStates();
    updatePendingStatus();

    if (failures.isEmpty()) {
        updateStatusMessage(QStringLiteral("已恢复 %1 项为系统默认。").arg(restored), 8000);
        FluentMessage::info(
            this, QStringLiteral("恢复完成"),
            QStringLiteral("已把 %1 项恢复为系统默认状态。\n\n备份文件：\n%2")
                .arg(restored)
                .arg(backupPath.isEmpty() ? QStringLiteral("（无需备份）") : backupPath));
    } else {
        FluentMessage::warning(
            this, QStringLiteral("部分项目恢复失败"),
            QStringLiteral("成功 %1 项，失败 %2 项：\n\n%3")
                .arg(restored).arg(failures.size())
                .arg(failures.join(QStringLiteral("\n"))));
    }
}

void MainWindow::onBackupRegistry()
{
    // 备份是只读操作，不需要管理员权限
    const QVector<RegUtil::Target> targets = backupTargetsFor(m_currentItems);

    if (targets.isEmpty()) {
        FluentMessage::info(
            this, QStringLiteral("没有需要备份的内容"),
            QStringLiteral("当前分类下没有关联注册表键的调优项。"));
        return;
    }

    const QString suggested = QDir::homePath() + QLatin1Char('/')
                              + RegUtil::defaultBackupFileName();
    const QString filePath = QFileDialog::getSaveFileName(
        this, QStringLiteral("备份注册表"), suggested,
        QStringLiteral("注册表备份文件 (*.reg)"));
    if (filePath.isEmpty())
        return;

    if (RegUtil::exportTargets(targets, filePath)) {
        updateStatusMessage(QStringLiteral("已备份 %1 个注册表键到 %2")
                                .arg(targets.size()).arg(filePath), 8000);
        FluentMessage::info(
            this, QStringLiteral("备份完成"),
            QStringLiteral("已导出 %1 个注册表键：\n%2\n\n"
                           "如需回滚，双击该 .reg 文件即可合并还原。")
                .arg(targets.size()).arg(filePath));
    } else {
        FluentMessage::warning(this, QStringLiteral("备份失败"),
                             QStringLiteral("导出注册表失败：\n%1").arg(RegUtil::lastError()));
    }
}

void MainWindow::onReloadPage()
{
    refreshAllStates();
    updatePendingStatus();
    updateStatusMessage(QStringLiteral("已重新读取注册表当前值。"), 4000);
}

// =============================================================================
//  动作型条目
// =============================================================================
void MainWindow::runActionItem(const TweakItem& item)
{
    // ---------------- 由主窗口处理的动作（需要文件对话框 / 全局条目表）----------------
    if (item.id == QLatin1String("backup.export")) {
        const QList<TweakItem> all = TweakCatalog::allItems();
        const QVector<RegUtil::Target> targets = backupTargetsFor(all);

        if (targets.isEmpty()) {
            FluentMessage::info(this, QStringLiteral("没有需要备份的内容"),
                                     QStringLiteral("没有可导出的注册表键。"));
            return;
        }

        const QString suggested = QDir::homePath() + QLatin1Char('/')
                                  + RegUtil::defaultBackupFileName();
        const QString filePath = QFileDialog::getSaveFileName(
            this, QStringLiteral("备份全部调优项涉及的注册表"), suggested,
            QStringLiteral("注册表备份文件 (*.reg)"));
        if (filePath.isEmpty())
            return;

        if (RegUtil::exportTargets(targets, filePath)) {
            FluentMessage::info(
                this, QStringLiteral("备份完成"),
                QStringLiteral("已导出 %1 个注册表键：\n%2").arg(targets.size()).arg(filePath));
        } else {
            FluentMessage::warning(this, QStringLiteral("备份失败"),
                                 QStringLiteral("导出失败：\n%1").arg(RegUtil::lastError()));
        }
        return;
    }

    if (item.id == QLatin1String("backup.import")) {
        const bool ok = confirmHighRisk(
            QStringLiteral("从 .reg 文件恢复注册表"),
            QStringLiteral("导入会把文件中的键值直接合并进注册表，覆盖当前设置。"
                           "请确认该文件是你自己导出的备份。"));
        if (!ok)
            return;

        const QString filePath = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择 .reg 备份文件"), QDir::homePath(),
            QStringLiteral("注册表备份文件 (*.reg)"));
        if (filePath.isEmpty())
            return;

        QString error;
        if (RegUtil::importFile(filePath, &error)) {
            refreshAllStates();
            updatePendingStatus();
            FluentMessage::info(this, QStringLiteral("恢复完成"),
                                     QStringLiteral("已合并：\n%1\n\n建议重启后确认效果。").arg(filePath));
        } else {
            FluentMessage::warning(this, QStringLiteral("恢复失败"),
                                 QStringLiteral("导入过程中出现问题：\n%1").arg(error));
        }
        return;
    }

    if (item.id == QLatin1String("tool.resetall")) {
        const QList<TweakItem> all = TweakCatalog::allItems();

        const bool ok = confirmHighRisk(
            QStringLiteral("把所有调优项恢复为 Windows 默认值"),
            QStringLiteral("将遍历本工具全部条目并逐项恢复默认，涉及 HKLM 与 HKCU 下的"
                           "大量键值。\n这是本工具威力最大的操作，执行前务必确认已备份。"));
        if (!ok)
            return;

        QString backupPath;
        int keyCount = 0;
        if (!autoBackup(all, &backupPath, &keyCount)) {
            FluentMessage::warning(this, QStringLiteral("备份失败，已取消"),
                                 QStringLiteral("无法生成备份：\n%1").arg(RegUtil::lastError()));
            return;
        }

        QStringList failures;
        QList<TweakItem> targets;
        for (const TweakItem& it : all) {
            if (!it.isAction() && it.hasRegistryTarget())
                targets << it;
        }

        // 全局恢复不依赖页面控件，直接写入默认值
        int restored = 0;
        for (const TweakItem& it : targets) {
            QString error;
            bool okItem = false;
            if (it.options.isEmpty()) {
                okItem = TweakManager::applyDefault(it, &error);
            } else {
                // 扩展形态：落回默认档位（可能要删一串值 / 写联动键）
                const int di = qBound(0, it.radioDefaultIndex, it.options.size() - 1);
                okItem = applyOptionIndex(it, di, &error);
            }

            if (okItem)
                ++restored;
            else
                failures << QStringLiteral("· %1\n    %2").arg(it.displayName, error);
        }

        refreshAllStates();
        updatePendingStatus();

        FluentMessage::info(
            this, QStringLiteral("全局恢复完成"),
            QStringLiteral("已恢复 %1 项（共 %2 项），失败 %3 项。\n\n备份文件：\n%4\n\n"
                           "建议重启系统后确认效果。")
                .arg(restored).arg(targets.size()).arg(failures.size())
                .arg(backupPath));
        return;
    }

    // ---------------- 高风险动作二次确认 ----------------
    if (item.isHighRisk()) {
        if (!confirmHighRisk(item.displayName, item.description))
            return;
    } else if (item.risk == RiskLevel::Medium) {
        // 中风险动作（重置类、菜单项增删）也给一次确认，避免连点误触
        if (!confirmNormal(item.displayName, item.description))
            return;
    }

    const TweakActions::Result result =
        TweakActions::run(item.actionId, item.actionArg, this);

    if (result.cancelled) {
        updateStatusMessage(QStringLiteral("已取消该操作。"), 4000);
        return;
    }

    if (result.ok) {
        updateStatusMessage(QStringLiteral("完成：%1").arg(item.displayName), 8000);
        // 表单式工具（XSudo）在对话框内自行展示结果，message 为空时不再弹空框。
        if (!result.message.isEmpty())
            FluentMessage::info(this, QStringLiteral("操作完成"), result.message);
    } else {
        updateStatusMessage(QStringLiteral("操作失败：%1").arg(item.displayName), 8000);
        FluentMessage::warning(this, QStringLiteral("操作失败"), result.message);
    }

    // 动作可能改变了注册表，刷新当前页显示
    refreshAllStates();
    updatePendingStatus();
}

// =============================================================================
//  辅助
// =============================================================================
void MainWindow::updateStatusMessage(const QString& text, int timeoutMs)
{
    if (!m_statusHintLabel)
        return;

    if (timeoutMs > 0) {
        m_statusHintLabel->setText(text);
        QTimer::singleShot(timeoutMs, this, [this]() {
            if (m_statusHintLabel)
                m_statusHintLabel->setText(QStringLiteral("系统：%1").arg(systemDescription()));
        });
    } else {
        m_statusHintLabel->setText(text);
    }
}

bool MainWindow::confirmHighRisk(const QString& title, const QString& detail)
{
    // Fluent 版高风险确认：警示文案融进正文，按钮固定「继续执行 / 取消」。
    // confirm() 默认按钮是取消（安全默认），与旧的 setDefaultButton(No) 一致——防误触。
    return FluentMessage::confirm(
        this, QStringLiteral("⚠ 高风险操作确认：%1").arg(title),
        detail + QStringLiteral(
                     "\n\n修改注册表存在系统风险，高危操作可能导致系统异常，"
                     "修改前务必备份。\n\n确定要继续吗？"),
        QStringLiteral("继续执行"), QStringLiteral("取消"),
        /*defaultCancel=*/true);   // 默认选中「取消」，防误触
}

bool MainWindow::confirmNormal(const QString& title, const QString& detail)
{
    return FluentMessage::confirm(
        this, title, detail + QStringLiteral("\n\n确定要继续吗？"),
        QStringLiteral("继续"), QStringLiteral("取消"));
}

// =============================================================================
//  事件处理
// =============================================================================
void MainWindow::showEvent(QShowEvent* event)
{
    fluent::windowing::Window::showEvent(event);
}

bool MainWindow::nativeEvent(const QByteArray& eventType, void* message,
                             compatibility::FluentNativeEventResult* result)
{
    // 先交给 FluentQt 处理原生 chrome / 背景相关消息
    const bool handled =
        fluent::windowing::Window::nativeEvent(eventType, message, result);

#ifdef Q_OS_WIN
    // 0x0320 = WM_DWMCOLORIZATIONCOLORCHANGED
    // Windows 在系统强调色改变时向所有顶层窗口广播该消息（一次改色会连发数条），
    // 用 150ms 去抖后再重读 AccentColor 并刷新，避免界面连续重绘闪烁。
    if (!handled && eventType == QByteArrayLiteral("windows_generic_MSG")) {
        auto* msg = static_cast<MSG*>(message);
        if (msg && msg->message == 0x0320 && m_accentDebounce) {
            m_accentDebounce->start();
        }
    }
#else
    Q_UNUSED(eventType);
    Q_UNUSED(message);
#endif

    return handled;
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    QSettings settings(QStringLiteral("Slexion"), QStringLiteral("SlexionTools"));
    settings.setValue(QStringLiteral("ui/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("ui/lastCategory"), m_currentCategoryId);
    settings.sync();

    fluent::windowing::Window::closeEvent(event);
}
