// =============================================================================
//  SlexionTools - 调优项数据模型 (tweakitem.h)
// -----------------------------------------------------------------------------
//  本文件只定义「数据」与「枚举」，不含任何平台调用，属于纯数据层。
//
//  【设计目的】
//  每新增一个 WinAero Tweaker 功能，只需要在调优项目录（core/tweakcatalog.cpp）
//  中追加一条 TweakItem：
//    · UI 层（MainWindow）根据 widgetHint / valueType 自动生成对应控件；
//    · 业务层（TweakManager）根据 regRoot/regSubKey/regValueName 自动完成
//      读取、写入、备份与回滚；
//    · onValue / offValue / defaultState 三个 RegValue 完整描述
//      「开启态 / 关闭态 / Windows 默认态」，恢复默认与"是否已改动"判断都靠它们。
//  从而做到「加功能不改界面代码」。
//
//  【控件与数据的对应关系】
//    widgetHint == "check"  → QCheckBox   ，勾选写 onValue，取消写 offValue
//    widgetHint == "radio"  → QRadioButton 组，第 i 项写 radioValues[i]（DWORD）
//    widgetHint == "spin"   → QSpinBox    ，按 valueType 决定写 DWORD 还是字符串
//    widgetHint == "button" → QPushButton ，触发 actionId 对应动作，不写注册表
//
//  【单选组的扩展形态（options）】
//    "选一个档位 = 往一个值写一个 DWORD" 覆盖不了不少真实功能：
//      · 暂停 Windows 更新要同时写 5 个 REG_SZ 日期值；
//      · Meltdown/Spectre 要同时写 FeatureSettingsOverride 与 FeatureSettingsOverrideMask；
//      · "由系统决定"这类档位要表达的是**删除值**而不是写某个数；
//      · TCP BBR2 / DEP 根本没有注册表值，只能执行系统命令。
//    于是有了 TweakOption：一个档位可以携带一串 RegWrite（可跨键、可删除），
//    也可以绑定一个 actionId。老字段 radioLabels/radioValues 不受影响，
//    两者互斥使用：options 非空就完全走新路径。
//
//  【为什么 onValue/offValue 要支持 present=false】
//    Windows 上大量调优项"关闭"的正确做法不是写 0，而是**删除该值**，
//    让系统回到"未设置即默认"的状态（例如快捷方式箭头、NTFS 蓝箭头）。
//    用 present=false 显式表达"删除值"，避免写 0 造成语义偏差。
//
//  ！！风险警告！！
//  修改注册表存在系统风险，高危操作可能导致系统异常（如无法开机、资源管理器
//  崩溃、更新失败、安全防护失效等）。修改前务必备份注册表！
// =============================================================================

#pragma once

#include <QString>
#include <QStringList>
#include <QByteArray>
#include <QMetaType>

// -----------------------------------------------------------------------------
// 风险等级：数值越大越危险，UI 据此着色 / 禁用 / 二次确认
// -----------------------------------------------------------------------------
enum class RiskLevel : int {
    Safe     = 0,
    Low      = 1,
    Medium   = 2,
    High     = 3,
    Critical = 4
};

// -----------------------------------------------------------------------------
// 注册表值类型（与 Win32 REG_* 常量一一对应）
// -----------------------------------------------------------------------------
enum class TweakValueType : int {
    Dword        = 0,   // REG_DWORD
    Qword        = 1,   // REG_QWORD
    String       = 2,   // REG_SZ
    ExpandString = 3,   // REG_EXPAND_SZ
    MultiString  = 4,   // REG_MULTI_SZ
    Binary       = 5    // REG_BINARY
};

// -----------------------------------------------------------------------------
// 注册表视图：HKLM\SOFTWARE 在 64 位系统上有两份数据；HKCR 不允许叠加 WOW64 标志
// -----------------------------------------------------------------------------
enum class TweakRegView : int {
    Auto    = 0,   // 跟随当前进程（32 位程序读 32 位视图）
    Force64 = 1    // 强制 64 位视图（本工程是 64 位程序，仅个别项需要显式声明）
};

// -----------------------------------------------------------------------------
// RegValue —— 「一个注册表值应该长什么样」的完整描述
//   present == false 表示该状态下**删除这个值**（回到"未设置"）
// -----------------------------------------------------------------------------
struct RegValue
{
    bool        present = true;
    quint32     dword   = 0;
    QString     str;
    QStringList multi;
    QByteArray  bin;

