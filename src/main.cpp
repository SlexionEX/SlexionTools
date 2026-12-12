// =============================================================================
//  SlexionTools - 程序入口 (main.cpp)
// -----------------------------------------------------------------------------
//  启动流程：
//    1) 创建 QApplication（Qt6 默认启用高 DPI 缩放，无需手动设置）
//    2) 应用全局主题（FluentQt 深色 token + Acrylic 标题栏/侧边栏）
//    3) 调优数据自检：目录里引用了未实现的动作时给出明确告警
//    4) 检测管理员权限 → 非管理员时弹窗警告（高危选项已在主窗口中禁用）
//    5) 创建并显示主窗口（Windows 原生标题栏，保留系统最大化 / 最小化动画）
//
//  【命令行参数】
//    --category=<分类ID>   启动后直接定位到该调优页（"创建调优页快捷方式"用到）
//
//  【外观说明】
//    界面使用 Fluent Design 深色主题，由 MIT 授权的 FluentQt 静态库提供：
//    MainWindow 继承 fluent::windowing::Window，Acrylic 只用于标题栏和
//    左侧分类栏，其余区域为不透明 Fluent 色；控件走 FluentQt 设计 token。
//    旧的赛博朋克 QSS 不再加载。
//
//  ！！风险警告！！
//    本程序会修改 Windows 注册表。修改注册表存在系统风险，高危操作可能导致
//    系统异常（无法启动、登录异常、安全防护失效等）。修改前务必备份。
//    首次使用建议：先执行一次「备份注册表」，再执行任何写入操作。
// =============================================================================

#include <FluentQt/FluentQt.h>

#include <QApplication>
#include <QCoreApplication>
#include <QIcon>
#include <QString>
#include <QStringList>
#include <QDebug>

#include <utility>

#include "mainwindow.h"
#include "ui/fluentmessage.h"

#include "core/regutil.h"
#include "core/tweakactions.h"
#include "core/tweakcatalog.h"
#include "core/xsudo.h"

namespace {

// -----------------------------------------------------------------------------
//  调优数据自检
//
//  目录（tweakcatalog.cpp）与动作实现（tweakactions.cpp）是两份文件，
//  很容易出现"加了按钮但忘了写动作"的情况。这里在启动时扫一遍，
//  把问题直接打到日志（控制台版 -DSLEXIONTOOLS_CONSOLE=ON 可直接看到）。
// -----------------------------------------------------------------------------
void selfCheckCatalog()
{
    const QList<TweakItem> all = TweakCatalog::allItems();

    int actionCount = 0;
    QStringList unknownActions;
    for (const TweakItem& item : all) {
        if (!item.isAction())
            continue;
        ++actionCount;
        if (!item.actionId.isEmpty() && !TweakActions::isKnown(item.actionId))
            unknownActions << QStringLiteral("%1 → %2").arg(item.id, item.actionId);
    }

    // 扩展形态的单选：档位可以绑定动作（BBR2 / DEP），条目可以挂探测器。
    // 这两种引用比 button 项更隐蔽 —— 界面上看不出"动作没实现"，
    // 只有点下去才报"未知动作"，所以必须一起自检。
    int optionActionCount = 0;
    int probeCount = 0;
    QStringList unknownOptionActions;
    QStringList unknownProbes;
    for (const TweakItem& item : all) {
        for (const TweakOption& opt : item.options) {
            if (opt.actionId.isEmpty())
                continue;
            ++optionActionCount;
            if (!TweakActions::isKnown(opt.actionId)) {
                unknownOptionActions << QStringLiteral("%1 的第「%2」档 → %3")
                                            .arg(item.id, opt.label, opt.actionId);
            }
        }
        if (!item.probeId.isEmpty()) {
            ++probeCount;
            if (!TweakActions::knownProbeIds().contains(item.probeId))
                unknownProbes << QStringLiteral("%1 → %2").arg(item.id, item.probeId);
        }
    }

    qInfo().noquote()
        << QStringLiteral("[SlexionTools] 调优数据自检：%1 项（动作项 %2 个 / "
                          "档位动作 %3 个 / 探测器 %4 个；已实现动作 %5 个、探测器 %6 个）")
               .arg(all.size())
               .arg(actionCount)
               .arg(optionActionCount)
               .arg(probeCount)
               .arg(TweakActions::knownActionIds().size())
               .arg(TweakActions::knownProbeIds().size());

    if (!unknownActions.isEmpty()) {
        qWarning().noquote()
            << QStringLiteral("[SlexionTools] 以下条目引用了未实现的动作，"
                              "点击按钮时会提示“未知动作”：");
        for (const QString& entry : std::as_const(unknownActions))
            qWarning().noquote() << QStringLiteral("    ") + entry;
    }

    if (!unknownOptionActions.isEmpty()) {
        qWarning().noquote()
            << QStringLiteral("[SlexionTools] 以下**单选档位**引用了未实现的动作，"
                              "选中该档位时会提示“未知动作”：");
        for (const QString& entry : std::as_const(unknownOptionActions))
            qWarning().noquote() << QStringLiteral("    ") + entry;
    }

    if (!unknownProbes.isEmpty()) {
        qWarning().noquote()
            << QStringLiteral("[SlexionTools] 以下条目引用了未实现的探测器，"
                              "状态会一直显示“读不出来”：");
        for (const QString& entry : std::as_const(unknownProbes))
            qWarning().noquote() << QStringLiteral("    ") + entry;
    }
}

} // namespace

