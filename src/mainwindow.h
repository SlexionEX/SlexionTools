// =============================================================================
//  SlexionTools - 主窗口 (mainwindow.h)
// -----------------------------------------------------------------------------
//  UI 结构（标题栏由 Windows 提供，见下方「外观方案」）：
//    ┌────────────────────────────┬──────────────────────────────────────┐
//    │ 左侧 QTreeWidget 分类树    │ 右侧 QScrollArea 调优项卡片           │
//    │ （15 个分类 / 41 个子页）   │  名称 + 风险徽章 + 说明 + 注册表路径   │
//    │                            │  + 当前值 + 控件（勾选/单选/数值/颜色/动作）│
//    ├────────────────────────────┴──────────────────────────────────────┤
//    │ 操作栏：[重新读取] [备份注册表] [恢复系统默认] [应用更改]           │
//    ├───────────────────────────────────────────────────────────────────┤
//    │ QStatusBar：权限模式 · 待写入项数 · 提示信息                        │
//    └───────────────────────────────────────────────────────────────────┘
//
//  【本阶段能力（已接入真实写入）】
//    · 分类与条目全部来自 TweakCatalog（数据驱动，加功能只改数据）
//    · 控件初始值 = 注册表当前值（TweakManager::query）
//    · 「应用更改」= 只写入真正改动过的项；写前自动备份 .reg；高风险二次确认
//    · 「恢复系统默认」= 把当前分类下的项改回 Windows 默认状态
//    · button 型条目由 TweakActions 执行（打开系统对话框 / 重置 / 创建快捷方式）
//
//  【外观方案】
//    Fluent Design 深色主题（MIT 授权的 FluentQt 静态库）：
//    窗口壳 = fluent::windowing::Window。Acrylic 材质只在标题栏与左侧
//    分类栏露出；右侧内容 / 操作栏 / 状态栏是不透明 Fluent 色。
//    标题栏走 Windows 原生窗口以保留最大化 / 最小化动画；控件 = FluentQt
//    的 Button / CheckBox / RadioButton / NumberBox / Card 等。
//    分类页切换带 Fluent 淡入 + 轻微下落动画。
//    旧赛博朋克 QSS 不再加载，仅作为历史参考保留在 resources/qss/。
//
//  ！！风险警告！！
//    修改注册表存在系统风险，高危操作可能导致系统异常，修改前务必备份。
// =============================================================================

#pragma once

#include <FluentQt/Windowing.h>

#include <QHash>
#include <QList>
#include <QString>

#include "tweakitem.h"
#include "tweakmanager.h"   // TweakManager::State（单选当前档位判定要用）

QT_BEGIN_NAMESPACE
class QCheckBox;
class QCloseEvent;
class QFrame;
class QGraphicsOpacityEffect;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QShowEvent;
class QStyledItemDelegate;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class QVariantAnimation;
class QVBoxLayout;
class QWidget;
QT_END_NAMESPACE

class MainWindow : public fluent::windowing::Window
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // 把 cyberpunk.qss 里的 @TOKEN@ 替换为配色值，返回可 setStyleSheet() 的完整样式表
    static QString buildCyberpunkStyleSheet();

    // 应用全局主题：Fusion 样式 + 赛博朋克调色板 + 样式表。
    // 在创建任何窗口之前调用一次；字体大小等设置变化后可再次调用刷新。
    static void applyApplicationTheme();

    // 当前生效的 Fluent 主题：跟随 Windows 系统配色（浅色 / 深色 / 高对比度）
    static fluent::FluentElement::Theme currentTheme();

    // 系统版本描述，例如 "Windows 11 Pro 24H2 (Build 26100)"
    static QString systemDescription();

    // 强调色来源：true = 跟随 Windows 系统强调色；false = 固定 Fluent 内置蓝色。
    // 存 HKCU\Software\Slexion\SlexionTools\Ui\FollowAccent（默认 1）。
    static bool followSystemAccent();
    static void setFollowSystemAccent(bool on);

    // 把当前应生效的强调色应用到 Fluent 主题（运行时改变也可重入）
    static void applySystemAccent();

    // 界面字号（来自本工具自己的注册表键，默认 13px）
    static int  appFontSizePx();

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool nativeEvent(const QByteArray& eventType, void* message,
                     compatibility::FluentNativeEventResult* result) override;