    // ---- 便捷构造 ----
    static RegValue absent()                  { RegValue v; v.present = false; return v; }
    static RegValue fromDword(quint32 d)      { RegValue v; v.dword = d; return v; }
    static RegValue fromString(const QString& s)
    {
        RegValue v; v.str = s; return v;
    }
};

// -----------------------------------------------------------------------------
// RegWrite —— 「一次写入」的完整描述（单选选项的扩展能力）
//   · subKey 为空  → 沿用所属条目的 regSubKey
//   · valueName 为空 → 目标键的「默认值」
//   · value.present == false → 删除这个值
//   一个选项可以携带若干个 RegWrite，于是"一次点击写多个值 / 跨键写 /
//   写成删除"三种以前表达不了的形态都成了普通数据。
// -----------------------------------------------------------------------------
struct RegWrite
{
    QString        subKey;
    QString        valueName;
    TweakValueType valueType = TweakValueType::Dword;
    RegValue       value;
};

// -----------------------------------------------------------------------------
// TweakOption —— 单选组的一个选项（扩展形态）
//
//   老形态：radioLabels[i] + radioValues[i]  → 选中即"往主值写一个 DWORD"。
//   新形态：本结构。三种选项可以混在同一个单选组里：
//     · writes 非空          → 选中时按顺序落盘这一串写入（可含删除）
//     · actionId 非空        → 选中时交给 TweakActions 执行，不写注册表
//     · 两者都为空           → 空操作（仅用于占位）
//
//   state 只用于两件事：
//     ① 打开页面时判断"当前选中哪一项"（与主值比较，present=false 表示主值应不存在）；
//     ② 生成状态文案。
//   所以哪怕一个选项要写 5 个值，state 也只需要挑其中一个"有代表性"的即可。
// -----------------------------------------------------------------------------
struct TweakOption
{
    QString         label;
    RegValue        state;
    QList<RegWrite> writes;
    QString         actionId;
    QString         actionArg;
};

// -----------------------------------------------------------------------------
// TweakItem —— 单个调优项的完整描述
// -----------------------------------------------------------------------------
struct TweakItem
{
    // ---- 标识与展示 ----
    QString id;                 // 稳定唯一标识，例如 "win11.contextmenu.classic"
    QString categoryId;         // 所属分类，对应左侧树叶子节点
    QString displayName;        // 显示名称
    QString description;        // 描述文本（界面上显示在名称下方）

    // ---- 风险 ----
    RiskLevel risk = RiskLevel::Safe;
    bool      requiresAdmin  = false;   // 是否必须管理员权限
    bool      requiresReboot = false;   // 是否必须重启生效

    // ---- 注册表定位 ----
    QString        regRoot;       // "HKEY_CURRENT_USER" / "HKEY_LOCAL_MACHINE" ...
    QString        regSubKey;     // "Software\\Microsoft\\Windows\\CurrentVersion\\..."
    QString        regValueName;  // "" 表示该键的「默认」值
    TweakValueType valueType    = TweakValueType::Dword;
    TweakRegView   regView     = TweakRegView::Auto;

    // ---- 三态取值 ----
    RegValue onValue;        // 控件处于「开 / 选中」时写入的值
    RegValue offValue;       // 控件处于「关 / 未选中」时写入的值
    RegValue defaultState;   // Windows 默认状态（用于【恢复系统默认】与"是否已改动"判断）
                             //   默认构造 = present=true, dword=0；
                             //   想表达"默认不存在"请用 RegValue::absent()

    // ---- 单选（老形态）----
    QStringList radioLabels;   // widgetHint == "radio" 的选项文字
    QList<quint32> radioValues;// 每个选项对应的 DWORD 值（与 radioLabels 一一对应）
    int radioDefaultIndex = 0; // 注册表值不存在时默认选中第几项（-1 = 全部不选）

    // ---- 单选（扩展形态）----
    //   非空时**完全取代** radioLabels / radioValues（老字段留空即可）。
    //   radioDefaultIndex 继续有效，含义变为"没有任何选项匹配时默认选中第几项"。
    QList<TweakOption> options;
    //   动作型选项的"当前态"探测器 ID（见 TweakActions::probe）。
    //   纯注册表选项不需要它 —— 那类选项靠 state 与主值比较即可。
    QString probeId;
    int spinMin = 0;           // widgetHint == "spin"
    int spinMax = 9999;
    quint32 spinDefault = 0;   // spin 的初始 / 默认值（按 valueType 写成 DWORD 或字符串）

