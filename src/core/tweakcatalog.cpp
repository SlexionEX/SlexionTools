// =============================================================================
//  SlexionTools - 调优项目录实现 (tweakcatalog.cpp)
// -----------------------------------------------------------------------------
//  本文件是 SlexionTools 的**功能总表**：全部功能以 TweakItem 数据的形式描述，
//  没有一行界面代码、也没有一行注册表 API 调用。
//
//  【如何新增一个功能】
//    1) 若属于已有子页：在本文件对应位置追加
//         index[QStringLiteral("xxx.page")] << ItemBuilder(...)
//             .name(...).desc(...).risk(...).at(...).dword(...).build();
//    2) 若需要新的子页 / 新分类：在 groups() 里加一项，再加上面对应的数据。
//    界面与调优引擎会自动适配，无需改动任何其它文件。
//
//  【字段速查】
//    .at(根键, 子键, 值名, 类型)  → 注册表定位（值名为空表示该键的默认值）
//    .dword(开, 关, 默认)        → 复选框：勾选写「开」，取消写「关」
//    .str(开, 关, 默认)          → 字符串型复选框
//    .onSetOffAbsent(开)         → 勾选写值，取消=删除值（Windows 常见语义）
//    .radio(标签, 值表, 默认项)   → 单选组
//    .spin(最小, 最大, 默认)      → 数值框
//    .color()                    → 颜色选择（DWM 用 0x00BBGGRR 存储）
//    .button(动作ID, 文字, 参数)  → 动作按钮（不写注册表，交由 TweakActions 执行）
//    .defaultState / RegValue::absent() → 系统默认状态（恢复默认时使用）
//
//  ！！风险警告！！
//    下表中每一条注册表路径都会成为真实的写入目标。修改任何路径前，
//    请先在虚拟机快照里验证。修改注册表存在系统风险，修改前务必备份。
// =============================================================================

#include "tweakcatalog.h"

#include <QHash>

namespace {

// =============================================================================
//  常用根键与路径常量
// =============================================================================
const QString kHKCU = QStringLiteral("HKEY_CURRENT_USER");
const QString kHKLM = QStringLiteral("HKEY_LOCAL_MACHINE");
const QString kHKCR = QStringLiteral("HKEY_CLASSES_ROOT");

// ---- HKCU ----
const QString kExpAdv      = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced");
const QString kExp          = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer");
const QString kClasses      = QStringLiteral("Software\\Classes");
const QString kPersonalize  = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize");
const QString kDwm          = QStringLiteral("Software\\Microsoft\\Windows\\DWM");
const QString kDesktop      = QStringLiteral("Control Panel\\Desktop");
const QString kWinMetrics   = QStringLiteral("Control Panel\\Desktop\\WindowMetrics");
const QString kContentDeliv = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\ContentDeliveryManager");
const QString kBackground   = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\BackgroundAccessApplications");
const QString kPolExpHKCU   = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer");
const QString kPolWscHKCU   = QStringLiteral("Software\\Policies\\Microsoft\\Windows\\Explorer");
const QString kPolCopilot   = QStringLiteral("Software\\Policies\\Microsoft\\Windows\\WindowsCopilot");
const QString kSerialize    = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Serialize");
const QString kAutocomplete = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoComplete");
const QString kSearchSettings = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\SearchSettings");
const QString kAdvertising  = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\AdvertisingInfo");
const QString kAppUi        = QStringLiteral("Software\\Slexion\\SlexionTools\\Ui");

// ---- HKLM ----
const QString kPolSys       = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System");
const QString kPolSystem    = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\System");
const QString kPolExpHKLM   = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\Explorer");
const QString kPolSearch    = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\Windows Search");
const QString kPolDataColl  = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\DataCollection");
const QString kPolWU        = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\WindowsUpdate");
const QString kPolWUau      = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\WindowsUpdate\\AU");
const QString kPolStore     = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\WindowsStore");
const QString kPolPerso     = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\Personalization");
const QString kPolDefender  = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows Defender");
const QString kPolPower     = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Power\\PowerSettings\\0e796bdb-100d-47d6-a2d5-f7d2daa51f51");
const QString kExplorerX64  = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer");
const QString kFolderDesc   = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FolderDescriptions");
const QString kAuthLogonUI  = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\LogonUI\\BootAnimation");
const QString kMtcuvc       = QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\MTCUVC");
const QString kDriverSearch = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\DriverSearching");
const QString kMaintenance  = QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\Maintenance");

// ---- 「轻松设置」页用到的路径 ----
// 程序兼容性助手的策略值名是 DisablePcaUI（不是流传很广的 DisablePCA ——
// 全量扫描 System32 的 9553 个 dll/exe，ASCII 与 UTF-16 两种编码下都查不到
// 「DisablePCA」这个字符串，pcasvc.dll 里真实存在的是 DisablePcaUI）。
const QString kSystemRestore = QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SystemRestore");
const QString kPolDsh        = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Dsh");
const QString kSqmClient     = QStringLiteral("SOFTWARE\\Microsoft\\SQMClient\\Windows");
const QString kPolAppCompat  = QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\AppCompat");
const QString kReserveMgr    = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\ReserveManager");
const QString kWuUxSettings  = QStringLiteral("SOFTWARE\\Microsoft\\WindowsUpdate\\UX\\Settings");

// ---- 「轻松设置」页的 HKLM\SYSTEM 侧路径 ----
const QString kMemMgmt       = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management");
const QString kDeviceGuard   = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\DeviceGuard");
const QString kHvci          = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity");
const QString kCiPolicy      = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\CI\\Policy");
const QString kDpsSvc        = QStringLiteral("SYSTEM\\CurrentControlSet\\Services\\DPS");

// Shell 扩展屏蔽名单。Windows 会**枚举本键下的值名**，凡是出现在这里面的
// CLSID 都不会被外壳加载；值的数据内容只是给自己看的备注（系统自带的条目
// 也写的是「xxx: Blocked by {CLSID}」这类说明文字），不参与任何判断。
const QString kShellExtBlocked = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked");
// Win11 顶部命令栏（同时提供「共享」动词）的 Shell 扩展。
// 注册名 Ribbon Modern Share Verb，实现在 ntshrui.dll。
const QString kRibbonBlockClsid = QStringLiteral("{e2bf9676-5f8f-435c-97eb-11607a5bedf7}");
const QString kRibbonBlockNote  = QStringLiteral("SlexionTools - 屏蔽 Win11 命令栏以启用 Ribbon");

const QString kSessionMgr   = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Session Manager");
const QString kConfigMgr    = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Configuration Manager");
const QString kServices     = QStringLiteral("SYSTEM\\CurrentControlSet\\Services");
const QString kDiagTrack    = QStringLiteral("SYSTEM\\CurrentControlSet\\Services\\DiagTrack");
const QString kRdpTcp       = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\WinStations\\RDP-Tcp");
const QString kLanmanServer = QStringLiteral("SYSTEM\\CurrentControlSet\\Services\\LanmanServer\\Parameters");
const QString kUsbPol       = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\StorageDevicePolicies");
const QString kPowerCtl     = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Power");

// 注意：这里原本有一个 kBlankIcon = "%SystemRoot%\\System32\\shell32.dll,-50"，
// 用来"指向系统自带的空白图标"从而去掉快捷方式箭头。
// 实测该资源在 Win10/11 上并不会渲染成透明 —— 表现是箭头位置变成黑块，
// 严重时整个图标变黑。现在改为由 tweakactions.cpp 释放一枚真正全透明的 .ico，
// 相关条目也从"写注册表"改成了动作按钮（见 appearance.icons.arrow.*）。

// 已知文件夹 KNOWNFOLDERID（用于「此电脑」中显示 / 隐藏各项）
const QString kGuidDesktop   = QStringLiteral("{B4BFCC3A-DB2C-424C-B029-7FE99A87C641}");
const QString kGuidDocuments = QStringLiteral("{FDD39AD0-238F-46AF-ADB4-6C85480369C7}");
const QString kGuidDownloads = QStringLiteral("{374DE290-123F-4565-9164-39C4925E467B}");
const QString kGuidPictures  = QStringLiteral("{33E28130-4E1E-4676-835A-98395C3BC3BB}");
const QString kGuidMusic     = QStringLiteral("{4BD8D571-6D19-48D3-BE97-422220080E43}");
const QString kGuidVideos    = QStringLiteral("{18989B1D-99B5-455B-841C-AB7C74E4DDFC}");

// =============================================================================
//  ItemBuilder —— 让每一条数据都能写成一行链式调用的语法糖
// =============================================================================
class ItemBuilder
{
public:
    ItemBuilder(const QString& id, const QString& category)
    {
        m_item.id         = id;
        m_item.categoryId = category;
    }

    // ---- 展示与风险 ----
    ItemBuilder& name(const QString& v) { m_item.displayName = v; return *this; }
    ItemBuilder& desc(const QString& v) { m_item.description = v; return *this; }
    ItemBuilder& risk(RiskLevel v)      { m_item.risk = v; return *this; }
    ItemBuilder& admin()                { m_item.requiresAdmin = true; return *this; }
    ItemBuilder& reboot()               { m_item.requiresReboot = true; m_item.needsSignOut = true; return *this; }
    ItemBuilder& signOut()              { m_item.needsSignOut = true; return *this; }
    ItemBuilder& explorerRestart()      { m_item.needsExplorerRestart = true; return *this; }
    ItemBuilder& w10(const QString& v)  { m_item.win10Note = v; return *this; }
    ItemBuilder& w11(const QString& v)  { m_item.win11Note = v; return *this; }
    ItemBuilder& win11Only()            { m_item.win10Supported = false; return *this; }
    ItemBuilder& win10Only()            { m_item.win11Supported = false; return *this; }

    // ---- 注册表定位 ----
    ItemBuilder& at(const QString& root, const QString& sub, const QString& value,
                    TweakValueType type = TweakValueType::Dword)
    {
        m_item.regRoot      = root;
        m_item.regSubKey    = sub;
        m_item.regValueName = value;
        m_item.valueType    = type;
        return *this;
    }
    ItemBuilder& view64() { m_item.regView = TweakRegView::Force64; return *this; }

    // ---- 三态取值 ----
    ItemBuilder& dword(quint32 on, quint32 off, const RegValue& def = RegValue::absent())
    {
        m_item.onValue      = RegValue::fromDword(on);
        m_item.offValue     = RegValue::fromDword(off);
        m_item.defaultState = def;
        return *this;
    }
    ItemBuilder& str(const QString& on, const QString& off, const RegValue& def = RegValue::absent())
    {
        m_item.onValue      = RegValue::fromString(on);
        m_item.offValue     = RegValue::fromString(off);
        m_item.defaultState = def;
        return *this;
    }
    // 勾选=写入值；取消=删除值（Windows 最常见的"默认即未设置"语义）
    ItemBuilder& onSetOffAbsent(quint32 on, bool defaultAbsent = true)
    {
        m_item.onValue      = RegValue::fromDword(on);
        m_item.offValue     = RegValue::absent();
        m_item.defaultState = defaultAbsent ? RegValue::absent() : RegValue::fromDword(on);
        return *this;
    }
    ItemBuilder& onSetStringOffAbsent(const QString& on, bool defaultAbsent = true)
    {
        m_item.onValue      = RegValue::fromString(on);
        m_item.offValue     = RegValue::absent();
        m_item.defaultState = defaultAbsent ? RegValue::absent() : RegValue::fromString(on);
        return *this;
    }
    // 关闭 / 恢复默认时需要删除**整个键**（而不是只删一个值）
    ItemBuilder& removeKeyWhenAbsent() { m_item.removeKeyWhenAbsent = true; return *this; }
    // 显式指定系统默认状态
    ItemBuilder& def(const RegValue& v) { m_item.defaultState = v; return *this; }

    // ---- 控件形态 ----
    ItemBuilder& radio(const QStringList& labels, const QList<quint32>& values,
                       int defaultIndex = 0, const RegValue& def = RegValue::absent())
    {
        m_item.widgetHint        = QStringLiteral("radio");
        m_item.radioLabels       = labels;
        m_item.radioValues       = values;
        m_item.radioDefaultIndex = defaultIndex;
        m_item.defaultState      = def;
        return *this;
    }
    ItemBuilder& spin(int mn, int mx, int def)
    {
        m_item.widgetHint   = QStringLiteral("spin");
        m_item.spinMin      = mn;
        m_item.spinMax      = mx;
        m_item.spinDefault  = quint32(def);
        return *this;
    }
    ItemBuilder& color(quint32 preset = 0)
    {
        m_item.widgetHint  = QStringLiteral("color");
        m_item.spinDefault = preset;   // 复用 spinDefault 存"初始颜色"
        m_item.onValue     = RegValue::fromDword(preset);
        m_item.offValue    = RegValue::absent();
        return *this;
    }
    ItemBuilder& button(const QString& actionId, const QString& text,
                        const QString& arg = QString())
    {
        m_item.widgetHint = QStringLiteral("button");
        m_item.actionId   = actionId;
        m_item.buttonText = text;
        m_item.actionArg  = arg;
        return *this;
    }

    // =========================================================================
    //  单选（扩展形态）
    //
    //  【用法顺序很重要】必须先 .at(...) 再逐个追加选项 ——
    //  选项里"主值"那一笔（值名与类型）是调用时从 m_item 上取的。
    //
    //    .at(kHKLM, kKey, "Value")
    //    .optValue("启用（系统默认）", RegValue::fromDword(1))
    //    .optValue("禁用",            RegValue::fromDword(0))
    //    .optionsDefault(0)
    //  需要"选中即删值"就用 .optAbsent()；
    //  需要在同一次点击里多写几个值，就在选项后面跟 .alsoWrite / .alsoAbsent；
    //  完全不需要注册表、只想执行系统命令的档位用 .optAction()。
    // =========================================================================

    // 选中 = 删除主值（"系统默认 / 由系统决定"这类档位）
    ItemBuilder& optAbsent(const QString& label)
    {
        ensureRadio();
        TweakOption o;
        o.label = label;
        o.state = RegValue::absent();
        RegWrite w;
        w.valueName = m_item.regValueName;
        w.valueType = m_item.valueType;
        w.value     = RegValue::absent();
        o.writes << w;
        m_item.options << o;
        return *this;
    }

    // 选中 = 主值写一个 DWORD / 字符串
    ItemBuilder& optDword(const QString& label, quint32 d)
    {
        return optValue(label, RegValue::fromDword(d));
    }
    ItemBuilder& optString(const QString& label, const QString& s)
    {
        return optValue(label, RegValue::fromString(s));
    }
    ItemBuilder& optValue(const QString& label, const RegValue& v)
    {
        ensureRadio();
        TweakOption o;
        o.label = label;
        o.state = v;
        RegWrite w;
        w.valueName = m_item.regValueName;
        w.valueType = m_item.valueType;
        w.value     = v;
        o.writes << w;
        m_item.options << o;
        return *this;
    }

    // 选中 = 执行动作（该档位不写注册表，只有动作）
    ItemBuilder& optAction(const QString& label, const QString& actionId,
                           const QString& arg = QString())
    {
        ensureRadio();
        TweakOption o;
        o.label     = label;
        o.state     = RegValue::absent();   // 没有注册表主值可比
        o.actionId  = actionId;
        o.actionArg = arg;
        m_item.options << o;
        return *this;
    }

    // 给"上一个选项"再挂一笔写入（subKey 传空 = 主键；value 传 absent() = 删除）
    ItemBuilder& alsoWrite(const QString& subKey, const QString& valueName,
                           TweakValueType type, const RegValue& value)
    {
        if (m_item.options.isEmpty())
            return *this;
        RegWrite w;
        w.subKey    = subKey;
        w.valueName = valueName;
        w.valueType = type;
        w.value     = value;
        m_item.options.last().writes << w;
        return *this;
    }
    ItemBuilder& alsoAbsent(const QString& subKey, const QString& valueName,
                            TweakValueType type)
    {
        return alsoWrite(subKey, valueName, type, RegValue::absent());
    }

    // 没有任何选项匹配时默认选中第几档（同时用于「恢复系统默认」）
    ItemBuilder& optionsDefault(int idx) { m_item.radioDefaultIndex = idx; return *this; }

    // 动作型档位的"当前态"探测器（见 TweakActions::probe）
    ItemBuilder& probeId(const QString& id) { m_item.probeId = id; return *this; }

    TweakItem build() const { return m_item; }

private:
    // 扩展单选的控件形态仍是"单选组"，这里统一开一下，免得每条数据都写一遍
    void ensureRadio()
    {
        m_item.widgetHint = QStringLiteral("radio");
    }