int main(int argc, char* argv[])
{
    // FluentQt 必须在 QApplication 之前配置高 DPI 直通策略；
    // 窗口自身的 DPI 感知仍由 app.manifest 的 PerMonitorV2 声明提供。
    fluent::prepareHighDpiApplication();

    QApplication app(argc, argv);

    // 注册 FluentQt 内置资源与字体（图标字形、Segoe 替代字体），
    // 必须在 QApplication 之后、创建任何 Fluent 控件之前调用。
    fluent::initializeResources();

    // 动效全开：Fluent 控件自身的 hover / 选中动画与分类页切换动画都走这里。
    fluent::MotionPolicy::instance().setMode(fluent::MotionPolicy::Mode::Full);

    // ---------------- XSudo 助手模式 ----------------
    // 由 XSudo 在需要 SYSTEM/TI 时经 UAC 拉起。必须先于主题、目录自检、
    // 管理员警告与 MainWindow 返回，否则助手会弹出主程序界面/权限提示。
    const QStringList startupArgs = QCoreApplication::arguments();
    for (int i = 0; i + 1 < startupArgs.size(); ++i) {
        if (XSudo::isHelperArg(startupArgs.at(i)))
            return XSudo::runHelper(startupArgs.at(i + 1));
    }

    // ---------------- 应用元信息（影响 QSettings 存储路径）----------------
    QCoreApplication::setOrganizationName(QStringLiteral("Slexion"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("slexion.local"));
    QCoreApplication::setApplicationName(QStringLiteral("SlexionTools"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.4.0"));

    // ---------------- 应用图标 ----------------
    //  exe 图标由 resources/app.rc 的 ICON 资源提供（资源管理器看的是它）；
    //  这里额外设一次窗口图标 —— 任务栏、Alt-Tab、窗口左上角取的是窗口图标。
    //  图标是 10 尺寸多帧 ICO，由 tools/make_app_icon.py 从 AI 主图裁切导出。
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/slexion.ico")));

    // ⚠ 刻意**不设** applicationDisplayName。
    //   Qt 会把它无条件追加到每个顶层窗口的标题后面（captions 变成
    //   "<窗口标题> - <displayName>"）。本工程的主窗口标题已经写作
    //   "SlexionTools - Windows 10/11 调优工具"，再追加一次就成了
    //   "... - SlexionTools"。不设它，窗口/对话框的标题就与代码里写的一致。
    //   （这一点只在窗口有系统标题栏时可见 —— 之前用自绘标题栏时标题栏文本
    //     由我们自己画，所以没暴露出来。）

    // ---------------- 全局主题：赛博朋克深色皮肤 ----------------
    // 单一主题，无参数；在创建任何窗口之前调用，避免"先默认皮肤后换肤"的闪烁。
    MainWindow::applyApplicationTheme();

    // ---------------- 调优数据自检 ----------------
    selfCheckCatalog();

    // 启动日志：方便排查权限异常 / 样式表资源未加载等问题
    const QString themeName = []() {
        switch (MainWindow::currentTheme()) {
        case fluent::FluentElement::Light:         return QStringLiteral("浅色");
        case fluent::FluentElement::HighContrast:  return QStringLiteral("高对比度");
        case fluent::FluentElement::Dark:
        default:                                   return QStringLiteral("深色");
        }
    }();
    qInfo().noquote()
        << QStringLiteral("[SlexionTools] 系统: %1 | 主题: Fluent(跟随系统:%2/Acrylic) | 界面字号: %3px | 管理员: %4")
               .arg(MainWindow::systemDescription())
               .arg(themeName)
               .arg(MainWindow::appFontSizePx())
               .arg(RegUtil::isRunningAsAdmin() ? QStringLiteral("是") : QStringLiteral("否"));

    MainWindow window;
    window.show();

    // ---------------- 管理员权限检测与警告 ----------------
    // 需求：程序启动自动检测管理员权限；非管理员时高危选项全部禁用并弹窗警告。
    // 高危选项的禁用已由 MainWindow::applyAdminPolicy() 完成，这里负责弹窗告知。
    if (!RegUtil::isRunningAsAdmin()) {
        // Fluent 权限提示：两个按钮 = 主按钮「以管理员身份重启」/ 次按钮「继续使用（受限）」。
        // confirm() 返回 true 表示点了主按钮（重启），false 表示继续使用。
        const bool wantRestart = FluentMessage::confirm(
            &window, QStringLiteral("⚠ 权限提示"),
            QStringLiteral(
                "SlexionTools 当前以「非管理员」权限运行。\n\n"
                "为避免误操作损坏系统，所有高风险选项已被自动禁用，"
                "涉及 HKEY_LOCAL_MACHINE 的写入与「恢复系统默认」功能不可用。\n\n"
                "以管理员身份重新启动后即可解锁全部功能。\n\n"
                "注意：修改注册表存在系统风险，高危操作可能导致系统异常，"
                "修改前务必备份（可使用主界面的「备份注册表」按钮）。"),
            QStringLiteral("以管理员身份重启"),
            QStringLiteral("继续使用（受限）"));

        if (wantRestart) {
            if (RegUtil::relaunchAsAdministrator()) {
                // 已成功拉起提权后的新进程，当前进程立即退出
                return 0;
            }
            FluentMessage::warning(
                &window, QStringLiteral("提权失败"),
                QStringLiteral("无法以管理员身份重新启动：\n%1\n\n"
                               "你也可以手动右键程序图标，选择“以管理员身份运行”。")
                    .arg(RegUtil::lastError()));
        }
    }

    return app.exec();
}