private slots:
    void onCategoryChanged(QTreeWidgetItem* current, QTreeWidgetItem* previous);
    void onApplyChanges();        // 【应用更改】
    void onRestoreDefaults();     // 【恢复系统默认】（当前分类）
    void onBackupRegistry();      // 【备份注册表】（当前分类）
    void onReloadPage();          // 【重新读取】
    void onControlChanged();      // 任一控件被改动 → 刷新待写入计数
    void onSystemColorSchemeChanged();  // 系统深浅色切换 → 全界面重刷配色
    void onToggleAccentFollow();        // 切换「强调色跟随系统 / 固定 Fluent 蓝」

private:
    // ---------------------- 界面构建 ----------------------
    void buildUi();
    void buildCategoryPanel();
    // 内容区顶部的风险提示条（Fluent InfoBar）；侧边栏与操作栏的旧提示文案已并入这里
    QWidget* buildRiskInfoBar(QWidget* parent);
    void buildOptionPanel();
    void buildActionBar();
    void buildStatusBar();

    // ---------------------- Fluent 可折叠侧边栏 ----------------------
    // 折叠形态 = NavigationView 的 compact 档：56px 宽的图标栏，只留 16 个一级分类，
    // 二级页与品牌文字隐去，图标在条目内水平居中（风险提示不在侧栏，见 buildRiskInfoBar）。
    void setNavCollapsed(bool collapsed, bool animate);
    void applyNavCollapsedVisuals(bool collapsed);   // 形态 / 边距 / 按钮对齐
    void applyCategoryRailMode(bool rail);   // 只切换内容形态，不碰宽度
    void ensureCurrentCategoryVisible();     // 重排后把当前项滚进视口并对齐到行边界
    void loadNavCollapsedState();
    void saveNavCollapsedState() const;

    // ---------------------- 页面构建 ----------------------
    void     clearOptionPage();
    void     showCategoryPage(const TweakCategory& category);
    QWidget* createTweakCard(const TweakItem& item);
    QWidget* createControlForItem(const TweakItem& item);
    QLabel*  createRiskBadge(RiskLevel risk);
    void     selectCategory(const QString& categoryId);

    // ---------------------- 状态刷新 ----------------------
    // 系统配色切换后，重刷那些不走 QPalette 自动传播、而是创建时写死颜色的小部件
    // （不透明表面色、风险徽章前景色、各类标题/副标题文字色）。
    void refreshThemeDependentColors();
    // 重新读取注册表，把控件与「当前值」标签刷新为最新状态
    void refreshAllStates();
    void updateStateLabel(const TweakItem& item);
    void updatePendingStatus();

    // ---------------------- 权限策略 ----------------------
    void applyAdminPolicy();

    // ---------------------- 单选（含扩展形态） ----------------------
    // 单选组当前的档位：先按注册表主值比对，比对不出来再问探测器（netsh / bcdedit）。
    // 探测开销不小（要起进程），所以结果按 probeId 缓存在 m_probeCache 里。
    int  currentOptionOf(const TweakItem& item, const TweakManager::State& state) const;
    // 动作型档位执行完必须让缓存失效，否则界面上还是旧档位
    void invalidateProbe(const QString& probeId) const;
    // 点击动作型档位：二次确认 → 执行 → 刷新状态
    void onOptionActionClicked(const TweakItem& item, int index);
    // 把第 index 档落盘（注册表档位走 TweakManager::applyWrites，动作档位走 TweakActions）
    // messageOut 只在动作档位有值（用于给用户看执行结果）
    bool applyOptionIndex(const TweakItem& item, int index, QString* error,
                          QString* messageOut = nullptr);
    // 探测器结果（带缓存）；-1 = 查不出来
    int  probedOption(const TweakItem& item) const;

    // ---------------------- 写入流程 ----------------------
    // 从控件推导出「期望的注册表值」；valid=false 表示该控件当前无法确定目标值
    RegValue desiredValueFor(const TweakItem& item, QWidget* control, bool* valid) const;

    // 收集当前页面上真正改动过的条目
    QList<TweakItem> collectPendingItems() const;

    // 写入一组条目；toDefault=true 表示写入系统默认值
    // 返回实际成功写入的条目数
    int writeItems(const QList<TweakItem>& items, bool toDefault, QStringList* failures);

    // 写之前自动备份到「文档\SlexionTools-backups」，返回是否成功。
    // pathOut = 备份文件路径（无注册表目标时为空）；keyCountOut = 备份的键数量。
    bool autoBackup(const QList<TweakItem>& items, QString* pathOut, int* keyCountOut) const;

    // 执行动作型条目（含备份 / 全局恢复等由本窗口处理的动作）
    void runActionItem(const TweakItem& item);

    bool confirmHighRisk(const QString& title, const QString& detail);
    bool confirmNormal(const QString& title, const QString& detail);

    // ---------------------- 辅助 ----------------------
    void updateStatusMessage(const QString& text, int timeoutMs = 0);
    void updateAccentModeButton();   // 刷新状态栏「强调色」按钮文案与提示

    // ---------------------- 控件成员 ----------------------
    QWidget*     m_categoryPanel    = nullptr;
    QTreeWidget* m_categoryTree     = nullptr;
    // 折叠侧边栏
    QVBoxLayout*   m_categoryLayout  = nullptr;
    QHBoxLayout*   m_navHeaderLayout = nullptr;
    QLabel*        m_brandTitle      = nullptr;
    QLabel*        m_brandSubtitle   = nullptr;
    QPushButton*   m_navToggle       = nullptr;   // 汉堡按钮：折叠 / 展开
    QStyledItemDelegate* m_categoryItemDelegate = nullptr;
    QVariantAnimation*   m_navAnim   = nullptr;   // 侧栏宽度动画
    bool           m_navCollapsed    = false;
    QString        m_railSelection;              // 折叠瞬间选中的分类 id，展开时还原
    QWidget*     m_contentSurface   = nullptr;   // 右侧内容卡片（只左上角圆角，自绘底色）
    QScrollArea* m_optionScroll     = nullptr;
    QWidget*     m_optionContainer  = nullptr;
    QVBoxLayout* m_optionLayout     = nullptr;
    QGraphicsOpacityEffect* m_pageOpacity = nullptr;   // 分类页淡入动画

    QFrame*      m_actionBar        = nullptr;
    QWidget*     m_statusBar        = nullptr;   // Fluent 窗口中用普通 QWidget 代替 QMainWindow::statusBar()
    QPushButton* m_btnReload        = nullptr;
    QPushButton* m_btnBackup        = nullptr;
    QPushButton* m_btnRestore       = nullptr;
    QPushButton* m_btnApply         = nullptr;

    QLabel*      m_statusModeLabel    = nullptr;
    QLabel*      m_statusPendingLabel = nullptr;
    QLabel*      m_statusHintLabel    = nullptr;
    QPushButton* m_btnAccentMode      = nullptr;   // 状态栏右侧：强调色来源切换

    // 系统强调色变化的去抖：Windows 改一次强调色会连发多条广播，
    // 直接每次全量重刷会导致界面明显闪烁。
    QTimer*      m_accentDebounce     = nullptr;

    // ---------------------- 运行时状态 ----------------------
    QString                   m_currentCategoryId;
    QList<TweakItem>          m_currentItems;         // 保持目录顺序
    QHash<QString, TweakItem> m_itemById;
    QHash<QString, QWidget*>  m_controls;             // 条目 ID -> 控件
    QHash<QString, QLabel*>   m_stateLabels;          // 条目 ID -> 「当前值」标签
    // probeId -> 档位下标。探测要起 netsh / bcdedit 进程，不缓存的话
    // 每次重建页面、每次刷新状态标签都要再起一次，代价太大。
    mutable QHash<QString, int> m_probeCache;
    bool m_isAdmin = false;
};