    TweakItem m_item;
};

// =============================================================================
//  便捷：往某个子页追加入口
// =============================================================================
void add(QHash<QString, QList<TweakItem>>& index, const QString& category, const TweakItem& item)
{
    index[category] << item;
}

// =============================================================================
//  目录索引构建（首次调用时构建一次，之后复用）
// =============================================================================
QHash<QString, QList<TweakItem>> buildIndex()
{
    QHash<QString, QList<TweakItem>> index;

    // =========================================================================
    //  1. Windows 11 专属
    // =========================================================================

    // ---- 经典右键菜单 ----
    add(index, QStringLiteral("win11.contextmenu"),
        ItemBuilder(QStringLiteral("win11.contextmenu.classic"),
                    QStringLiteral("win11.contextmenu"))
            .name(QStringLiteral("启用完整经典右键菜单（免“显示更多选项”）"))
            .desc(QStringLiteral(
                "Win11 把传统右键菜单折叠进了“显示更多选项”。本项通过注册一个空的 "
                "InprocServer32 覆盖来让系统回退到完整的 Win10 风格菜单。\n"
                "生效后需要重启资源管理器；恢复默认时会删除整个 CLSID 键。"))
            .risk(RiskLevel::Medium)
            .at(kHKCU,
                QStringLiteral("Software\\Classes\\CLSID\\{86ca1aa0-34aa-4e8b-a509-50c905bae2a2}\\InprocServer32"),
                QString(), TweakValueType::String)
            .onSetStringOffAbsent(QString())      // 勾选=把默认值写成空字符串
            .removeKeyWhenAbsent()
            .explorerRestart()
            .win11Only()
            .w11(QStringLiteral("Win11 22H2 / 23H2 / 24H2 均有效；Win11 24H2 部分版本需重启两次资源管理器。"))
            .w10(QStringLiteral("Win10 本身就是完整右键菜单，该项无意义。"))
            .build());

    add(index, QStringLiteral("win11.contextmenu"),
        ItemBuilder(QStringLiteral("win11.contextmenu.copilot"),
                    QStringLiteral("win11.contextmenu"))
            .name(QStringLiteral("移除右键菜单中的“询问 Copilot”"))
            .desc(QStringLiteral(
                "关闭 Windows Copilot 集成，右键菜单里的“询问 Copilot”入口随之消失。"
                "该策略键位于 HKCU，不需要管理员权限。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kPolCopilot, QStringLiteral("TurnOffWindowsCopilot"))
            .onSetOffAbsent(1)
            .signOut()
            .win11Only()
            .w11(QStringLiteral("Win11 23H2+ 有效；24H2 上 Copilot 已改为独立应用，入口可能立即消失。"))
            .build());

    // ---- 任务栏 ----
    add(index, QStringLiteral("win11.taskbar"),
        ItemBuilder(QStringLiteral("win11.taskbar.align"), QStringLiteral("win11.taskbar"))
            .name(QStringLiteral("任务栏图标对齐方式"))
            .desc(QStringLiteral("Win11 独有的任务栏对齐设置：居中是系统默认，左对齐更接近 Win10 习惯。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kExpAdv, QStringLiteral("TaskbarAl"))
            .radio(QStringList{ QStringLiteral("左对齐"), QStringLiteral("居中（默认）") },
                   QList<quint32>{ 0u, 1u }, 1, RegValue::fromDword(1))
            .explorerRestart()
            .win11Only()
            .w11(QStringLiteral("Win11 22H2 起支持；任务栏位置仍固定在底部。"))
            .w10(QStringLiteral("Win10 无 TaskbarAl，请使用“任务栏位置”相关项。"))
            .build());

    add(index, QStringLiteral("win11.taskbar"),
        ItemBuilder(QStringLiteral("win11.taskbar.size"), QStringLiteral("win11.taskbar"))
            .name(QStringLiteral("任务栏高度 / 图标大小"))
            .desc(QStringLiteral("调整 Win11 任务栏的整体高度与图标尺寸。修改后需重启资源管理器。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kExpAdv, QStringLiteral("TaskbarSi"))
            .radio(QStringList{ QStringLiteral("小"), QStringLiteral("中（默认）"), QStringLiteral("大") },
                   QList<quint32>{ 0u, 1u, 2u }, 1, RegValue::fromDword(1))
            .explorerRestart()
            .win11Only()
            .w11(QStringLiteral("Win11 22H2 起支持；任务栏为空时可能显示异常，重启资源管理器即可。"))
            .build());

    add(index, QStringLiteral("win11.taskbar"),
        ItemBuilder(QStringLiteral("win11.taskbar.backgroundapps"), QStringLiteral("win11.taskbar"))
            .name(QStringLiteral("批量禁用后台应用"))
            .desc(QStringLiteral(
                "把所有 UWP 应用的后台运行权限一次性关掉，可显著减少待机时的 CPU 与网络占用。\n"
                "副作用：邮件、日历、消息等应用将不再后台同步推送。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kBackground, QStringLiteral("GlobalUserDisabled"))
            .onSetOffAbsent(1)
            .signOut()
            .w10(QStringLiteral("Win10 键位一致，同样生效。"))
            .w11(QStringLiteral("Win11 键位一致；某些系统组件仍会保留后台权限。"))
            .build());

    add(index, QStringLiteral("win11.taskbar"),
        ItemBuilder(QStringLiteral("win11.taskbar.accent"), QStringLiteral("win11.taskbar"))
            .name(QStringLiteral("强调色应用范围"))
            .desc(QStringLiteral(
                "控制强调色出现在哪些界面元素上。\n"
                "注：Windows 并不提供“只给任务栏、不给开始菜单”的独立开关，"
                "“仅任务栏与开始菜单”是系统能给出的最小范围。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kDwm, QStringLiteral("ColorPrevalence"))
            .radio(QStringList{ QStringLiteral("关闭强调色"),
                                QStringLiteral("仅任务栏与开始菜单"),
                                QStringLiteral("任务栏 + 标题栏与窗口边框") },
                   QList<quint32>{ 0u, 1u, 2u }, 1, RegValue::fromDword(1))
            .w10(QStringLiteral("Win10 语义相同。"))
            .w11(QStringLiteral("Win11 语义相同；操作中心不再单独受强调色控制。"))
            .build());

    add(index, QStringLiteral("win11.taskbar"),
        ItemBuilder(QStringLiteral("win11.taskbar.position"), QStringLiteral("win11.taskbar"))
            .name(QStringLiteral("任务栏位置（底部 / 顶部 / 左侧 / 右侧）"))
            .desc(QStringLiteral(
                "选择任务栏停靠在屏幕的哪条边上。\n"
                "⚠ 这项能力是 Win11 后期版本才补上的，写入前请确认系统版本：\n"
                "  · 24H2 ≥ build 26100.9278\n"
                "  · 25H2 ≥ build 26200.9278\n"
                "  · 26H1 ≥ build 2800.3086\n"
                "低于上述版本时该值不生效，任务栏仍会停在底部 —— 旧版本里任务栏位置由"
                "任务栏进程强制写回屏幕底部，注册表方案确实无效，只能借助 ExplorerPatcher /"
                " StartAllBack 这类第三方外壳替换工具。\n"
                "系统“设置 → 个性化 → 任务栏 → 任务栏行为”里也有同样的下拉框。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kExpAdv, QStringLiteral("TaskbarLocation"))
            .radio(QStringList{ QStringLiteral("底部（默认）"),
                                QStringLiteral("顶部"),
                                QStringLiteral("左侧"),
                                QStringLiteral("右侧") },
                   QList<quint32>{ 3u, 1u, 0u, 2u },   // 3=底部 1=顶部 0=左侧 2=右侧
                   0, RegValue::fromDword(3))
            .explorerRestart()
            .win11Only()
            .w11(QStringLiteral("新版本写入后重启资源管理器即生效；若没变化，注销一次即可。"))
            .build());

    add(index, QStringLiteral("win11.taskbar"),
        ItemBuilder(QStringLiteral("win11.taskbar.restore"), QStringLiteral("win11.taskbar"))
            .name(QStringLiteral("恢复 Win10 风格经典任务栏"))
            .desc(QStringLiteral(
                "Win11 的“经典任务栏”属于外壳实现层面的替换，不是注册表开关。"
                "系统只保留新版任务栏（WinUI 3 + XAML Islands），旧任务栏代码已被移除。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("info.classictaskbar"), QStringLiteral("查看说明"))
            .win11Only()
            .w11(QStringLiteral("只能通过第三方工具（如 ExplorerPatcher / StartAllBack）实现，本工具不内置此类工具。"))
            .build());

    // ---- 开始菜单 ----
    //
    //  ⚠ 重要：「推荐的项目」不是由一个开关控制的，而是由多个"推荐来源"共同填充：
    //      Start_TrackProgs          —— 显示最近添加的应用
    //      Start_TrackDocs           —— 显示推荐的文件 / 最近打开的项目
    //      Start_IrisRecommendations —— 显示有关提示、快捷方式、新应用等的建议
    //      （策略）HideRecommendedSection —— 直接不渲染整块区域
    //    在 24H2 / 25H2 上，必须把这些来源**全部关掉**，整块「推荐的项目」才会自动消失；
    //    只关其中一项的话区域仍在（只是内容变少）。
    //    23H2 及更早版本即使全关，区域也只会变空 / 留一块空白并补一行固定应用。
    //    所以下面按系统设置里的四个开关逐一拆开，方便对照排查。
    add(index, QStringLiteral("win11.start"),
        ItemBuilder(QStringLiteral("win11.start.recommended"), QStringLiteral("win11.start"))
            .name(QStringLiteral("移除「推荐的项目」整块区域（组策略）"))
            .desc(QStringLiteral(
                "写入组策略 HideRecommendedSection=1，让开始菜单不再渲染「推荐的项目」区域。\n"
                "· 支持范围：Win11 24H2 + KB5062660 及以上，且为专业版 / 企业版 / 教育版 / "
                "IoT 企业版。\n"
                "· 家庭版没有这条策略，写入后可能不生效 —— 家庭版请改用本页下面几条，"
                "把各个推荐来源分别关掉。\n"
                "· 策略写入后建议重启一次；只注销有时不够。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kPolWscHKCU, QStringLiteral("HideRecommendedSection"))
            .onSetOffAbsent(1)
            .signOut()
            .win11Only()
            .w11(QStringLiteral("24H2 + KB5062660 起提供；更早版本写入无效。"))
            .build());

    add(index, QStringLiteral("win11.start"),
        ItemBuilder(QStringLiteral("win11.start.recentapps"), QStringLiteral("win11.start"))
            .name(QStringLiteral("关闭「显示最近添加的应用」"))
            .desc(QStringLiteral(
                "对应 设置 → 个性化 → 开始 里的「显示最近添加的应用」，"
                "关掉后新安装的应用不再进推荐区。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kExpAdv, QStringLiteral("Start_TrackProgs"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .win11Only()
            .w11(QStringLiteral("Win11 22H2 起提供该开关。"))
            .build());

    add(index, QStringLiteral("win11.start"),
        ItemBuilder(QStringLiteral("win11.start.recentdocs"), QStringLiteral("win11.start"))
            .name(QStringLiteral("关闭「推荐的文件 / 最近打开的项目」"))
            .desc(QStringLiteral(
                "对应 设置 → 个性化 → 开始 里的「显示推荐的文件、"
                "开始菜单中的最近文件，以及跳转列表中的项」。\n"
                "除开始菜单外，还会同时关掉资源管理器的「最近使用的文件」与跳转列表。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kExpAdv, QStringLiteral("Start_TrackDocs"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 同键位。"))
            .w11(QStringLiteral("Win11 同键位。"))
            .build());

    add(index, QStringLiteral("win11.start"),
        ItemBuilder(QStringLiteral("win11.start.iris"), QStringLiteral("win11.start"))
            .name(QStringLiteral("关闭「提示、快捷方式、新应用等的建议」"))
            .desc(QStringLiteral(
                "对应 设置 → 个性化 → 开始 里的「显示有关提示、快捷方式、新应用等的建议」。"
                "这一项才是真正推送推广内容（含商店应用推荐）的开关。\n"
                "⚠ 只关这一项并不会让「推荐的项目」整块消失，需要把本页各推荐来源全部关掉。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kExpAdv, QStringLiteral("Start_IrisRecommendations"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .win11Only()
            .w11(QStringLiteral("Win11 24H2 起提供该开关。"))
            .build());

    // ---- 资源管理器 ----
    //
    //  ！！认知纠错（2026-10-14）！！
    //  本项早期版本写的是 HKCU\...\Explorer\Ribbon\IsRibbonPresent = 1，
    //  那是在照抄网上流传、但**系统中并不存在**的键。实测（Win11 build 26300）：
    //    · 全量扫描 C:\Windows\System32 下 4260 个 dll/exe，没有任何一个文件含有
    //      IsRibbonPresent 字符串（ASCII 与 UTF-16 两种编码都没有）—— 也就是说
    //      根本没有程序读它，写进去当然「毫无变化」；
    //    · 系统里真正还在处理 Ribbon 状态的是 ExplorerFrame.dll（含 QatItems、
    //      MinimizedStateTabletModeOn/Off 等 UTF-16 字符串），说明 26H2 仍然保留着
    //      旧版 Ribbon 实现，只是默认不加载。
    //  唯一有效的注册表做法：把 Win11 命令栏 / 共享模块登记进 HKLM 的
    //  Shell Extensions\Blocked，阻止其加载，资源管理器随即回退到旧版 Ribbon。
    add(index, QStringLiteral("win11.explorer"),
        ItemBuilder(QStringLiteral("win11.explorer.ribbon"), QStringLiteral("win11.explorer"))
            .name(QStringLiteral("在文件资源管理器中启用 Ribbon 功能区"))
            .desc(QStringLiteral(
                "把 Win11 资源管理器顶部的命令栏换回 Win10 风格的 Ribbon 功能区"
                "（「文件 / 主页 / 共享 / 查看」选项卡）。\n"
                "做法：把 Shell 扩展 {e2bf9676-5f8f-435c-97eb-11607a5bedf7}"
                "（注册名 Ribbon Modern Share Verb，实现在 ntshrui.dll）登记到\n"
                "  HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked，\n"
                "让命令栏模块无法加载，资源管理器就会回退到系统自带的旧版 Ribbon 实现"
                "（ExplorerFrame.dll）。\n"
                "⚠ 副作用：该模块同时提供「共享」动词，屏蔽之后资源管理器的共享功能会"
                "一并失效 —— 这正是本项能够生效的原因，需要共享时请取消勾选。\n"
                "⚠ 属于机器级设置（HKLM，影响所有用户），需要管理员权限；改完需要重启"
                "资源管理器，若界面没变化请再注销或重启一次。\n"
                "⚠ 24H2 之后（含本机 26H2）部分内部版本可能已强制使用新命令栏。若勾选并"
                "重启后界面毫无变化，说明该系统版本不再回退旧 Ribbon，只能用第三方工具。"))
            .risk(RiskLevel::Medium)
            .at(kHKLM, kShellExtBlocked, kRibbonBlockClsid, TweakValueType::String)
            .onSetStringOffAbsent(kRibbonBlockNote)
            .admin()
            .signOut()
            .explorerRestart()
            .win11Only()
            .w10(QStringLiteral("Win10 资源管理器本身就带 Ribbon，不需要本项。"))
            .w11(QStringLiteral("Win11 自 21H2 起用命令栏取代 Ribbon；本项让系统回退到旧版 Ribbon。"))
            .build());

    add(index, QStringLiteral("win11.explorer"),
        ItemBuilder(QStringLiteral("win11.explorer.ribbon.info"), QStringLiteral("win11.explorer"))
            .name(QStringLiteral("「启用 Ribbon」的原理与失效后的备选方案"))
            .desc(QStringLiteral(
                "说明本项为什么以前写的键没用（附全量扫描证据）、真正生效的机制是什么、"
                "有什么副作用，以及在 24H2 之后仍然失效时还能怎么办。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("info.ribbon"), QStringLiteral("查看说明"))
            .build());

    // ---- 轻松设置（16 项常用开关）----
    //
    //  形如「启用（系统默认）／禁用」的成对单选。这一页里有 6 项**无法**用
    //  「往一个注册表值写一个 DWORD」表达，因此第一次用上了 TweakOption
    //  （见 tweakitem.h 的"单选组扩展形态"）：
    //    · 暂停更新到 2042 年  → 一次要写 5 个 REG_SZ 日期值
    //    · Meltdown 与 Spectre  → 必须同时写 Override 与 OverrideMask，
    //                             只写前者会被内核直接忽略
    //    · 内存完整 / VBS       → "由系统决定"的语义是**删值**，不是写某个数
    //    · TCP BBR2 / DEP       → 根本没有注册表值，只能执行系统命令
    //
    //  另外这一页更正了两个流传很广的假键名（DisablePCA、FlightSettingsMaxPauseDays），
    //  依据是 System32 下 9553 个 dll/exe 的 ASCII + UTF-16 全量字符串扫描。

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.systemrestore"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("系统还原"))
            .desc(QStringLiteral(
                "系统还原的总开关。禁用后不再创建新的还原点，「系统保护」里的相关设置一并失效，"
                "系统出问题时无法回滚到之前的还原点。\n"
                "写入 DisableSR：不写（系统默认，还原功能开启）/ 1（禁用）。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kSystemRestore, QStringLiteral("DisableSR"))
            .optAbsent(QStringLiteral("启用（系统默认）"))
            .optDword(QStringLiteral("禁用"), 1u)
            .optionsDefault(0)
            .def(RegValue::absent())
            .reboot()
            .w10(QStringLiteral("Win10 同键位。"))
            .w11(QStringLiteral("Win11 同键位；家庭版同样有效。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.searchhighlights"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("显示搜索热点"))
            .desc(QStringLiteral(
                "控制开始菜单搜索框里的「搜索亮点」：节日插画、每日一词、热门搜索建议等。\n"
                "写入 IsDynamicSearchBoxEnabled：1（启用，系统默认）/ 0（禁用）。\n"
                "只写 HKCU，不需要管理员权限。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kSearchSettings, QStringLiteral("IsDynamicSearchBoxEnabled"))
            .optDword(QStringLiteral("启用（系统默认）"), 1u)
            .optDword(QStringLiteral("禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::fromDword(1))
            .w10(QStringLiteral("Win10 21H1 起才有搜索热点。"))
            .w11(QStringLiteral("Win11 有效；个别版本改完要等搜索宿主重新加载才看到变化。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.widgets"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("小组件"))
            .desc(QStringLiteral(
                "在整个系统范围内关闭「小组件」。写入策略 AllowNewsAndInterests："
                "1（启用，系统默认）/ 0（禁用）。\n"
                "禁用后任务栏上的小组件按钮会一并消失，设置里也无法重新打开 —— "
                "因为这是一条**策略**，只有把它改回「启用」才能恢复。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolDsh, QStringLiteral("AllowNewsAndInterests"))
            .optDword(QStringLiteral("启用（系统默认）"), 1u)
            .optDword(QStringLiteral("禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::fromDword(1))
            .explorerRestart()
            .w10(QStringLiteral("Win10 的资讯和兴趣用同一个策略键。"))
            .w11(QStringLiteral("Win11 有效；改完需重启资源管理器才看到按钮消失。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.drivers"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("自动更新硬件驱动"))
            .desc(QStringLiteral(
                "对应「设备安装设置」里的「是否自动下载制造商应用和自定义图标」。\n"
                "写入 DriverSearching\\SearchOrderConfig：1（是，系统默认）/ 0（否）。\n"
                "⚠ 与本工具「隐私、遥测与广告 → 商店与驱动更新」里的那条不是一回事："
                "那条写的是 Windows 更新的策略值 ExcludeWUDriversInQualityUpdate，"
                "管的是质量更新附带下发的驱动；本项管的是系统主动去 Windows 更新找驱动。"
                "两者都关掉才算彻底断开驱动自动更新。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kDriverSearch, QStringLiteral("SearchOrderConfig"))
            .optDword(QStringLiteral("启用（系统默认）"), 1u)
            .optDword(QStringLiteral("禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.ceip"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("微软客户体验改善计划"))
            .desc(QStringLiteral(
                "微软「客户体验改善计划」（CEIP）的开关。\n"
                "写入 SQMClient\\Windows\\CEIPEnable：1（启用）/ 0（禁用）。\n"
                "⚠ 与参考截图里那个工具不同：Win10/11 上该值出厂就是 0，"
                "所以本项的「系统默认」落在**禁用**这一档 —— 本机读到的也正是 0。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kSqmClient, QStringLiteral("CEIPEnable"))
            .optDword(QStringLiteral("启用"), 1u)
            .optDword(QStringLiteral("禁用（系统默认）"), 0u)
            .optionsDefault(1)
            .def(RegValue::fromDword(0))
            .w10(QStringLiteral("Win10 默认 0（已不收集）。"))
            .w11(QStringLiteral("Win11 默认 0（CEIP 早已退役，仅为兼容保留该值）。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.pauseupdate"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("Windows 更新"))
            .desc(QStringLiteral(
                "「暂停更新到 2042 年」：把更新的暂停截止时间写到 20 年后。\n"
                "一次写 5 个 REG_SZ 值（都在 WindowsUpdate\\UX\\Settings 下）：\n"
                "  PauseUpdatesExpiryTime / PauseFeatureUpdatesEndTime /\n"
                "  PauseQualityUpdatesEndTime                = 2042-01-01T00:00:00Z\n"
                "  PauseFeatureUpdatesStartTime / PauseQualityUpdatesStartTime = 2025-01-01T00:00:00Z\n"
                "选「启用（系统默认）」会把 5 个值全部删除，更新立刻恢复。\n"
                "⚠ 这是「暂停」不是「关闭」：安全补丁在这期间同样不会安装，请自行权衡。\n"
                "  （顺带纠正：网上常见的 FlightSettingsMaxPauseDays 是假键名，"
                "全量扫描 System32 同样查不到它。）"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kWuUxSettings, QStringLiteral("PauseUpdatesExpiryTime"),
                TweakValueType::String)
            .optAbsent(QStringLiteral("启用（系统默认）"))
            .alsoAbsent(kWuUxSettings, QStringLiteral("PauseFeatureUpdatesStartTime"),
                        TweakValueType::String)
            .alsoAbsent(kWuUxSettings, QStringLiteral("PauseFeatureUpdatesEndTime"),
                        TweakValueType::String)
            .alsoAbsent(kWuUxSettings, QStringLiteral("PauseQualityUpdatesStartTime"),
                        TweakValueType::String)
            .alsoAbsent(kWuUxSettings, QStringLiteral("PauseQualityUpdatesEndTime"),
                        TweakValueType::String)
            .optString(QStringLiteral("暂停更新到 2042 年"), QStringLiteral("2042-01-01T00:00:00Z"))
            .alsoWrite(kWuUxSettings, QStringLiteral("PauseFeatureUpdatesStartTime"),
                       TweakValueType::String,
                       RegValue::fromString(QStringLiteral("2025-01-01T00:00:00Z")))
            .alsoWrite(kWuUxSettings, QStringLiteral("PauseFeatureUpdatesEndTime"),
                       TweakValueType::String,
                       RegValue::fromString(QStringLiteral("2042-01-01T00:00:00Z")))
            .alsoWrite(kWuUxSettings, QStringLiteral("PauseQualityUpdatesStartTime"),
                       TweakValueType::String,
                       RegValue::fromString(QStringLiteral("2025-01-01T00:00:00Z")))
            .alsoWrite(kWuUxSettings, QStringLiteral("PauseQualityUpdatesEndTime"),
                       TweakValueType::String,
                       RegValue::fromString(QStringLiteral("2042-01-01T00:00:00Z")))
            .optionsDefault(0)
            .def(RegValue::absent())
            .w10(QStringLiteral("Win10 同键位，日期写法一致。"))
            .w11(QStringLiteral("Win11 有效；若系统已装有 24H2 之后的\"更新暂停\"改动，"
                                "设置页可能显示相同的到期时间。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.pca"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("程序兼容性助手"))
            .desc(QStringLiteral(
                "关闭「程序兼容性助手」（PCA）—— 就是那个在程序异常退出时弹出"
                "「此程序可能无法正常运行」并自动套用兼容性设置的组件。\n"
                "写入策略 DisablePcaUI：0（启用，系统默认）/ 1（禁用）。\n"
                "⚠ 键名更正：网上流传的 DisablePCA 是**假键名** —— "
                "System32 下 9553 个 dll/exe 的 ASCII + UTF-16 全量扫描查不到这个字符串；"
                "pcasvc.dll 里真实存在的是 DisablePcaUI。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kPolAppCompat, QStringLiteral("DisablePcaUI"))
            .optDword(QStringLiteral("启用（系统默认）"), 0u)
            .optDword(QStringLiteral("禁用"), 1u)
            .optionsDefault(0)
            .def(RegValue::fromDword(0))
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；策略由 pcasvc.dll 读取，家庭版也生效。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.dps"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("诊断策略服务"))
            .desc(QStringLiteral(
                "对应服务 DPS（Diagnostic Policy Service）。\n"
                "写 Services\\DPS\\Start：2（自动，系统默认）/ 4（禁用）。\n"
                "它负责按诊断策略收集与上报系统诊断信息。关掉可以减少后台活动，"
                "代价是「获取帮助」「存储感知」里部分诊断类功能不可用。\n"
                "⚠ 服务的启动类型只在开机时读取，所以本项**必须重启**才真正生效 —— "
                "改完之后进程还在跑是正常现象。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kDpsSvc, QStringLiteral("Start"))
            .optDword(QStringLiteral("启用（系统默认）"), 2u)
            .optDword(QStringLiteral("禁用"), 4u)
            .optionsDefault(0)
            .def(RegValue::fromDword(2))
            .reboot()
            .w10(QStringLiteral("Win10 服务名同为 DPS。"))
            .w11(QStringLiteral("Win11 服务名同为 DPS。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.spectre"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("Meltdown 与 Spectre 保护"))
            .desc(QStringLiteral(
                "Spectre / Meltdown 推测执行缓解（KVA Shadow 等）的开关。\n"
                "⚠ 必须**同时**写两个值，只写一个会被内核直接忽略：\n"
                "  Memory Management\\FeatureSettingsOverride      = 3\n"
                "  Memory Management\\FeatureSettingsOverrideMask  = 3\n"
                "掩码决定「哪些位允许被 Override 覆盖」；掩码是 0 时 Override 形同虚设 —— "
                "这正是网上大量「只写 Override」教程没有效果的原因。\n"
                "禁用缓解能换回一部分 CPU 性能（老平台比较明显），"
                "代价是暴露对应的侧信道漏洞。选「启用（系统默认）」会把两个值都删掉。"))
            .risk(RiskLevel::Critical)
            .admin()
            .at(kHKLM, kMemMgmt, QStringLiteral("FeatureSettingsOverride"))
            .optAbsent(QStringLiteral("启用（系统默认）"))
            .alsoAbsent(kMemMgmt, QStringLiteral("FeatureSettingsOverrideMask"),
                        TweakValueType::Dword)
            .optDword(QStringLiteral("禁用"), 3u)
            .alsoWrite(kMemMgmt, QStringLiteral("FeatureSettingsOverrideMask"),
                       TweakValueType::Dword, RegValue::fromDword(3u))
            .optionsDefault(0)
            .def(RegValue::absent())
            .reboot()
            .w10(QStringLiteral("Win10 只在特定 CPU 上启用缓解，写法一致。"))
            .w11(QStringLiteral("Win11 同键位。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.memintegrity"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("内存完整"))
            .desc(QStringLiteral(
                "内存完整性（HVCI，基于虚拟化的代码完整性保护），"
                "就是「Windows 安全中心 → 设备安全性 → 内核隔离」里的那一项。\n"
                "写 DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity\\Enabled。\n"
                "「开启（由系统决定）」= 删除该值，交回 Windows 自己决定。\n"
                "⚠ 删值不等于「一定开着」：Win11 全新安装时默认开启，但微软后来改成由用户手动开启，"
                "所以实际状态请以「Windows 安全中心」显示为准，本工具不替系统下结论。\n"
                "「禁用」= 写 0。两者都需要重启才生效。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kHvci, QStringLiteral("Enabled"))
            .optAbsent(QStringLiteral("开启（由系统决定）"))
            .optDword(QStringLiteral("禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::absent())
            .reboot()
            .w10(QStringLiteral("Win10 1803 起支持该项。"))
            .w11(QStringLiteral("Win11 支持；关闭后部分驱动与老游戏才能正常运行。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.wdac"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("WD 应用程序控制（WDAC）"))
            .desc(QStringLiteral(
                "⚠ 先说清名实：完整的 WDAC 策略是 .cip / .p7b 策略文件，"
                "注册表里没有任何一个「开 / 关」值能表达它。本项写的是\n"
                "  SYSTEM\\CurrentControlSet\\Control\\CI\\Policy\\VerifiedAndReputablePolicyState\n"
                "这是注册表中唯一可切换的应用程序控制状态值，也就是 Win11 的"
                "「智能应用控制（Smart App Control）」。\n"
                "  1 = 启用（强制）、0 = 禁用（系统默认，本机 SPI 记录 SAC_PreviousState = -1）。\n"
                "⚠ 智能应用控制只能在一台全新安装的系统上开启：一旦关闭或被系统判定不适合，"
                "再写 1 也不会真正回到强制模式（微软的限制，不是本工具的锅）。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kCiPolicy, QStringLiteral("VerifiedAndReputablePolicyState"))
            .optDword(QStringLiteral("启用"), 1u)
            .optDword(QStringLiteral("禁用（系统默认）"), 0u)
            .optionsDefault(1)
            .def(RegValue::fromDword(0))
            .reboot()
            .w10(QStringLiteral("Win10 没有智能应用控制，该值无效。"))
            .w11(QStringLiteral("Win11 22H2 起才有智能应用控制。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.vbs"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("启用基于虚拟化的安全性"))
            .desc(QStringLiteral(
                "VBS（Virtualization-Based Security）的总开关。\n"
                "写 DeviceGuard\\EnableVirtualizationBasedSecurity。\n"
                "「由系统决定」= 删除该值；「强制禁用」= 写 0。\n"
                "⚠ 关掉 VBS 之后，依赖它的功能会一起失效：Credential Guard、内存完整性、"
                "部分沙箱与 DRM。某些游戏的反作弊、企业合规策略也会因此拒绝运行。\n"
                "这是本页风险最高的一项，改之前请确认自己确实需要。"))
            .risk(RiskLevel::Critical)
            .admin()
            .at(kHKLM, kDeviceGuard, QStringLiteral("EnableVirtualizationBasedSecurity"))
            .optAbsent(QStringLiteral("由系统决定"))
            .optDword(QStringLiteral("强制禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::absent())
            .reboot()
            .w10(QStringLiteral("Win10 支持，但默认通常不开。"))
            .w11(QStringLiteral("Win11 全新安装默认开启 VBS。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.bbr2"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("TCP 网络拥塞控制开启 BBR2"))
            .desc(QStringLiteral(
                "把 Internet 模板的拥塞控制算法从默认的 cubic 换成 BBR2"
                "（Google 的基于带宽时延积的算法，高丢包链路上通常更稳）。\n"
                "⚠ 本项**没有注册表值**：全量扫描 System32（9553 个 dll/exe，ASCII + UTF-16）后确认，"
                "算法名只出现在 netiohlp.dll 与 tcpip.sys 里，"
                "Tcpip\\Parameters 下没有任何对应键值，只能走系统命令：\n"
                "  netsh int tcp set supplemental template=internet congestionprovider=bbr2\n"
                "本工具执行后会用同一条命令**回读确认** —— netsh 失败时也常返回 0 退出码，"
                "所以不看退出码，只看回读结果。\n"
                "选择即执行（有确认弹窗），不参与页面下方的「应用」流程。\n"
                "⏱ 只对新建连接生效，已建立的连接不受影响。"))
            .risk(RiskLevel::Medium)
            .admin()
            .probeId(QStringLiteral("probe.tcp.congestion"))
            .optAction(QStringLiteral("不开启（系统默认）"),
                       QStringLiteral("tool.tcp.congestion.default"))
            .optAction(QStringLiteral("开启 BBR2"),
                       QStringLiteral("tool.tcp.congestion.bbr2"))
            .optionsDefault(0)
            .w10(QStringLiteral("Win10 的 netsh 不提供 bbr2，选开启会如实报错。"))
            .w11(QStringLiteral("Win11 / Server 2022 起支持 BBR2。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.dep"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("数据执行保护 DEP"))
            .desc(QStringLiteral(
                "DEP / nx 策略。它存在 **BCD 启动配置**里，不是注册表值"
                "（HKLM\\BCD00000000 由 SYSTEM 独占 ACL，管理员也读不了），"
                "所以只能走系统命令：\n"
                "  bcdedit /set {current} nx OptIn       ← 开启（系统默认，只保护核心程序与服务）\n"
                "  bcdedit /set {current} nx AlwaysOff   ← 禁用\n"
                "本工具改完会回读 BCD 确认；重启后才真正生效。\n"
                "⚠ 关闭 DEP 会显著降低对缓冲区溢出类攻击的防护，仅建议在排查"
                "老软件兼容性问题时临时使用。\n"
                "选择即执行（有确认弹窗），不参与页面下方的「应用」流程。"))
            .risk(RiskLevel::High)
            .admin()
            .probeId(QStringLiteral("probe.dep"))
            .optAction(QStringLiteral("开启（系统默认）"), QStringLiteral("tool.dep.optin"))
            .optAction(QStringLiteral("禁用"), QStringLiteral("tool.dep.alwaysoff"))
            .optionsDefault(0)
            .reboot()
            .w10(QStringLiteral("Win10 同命令。"))
            .w11(QStringLiteral("Win11 同命令。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.uac"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("用户账户控制 UAC"))
            .desc(QStringLiteral(
                "UAC 总开关（EnableLUA）。\n"
                "1 = 启用（系统默认）、0 = 禁用。\n"
                "⚠ 与本工具「用户账户与 UAC → UAC 用户账户控制」写的是**同一个值**，"
                "两处会互相反映；关掉之后 UWP 应用、设置、开始菜单会大面积无法工作，"
                "这是本工具里最不建议动的一项之一。"))
            .risk(RiskLevel::Critical)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("EnableLUA"))
            .optDword(QStringLiteral("启用（系统默认）"), 1u)
            .optDword(QStringLiteral("禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10：关闭后商店应用与设置应用无法启动。"))
            .w11(QStringLiteral("Win11：关闭后系统组件大面积不可用，强烈不建议。"))
            .build());

    add(index, QStringLiteral("win11.easysettings"),
        ItemBuilder(QStringLiteral("win11.easysettings.reservedstorage"), QStringLiteral("win11.easysettings"))
            .name(QStringLiteral("Windows 系统保留的存储"))
            .desc(QStringLiteral(
                "「设置 → 系统 → 存储 → 保留的存储」的开关。\n"
                "写 ReserveManager\\ShippedWithReserves：1（启用，系统默认）/ 0（禁用）。\n"
                "启用时系统会预留大约 7 GB 磁盘空间专供更新使用；"
                "关掉能立刻释放这块空间，但更新时可能因为空间不足而失败。\n"
                "本机读到的当前值是 1（已启用）。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kReserveMgr, QStringLiteral("ShippedWithReserves"))
            .optDword(QStringLiteral("启用（系统默认）"), 1u)
            .optDword(QStringLiteral("禁用"), 0u)
            .optionsDefault(0)
            .def(RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10 1903 起有保留的存储。"))
            .w11(QStringLiteral("Win11 支持；也可以用 DISM /Set-ReservedStorageState 达到同样效果。"))
            .build());

    // =========================================================================
    //  2. 外观
    // =========================================================================

    // ---- 窗口与标题栏 ----
    add(index, QStringLiteral("appearance.window"),
        ItemBuilder(QStringLiteral("appearance.window.captioncolor"), QStringLiteral("appearance.window"))
            .name(QStringLiteral("自定义活动窗口标题栏颜色"))
            .desc(QStringLiteral(
                "直接写入 DWM 的 AccentColor（格式 0x00BBGGRR）。\n"
                "选择颜色后点击「应用更改」生效；点击「恢复系统默认」会删除该值，"
                "标题栏回到跟随系统强调色。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kDwm, QStringLiteral("AccentColor"))
            .color()
            .build());

    add(index, QStringLiteral("appearance.window"),
        ItemBuilder(QStringLiteral("appearance.window.inactivecolor"), QStringLiteral("appearance.window"))
            .name(QStringLiteral("自定义非活动窗口标题栏颜色"))
            .desc(QStringLiteral(
                "写入 DWM 的 AccentColorInactive，让失去焦点的窗口标题栏呈现另一种颜色，"
                "便于在多窗口环境下快速分辨焦点。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kDwm, QStringLiteral("AccentColorInactive"))
            .color()
            .build());

    add(index, QStringLiteral("appearance.window"),
        ItemBuilder(QStringLiteral("appearance.window.syncaccent"), QStringLiteral("appearance.window"))
            .name(QStringLiteral("同步 Aero 与 Metro 强调色"))
            .desc(QStringLiteral(
                "传统 Aero 玻璃色（ColorizationColor）与现代强调色（AccentColor）是两个独立的值，"
                "常常互不匹配。本动作把 ColorizationColor 同步为当前 AccentColor。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.syncaccent"), QStringLiteral("立即同步"))
            .build());

    // ---- Aero 与主题 ----
    add(index, QStringLiteral("appearance.aero"),
        ItemBuilder(QStringLiteral("appearance.aero.lite"), QStringLiteral("appearance.aero"))
            .name(QStringLiteral("启用 Aero Lite 主题（默认黑色标题文字）"))
            .desc(QStringLiteral(
                "Aero Lite 是 Windows 隐藏的精简视觉样式：系统自带，但个性化里不显示。\n"
                "启用后任务栏变为不透明、窗口有清晰边框、活动窗口的关闭按钮变红，\n"
                "便于区分活动与非活动窗口。\n"
                "做法：生成一个 [VisualStyles] 指向 Aerolite.msstyles 的 .theme 文件并应用它，\n"
                "由系统主题处理器（themecpl.dll 的 OpenThemeAction）完成，因此【立即生效】，\n"
                "不需要重启、也不需要注销。\n"
                "执行后会回读系统实际加载的视觉样式（ThemeManager\\DllName）来确认，\n"
                "没有真正切过去会如实报错，不会假装成功。\n"
                "本工具不会修改 C:\\Windows 下的任何文件，主题文件写在当前用户目录里。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.aerolite"), QStringLiteral("启用 Aero Lite"),
                    QStringLiteral("default"))
            .w10(QStringLiteral("Win8 / 8.1 / 10 均支持，效果与 Win8 的 Windows Basic 相近。"))
            .w11(QStringLiteral("Win11 仍自带该视觉样式，可用；但少数新组件未适配 Aero Lite，"
                                "可能显示不一致，可随时用下面的〔恢复默认主题〕还原。"))
            .build());

    add(index, QStringLiteral("appearance.aero"),
        ItemBuilder(QStringLiteral("appearance.aero.litewhite"), QStringLiteral("appearance.aero"))
            .name(QStringLiteral("启用 Aero Lite 主题（白色标题文字）"))
            .desc(QStringLiteral(
                "与上一条相同，但把窗口标题栏文字改为白色。\n"
                "Aero Lite 的标题文字颜色取自经典配色键 HKCU\\Control Panel\\Colors 的\n"
                "TitleText / InactiveTitleText，系统默认是黑色；本项把它们写成 255 255 255。\n"
                "这个颜色是在【应用主题之后】才写入的 —— 应用 .theme 会把它自带的\n"
                "[Control Panel\\Colors] 整段刷进注册表，写在应用之前会被直接覆盖掉。\n"
                "使用深色标题栏时白色文字更易读，这也是 WinAero Tweaker 的第二个选项。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.aerolite"), QStringLiteral("启用 Aero Lite（白字）"),
                    QStringLiteral("white"))
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；同样可用下一条还原。"))
            .build());

    add(index, QStringLiteral("appearance.aero"),
        ItemBuilder(QStringLiteral("appearance.aero.restore"), QStringLiteral("appearance.aero"))
            .name(QStringLiteral("恢复 Windows 默认主题"))
            .desc(QStringLiteral(
                "回到启用 Aero Lite 之前的主题：本工具在启用前会把当时的主题文件另存为\n"
                "还原点（SlexionAeroLite.backup.theme），本项直接应用它，\n"
                "因此壁纸、光标、声音、配色都能一并回到原样。\n"
                "同时把标题文字颜色还原为系统默认的黑色，并删除本工具生成的主题文件\n"
                "（还原点会保留，不会被删）。\n"
                "若还原点不存在、或还原点缺少 [VisualStyles] 段（Windows 自动生成的\n"
                "Custom.theme 可能是这样），则改为应用系统自带的 aero.theme。\n"
                "执行后会回读系统实际加载的视觉样式确认是否真的切回去了；\n"
                "没切过去会明确报错并给出手工完成的方法。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.aerolite"), QStringLiteral("恢复默认主题"),
                    QStringLiteral("restore"))
            .build());

    add(index, QStringLiteral("appearance.aero"),
        ItemBuilder(QStringLiteral("appearance.aero.about"), QStringLiteral("appearance.aero"))
            .name(QStringLiteral("Aero Lite 是什么？有哪些限制？"))
            .desc(QStringLiteral("Aero Lite 不等于 Windows 7 的 Aero 玻璃效果。"
                                 "它与系统自带视觉样式的差异、以及 Win11 上的兼容性注意事项，"
                                 "请点右侧按钮查看。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("info.aerolite"), QStringLiteral("查看说明"))
            .build());

    add(index, QStringLiteral("appearance.aero"),
        ItemBuilder(QStringLiteral("appearance.aero.reset"), QStringLiteral("appearance.aero"))
            .name(QStringLiteral("重置高级外观设置"))
            .desc(QStringLiteral(
                "删除 HKCU\\Control Panel\\Desktop\\WindowMetrics，把窗口边框宽度、图标间距、"
                "菜单尺寸以及各元素的字体全部还原为系统默认。\n"
                "⚠ 该键下保存着你的全部外观微调，删除后需要重新登录才能完全重建。"))
            .risk(RiskLevel::Medium)
            .button(QStringLiteral("tool.reset.windowmetrics"), QStringLiteral("立即重置"))
            .signOut()
            .build());

    // ---- 任务栏外观 ----
    add(index, QStringLiteral("appearance.taskbar"),
        ItemBuilder(QStringLiteral("appearance.taskbar.seconds"), QStringLiteral("appearance.taskbar"))
            .name(QStringLiteral("任务栏时钟显示秒"))
            .desc(QStringLiteral("在任务栏时钟上增加秒数显示。修改后需要重启资源管理器。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kExpAdv, QStringLiteral("ShowSecondsInSystemClock"))
            .onSetOffAbsent(1)
            .explorerRestart()
            .w10(QStringLiteral("Win10 1803+ 支持。"))
            .w11(QStringLiteral("Win11 22H2 起支持；早期 Win11 该值无效。"))
            .build());

    add(index, QStringLiteral("appearance.taskbar"),
        ItemBuilder(QStringLiteral("appearance.taskbar.transparency"), QStringLiteral("appearance.taskbar"))
            .name(QStringLiteral("增强任务栏透明度"))
            .desc(QStringLiteral(
                "启用 OLED 专用的低占空比任务栏渲染，在深色背景下任务栏会明显更透。"
                "需要系统“透明效果”已开启。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kExpAdv, QStringLiteral("UseOLEDTaskbarTransparency"))
            .onSetOffAbsent(1)
            .explorerRestart()
            .w10(QStringLiteral("Win10 1803+ 支持。"))
            .w11(QStringLiteral("Win11 支持；配合“透明效果”更明显。"))
            .build());

    add(index, QStringLiteral("appearance.taskbar"),
        ItemBuilder(QStringLiteral("appearance.taskbar.flashcount"), QStringLiteral("appearance.taskbar"))
            .name(QStringLiteral("任务栏闪烁次数"))
            .desc(QStringLiteral("应用请求注意时任务栏按钮闪烁的次数，0 表示一直闪烁直到用户操作。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kDesktop, QStringLiteral("ForegroundFlashCount"), TweakValueType::Dword)
            .spin(0, 20, 3)
            .def(RegValue::fromDword(3))
            .signOut()
            .w10(QStringLiteral("Win10 默认 3 次。"))
            .w11(QStringLiteral("Win11 同键位。"))
            .build());

    add(index, QStringLiteral("appearance.taskbar"),
        ItemBuilder(QStringLiteral("appearance.taskbar.menudelay"), QStringLiteral("appearance.taskbar"))
            .name(QStringLiteral("菜单显示延迟（毫秒）"))
            .desc(QStringLiteral(
                "鼠标悬停后菜单弹出的等待时间，系统默认 400ms。调小可让操作更跟手，"
                "但过低（<100）容易误触子菜单。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kDesktop, QStringLiteral("MenuShowDelay"), TweakValueType::String)
            .spin(0, 2000, 400)
            .def(RegValue::fromString(QStringLiteral("400")))
            .signOut()
            .w10(QStringLiteral("Win10 为字符串型，默认 \"400\"。"))
            .w11(QStringLiteral("Win11 同键位、同类型。"))
            .build());

    add(index, QStringLiteral("appearance.taskbar"),
        ItemBuilder(QStringLiteral("appearance.taskbar.aeroshake"), QStringLiteral("appearance.taskbar"))
            .name(QStringLiteral("禁用 Aero Shake（摇动最小化）"))
            .desc(QStringLiteral("关闭“抓住窗口晃动即可最小化其它所有窗口”的手势，避免误触发。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kPolWscHKCU, QStringLiteral("NoWindowMinimizingShortcuts"))
            .onSetOffAbsent(1)
            .signOut()
            .w10(QStringLiteral("Win10 有效（HKCU 策略键）。"))
            .w11(QStringLiteral("Win11 同样有效。"))
            .build());

    // ---- 图标与快捷方式 ----
    add(index, QStringLiteral("appearance.icons"),
        ItemBuilder(QStringLiteral("appearance.icons.cache"), QStringLiteral("appearance.icons"))
            .name(QStringLiteral("图标缓存大小（Max Cached Icons）"))
            .desc(QStringLiteral(
                "控制资源管理器最多缓存多少个图标。系统默认 500；大图标库（如开发机）"
                "可适当调大到 4096，减少反复重绘。"))
            .risk(RiskLevel::Low)
            .at(kHKLM, kExplorerX64, QStringLiteral("Max Cached Icons"), TweakValueType::String)
            .view64()
            .admin()
            .spin(100, 8192, 500)
            .def(RegValue::fromString(QStringLiteral("500")))
            .explorerRestart()
            .w10(QStringLiteral("Win10 为字符串型，键位一致。"))
            .w11(QStringLiteral("Win11 同键位；修改后需重启资源管理器重建缓存。"))
            .build());

    add(index, QStringLiteral("appearance.icons"),
        ItemBuilder(QStringLiteral("appearance.icons.arrow.remove"), QStringLiteral("appearance.icons"))
            .name(QStringLiteral("移除快捷方式箭头覆盖图标"))
            .desc(QStringLiteral(
                "把 Shell Icons 的 29 号覆盖图标指向一枚**真正的全透明 .ico**"
                "（由本程序释放到 %ProgramData%\\SlexionTools\\blank.ico），"
                "快捷方式左上角的白色箭头随之消失，快捷方式本身仍然有效。\n"
                "这枚图标包含 1/2/4/8/16/20/24/32/40/48/64/96/128/256 共 14 种尺寸，"
                "且 AND 掩码全部为「透明」，任何 DPI 缩放下都不会画出黑块。\n"
                "⚠ 不要手工改成网上一堆教程里写的 shell32.dll,-50：该资源在 Win10/11 上"
                "并不会渲染成透明，表现是箭头位置一块黑，严重时整个图标都变黑；"
                "自己拿画图之类的工具做「全透明」图标也常常踩同一个坑"
                "（只把图像涂成透明、忘了 AND 掩码，结果一样是黑块）。\n"
                "执行后会自动重建图标缓存并重启资源管理器。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.shellicon.blank"), QStringLiteral("移除箭头"),
                    QStringLiteral("29"))
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("appearance.icons"),
        ItemBuilder(QStringLiteral("appearance.icons.arrow.restore"), QStringLiteral("appearance.icons"))
            .name(QStringLiteral("恢复快捷方式箭头覆盖图标"))
            .desc(QStringLiteral(
                "删除 Shell Icons 的 29 号值，快捷方式箭头恢复系统默认。\n"
                "如果之前被别的工具改成了 shell32.dll,-50 之类并导致图标变黑，"
                "执行本项即可一并修复（黑块的根源是那类资源 / 自造图标在 "
                "1bpp AND 掩码里被标成了「不透明」，等于拿黑图覆盖原图标）。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.shellicon.restore"), QStringLiteral("恢复箭头"),
                    QStringLiteral("29"))
            .build());

    add(index, QStringLiteral("appearance.icons"),
        ItemBuilder(QStringLiteral("appearance.icons.shortcutsuffix"), QStringLiteral("appearance.icons"))
            .name(QStringLiteral("移除快捷方式的“ - 快捷方式”后缀"))
            .desc(QStringLiteral(
                "通过 NamingTemplates\\ShortcutNameTemplate 把新建快捷方式的命名模板改为 \"%s\"，"
                "以后新建的快捷方式不再带“ - 快捷方式”字样（已存在的不会改名）。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\NamingTemplates"),
                QStringLiteral("ShortcutNameTemplate"), TweakValueType::String)
            .onSetStringOffAbsent(QStringLiteral("%s"))
            .signOut()
            .w10(QStringLiteral("Win10 支持。"))
            .w11(QStringLiteral("Win11 支持。"))
            .build());

    add(index, QStringLiteral("appearance.icons"),
        ItemBuilder(QStringLiteral("appearance.icons.ntfscompress.remove"), QStringLiteral("appearance.icons"))
            .name(QStringLiteral("移除压缩 NTFS 文件上的蓝色双箭头"))
            .desc(QStringLiteral(
                "NTFS 对启用“压缩内容以便节省磁盘空间”的文件会叠加蓝色双箭头覆盖图标。"
                "把 Shell Icons 的 179 号覆盖图标指向全透明 .ico 即可去掉它"
                "（与快捷方式箭头使用同一枚内嵌的透明图标，含 14 种尺寸）。\n"
                "压缩属性本身不受影响，只是不再有视觉标记。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.shellicon.blank"), QStringLiteral("移除蓝箭头"),
                    QStringLiteral("179"))
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；压缩属性本身不受影响。"))
            .build());

    add(index, QStringLiteral("appearance.icons"),
        ItemBuilder(QStringLiteral("appearance.icons.ntfscompress.restore"), QStringLiteral("appearance.icons"))
            .name(QStringLiteral("恢复压缩 NTFS 文件的蓝色双箭头"))
            .desc(QStringLiteral(
                "删除 Shell Icons 的 179 号值，蓝箭头覆盖图标恢复系统默认。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.shellicon.restore"), QStringLiteral("恢复蓝箭头"),
                    QStringLiteral("179"))
            .build());

    // ---- 字体与动画 ----
    add(index, QStringLiteral("appearance.animation"),
        ItemBuilder(QStringLiteral("appearance.animation.minanimate"), QStringLiteral("appearance.animation"))
            .name(QStringLiteral("窗口最小化 / 最大化动画"))
            .desc(QStringLiteral("关闭后窗口缩放与任务栏切换动画会立即完成，界面响应更干脆；老机器收益明显。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kWinMetrics, QStringLiteral("MinAnimate"), TweakValueType::String)
            .str(QStringLiteral("0"), QStringLiteral("1"), RegValue::fromString(QStringLiteral("1")))
            .signOut()
            .w10(QStringLiteral("Win10 为字符串型 \"0\"/\"1\"。"))
            .w11(QStringLiteral("Win11 同类；需要注销后彻底生效。"))
            .build());

    add(index, QStringLiteral("appearance.animation"),
        ItemBuilder(QStringLiteral("appearance.animation.speed"), QStringLiteral("appearance.animation"))
            .name(QStringLiteral("系统动画速度（放慢 / 关闭动画）"))
            .desc(QStringLiteral(
                "动画速度由“性能选项 → 视觉效果”统一控制（内部是 UserPreferencesMask 位掩码），"
                "直接改二进制掩码风险高且不可预期，因此这里提供系统原生设置入口。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.performanceoptions"), QStringLiteral("打开视觉效果设置"))
            .build());

    // =========================================================================
    //  3. 文件资源管理器
    // =========================================================================

    // ---- 基础行为 ----
    add(index, QStringLiteral("explorer.behavior"),
        ItemBuilder(QStringLiteral("explorer.behavior.classicsearch"), QStringLiteral("explorer.behavior"))
            .name(QStringLiteral("恢复经典搜索（禁用网络搜索建议）"))
            .desc(QStringLiteral(
                "关闭资源管理器搜索框的 Bing / 网络建议，只在本机索引中搜索，"
                "既能提速也能减少联网行为。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kPolWscHKCU, QStringLiteral("DisableSearchBoxSuggestions"))
            .onSetOffAbsent(1)
            .signOut()
            .w10(QStringLiteral("Win10 有效，需重启资源管理器。"))
            .w11(QStringLiteral("Win11 有效；若开始菜单仍联网，请另配合“禁用 Cortana”。"))
            .build());

    add(index, QStringLiteral("explorer.behavior"),
        ItemBuilder(QStringLiteral("explorer.behavior.autocomplete.append"), QStringLiteral("explorer.behavior"))
            .name(QStringLiteral("自动补全（Append Completion）"))
            .desc(QStringLiteral("在地址栏输入路径时自动补全剩余部分（按 Tab 依次切换候选）。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kAutocomplete, QStringLiteral("Append Completion"), TweakValueType::String)
            .str(QStringLiteral("yes"), QStringLiteral("no"), RegValue::fromString(QStringLiteral("yes")))
            .explorerRestart()
            .w10(QStringLiteral("Win10 键位与取值一致。"))
            .w11(QStringLiteral("Win11 键位与取值一致。"))
            .build());

    add(index, QStringLiteral("explorer.behavior"),
        ItemBuilder(QStringLiteral("explorer.behavior.autocomplete.suggest"), QStringLiteral("explorer.behavior"))
            .name(QStringLiteral("自动建议（AutoSuggest）"))
            .desc(QStringLiteral("输入时下拉列出匹配的路径与历史记录项。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kAutocomplete, QStringLiteral("AutoSuggest"), TweakValueType::String)
            .str(QStringLiteral("yes"), QStringLiteral("no"), RegValue::fromString(QStringLiteral("yes")))
            .explorerRestart()
            .w10(QStringLiteral("Win10 一致。"))
            .w11(QStringLiteral("Win11 一致。"))
            .build());

    add(index, QStringLiteral("explorer.behavior"),
        ItemBuilder(QStringLiteral("explorer.behavior.jumplist"), QStringLiteral("explorer.behavior"))
            .name(QStringLiteral("禁用跳转列表与最近文档记录"))
            .desc(QStringLiteral(
                "关闭任务栏右键跳转列表所依赖的“最近使用文档”跟踪，"
                "同时清空开始菜单的最近文档；对企业/共享机器有助于减少信息残留。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kPolExpHKCU, QStringLiteral("NoRecentDocsHistory"))
            .onSetOffAbsent(1)
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；任务栏跳转列表会退化为仅有固定项。"))
            .build());

    add(index, QStringLiteral("explorer.behavior"),
        ItemBuilder(QStringLiteral("explorer.behavior.clearhistory"), QStringLiteral("explorer.behavior"))
            .name(QStringLiteral("清除文件资源管理器搜索历史"))
            .desc(QStringLiteral(
                "删除 HKCU\\...\\Explorer\\WordWheelQuery（搜索框下拉历史）。\n"
                "Windows 没有提供“永久禁止记录搜索历史”的注册表开关，"
                "因此这里提供一次性清理动作。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.clear.searchhistory"), QStringLiteral("立即清除"))
            .build());

    add(index, QStringLiteral("explorer.behavior"),
        ItemBuilder(QStringLiteral("explorer.behavior.resetfolderview"), QStringLiteral("explorer.behavior"))
            .name(QStringLiteral("重置所有文件夹视图（文件夹类型自定义）"))
            .desc(QStringLiteral(
                "资源管理器会为每个文件夹记住视图（图标/列表/详细信息）与列宽，数据存放在 "
                "Shell\\Bags。当出现“图片文件夹自动变成音乐视图”之类的错乱时，"
                "重新生成 Bags 是最彻底的修复手段。\n"
                "⚠ 会丢失你为各个文件夹单独设置过的视图与排序。"))
            .risk(RiskLevel::Medium)
            .button(QStringLiteral("tool.reset.folderviews"), QStringLiteral("立即重置"))
            .explorerRestart()
            .build());

    // ---- 此电脑与导航窗格 ----
    add(index, QStringLiteral("explorer.namespace"),
        ItemBuilder(QStringLiteral("explorer.namespace.navpane.all"), QStringLiteral("explorer.namespace"))
            .name(QStringLiteral("导航窗格：显示所有文件夹"))
            .desc(QStringLiteral("让左侧导航窗格以“文件夹树”形式展示所有目录，而不是只列常用位置。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kExpAdv, QStringLiteral("NavPaneShowAllFolders"))
            .onSetOffAbsent(1)
            .explorerRestart()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("explorer.namespace"),
        ItemBuilder(QStringLiteral("explorer.namespace.navpane.expand"), QStringLiteral("explorer.namespace"))
            .name(QStringLiteral("导航窗格：自动展开到当前文件夹"))
            .desc(QStringLiteral("导航窗格自动展开并高亮当前正在浏览的目录。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kExpAdv, QStringLiteral("NavPaneExpandToCurrentFolder"))
            .onSetOffAbsent(1)
            .explorerRestart()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    // 「此电脑」中显示 / 隐藏各已知文件夹（Win10 用 ThisPCPolicy，Win11 用 Show/Hide）
    struct KnownFolder {
        const char*  id;
        const char*  label;
        const QString* guid;
    };
    const KnownFolder knownFolders[] = {
        { "desktop",   "桌面",   &kGuidDesktop   },
        { "documents", "文档",   &kGuidDocuments },
        { "downloads", "下载",   &kGuidDownloads },
        { "pictures",  "图片",   &kGuidPictures  },
        { "music",     "音乐",   &kGuidMusic     },
        { "videos",    "视频",   &kGuidVideos    },
    };
    for (const KnownFolder& kf : knownFolders) {
        add(index, QStringLiteral("explorer.namespace"),
            ItemBuilder(QStringLiteral("explorer.namespace.thispc.") + QString::fromUtf8(kf.id),
                        QStringLiteral("explorer.namespace"))
                .name(QStringLiteral("在“此电脑”中显示：") + QString::fromUtf8(kf.label))
                .desc(QStringLiteral(
                    "通过 FolderDescriptions\\<GUID>\\PropertyBag 的 ThisPCPolicy "
                    "控制该已知文件夹是否出现在“此电脑”里。取消勾选会隐藏它。"))
                .risk(RiskLevel::Medium)
                .at(kHKLM, kFolderDesc + QStringLiteral("\\") + *kf.guid + QStringLiteral("\\PropertyBag"),
                    QStringLiteral("ThisPCPolicy"), TweakValueType::String)
                .view64()
                .admin()
                .str(QStringLiteral("Show"), QStringLiteral("Hide"),
                     RegValue::fromString(QStringLiteral("Show")))
                .explorerRestart()
                .w10(QStringLiteral("Win10 使用同一 GUID 与 ThisPCPolicy，取值 Show/Hide。"))
                .w11(QStringLiteral("Win11 同样有效；24H2 上「下载」项受设置应用影响，可能被覆盖。"))
                .build());
    }

    add(index, QStringLiteral("explorer.namespace"),
        ItemBuilder(QStringLiteral("explorer.namespace.quickaccess"), QStringLiteral("explorer.namespace"))
            .name(QStringLiteral("重命名 / 更改“快速访问”图标"))
            .desc(QStringLiteral(
                "“快速访问”的名称与图标由 CLSID {679f85cb-0220-4080-b29b-5540cc05aab6} 决定，"
                "需要同时写默认值与 DefaultIcon 两个位置，并清理图标缓存。\n"
                "WinAero 用脚本完成，本工具提供注册表定位入口以便手动调整。"))
            .risk(RiskLevel::Medium)
            .button(QStringLiteral("open.regedit.key"), QStringLiteral("在注册表中定位"),
                    QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\CLSID\\{679f85cb-0220-4080-b29b-5540cc05aab6}"))
            .build());

    add(index, QStringLiteral("explorer.namespace"),
        ItemBuilder(QStringLiteral("explorer.namespace.briefcase"), QStringLiteral("explorer.namespace"))
            .name(QStringLiteral("启用“公文包”功能"))
            .desc(QStringLiteral(
                "公文包（Briefcase）是 Windows 95 时代的双向同步工具，Win10/11 默认隐藏。"
                "启用需要注册 CLSID {85BBD920-42A0-1069-A2E4-08002B30309D} 及其 ShellNew、"
                "并把它加回「此电脑」命名空间。"))
            .risk(RiskLevel::Medium)
            .button(QStringLiteral("info.briefcase"), QStringLiteral("查看说明"))
            .build());

    add(index, QStringLiteral("explorer.namespace"),
        ItemBuilder(QStringLiteral("explorer.namespace.libraries"), QStringLiteral("explorer.namespace"))
            .name(QStringLiteral("管理库（Libraries）"))
            .desc(QStringLiteral(
                "库是虚拟文件夹，用 shell 命令即可打开其管理界面；"
                "其显示/隐藏由 HKCU\\...\\Explorer\\ShowLibraries 与命名空间键控制。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.uri"), QStringLiteral("打开库"),
                    QStringLiteral("shell:Libraries"))
            .build());

    // =========================================================================
    //  4. 右键菜单
    // =========================================================================
    add(index, QStringLiteral("contextmenu.entries"),
        ItemBuilder(QStringLiteral("contextmenu.entries.blocked"), QStringLiteral("contextmenu.entries"))
            .name(QStringLiteral("管理被屏蔽的 Shell 扩展"))
            .desc(QStringLiteral(
                "Windows 会把加载失败或用户手动屏蔽的右键菜单扩展记录在 "
                "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\shell extensions\\Blocked。"
                "本项直接定位到该键，便于排查“右键菜单少了某项”。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.regedit.key"), QStringLiteral("在注册表中定位"),
                    QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\shell extensions\\Blocked"))
            .build());

    add(index, QStringLiteral("contextmenu.entries"),
        ItemBuilder(QStringLiteral("contextmenu.entries.openwith"), QStringLiteral("contextmenu.entries"))
            .name(QStringLiteral("自定义“打开方式”列表"))
            .desc(QStringLiteral(
                "“打开方式”候选来自 HKCR\\Applications 与各类文件的 OpenWithProgids，"
                "卸载残留会让列表里出现打不开的无效项，需要手动清理。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.regedit.key"), QStringLiteral("在注册表中定位"),
                    QStringLiteral("HKEY_CLASSES_ROOT\\Applications"))
            .build());

    add(index, QStringLiteral("contextmenu.admin"),
        ItemBuilder(QStringLiteral("contextmenu.admin.runas.add"), QStringLiteral("contextmenu.admin"))
            .name(QStringLiteral("为 MSI / VBS / CMD / BAT / REG 添加“以管理员身份运行”"))
            .desc(QStringLiteral(
                "为这些类型的文件在右键菜单中加入提权运行项（写入 HKEY_CLASSES_ROOT 下的 "
                "shell\\runas\\command）。安装包、批处理脚本无需再手动“以管理员身份运行”。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.runas.add"), QStringLiteral("添加"))
            .build());

    add(index, QStringLiteral("contextmenu.admin"),
        ItemBuilder(QStringLiteral("contextmenu.admin.runas.remove"), QStringLiteral("contextmenu.admin"))
            .name(QStringLiteral("移除“以管理员身份运行”菜单项"))
            .desc(QStringLiteral("撤销上一步写入的 runas 菜单项，恢复系统默认右键菜单。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.runas.remove"), QStringLiteral("移除"))
            .build());

    add(index, QStringLiteral("contextmenu.admin"),
        ItemBuilder(QStringLiteral("contextmenu.admin.takeownership.add"), QStringLiteral("contextmenu.admin"))
            .name(QStringLiteral("添加“取得所有权”右键菜单项"))
            .desc(QStringLiteral(
                "为文件、目录、驱动器添加一键取得所有权的菜单项，"
                "内部执行 takeown + icacls，省去手敲命令。\n"
                "⚠ 取得所有权会改变 ACL，请只对自己确实需要的文件使用。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.takeownership.add"), QStringLiteral("添加"))
            .build());

    add(index, QStringLiteral("contextmenu.admin"),
        ItemBuilder(QStringLiteral("contextmenu.admin.takeownership.remove"), QStringLiteral("contextmenu.admin"))
            .name(QStringLiteral("移除“取得所有权”菜单项"))
            .desc(QStringLiteral("撤销上一步写入的 TakeOwnership 菜单项。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.takeownership.remove"), QStringLiteral("移除"))
            .build());

    add(index, QStringLiteral("contextmenu.tools"),
        ItemBuilder(QStringLiteral("contextmenu.tools.uefi.add"), QStringLiteral("contextmenu.tools"))
            .name(QStringLiteral("在桌面右键菜单添加“重启到 UEFI 固件设置”"))
            .desc(QStringLiteral(
                "在桌面空白处右键即可直接重启进入 BIOS/UEFI，命令为 shutdown /r /fw /t 0。\n"
                "⚠ 需要固件支持 UEFI 且已关闭快速启动，Legacy BIOS 机器执行会直接重启而不进固件界面。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.uefi.add"), QStringLiteral("添加"))
            .build());

    add(index, QStringLiteral("contextmenu.tools"),
        ItemBuilder(QStringLiteral("contextmenu.tools.uefi.remove"), QStringLiteral("contextmenu.tools"))
            .name(QStringLiteral("移除“重启到 UEFI 固件设置”菜单项"))
            .desc(QStringLiteral("撤销上一步写入的桌面右键菜单项。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.uefi.remove"), QStringLiteral("移除"))
            .build());

    add(index, QStringLiteral("contextmenu.tools"),
        ItemBuilder(QStringLiteral("contextmenu.tools.winx"), QStringLiteral("contextmenu.tools"))
            .name(QStringLiteral("编辑 Win+X 电源用户菜单"))
            .desc(QStringLiteral(
                "Win+X 菜单项来自用户目录下的 WinX 快捷方式文件夹，"
                "增删其中的 .lnk 即可自定义菜单，无需管理员权限。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.path"), QStringLiteral("打开 WinX 文件夹"),
                    QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\WinX"))
            .build());

    // =========================================================================
    //  5. 快捷方式与快捷工具
    // =========================================================================
    add(index, QStringLiteral("shortcut.launch"),
        ItemBuilder(QStringLiteral("shortcut.launch.uac"), QStringLiteral("shortcut.launch"))
            .name(QStringLiteral("免 UAC 提示启动程序（管理员）"))
            .desc(QStringLiteral(
                "Windows 没有“免 UAC 提权启动”的注册表开关。主流做法是创建一个"
                "“以最高权限运行”的计划任务，再为该任务创建快捷方式——"
                "双击快捷方式即可静默提权。\n"
                "⚠ 这会引入一个可被任何本地用户调用的提权路径，安全上等同于放开了 UAC。"))
            .risk(RiskLevel::High)
            .admin()
            .button(QStringLiteral("info.ucalaunch"), QStringLiteral("查看说明"))
            .build());

    add(index, QStringLiteral("shortcut.launch"),
        ItemBuilder(QStringLiteral("shortcut.launch.controlpanel"), QStringLiteral("shortcut.launch"))
            .name(QStringLiteral("打开经典控制面板"))
            .desc(QStringLiteral("直接启动 control.exe，跳过“设置”应用的重定向。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("shell.run"), QStringLiteral("打开"), QStringLiteral("control.exe"))
            .build());

    add(index, QStringLiteral("shortcut.launch"),
        ItemBuilder(QStringLiteral("shortcut.launch.settings"), QStringLiteral("shortcut.launch"))
            .name(QStringLiteral("打开现代“设置”主页"))
            .desc(QStringLiteral("以 ms-settings: 协议打开系统设置，可用于制作直达快捷方式。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("shell.run"), QStringLiteral("打开"), QStringLiteral("ms-settings:"))
            .build());

    add(index, QStringLiteral("shortcut.launch"),
        ItemBuilder(QStringLiteral("shortcut.launch.sysfolders"), QStringLiteral("shortcut.launch"))
            .name(QStringLiteral("直达系统文件夹（shell: 命令）"))
            .desc(QStringLiteral(
                "shell: 命令可以直接打开“此电脑”“网络”“回收站”“控制面板”等虚拟位置，"
                "也可以作为快捷方式的目标。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.uri"), QStringLiteral("打开“此电脑”"),
                    QStringLiteral("shell:MyComputerFolder"))
            .build());

    add(index, QStringLiteral("shortcut.create"),
        ItemBuilder(QStringLiteral("shortcut.create.tweakpage"), QStringLiteral("shortcut.create"))
            .name(QStringLiteral("为当前分类创建桌面快捷方式"))
            .desc(QStringLiteral(
                "在本工具支持的分类中挑选一个，生成指向 SlexionTools.exe --category=<分类ID> 的"
                "桌面快捷方式，双击即可直接跳到对应调优页面。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.tweakpage"), QStringLiteral("创建…"))
            .build());

    add(index, QStringLiteral("shortcut.create"),
        ItemBuilder(QStringLiteral("shortcut.create.safemode.on"), QStringLiteral("shortcut.create"))
            .name(QStringLiteral("下次启动进入安全模式"))
            .desc(QStringLiteral(
                "写入 BCD 的 safeboot 标志，下次重启进入安全模式。\n"
                "⚠ 极高风险：若忘记关闭，系统会反复进入安全模式。"
                "执行前请记住下方“退出安全模式”条目，或使用 msconfig 手动恢复。"))
            .risk(RiskLevel::Critical)
            .admin()
            .button(QStringLiteral("tool.safemode.on"), QStringLiteral("启用安全模式启动"))
            .build());

    add(index, QStringLiteral("shortcut.create"),
        ItemBuilder(QStringLiteral("shortcut.create.safemode.off"), QStringLiteral("shortcut.create"))
            .name(QStringLiteral("退出安全模式（恢复正常启动）"))
            .desc(QStringLiteral("删除 BCD 中的 safeboot 标志，让系统恢复正常启动。若已被困在安全模式，请先执行本项。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.safemode.off"), QStringLiteral("恢复正常启动"))
            .build());

    // =========================================================================
    //  6. 用户账户与 UAC
    // =========================================================================
    add(index, QStringLiteral("account.uac"),
        ItemBuilder(QStringLiteral("account.uac.enablelua"), QStringLiteral("account.uac"))
            .name(QStringLiteral("启用用户账户控制（EnableLUA）"))
            .desc(QStringLiteral(
                "UAC 的总开关。设为 0 后所有程序都以完整管理员令牌启动，"
                "UWP 应用、设置、开始菜单会大面积无法工作。\n"
                "⚠ 极高风险，关闭等于放弃 Windows 的核心安全边界。"))
            .risk(RiskLevel::Critical)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("EnableLUA"))
            .dword(1, 0, RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10：关闭后商店应用与设置应用无法启动。"))
            .w11(QStringLiteral("Win11：关闭后系统组件大面积不可用，强烈不建议。"))
            .build());

    add(index, QStringLiteral("account.uac"),
        ItemBuilder(QStringLiteral("account.uac.consentprompt"), QStringLiteral("account.uac"))
            .name(QStringLiteral("管理员提权提示行为"))
            .desc(QStringLiteral(
                "决定管理员账户触发提权时系统的提示方式。\n"
                "“不提示直接提升”等价于对管理员关闭 UAC 提醒，任何程序都能静默获得管理员权限。"))
            .risk(RiskLevel::Critical)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("ConsentPromptBehaviorAdmin"))
            .radio(QStringList{ QStringLiteral("始终通知"),
                                QStringLiteral("仅非 Windows 程序通知"),
                                QStringLiteral("不提示直接提升（危险）") },
                   QList<quint32>{ 2u, 5u, 0u }, 1, RegValue::fromDword(5))
            .reboot()
            .w10(QStringLiteral("Win10 默认 5（仅应用通知）。"))
            .w11(QStringLiteral("Win11 同键位；需同时保持 EnableLUA=1 才生效。"))
            .build());

    add(index, QStringLiteral("account.uac"),
        ItemBuilder(QStringLiteral("account.uac.securedesktop"), QStringLiteral("account.uac"))
            .name(QStringLiteral("提权时使用安全桌面"))
            .desc(QStringLiteral(
                "开启后 UAC 对话框会显示在独立的安全桌面上（屏幕变暗）。"
                "关闭会让提示不那么打断，但也降低了防伪装能力。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("PromptOnSecureDesktop"))
            .dword(1, 0, RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10 默认 1（启用）。"))
            .w11(QStringLiteral("Win11 同键位。"))
            .build());

    add(index, QStringLiteral("account.uac"),
        ItemBuilder(QStringLiteral("account.uac.xsudo"), QStringLiteral("account.uac"))
            .name(QStringLiteral("XSudo 身份切换启动器"))
            .desc(QStringLiteral(
                "输入程序路径与参数，以 Users（真正降权）/ Administrator（内置管理员）/ "
                "SYSTEM / TI / TI 特权全开五种身份启动。\n"
                "可开关「交互模式」与「完成后暂停」。\n"
                "SYSTEM 与 TI 在普通权限下即可使用：点击运行时只请求一次 UAC 确认，"
                "无需先手动以管理员身份运行本工具。\n"
                "⚠ SYSTEM / TI 拥有对系统的完全控制权，请只启动可信程序。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("xsudo.open"), QStringLiteral("打开 XSudo"))
            .build());

    add(index, QStringLiteral("account.logon"),
        ItemBuilder(QStringLiteral("account.logon.lastlogon"), QStringLiteral("account.logon"))
            .name(QStringLiteral("登录界面显示上次登录信息"))
            .desc(QStringLiteral(
                "在登录界面显示上次登录成功/失败的时间，便于发现异常登录尝试。"
                "最新版本的 Windows 已把该开关迁移到“设置 → 账户 → 登录选项”，注册表仍然生效。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("DisplayLastLogonInfo"))
            .onSetOffAbsent(1)
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；若设置应用里同名开关被改动会覆盖此值。"))
            .build());

    add(index, QStringLiteral("account.logon"),
        ItemBuilder(QStringLiteral("account.logon.verbose"), QStringLiteral("account.logon"))
            .name(QStringLiteral("详细登录 / 关机状态消息"))
            .desc(QStringLiteral("登录、注销、关机和启动过程中显示正在执行的具体步骤，便于排障。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("VerboseStatus"))
            .onSetOffAbsent(1)
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("account.logon"),
        ItemBuilder(QStringLiteral("account.logon.wakepassword"), QStringLiteral("account.logon"))
            .name(QStringLiteral("唤醒计算机时需要密码"))
            .desc(QStringLiteral(
                "从睡眠 / 休眠唤醒时是否要求重新输入密码。"
                "写入电源策略 GUID 0e796bdb-100d-47d6-a2d5-f7d2daa51f51 的 ACSettingIndex。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolPower, QStringLiteral("ACSettingIndex"))
            .onSetOffAbsent(1)
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；笔记本上还有 DCSettingIndex（电池供电）可单独设置。"))
            .build());

    add(index, QStringLiteral("account.admin"),
        ItemBuilder(QStringLiteral("account.admin.enable"), QStringLiteral("account.admin"))
            .name(QStringLiteral("启用内置 Administrator 账户"))
            .desc(QStringLiteral(
                "通过 net user Administrator /active:yes 启用系统内置的超级管理员账户。\n"
                "⚠ 极高风险：该账户默认不受 UAC 约束，且无密码时任何人都可登录。"
                "启用后请立即为其设置强密码。"))
            .risk(RiskLevel::Critical)
            .admin()
            .button(QStringLiteral("tool.admin.enable"), QStringLiteral("启用"))
            .build());

    add(index, QStringLiteral("account.admin"),
        ItemBuilder(QStringLiteral("account.admin.disable"), QStringLiteral("account.admin"))
            .name(QStringLiteral("禁用内置 Administrator 账户"))
            .desc(QStringLiteral("恢复 Windows 默认状态（内置管理员账户处于禁用状态）。"))
            .risk(RiskLevel::High)
            .admin()
            .button(QStringLiteral("tool.admin.disable"), QStringLiteral("禁用"))
            .build());

    // =========================================================================
    //  7. 隐私、遥测与广告
    // =========================================================================
    add(index, QStringLiteral("privacy.telemetry"),
        ItemBuilder(QStringLiteral("privacy.telemetry.allowtelemetry"), QStringLiteral("privacy.telemetry"))
            .name(QStringLiteral("诊断数据等级（AllowTelemetry）"))
            .desc(QStringLiteral(
                "控制系统向微软上报的诊断数据量。\n"
                "0=仅安全（企业版可用）· 1=必需 · 3=完整（默认）。"
                "家庭/专业版把 0 会被系统回写为 1，属于已知行为。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kPolDataColl, QStringLiteral("AllowTelemetry"))
            .radio(QStringList{ QStringLiteral("0 · 仅安全（企业版）"),
                                QStringLiteral("1 · 必需（默认）"),
                                QStringLiteral("3 · 完整") },
                   QList<quint32>{ 0u, 1u, 3u }, 1, RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10：家庭/专业版会回写为 1；建议同时禁用 DiagTrack 服务。"))
            .w11(QStringLiteral("Win11：同 Win10；22H2 起还需关注“诊断与反馈”页面。"))
            .build());

    add(index, QStringLiteral("privacy.telemetry"),
        ItemBuilder(QStringLiteral("privacy.telemetry.diagtrack"), QStringLiteral("privacy.telemetry"))
            .name(QStringLiteral("禁用“连接用户体验和遥测”服务"))
            .desc(QStringLiteral("把 DiagTrack 的启动类型设为 4（禁用），从服务层面阻断遥测上报。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kDiagTrack, QStringLiteral("Start"))
            .dword(4, 2, RegValue::fromDword(2))
            .reboot()
            .w10(QStringLiteral("Win10：可安全禁用，反馈中心等少数功能会失效。"))
            .w11(QStringLiteral("Win11：禁用后“设置 → 隐私”部分页面可能显示异常，属正常现象。"))
            .build());

    add(index, QStringLiteral("privacy.telemetry"),
        ItemBuilder(QStringLiteral("privacy.telemetry.activityfeed"), QStringLiteral("privacy.telemetry"))
            .name(QStringLiteral("禁用活动历史记录（时间线）"))
            .desc(QStringLiteral("关闭跨设备活动记录与时间线，系统不再收集你打开过的文件与应用。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kPolSystem, QStringLiteral("EnableActivityFeed"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 1809+ 支持。"))
            .w11(QStringLiteral("Win11 已移除时间线 UI，该值主要影响后台收集。"))
            .build());

    add(index, QStringLiteral("privacy.ads"),
        ItemBuilder(QStringLiteral("privacy.ads.silentapps"), QStringLiteral("privacy.ads"))
            .name(QStringLiteral("禁止自动静默安装推荐应用"))
            .desc(QStringLiteral("阻止系统在后台自动安装 Candy Crush、Spotify 之类的推广应用。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kContentDeliv, QStringLiteral("SilentInstalledAppsEnabled"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("privacy.ads"),
        ItemBuilder(QStringLiteral("privacy.ads.startmenu"), QStringLiteral("privacy.ads"))
            .name(QStringLiteral("禁用开始菜单与设置中的推荐内容"))
            .desc(QStringLiteral("关闭 SubscribedContent-338388（开始菜单建议）与设置应用的推广卡片。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kContentDeliv, QStringLiteral("SubscribedContent-338388Enabled"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；另建议关闭“提示和技巧”（SoftLanding）。"))
            .build());

    add(index, QStringLiteral("privacy.ads"),
        ItemBuilder(QStringLiteral("privacy.ads.lockscreen"), QStringLiteral("privacy.ads"))
            .name(QStringLiteral("禁用锁屏 Spotlight 广告与建议"))
            .desc(QStringLiteral("关闭锁屏上由 Windows 聚焦推送的推广内容，保留壁纸轮换本身。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kContentDeliv, QStringLiteral("SubscribedContent-338387Enabled"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("privacy.ads"),
        ItemBuilder(QStringLiteral("privacy.ads.advertisingid"), QStringLiteral("privacy.ads"))
            .name(QStringLiteral("禁用广告 ID"))
            .desc(QStringLiteral("阻止应用读取广告标识符，从而无法做跨应用的个性化广告投放。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kAdvertising, QStringLiteral("Enabled"))
            .dword(0, 1, RegValue::fromDword(1))
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("privacy.cortana"),
        ItemBuilder(QStringLiteral("privacy.cortana.allow"), QStringLiteral("privacy.cortana"))
            .name(QStringLiteral("禁用 Cortana"))
            .desc(QStringLiteral("通过策略键关闭 Cortana 助手。Win11 上 Cortana 已改为独立应用，本项主要影响搜索集成。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolSearch, QStringLiteral("AllowCortana"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10：任务栏搜索框会退化为纯本地搜索。"))
            .w11(QStringLiteral("Win11：Cortana 独立应用不受影响，可在“已安装的应用”中单独卸载。"))
            .build());

    add(index, QStringLiteral("privacy.cortana"),
        ItemBuilder(QStringLiteral("privacy.cortana.cloudsearch"), QStringLiteral("privacy.cortana"))
            .name(QStringLiteral("禁用云内容搜索"))
            .desc(QStringLiteral("搜索结果不再包含来自 OneDrive / Bing 的云端内容，只返回本机结果。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kPolSearch, QStringLiteral("AllowCloudSearch"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("privacy.store"),
        ItemBuilder(QStringLiteral("privacy.store.autoupdate"), QStringLiteral("privacy.store"))
            .name(QStringLiteral("禁用商店应用自动更新"))
            .desc(QStringLiteral("阻止 Microsoft Store 在后台自动更新 UWP 应用（仍可手动更新）。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolStore, QStringLiteral("AutoDownload"))
            .dword(2, 4, RegValue::fromDword(4))
            .w10(QStringLiteral("Win10：2=禁用自动下载，4=启用。"))
            .w11(QStringLiteral("Win11：同键位；新版 Store 可能忽略该策略。"))
            .build());

    add(index, QStringLiteral("privacy.store"),
        ItemBuilder(QStringLiteral("privacy.store.drivers"), QStringLiteral("privacy.store"))
            .name(QStringLiteral("禁用自动驱动更新"))
            .desc(QStringLiteral("让 Windows 更新不再随质量更新下发驱动程序，避免驱动被自动替换导致的兼容问题。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolWU, QStringLiteral("ExcludeWUDriversInQualityUpdate"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；也可在“设备安装设置”中单独关闭。"))
            .build());

    // =========================================================================
    //  8. Windows 应用与经典组件
    // =========================================================================
    add(index, QStringLiteral("apps.classic"),
        ItemBuilder(QStringLiteral("apps.classic.photoviewer.add"), QStringLiteral("apps.classic"))
            .name(QStringLiteral("恢复经典 Windows 照片查看器"))
            .desc(QStringLiteral(
                "重新注册 photoviewer.dll 的文件关联，让“打开方式”里重新出现"
                "经典的 Windows 照片查看器（Win7 风格，启动快、无 Cloud 集成）。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.photoviewer.add"), QStringLiteral("注册"))
            .build());

    add(index, QStringLiteral("apps.classic"),
        ItemBuilder(QStringLiteral("apps.classic.photoviewer.remove"), QStringLiteral("apps.classic"))
            .name(QStringLiteral("移除经典照片查看器关联"))
            .desc(QStringLiteral("删除上一步写入的注册表项，恢复系统默认的照片应用关联。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.photoviewer.remove"), QStringLiteral("移除"))
            .build());

    add(index, QStringLiteral("apps.classic"),
        ItemBuilder(QStringLiteral("apps.classic.volumeslider"), QStringLiteral("apps.classic"))
            .name(QStringLiteral("恢复旧版音量滑块弹窗"))
            .desc(QStringLiteral(
                "Win10 被新的 Media Transport Controls 音量浮层取代。"
                "把 EnableMTCUVC 设为 0 可换回左上角的小巧旧滑块。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kMtcuvc, QStringLiteral("EnableMTCUVC"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .win10Only()
            .w10(QStringLiteral("Win10 1809+ 有效。"))
            .w11(QStringLiteral("Win11 已彻底移除旧滑块，该键无效。"))
            .build());

    add(index, QStringLiteral("apps.uwp"),
        ItemBuilder(QStringLiteral("apps.uwp.installedapps"), QStringLiteral("apps.uwp"))
            .name(QStringLiteral("卸载预装的 UWP 应用"))
            .desc(QStringLiteral(
                "预装应用（Candy Crush、Xbox、新必应等）的卸载由 AppX 包管理负责，"
                "不属于注册表调优。本项打开“已安装的应用”页面，由你自行选择卸载。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.uri"), QStringLiteral("打开“已安装的应用”"),
                    QStringLiteral("ms-settings:appsfeatures"))
            .build());

    add(index, QStringLiteral("apps.uwp"),
        ItemBuilder(QStringLiteral("apps.uwp.optionalfeatures"), QStringLiteral("apps.uwp"))
            .name(QStringLiteral("管理 Windows 可选功能"))
            .desc(QStringLiteral("打开系统原生的“Windows 功能”对话框，启用或禁用 .NET、Hyper-V、WSL 等组件。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("shell.run"), QStringLiteral("打开"), QStringLiteral("optionalfeatures.exe"))
            .build());

    // =========================================================================
    //  9. 电源、启动与登录
    // =========================================================================
    add(index, QStringLiteral("power.boot"),
        ItemBuilder(QStringLiteral("power.boot.chkdsk"), QStringLiteral("power.boot"))
            .name(QStringLiteral("开机磁盘检查等待时间（秒）"))
            .desc(QStringLiteral(
                "系统在自动 chkdsk 前显示的倒计时秒数，默认 10 秒。设为 0 表示不等待直接开始检查，"
                "设为一个很大的值可留出跳过的时间（登录后可在命令行执行 chkntfs /x 跳过本次检查）。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kSessionMgr, QStringLiteral("AutoChkTimeOut"))
            .spin(0, 600, 10)
            .def(RegValue::fromDword(10))   // 键不存在时系统等效等待 10 秒
            .w10(QStringLiteral("Win10：键默认不存在（等效 10 秒）。"))
            .w11(QStringLiteral("Win11：同 Win10。"))
            .build());

    add(index, QStringLiteral("power.boot"),
        ItemBuilder(QStringLiteral("power.boot.maintenance"), QStringLiteral("power.boot"))
            .name(QStringLiteral("禁用自动维护"))
            .desc(QStringLiteral(
                "Windows 会在空闲时自动执行磁盘整理、更新检查、遥测清理等维护任务，"
                "常在游戏过程中突然抢占磁盘。禁用后这些任务不再自动触发。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kMaintenance, QStringLiteral("MaintenanceDisabled"))
            .onSetOffAbsent(1)
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；如需手动维护可运行 taskschd 中的 Idle Maintenance 任务。"))
            .build());

    add(index, QStringLiteral("power.boot"),
        ItemBuilder(QStringLiteral("power.boot.startsound"), QStringLiteral("power.boot"))
            .name(QStringLiteral("禁用启动声音"))
            .desc(QStringLiteral("关闭登录前的 Windows 启动音。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kAuthLogonUI, QStringLiteral("DisableStartupSound"))
            .onSetOffAbsent(1)
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；“Windows 启动声音”设置页面亦可关闭。"))
            .build());

    add(index, QStringLiteral("power.boot"),
        ItemBuilder(QStringLiteral("power.boot.startupdelay"), QStringLiteral("power.boot"))
            .name(QStringLiteral("加快桌面应用开机启动（禁用启动延迟）"))
            .desc(QStringLiteral(
                "登录后系统会故意延迟约 10 秒才依次启动自启程序，以免抢占资源。"
                "把 StartupDelayInMSec 设为 0 可取消该延迟，让自启项立刻加载。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kSerialize, QStringLiteral("StartupDelayInMSec"))
            .onSetOffAbsent(0)
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；机械硬盘上可能导致登录后短时卡顿。"))
            .build());

    add(index, QStringLiteral("power.boot"),
        ItemBuilder(QStringLiteral("power.boot.usbwrite"), QStringLiteral("power.boot"))
            .name(QStringLiteral("USB 存储设备写保护"))
            .desc(QStringLiteral(
                "开启后所有 USB 存储设备变为只读，可有效防止 U 盘病毒写入与数据外泄。\n"
                "⚠ 关闭后需重启才能恢复写入；开启状态会影响所有 USB 存储设备。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kUsbPol, QStringLiteral("WriteProtect"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 有效，需重启。"))
            .w11(QStringLiteral("Win11 有效，需重启。"))
            .build());

    add(index, QStringLiteral("power.logon"),
        ItemBuilder(QStringLiteral("power.logon.lockscreen"), QStringLiteral("power.logon"))
            .name(QStringLiteral("禁用锁屏界面"))
            .desc(QStringLiteral(
                "跳过锁屏（显示时间/壁纸的那一层），开机或唤醒后直接进入登录界面。"
                "需要专业版及以上版本；家庭版会忽略该策略。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolPerso, QStringLiteral("NoLockScreen"))
            .onSetOffAbsent(1)
            .signOut()
            .w10(QStringLiteral("Win10 专业版/企业版有效。"))
            .w11(QStringLiteral("Win11 专业版/企业版有效；家庭版无效。"))
            .build());

    add(index, QStringLiteral("power.logon"),
        ItemBuilder(QStringLiteral("power.logon.networkicon"), QStringLiteral("power.logon"))
            .name(QStringLiteral("锁屏界面显示网络图标"))
            .desc(QStringLiteral("在锁屏右下角显示网络连接按钮，便于在无网/断网状态下重新连接。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kPolSystem, QStringLiteral("DontDisplayNetworkSelectionUI"))
            .dword(0, 1, RegValue::fromDword(0))   // 系统默认不隐藏网络按钮
            .signOut()
            .w10(QStringLiteral("Win10 有效（1=隐藏，0=显示）。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("power.logon"),
        ItemBuilder(QStringLiteral("power.logon.powerbutton"), QStringLiteral("power.logon"))
            .name(QStringLiteral("登录界面显示电源按钮"))
            .desc(QStringLiteral("控制锁屏/登录界面右下角是否出现电源按钮（关机、重启、睡眠）。"))
            .risk(RiskLevel::Low)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("ShutdownWithoutLogon"))
            .dword(1, 0, RegValue::fromDword(1))
            .w10(QStringLiteral("Win10 默认显示。"))
            .w11(QStringLiteral("Win11 默认显示。"))
            .build());

    add(index, QStringLiteral("power.plan"),
        ItemBuilder(QStringLiteral("power.plan.hibernate"), QStringLiteral("power.plan"))
            .name(QStringLiteral("启用休眠（hiberfil.sys）"))
            .desc(QStringLiteral(
                "开启休眠后系统会把内存写入 hiberfil.sys，占用与内存等量的磁盘空间，"
                "同时这也是“快速启动”的前提条件。\n"
                "注：官方推荐用 powercfg /h on|off 控制，直接改注册表在部分版本会被系统自动纠正。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPowerCtl, QStringLiteral("HibernateEnabled"))
            .dword(1, 0, RegValue::fromDword(1))
            .reboot()
            .w10(QStringLiteral("Win10：键存在，可直接修改。"))
            .w11(QStringLiteral("Win11：建议改用 powercfg /h，直接改键可能被系统覆盖。"))
            .build());

    add(index, QStringLiteral("power.plan"),
        ItemBuilder(QStringLiteral("power.plan.hidden"), QStringLiteral("power.plan"))
            .name(QStringLiteral("显示所有隐藏的电源选项"))
            .desc(QStringLiteral(
                "电源计划中有大量默认隐藏的高级选项（处理器性能提升模式、硬盘关闭延迟等）。"
                "本动作遍历 PowerSettings 下全部 GUID 子键，把 Attributes 设为 2 使它们可见。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.power.unhide"), QStringLiteral("全部显示"))
            .build());

    add(index, QStringLiteral("power.plan"),
        ItemBuilder(QStringLiteral("power.plan.batteryreport"), QStringLiteral("power.plan"))
            .name(QStringLiteral("生成电池健康 / 使用报告"))
            .desc(QStringLiteral(
                "调用 powercfg /batteryreport 生成 HTML 报告，"
                "包含电池设计容量、实际容量、充放电历史与续航估算，"
                "可用来判断电池是否已经老化。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.batteryreport"), QStringLiteral("生成报告"))
            .build());

    // =========================================================================
    //  10. 通知与操作中心
    // =========================================================================
    add(index, QStringLiteral("notification.center"),
        ItemBuilder(QStringLiteral("notification.center.disable"), QStringLiteral("notification.center"))
            .name(QStringLiteral("完全禁用操作中心"))
            .desc(QStringLiteral("关闭通知中心（含通知横幅与右侧滑出的操作中心）。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kPolWscHKCU, QStringLiteral("DisableNotificationCenter"))
            .onSetOffAbsent(1)
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；任务栏上的通知图标也会一并消失。"))
            .build());

    add(index, QStringLiteral("notification.center"),
        ItemBuilder(QStringLiteral("notification.center.alwaysopen"), QStringLiteral("notification.center"))
            .name(QStringLiteral("始终打开操作中心"))
            .desc(QStringLiteral(
                "“始终展开操作中心”在 Win10/11 上没有对应的注册表开关，"
                "只能通过任务栏设置或组策略模板控制其默认展开行为。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("info.actioncenter"), QStringLiteral("查看说明"))
            .build());

    add(index, QStringLiteral("notification.tips"),
        ItemBuilder(QStringLiteral("notification.tips.balloon"), QStringLiteral("notification.tips"))
            .name(QStringLiteral("禁用气泡工具提示"))
            .desc(QStringLiteral("关闭托盘区域的气泡提示（例如“网络已连接”“U 盘可以安全移除”）。"))
            .risk(RiskLevel::Low)
            .at(kHKCU, kExpAdv, QStringLiteral("EnableBalloonTips"))
            .dword(0, 1, RegValue::fromDword(1))
            .signOut()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 部分气泡已改为 Toast 通知，不受该项控制。"))
            .build());

    add(index, QStringLiteral("notification.tips"),
        ItemBuilder(QStringLiteral("notification.tips.batteryflyout"), QStringLiteral("notification.tips"))
            .name(QStringLiteral("自定义电池弹出面板"))
            .desc(QStringLiteral(
                "电池弹出面板（剩余电量、电源模式滑块）由系统 Shell 内部实现，"
                "没有公开的注册表定制点，只能通过“电源与电池”设置调整其行为。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.uri"), QStringLiteral("打开电源与电池设置"),
                    QStringLiteral("ms-settings:batterysaver"))
            .build());

    // =========================================================================
    //  11. 网络
    // =========================================================================
    add(index, QStringLiteral("network.rdp"),
        ItemBuilder(QStringLiteral("network.rdp.port"), QStringLiteral("network.rdp"))
            .name(QStringLiteral("远程桌面默认监听端口"))
            .desc(QStringLiteral(
                "修改 RDP 的 TCP 监听端口（默认 3389）。\n"
                "⚠ 高危：改完必须同步放行防火墙，否则将无法远程连接；"
                "本机若无人值守，建议先在本机测试新端口可用再断开。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kRdpTcp, QStringLiteral("PortNumber"))
            .spin(1, 65535, 3389)
            .def(RegValue::fromDword(3389))
            .reboot()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；改端口不会自动修改防火墙规则。"))
            .build());

    add(index, QStringLiteral("network.shares"),
        ItemBuilder(QStringLiteral("network.shares.linkedconnections"), QStringLiteral("network.shares"))
            .name(QStringLiteral("允许提权程序访问映射的网络驱动器"))
            .desc(QStringLiteral(
                "解决“以管理员身份运行的程序看不到已映射的网络驱动器”这一经典问题"
                "（UAC 令牌隔离导致映射丢失）。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolSys, QStringLiteral("EnableLinkedConnections"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 有效，需重启。"))
            .w11(QStringLiteral("Win11 有效，需重启。"))
            .build());

    add(index, QStringLiteral("network.shares"),
        ItemBuilder(QStringLiteral("network.shares.admin"), QStringLiteral("network.shares"))
            .name(QStringLiteral("启用管理共享（ADMIN$ / C$）"))
            .desc(QStringLiteral(
                "工作站默认不强制创建 C$、ADMIN$ 等隐藏管理共享。\n"
                "⚠ 开启会扩大网络攻击面，仅在受信任的内网中使用。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kLanmanServer, QStringLiteral("AutoShareWks"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 客户端使用 AutoShareWks（服务器版用 AutoShareServer）。"))
            .w11(QStringLiteral("Win11 同 Win10。"))
            .build());

    add(index, QStringLiteral("network.tcpip"),
        ItemBuilder(QStringLiteral("network.tcpip.nagle"), QStringLiteral("network.tcpip"))
            .name(QStringLiteral("关闭 Nagle 算法与延迟确认（降低游戏延迟）"))
            .desc(QStringLiteral(
                "为每一个网络接口写入 TcpAckFrequency=1 与 TCPNoDelay=1，"
                "牺牲少量吞吐换取更低的实时延迟，常见于电竞场景。\n"
                "影响范围是 Interfaces\\<接口GUID>\\<IPv4/IPv6>，本动作会自动枚举全部接口。"))
            .risk(RiskLevel::Medium)
            .admin()
            .button(QStringLiteral("tool.tcp.nodelay.on"), QStringLiteral("关闭 Nagle"))
            .build());

    add(index, QStringLiteral("network.tcpip"),
        ItemBuilder(QStringLiteral("network.tcpip.nagle.off"), QStringLiteral("network.tcpip"))
            .name(QStringLiteral("恢复 Nagle 算法默认设置"))
            .desc(QStringLiteral("删除全部接口上的 TcpAckFrequency 与 TCPNoDelay 值，恢复系统默认行为。"))
            .risk(RiskLevel::Low)
            .admin()
            .button(QStringLiteral("tool.tcp.nodelay.off"), QStringLiteral("恢复默认"))
            .build());

    add(index, QStringLiteral("network.tcpip"),
        ItemBuilder(QStringLiteral("network.tcpip.metered"), QStringLiteral("network.tcpip"))
            .name(QStringLiteral("计量连接与路由选项"))
            .desc(QStringLiteral(
                "默认媒体成本（DefaultMediaCost）用于告诉系统哪些连接算“按流量计费”，"
                "通过注册表修改需要 SYSTEM 权限并重置 ACL，风险大。"
                "建议在“设置 → 网络和 Internet → 属性”中逐连接设置。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("open.uri"), QStringLiteral("打开网络设置"),
                    QStringLiteral("ms-settings:network-status"))
            .build());

    // =========================================================================
    //  12. Windows 更新与安全
    // =========================================================================
    add(index, QStringLiteral("update.wu"),
        ItemBuilder(QStringLiteral("update.wu.noautoupdate"), QStringLiteral("update.wu"))
            .name(QStringLiteral("禁用 Windows 自动更新"))
            .desc(QStringLiteral(
                "设置“自动更新”为关闭（NoAutoUpdate=1）。\n"
                "⚠ 高危：系统将不再自动获取安全补丁，请自行定期手动检查更新。"
                "部分版本会被“更新医生”重新打开。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kPolWUau, QStringLiteral("NoAutoUpdate"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 专业版有效；家庭版会忽略策略键。"))
            .w11(QStringLiteral("Win11 会较积极地覆盖该策略，24H2 上建议改用暂停更新。"))
            .build());

    add(index, QStringLiteral("update.wu"),
        ItemBuilder(QStringLiteral("update.wu.nointernet"), QStringLiteral("update.wu"))
            .name(QStringLiteral("阻止连接 Windows 更新网络位置"))
            .desc(QStringLiteral("阻止设备连接微软的更新分发节点，常用于完全离线或走自建 WSUS 的环境。"))
            .risk(RiskLevel::High)
            .admin()
            .at(kHKLM, kPolWU, QStringLiteral("DoNotConnectToWindowsUpdateInternetLocations"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效；Store 应用更新不受影响。"))
            .build());

    add(index, QStringLiteral("update.wu"),
        ItemBuilder(QStringLiteral("update.wu.deferfeature"), QStringLiteral("update.wu"))
            .name(QStringLiteral("延迟功能更新（最多 365 天）"))
            .desc(QStringLiteral("推迟大版本升级（如 23H2 → 24H2），只接收安全与质量更新。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolWU, QStringLiteral("DeferFeatureUpdates"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 专业版有效。"))
            .w11(QStringLiteral("Win11 专业版有效；家庭版只能在设置里临时暂停。"))
            .build());

    add(index, QStringLiteral("update.wu"),
        ItemBuilder(QStringLiteral("update.wu.noautoreboot"), QStringLiteral("update.wu"))
            .name(QStringLiteral("安装更新后不自动重启"))
            .desc(QStringLiteral("要求用户手动确认重启，避免工作时间被系统强制重启打断。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kPolWUau, QStringLiteral("NoAutoRebootWithLoggedOnUsers"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 有效。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    add(index, QStringLiteral("update.defender"),
        ItemBuilder(QStringLiteral("update.defender.disable"), QStringLiteral("update.defender"))
            .name(QStringLiteral("禁用 Windows Defender 实时保护"))
            .desc(QStringLiteral(
                "通过策略键关闭 Defender。\n"
                "⚠ 极高风险：请务必确认已安装并启用了替代杀毒软件，否则系统将完全失去实时防护。"
                "Win10 2004+ 起“篡改防护”会拦截该策略，此时本项不会生效。"))
            .risk(RiskLevel::Critical)
            .admin()
            .at(kHKLM, kPolDefender, QStringLiteral("DisableAntiSpyware"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10：早期版本有效，2004 之后多被篡改防护拦截。"))
            .w11(QStringLiteral("Win11：基本无效，请改用“Windows 安全中心”临时关闭。"))
            .build());

    add(index, QStringLiteral("update.defender"),
        ItemBuilder(QStringLiteral("update.defender.registrybackup"), QStringLiteral("update.defender"))
            .name(QStringLiteral("启用注册表自动备份"))
            .desc(QStringLiteral(
                "让系统每 10 天自动把 HKLM\\SYSTEM 与 HKLM\\SOFTWARE 备份到 "
                "%SystemRoot%\\System32\\config\\RegBack。\n"
                "Win10 1803 之后该功能默认关闭，手动开启可在系统损坏时救急。"))
            .risk(RiskLevel::Medium)
            .admin()
            .at(kHKLM, kConfigMgr, QStringLiteral("EnablePeriodicBackup"))
            .onSetOffAbsent(1)
            .reboot()
            .w10(QStringLiteral("Win10 有效；备份约占用几百 MB 磁盘空间。"))
            .w11(QStringLiteral("Win11 有效。"))
            .build());

    // =========================================================================
    //  13. 行为与鼠标输入
    // =========================================================================
    //  XMouse 说明（详见 tweakactions.cpp 里 actXMouse() 的头部注释）：
    //    这一项没有"可写的独立注册表值"。网上流传的
    //    HKCU\Control Panel\Desktop\ActiveWindowTracking 在 Win10/11 上不会被读取，
    //    写了等于没写（本工具 v0.3.x 就踩过这个坑）。
    //    真实位置是 Desktop\UserPreferencesMask 的二进制位图，必须调用
    //    SystemParametersInfo 让系统自己去改那一位；好处是改完立即生效、无需注销。
    //    因此这里用动作按钮，而不是勾选框 —— 勾选框只能写注册表，会假装成功。
    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.xmouse"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("开启 XMouse：鼠标悬停即激活窗口"))
            .desc(QStringLiteral(
                "鼠标移到哪个窗口，键盘输入就交给哪个窗口，无需点击。"
                "多窗口并行工作时效率很高，但打字时容易因误触切换而丢字。\n"
                "点击后立即生效，不需要注销或重启。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.xmouse.on"), QStringLiteral("开启"))
            .w10(QStringLiteral("Win10 有效；系统还提供「通过鼠标悬停激活窗口」的无障碍选项。"))
            .w11(QStringLiteral("Win11 有效；无需注销，改完立即生效。"))
            .build());

    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.xmouse.off"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("关闭 XMouse（恢复默认）"))
            .desc(QStringLiteral(
                "窗口恢复为「点击才激活」的默认行为。点击后立即生效，不需要注销。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.xmouse.off"), QStringLiteral("关闭"))
            .build());

    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.xmouse.zorder"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("开启「悬停时把窗口提到最前」（ZOrder）"))
            .desc(QStringLiteral(
                "配合上面的 XMouse 使用：悬停获得焦点时，同时把该窗口浮到最上层。\n"
                "不开这一项时，焦点会转移，但窗口不一定跑到前面 —— 很多人以为"
                "「XMouse 没用」，其实只是缺了这一半。\n"
                "点击后立即生效，不需要注销。"))
            .risk(RiskLevel::Low)
            .button(QStringLiteral("tool.xmouse.zorder.on"), QStringLiteral("开启"))
            .build());

    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.xmouse.zorder.off"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("关闭「悬停时把窗口提到最前」"))
            .desc(QStringLiteral(
                "只取消悬停置顶；焦点跟随鼠标本身不受影响，需用上面的〔关闭 XMouse〕。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.xmouse.zorder.off"), QStringLiteral("关闭"))
            .build());

    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.xmouse.note"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("关于 XMouse：为什么写注册表没用"))
            .desc(QStringLiteral(
                "说明这项功能的真实实现位置（用户偏好位图 + 系统 API），"
                "以及本工具为什么不提供「悬停延迟」调节。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("info.xmouse"), QStringLiteral("查看说明"))
            .build());

    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.dragheight"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("拖放灵敏度 - 高度阈值（DragHeight）"))
            .desc(QStringLiteral(
                "拖动文件时必须移动超过该像素高度才会被认定为拖放，"
                "调大可减少“手抖把文件拖到别的文件夹”。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kDesktop, QStringLiteral("DragHeight"), TweakValueType::String)
            .spin(1, 200, 4)
            .def(RegValue::fromString(QStringLiteral("4")))
            .signOut()
            .w10(QStringLiteral("Win10 为字符串型，默认 \"4\"。"))
            .w11(QStringLiteral("Win11 同键位。"))
            .build());

    add(index, QStringLiteral("input.mouse"),
        ItemBuilder(QStringLiteral("input.mouse.dragwidth"), QStringLiteral("input.mouse"))
            .name(QStringLiteral("拖放灵敏度 - 宽度阈值（DragWidth）"))
            .desc(QStringLiteral("与高度阈值成对使用，决定拖放的横向容差像素数。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kDesktop, QStringLiteral("DragWidth"), TweakValueType::String)
            .spin(1, 200, 4)
            .def(RegValue::fromString(QStringLiteral("4")))
            .signOut()
            .w10(QStringLiteral("Win10 为字符串型，默认 \"4\"。"))
            .w11(QStringLiteral("Win11 同键位。"))
            .build());

    // =========================================================================
    //  14. 系统维护工具
    // =========================================================================
    add(index, QStringLiteral("maintenance.reset"),
        ItemBuilder(QStringLiteral("maintenance.reset.iconcache"), QStringLiteral("maintenance.reset"))
            .name(QStringLiteral("重置图标缓存"))
            .desc(QStringLiteral(
                "删除 %LOCALAPPDATA%\\Microsoft\\Windows\\Explorer 下的 iconcache_*.db 与 thumbcache_*.db，"
                "并重启资源管理器让它重建。\n"
                "用于修复图标显示为白纸、错图、缩略图不刷新等问题。"))
            .risk(RiskLevel::Medium)
            .button(QStringLiteral("tool.reset.iconcache"), QStringLiteral("立即重置"))
            .explorerRestart()
            .build());

    add(index, QStringLiteral("maintenance.reset"),
        ItemBuilder(QStringLiteral("maintenance.reset.grouppolicy"), QStringLiteral("maintenance.reset"))
            .name(QStringLiteral("一键重置所有组策略设置"))
            .desc(QStringLiteral(
                "删除 HKLM/HKCU 下的 software\\policies 与 software\\microsoft\\windows\\currentversion\\policies，"
                "把系统里所有被策略锁定的设置恢复为未配置状态。\n"
                "⚠ 极高风险：会一并清除企业下发的全部策略（如禁用 U 盘、锁定壁纸、"
                "限制控制面板等）。企业域内机器请勿执行。"))
            .risk(RiskLevel::Critical)
            .admin()
            .button(QStringLiteral("tool.reset.grouppolicy"), QStringLiteral("立即重置"))
            .reboot()
            .build());

    add(index, QStringLiteral("maintenance.power"),
        ItemBuilder(QStringLiteral("maintenance.power.lock"), QStringLiteral("maintenance.power"))
            .name(QStringLiteral("创建“锁定计算机”桌面快捷方式"))
            .desc(QStringLiteral("在桌面生成一个双击即锁定工作站的快捷方式。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.lock"), QStringLiteral("创建"))
            .build());

    add(index, QStringLiteral("maintenance.power"),
        ItemBuilder(QStringLiteral("maintenance.power.sleep"), QStringLiteral("maintenance.power"))
            .name(QStringLiteral("创建“睡眠”桌面快捷方式"))
            .desc(QStringLiteral("在桌面生成一个双击即进入睡眠的快捷方式。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.sleep"), QStringLiteral("创建"))
            .build());

    add(index, QStringLiteral("maintenance.power"),
        ItemBuilder(QStringLiteral("maintenance.power.hibernate"), QStringLiteral("maintenance.power"))
            .name(QStringLiteral("创建“休眠”桌面快捷方式"))
            .desc(QStringLiteral("在桌面生成一个双击即休眠的快捷方式（需先启用休眠功能）。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.hibernate"), QStringLiteral("创建"))
            .build());

    add(index, QStringLiteral("maintenance.power"),
        ItemBuilder(QStringLiteral("maintenance.power.shutdown"), QStringLiteral("maintenance.power"))
            .name(QStringLiteral("创建“高级关机”快捷方式"))
            .desc(QStringLiteral("生成一个带二级确认的关机快捷方式（默认 10 秒延迟，可用 shutdown /a 取消）。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.shutdown"), QStringLiteral("创建"))
            .build());

    add(index, QStringLiteral("maintenance.startup"),
        ItemBuilder(QStringLiteral("maintenance.startup.advancedboot"), QStringLiteral("maintenance.startup"))
            .name(QStringLiteral("创建“高级启动选项”快捷方式"))
            .desc(QStringLiteral("生成指向“故障恢复界面”（重启后出现的高级启动菜单）的桌面快捷方式。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.advancedboot"), QStringLiteral("创建"))
            .build());

    add(index, QStringLiteral("maintenance.startup"),
        ItemBuilder(QStringLiteral("maintenance.startup.uefi"), QStringLiteral("maintenance.startup"))
            .name(QStringLiteral("创建“UEFI 固件设置”快捷方式"))
            .desc(QStringLiteral("生成双击即重启进入 BIOS/UEFI 的桌面快捷方式（需 UEFI 固件且以管理员运行）。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("tool.shortcut.uefi"), QStringLiteral("创建"))
            .build());

    add(index, QStringLiteral("maintenance.backup"),
        ItemBuilder(QStringLiteral("maintenance.backup.export"), QStringLiteral("maintenance.backup"))
            .name(QStringLiteral("备份全部调优项涉及的注册表"))
            .desc(QStringLiteral(
                "把本工具所有条目涉及的注册表键一次性导出为 .reg 文件，"
                "是执行任何写入操作前最稳妥的保险。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("backup.export"), QStringLiteral("导出全部备份"))
            .build());

    add(index, QStringLiteral("maintenance.backup"),
        ItemBuilder(QStringLiteral("maintenance.backup.import"), QStringLiteral("maintenance.backup"))
            .name(QStringLiteral("从 .reg 备份文件恢复"))
            .desc(QStringLiteral(
                "选择一个此前导出的 .reg 文件并合并回注册表，"
                "用于把系统整体回滚到备份时的状态。"))
            .risk(RiskLevel::High)
            .admin()
            .button(QStringLiteral("backup.import"), QStringLiteral("选择文件并合并"))
            .build());

    // =========================================================================
    //  15. 磁盘清理
    // -------------------------------------------------------------------------
    //  只放一个入口条目：清理需要「扫描 → 逐项看路径与大小 → 勾选 → 执行」
    //  的多步交互，塞进调优项列表会既看不到数据也无法选择性执行。
    // =========================================================================
    add(index, QStringLiteral("cleanup.deep"),
        ItemBuilder(QStringLiteral("cleanup.deep.open"), QStringLiteral("cleanup.deep"))
            .name(QStringLiteral("打开磁盘清理面板"))
            .desc(QStringLiteral(
                "扫描 C 盘可回收空间：临时目录、崩溃转储、Windows 更新缓存、"
                "浏览器缓存、NuGet 缓存、.NET 预编译映像与 WinSxS 组件存储。\n"
                "每一项都显示真实路径与实测大小，不存在就标「不适用」。\n"
                "不清理用户文件、已安装程序、MSI 安装缓存；组件存储走 DISM，"
                "不直接触碰 WinSxS 目录。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("cleanup.open"), QStringLiteral("打开面板"))
            .build());

    // =========================================================================
    //  16. 杂项
    // =========================================================================
    add(index, QStringLiteral("misc.app"),
        ItemBuilder(QStringLiteral("misc.app.fontsize"), QStringLiteral("misc.app"))
            .name(QStringLiteral("界面字体大小（适配 HiDPI）"))
            .desc(QStringLiteral(
                "调整本工具自身的界面字号，写入 SlexionTools 自己的注册表键，"
                "不影响系统其它程序。高分辨率屏幕上觉得字小可以调大。"))
            .risk(RiskLevel::Safe)
            .at(kHKCU, kAppUi, QStringLiteral("FontSize"))
            .spin(9, 20, 13)
            .def(RegValue::fromDword(13))
            .build());

    add(index, QStringLiteral("misc.app"),
        ItemBuilder(QStringLiteral("misc.app.resetall"), QStringLiteral("misc.app"))
            .name(QStringLiteral("一键把所有调优项恢复默认"))
            .desc(QStringLiteral(
                "遍历本工具全部条目，把每一项都改回 Windows 默认状态"
                "（删除值或写回默认值），相当于全局版的「恢复系统默认」。\n"
                "⚠ 执行前会自动生成一份备份，但仍建议先手动备份。"))
            .risk(RiskLevel::Critical)
            .admin()
            .button(QStringLiteral("tool.resetall"), QStringLiteral("全部恢复默认"))
            .reboot()
            .build());

    add(index, QStringLiteral("misc.app"),
        ItemBuilder(QStringLiteral("misc.app.theme"), QStringLiteral("misc.app"))
            .name(QStringLiteral("本工具深色主题（赛博朋克）"))
            .desc(QStringLiteral(
                "SlexionTools 的界面固定使用赛博朋克（Neon Noir）深色皮肤，"
                "配色由 cyberpunk.qss + 配色 token 决定，不跟随系统深浅色。\n"
                "如需更换配色，修改 MainWindow::cyberpunkTokens() 中的数值即可。"))
            .risk(RiskLevel::Safe)
            .button(QStringLiteral("info.theme"), QStringLiteral("查看说明"))
            .build());

    return index;
}

// 全局唯一索引（函数内静态变量，首次调用时构建）
const QHash<QString, QList<TweakItem>>& index()
{
    static const QHash<QString, QList<TweakItem>> s_index = buildIndex();
    return s_index;
}

} // namespace

// =============================================================================
//  TweakCatalog 对外接口
// =============================================================================
namespace TweakCatalog {

QList<TweakCategoryGroup> groups()
{
    return {
        { QStringLiteral("win11"), QStringLiteral("Windows 11 专属"),
          QStringLiteral("Win11 相关开关：经典右键菜单、任务栏、开始菜单、资源管理器，"
                         "以及一页集中了系统还原、搜索热点、小组件、内核缓解、"
                         "BBR2、DEP 等常用项的「轻松设置」。"),
          {
              { QStringLiteral("win11.contextmenu"), QStringLiteral("经典右键菜单"), QStringLiteral("恢复完整右键菜单、移除 Copilot 入口。") },
              { QStringLiteral("win11.taskbar"),     QStringLiteral("任务栏"),       QStringLiteral("屏幕位置、对齐方式、图标大小、后台应用、强调色范围。") },
              { QStringLiteral("win11.start"),       QStringLiteral("开始菜单"),     QStringLiteral("推荐区域（组策略）、最近添加的应用、推荐的文件、各类建议。") },
              { QStringLiteral("win11.explorer"),    QStringLiteral("文件资源管理器"), QStringLiteral("屏蔽命令栏扩展，把顶层界面回退到旧版 Ribbon 功能区。") },
              { QStringLiteral("win11.easysettings"), QStringLiteral("轻松设置"),    QStringLiteral("16 项常用开关：系统还原、搜索热点、小组件、驱动更新、CEIP、暂停更新到 2042、程序兼容性助手、诊断策略服务、Meltdown/Spectre、内存完整、WDAC、VBS、BBR2、DEP、UAC、保留的存储。") },
          } },

        { QStringLiteral("appearance"), QStringLiteral("外观"),
          QStringLiteral("窗口与标题栏配色、Aero 主题、任务栏外观、图标与快捷方式、动画与字体。"),
          {
              { QStringLiteral("appearance.window"),    QStringLiteral("窗口与标题栏"), QStringLiteral("活动 / 非活动窗口标题栏颜色、Aero 与 Metro 强调色同步。") },
              { QStringLiteral("appearance.aero"),      QStringLiteral("Aero 与主题"),  QStringLiteral("Aero Lite 主题、重置高级外观设置。") },
              { QStringLiteral("appearance.taskbar"),   QStringLiteral("任务栏外观"),   QStringLiteral("时钟秒数、透明度、闪烁次数、菜单延迟、Aero Shake。") },
              { QStringLiteral("appearance.icons"),     QStringLiteral("图标与快捷方式"), QStringLiteral("图标缓存大小、快捷方式箭头、名称后缀、NTFS 蓝箭头。") },
              { QStringLiteral("appearance.animation"), QStringLiteral("动画与字体"),   QStringLiteral("窗口动画开关与系统视觉效果入口。") },
          } },

        { QStringLiteral("explorer"), QStringLiteral("文件资源管理器"),
          QStringLiteral("搜索行为、自动完成、跳转列表、导航窗格与「此电脑」内容定制。"),
          {
              { QStringLiteral("explorer.behavior"),  QStringLiteral("基础行为"),     QStringLiteral("经典搜索、自动完成、跳转列表、搜索历史、文件夹视图。") },
              { QStringLiteral("explorer.namespace"), QStringLiteral("此电脑与导航窗格"), QStringLiteral("导航窗格选项、「此电脑」文件夹显示、快速访问、库。") },
          } },

        { QStringLiteral("contextmenu"), QStringLiteral("右键菜单"),
          QStringLiteral("默认菜单项管理、管理员运行与取得所有权、UEFI 重启与 Win+X 菜单。"),
          {
              { QStringLiteral("contextmenu.entries"), QStringLiteral("默认项管理"), QStringLiteral("被屏蔽的 Shell 扩展、打开方式列表。") },
              { QStringLiteral("contextmenu.admin"),   QStringLiteral("管理员与所有权"), QStringLiteral("以管理员身份运行、取得所有权菜单项。") },
              { QStringLiteral("contextmenu.tools"),   QStringLiteral("工具与 Win+X"), QStringLiteral("重启到 UEFI、Win+X 电源用户菜单。") },
          } },

        { QStringLiteral("shortcut"), QStringLiteral("快捷方式与快捷工具"),
          QStringLiteral("免 UAC 启动、直达系统位置、各类桌面快捷方式创建器。"),
          {
              { QStringLiteral("shortcut.launch"), QStringLiteral("免 UAC 与直达入口"), QStringLiteral("免 UAC 提权启动说明、控制面板 / 设置 / 系统文件夹直达。") },
              { QStringLiteral("shortcut.create"), QStringLiteral("快捷方式创建器"),     QStringLiteral("调优页快捷方式、安全模式启动与恢复。") },
          } },

        { QStringLiteral("account"), QStringLiteral("用户账户与 UAC"),
          QStringLiteral("UAC 等级与提示行为、登录界面信息、内置管理员账户。"),
          {
              { QStringLiteral("account.uac"),   QStringLiteral("UAC 用户账户控制"), QStringLiteral("EnableLUA、提权提示行为、安全桌面。") },
              { QStringLiteral("account.logon"), QStringLiteral("登录与锁屏"),       QStringLiteral("上次登录信息、详细状态消息、唤醒密码。") },
              { QStringLiteral("account.admin"), QStringLiteral("内置管理员"),       QStringLiteral("启用 / 禁用内置 Administrator 账户。") },
          } },

        { QStringLiteral("privacy"), QStringLiteral("隐私、遥测与广告"),
          QStringLiteral("诊断数据、活动历史、广告 ID、推荐内容、Cortana 与商店行为。"),
          {
              { QStringLiteral("privacy.telemetry"), QStringLiteral("遥测与诊断"),   QStringLiteral("AllowTelemetry、DiagTrack 服务、活动历史。") },
              { QStringLiteral("privacy.ads"),       QStringLiteral("广告与推荐"),   QStringLiteral("静默安装、开始菜单推荐、锁屏广告、广告 ID。") },
              { QStringLiteral("privacy.cortana"),   QStringLiteral("Cortana 与搜索"), QStringLiteral("禁用 Cortana 与云内容搜索。") },
              { QStringLiteral("privacy.store"),     QStringLiteral("商店与驱动更新"), QStringLiteral("商店自动更新、自动驱动更新。") },
          } },

        { QStringLiteral("apps"), QStringLiteral("Windows 应用与经典组件"),
          QStringLiteral("经典照片查看器、旧版音量滑块、预装应用与可选功能。"),
          {
              { QStringLiteral("apps.classic"), QStringLiteral("经典组件"),       QStringLiteral("Windows 照片查看器、旧版音量滑块。") },
              { QStringLiteral("apps.uwp"),     QStringLiteral("预装应用与可选功能"), QStringLiteral("已安装应用管理、Windows 功能对话框。") },
          } },

        { QStringLiteral("power"), QStringLiteral("电源、启动与登录"),
          QStringLiteral("chkdsk 超时、自动维护、启动声音与延迟、USB 写保护、锁屏与电源计划。"),
          {
              { QStringLiteral("power.boot"),  QStringLiteral("启动与磁盘检查"), QStringLiteral("chkdsk 等待、自动维护、启动声音、启动延迟、USB 写保护。") },
              { QStringLiteral("power.logon"), QStringLiteral("锁屏与登录界面"), QStringLiteral("禁用锁屏、网络图标、电源按钮。") },
              { QStringLiteral("power.plan"),  QStringLiteral("电源计划与电池"), QStringLiteral("休眠、隐藏电源选项、电池健康报告。") },
          } },

        { QStringLiteral("notification"), QStringLiteral("通知与操作中心"),
          QStringLiteral("操作中心开关与气泡提示行为。"),
          {
              { QStringLiteral("notification.center"), QStringLiteral("操作中心"), QStringLiteral("禁用操作中心、默认展开行为。") },
              { QStringLiteral("notification.tips"),   QStringLiteral("气泡提示"), QStringLiteral("托盘气泡、电池弹出面板。") },
          } },

        { QStringLiteral("network"), QStringLiteral("网络"),
          QStringLiteral("远程桌面端口、共享与映射驱动器、TCP/IP 延迟调优。"),
          {
              { QStringLiteral("network.rdp"),    QStringLiteral("远程桌面"),       QStringLiteral("RDP 监听端口。") },
              { QStringLiteral("network.shares"), QStringLiteral("共享与映射驱动器"), QStringLiteral("提权访问映射盘、管理共享。") },
              { QStringLiteral("network.tcpip"),  QStringLiteral("TCP/IP"),        QStringLiteral("Nagle 算法与延迟确认、计量连接。") },
          } },

        { QStringLiteral("update"), QStringLiteral("Windows 更新与安全"),
          QStringLiteral("更新行为、功能更新延迟、Defender 与注册表自动备份。"),
          {
              { QStringLiteral("update.wu"),       QStringLiteral("Windows 更新"),     QStringLiteral("禁用自动更新、阻止更新节点、延迟功能更新、禁止自动重启。") },
              { QStringLiteral("update.defender"), QStringLiteral("Defender 与备份"), QStringLiteral("Defender 实时保护、注册表周期性备份。") },
          } },

        { QStringLiteral("input"), QStringLiteral("行为与鼠标输入"),
          QStringLiteral("窗口焦点跟随、拖放灵敏度。"),
          {
              { QStringLiteral("input.mouse"), QStringLiteral("鼠标与拖放"), QStringLiteral("XMouse 焦点跟随 / 悬停置顶、拖放阈值。") },
          } },

        { QStringLiteral("maintenance"), QStringLiteral("系统维护工具"),
          QStringLiteral("图标缓存与组策略重置、电源与启动快捷方式、注册表备份与恢复。"),
          {
              { QStringLiteral("maintenance.reset"),   QStringLiteral("重置工具"),     QStringLiteral("重置图标缓存、重置全部组策略。") },
              { QStringLiteral("maintenance.power"),   QStringLiteral("电源快捷方式"), QStringLiteral("锁定、睡眠、休眠、关机快捷方式创建器。") },
              { QStringLiteral("maintenance.startup"), QStringLiteral("启动与固件"),   QStringLiteral("高级启动选项、UEFI 固件设置快捷方式。") },
              { QStringLiteral("maintenance.backup"),  QStringLiteral("注册表备份"),   QStringLiteral("导出全部备份、从 .reg 文件恢复。") },
          } },

        { QStringLiteral("cleanup"), QStringLiteral("磁盘清理"),
          QStringLiteral("只清理可再生成的缓存、临时文件与日志：临时目录、崩溃转储、"
                         "更新缓存、浏览器缓存、NuGet 缓存、.NET 预编译映像与 WinSxS 组件存储。"
                         "不触碰用户文件与已安装程序。"),
          {
              { QStringLiteral("cleanup.deep"), QStringLiteral("深度清理"), QStringLiteral("扫描并选择性清理 C 盘可回收空间。") },
          } },

        { QStringLiteral("misc"), QStringLiteral("杂项"),
          QStringLiteral("本工具自身的界面设置与全局重置。"),
          {
              { QStringLiteral("misc.app"), QStringLiteral("本工具设置"), QStringLiteral("字体大小、全局恢复默认、主题说明。") },
          } },
    };
}

QList<TweakItem> items(const QString& categoryId)
{
    return index().value(categoryId);
}

QList<TweakItem> allItems()
{
    QList<TweakItem> result;
    const QList<TweakCategoryGroup> groupsList = groups();
    for (const TweakCategoryGroup& group : groupsList) {
        for (const TweakCategory& category : group.children)
            result += items(category.id);
    }
    return result;
}

bool findItem(const QString& id, TweakItem* out)
{
    const QList<TweakItem> all = allItems();
    for (const TweakItem& item : all) {
        if (item.id == id) {
            if (out)
                *out = item;
            return true;
        }
    }
    return false;
}

} // namespace TweakCatalog