    // ---- UI ----
    // "check" / "radio" / "spin" / "text" / "color" / "button"
    QString widgetHint = QStringLiteral("check");
    QString buttonText;        // widgetHint == "button" 的按钮文字
    QString actionId;          // widgetHint == "button" 对应的 TweakActions 动作 ID
    QString actionArg;         // 动作参数（目标路径 / URL / 参数文本等）

    // ---- 生效方式 ----
    bool needsExplorerRestart = false;  // 需要重启 explorer.exe
    bool needsSignOut         = false;  // 需要注销 / 重启

    // ---- 删除语义 ----
    //   绝大多数项"关闭/恢复默认"只需删除一个值；
    //   但少数项（如 Win11 经典右键菜单的 CLSID 键）必须删除**整个键**才生效。
    //   置 true 后，apply(offValue) / applyDefault() 且值为 absent 时会删除 regSubKey。
    bool removeKeyWhenAbsent = false;

    // ---- Win10 / Win11 差异说明（需求 7）----
    bool    win10Supported = true;
    bool    win11Supported = true;
    QString win10Note;          // 例如 "Win10 使用 X 值，该键存在"
    QString win11Note;          // 例如 "Win11 已移除该键，写入无效"

    // ---- 备注 ----
    QString reference;          // 参考资料 / 文档链接（可选）

    // ---------------- 便捷判断 ----------------
    bool isHighRisk() const
    {
        return risk == RiskLevel::High || risk == RiskLevel::Critical;
    }
    bool needsElevation() const
    {
        return requiresAdmin || isHighRisk();
    }
    bool isAction() const
    {
        return widgetHint == QLatin1String("button");
    }
    // 是否是「扩展形态的单选组」（选项自己带写入集 / 动作，而非只写一个 DWORD）
    bool hasOptions() const
    {
        return widgetHint == QLatin1String("radio") && !options.isEmpty();
    }
    // 该条目是否会写注册表。
    //   注意：扩展单选的选项可以**只**写联动键（regSubKey 为空），
    //   只按 regSubKey 判断会把这类条目误判成"不碰注册表"，
    //   于是备份与"待写入"统计都会漏掉它们，所以这里要连选项一起看。
    bool hasRegistryTarget() const
    {
        if (isAction())
            return false;
        if (!regSubKey.isEmpty())
            return true;
        for (const TweakOption& o : options) {
            for (const RegWrite& w : o.writes) {
                if (!w.subKey.isEmpty())
                    return true;
            }
        }
        return false;
    }
    // 是否至少有一个选项是"执行动作"（这类选项点击即执行，不进「应用」流程）
    bool hasActionOption() const
    {
        for (const TweakOption& o : options) {
            if (!o.actionId.isEmpty())
                return true;
        }
        return false;
    }
};

// -----------------------------------------------------------------------------
// 分类节点（左侧 QTreeWidget 的数据来源）
// -----------------------------------------------------------------------------
struct TweakCategory
{
    QString id;            // "win11.taskbar"
    QString name;          // "任务栏"
    QString description;   // 分类说明（右侧页面头部显示）
};

// 顶层分类：包含若干子页
struct TweakCategoryGroup
{
    QString              id;            // "win11"
    QString              name;          // "Windows 11 专属"
    QString              description;
    QList<TweakCategory> children;
};

// -----------------------------------------------------------------------------
// 小工具函数（header-only）
// -----------------------------------------------------------------------------
inline QString riskText(RiskLevel r)
{
    switch (r) {
    case RiskLevel::Safe:     return QStringLiteral("安全");
    case RiskLevel::Low:      return QStringLiteral("低风险");
    case RiskLevel::Medium:   return QStringLiteral("中风险");
    case RiskLevel::High:     return QStringLiteral("高风险");
    case RiskLevel::Critical: return QStringLiteral("极高风险");
    }
    return QStringLiteral("未知");
}

inline QString valueTypeText(TweakValueType t)
{
    switch (t) {
    case TweakValueType::Dword:        return QStringLiteral("REG_DWORD");
    case TweakValueType::Qword:        return QStringLiteral("REG_QWORD");
    case TweakValueType::String:       return QStringLiteral("REG_SZ");
    case TweakValueType::ExpandString: return QStringLiteral("REG_EXPAND_SZ");
    case TweakValueType::MultiString:  return QStringLiteral("REG_MULTI_SZ");
    case TweakValueType::Binary:       return QStringLiteral("REG_BINARY");
    }
    return QStringLiteral("UNKNOWN");
}

Q_DECLARE_METATYPE(TweakItem)
Q_DECLARE_METATYPE(RiskLevel)
