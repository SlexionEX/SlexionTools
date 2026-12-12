// =============================================================================
//  SlexionTools - 调优引擎实现 (tweakmanager.cpp)
// -----------------------------------------------------------------------------
//  本文件把 TweakItem 的三态取值（onValue / offValue / defaultState）翻译成
//  真正的 advapi32 调用。全部读写都通过 RegUtil 完成，这里只负责：
//      · 类型转换（TweakValueType → REG_*）
//      · 原始字节 ↔ RegValue 的编解码
//      · "值不存在" 与 "删除整个键" 两种删除语义的分流
//
//  ！！风险警告！！
//    修改注册表存在系统风险。本文件中的每一次 write/delete 都会立即作用于
//    真实系统；调用方必须保证已经完成备份与用户确认。
// =============================================================================

#include "tweakmanager.h"
#include "regutil.h"

#include <QStringList>
#include <cstring>

namespace {

// TweakRegView → RegUtil::View
RegUtil::View toRegView(TweakRegView view)
{
    return view == TweakRegView::Force64 ? RegUtil::View::Force64 : RegUtil::View::Auto;
}

// 根键简写（错误信息里用 HKLM 比 HKEY_LOCAL_MACHINE 好读，也与界面显示一致）
QString shortRootName(HKEY root)
{
    if (root == HKEY_LOCAL_MACHINE) return QStringLiteral("HKLM");
    if (root == HKEY_CURRENT_USER)  return QStringLiteral("HKCU");
    if (root == HKEY_CLASSES_ROOT)  return QStringLiteral("HKCR");
    if (root == HKEY_USERS)         return QStringLiteral("HKU");
    if (root == HKEY_CURRENT_CONFIG) return QStringLiteral("HKCC");
    return RegUtil::rootName(root);
}

// QByteArray（原始注册表数据）→ QString（UTF-16LE 解码，丢弃结尾 NUL）
QString stringFromRaw(const QByteArray& raw)
{
    if (raw.size() < 2)
        return QString();
    const int chars = raw.size() / 2;
    const auto* p = reinterpret_cast<const char16_t*>(raw.constData());
    QString s = QString::fromUtf16(p, chars);
    // 去掉 REG_SZ 的结尾空字符
    while (s.endsWith(QChar(u'\0')))
        s.chop(1);
    return s;
}

// QByteArray（REG_MULTI_SZ）→ QStringList
QStringList multiFromRaw(const QByteArray& raw)
{
    QStringList result;
    if (raw.size() < 2)
        return result;

    const int chars = raw.size() / 2;
    const auto* p = reinterpret_cast<const char16_t*>(raw.constData());

    QString current;
    for (int i = 0; i < chars; ++i) {
        const char16_t c = p[i];
        if (c == u'\0') {
            if (current.isEmpty())
                break;              // 双 NUL 结束
            result << current;
            current.clear();
        } else {
            current.append(QChar(c));
        }
    }
    if (!current.isEmpty())
        result << current;
    return result;
}

// -----------------------------------------------------------------------------
// 一次"值级"写入：写一个值，或（present == false 时）删掉它。
// apply() 与 applyWrites() 共用，保证"删除不能把不存在的值当失败"这一语义
// 在两条路径上完全一致。
// -----------------------------------------------------------------------------
bool writeValueRaw(HKEY root, const QString& subKey, const QString& valueName,
                   TweakValueType type, const RegValue& v, RegUtil::View rv)
{
    if (!v.present) {
        if (!RegUtil::valueExists(root, subKey, valueName, rv))
            return true;                       // 值本就不存在 = 已达成目标
        return RegUtil::deleteValue(root, subKey, valueName, rv);
    }

    switch (type) {
    case TweakValueType::Dword:
        return RegUtil::writeDword(root, subKey, valueName, v.dword, rv);
    case TweakValueType::Qword:
        return RegUtil::writeQword(root, subKey, valueName, v.dword, rv);
    case TweakValueType::String:
        return RegUtil::writeString(root, subKey, valueName, v.str, false, rv);
    case TweakValueType::ExpandString:
        return RegUtil::writeString(root, subKey, valueName, v.str, true, rv);
    case TweakValueType::MultiString:
        return RegUtil::writeMultiString(root, subKey, valueName, v.multi, rv);
    case TweakValueType::Binary:
        return RegUtil::writeBinary(root, subKey, valueName, v.bin, rv);
    }
    return false;
}

} // namespace

// =============================================================================
//  类型映射与定位
// =============================================================================
DWORD TweakManager::win32Type(TweakValueType type)
{
    switch (type) {
    case TweakValueType::Dword:        return REG_DWORD;
    case TweakValueType::Qword:        return REG_QWORD;
    case TweakValueType::String:       return REG_SZ;
    case TweakValueType::ExpandString: return REG_EXPAND_SZ;
    case TweakValueType::MultiString:  return REG_MULTI_SZ;
    case TweakValueType::Binary:       return REG_BINARY;
    }
    return REG_DWORD;
}

bool TweakManager::resolve(const TweakItem& item, HKEY* root, QString* subKey,
                           TweakRegView* view)
{
    if (!item.hasRegistryTarget())
        return false;

    HKEY h = RegUtil::rootFromName(item.regRoot);
    if (!h)
        return false;

    if (root)
        *root = h;
    if (subKey)
        *subKey = item.regSubKey;
    if (view)
        *view = item.regView;
    return true;
}

// =============================================================================
//  读取
// =============================================================================
TweakManager::State TweakManager::query(const TweakItem& item)
{
    State state;

    HKEY root = nullptr;
    QString subKey;
    TweakRegView view = TweakRegView::Auto;
    if (!resolve(item, &root, &subKey, &view))
        return state;

    DWORD type = 0;
    QByteArray raw;
    if (!RegUtil::readRawValue(root, subKey, item.regValueName, &type, &raw,
                               toRegView(view))) {
        state.exists = false;
        return state;
    }

    state.exists = true;
    state.type   = type;
    state.value.present = true;

    switch (type) {
    case REG_DWORD: {
        quint32 v = 0;
        if (raw.size() >= 4)
            std::memcpy(&v, raw.constData(), 4);
        state.value.dword = v;
        break;
    }
    case REG_QWORD: {
        quint64 v = 0;
        if (raw.size() >= 8)
            std::memcpy(&v, raw.constData(), 8);
        state.value.dword = static_cast<quint32>(v & 0xFFFFFFFFu);
        break;
    }
    case REG_SZ:
    case REG_EXPAND_SZ:
        state.value.str = stringFromRaw(raw);
        break;
    case REG_MULTI_SZ:
        state.value.multi = multiFromRaw(raw);
        break;
    case REG_BINARY:
        state.value.bin = raw;
        break;
    default:
        state.value.bin = raw;
        break;
    }

    return state;
}

bool TweakManager::matches(const TweakItem& item, const State& state, const RegValue& desired)
{
    // 期望「不存在」
    if (!desired.present)
        return !state.exists;

    // 期望存在，但实际没有
    if (!state.exists) {
        // 注册表里没有这个值 == 系统正在使用它的默认状态。
        // 因此当"期望值"恰好等于系统默认值时，两者行为一致，视为没有改动，
        // 否则会出现"刚打开页面就显示 1 项待写入"的假报警。
        if (item.defaultState.present) {
            State s;
            s.exists = true;                 // 保证下面走正常比较分支，不会递归
            s.type   = win32Type(item.valueType);
            s.value  = item.defaultState;
            return matches(item, s, desired);
        }
        return false;
    }

    const DWORD wanted = win32Type(item.valueType);

    switch (wanted) {
    case REG_DWORD:
    case REG_QWORD:
        // 允许 QWORD/DWORD 之间互相比较（Windows 上有程序把 DWORD 写成 QWORD）
        return (state.type == REG_DWORD || state.type == REG_QWORD)
               && state.value.dword == desired.dword;

    case REG_SZ:
    case REG_EXPAND_SZ:
        return state.existsAsString() && state.value.str == desired.str;

    case REG_MULTI_SZ:
        return state.type == REG_MULTI_SZ && state.value.multi == desired.multi;

    case REG_BINARY:
        return state.type == REG_BINARY && state.value.bin == desired.bin;

    default:
        break;
    }
    return false;
}

bool TweakManager::isDefault(const TweakItem& item, const State& state)
{
    return matches(item, state, item.defaultState);
}

// =============================================================================
//  状态文案
// =============================================================================
QString TweakManager::stateText(const TweakItem& item, const State& state)
{
    if (item.isAction())
        return QStringLiteral("动作项（点击右侧按钮执行）");

    if (!state.exists)
        return QStringLiteral("未设置（系统默认）");

    const QString rawText = describe(item, state.value);

    // 单选（扩展形态）：把主值翻译成"当前落在哪一档"
    if (item.hasOptions()) {
        // 动作型档位的状态根本不在注册表里，这里给不出答案，
        // 只能交给界面去问探测器 —— 不能拿 optionIndex 的结果冒充
        // （它们的 state 全是"删除该值"，主值又不存在，每个档位都会"匹配"）。
        if (item.hasActionOption())
            return QStringLiteral("当前：由系统状态决定");

        const int idx = optionIndex(item, state);
        if (idx >= 0 && idx < item.options.size())
            return QStringLiteral("当前：%1").arg(item.options.at(idx).label);
        return QStringLiteral("当前：%1").arg(rawText);
    }

    // 单选：把数值翻译成选项文字
    if (item.widgetHint == QLatin1String("radio") && !item.radioValues.isEmpty()) {
        if (state.existsAsDword()) {
            for (int i = 0; i < item.radioValues.size() && i < item.radioLabels.size(); ++i) {
                if (item.radioValues.at(i) == state.value.dword)
                    return QStringLiteral("当前：%1").arg(item.radioLabels.at(i));
            }
        }
        return QStringLiteral("当前：%1").arg(rawText);
    }

    // 开关：翻译成「已启用 / 已禁用」
    if (item.widgetHint == QLatin1String("check")) {
        const bool isOn  = matches(item, state, item.onValue);
        const bool isOff = matches(item, state, item.offValue);
        if (isOn && isOff && item.onValue.dword == item.offValue.dword)
            return QStringLiteral("当前：%1").arg(rawText);
        if (isOn)
            return QStringLiteral("已启用（%1）").arg(rawText);
        if (isOff)
            return QStringLiteral("已禁用（%1）").arg(rawText);
        return QStringLiteral("当前：%1").arg(rawText);
    }

    return QStringLiteral("当前：%1").arg(rawText);
}

QString TweakManager::describe(const TweakItem& item, const RegValue& value)
{
    if (!value.present)
        return QStringLiteral("(删除该值)");

    switch (win32Type(item.valueType)) {
    case REG_DWORD:
        return QString::number(value.dword);
    case REG_QWORD:
        return QString::number(value.dword);
    case REG_SZ:
    case REG_EXPAND_SZ:
        return value.str.isEmpty() ? QStringLiteral("(空字符串)") : value.str;
    case REG_MULTI_SZ:
        return value.multi.join(QStringLiteral(" | "));
    case REG_BINARY:
        return QStringLiteral("%1 字节").arg(value.bin.size());
    default:
        break;
    }
    return QStringLiteral("?");
}

// =============================================================================
//  写入
// =============================================================================
bool TweakManager::apply(const TweakItem& item, const RegValue& value, QString* error)
{
    HKEY root = nullptr;
    QString subKey;
    TweakRegView view = TweakRegView::Auto;
    if (!resolve(item, &root, &subKey, &view)) {
        if (error)
            *error = QStringLiteral("条目未关联注册表：%1").arg(item.id);
        return false;
    }

    const RegUtil::View rv = toRegView(view);

    // ---------------- 删除语义 ----------------
    if (!value.present) {
        if (item.removeKeyWhenAbsent) {
            // 需要删除整个键才能还原（例如 Win11 经典右键菜单的 CLSID 键）
            if (!RegUtil::keyExists(root, subKey, rv))
                return true;                   // 本来就不存在 = 已达成目标
            if (!RegUtil::deleteKey(root, subKey, true, rv)) {
                if (error)
                    *error = RegUtil::lastError();
                return false;
            }
            return true;
        }

        if (!RegUtil::valueExists(root, subKey, item.regValueName, rv))
            return true;                       // 值本就不存在
        if (!RegUtil::deleteValue(root, subKey, item.regValueName, rv)) {
            if (error)
                *error = RegUtil::lastError();
            return false;
        }
        return true;
    }

    // ---------------- 写入语义 ----------------
    const bool ok = writeValueRaw(root, subKey, item.regValueName, item.valueType, value, rv);

    if (!ok && error)
        *error = RegUtil::lastError();
    return ok;
}

bool TweakManager::applyWrites(HKEY root, const QString& defaultSubKey, TweakRegView view,
                               const QList<RegWrite>& writes, QString* error)
{
    if (!root) {
        if (error)
            *error = QStringLiteral("无效的根键。");
        return false;
    }

    const RegUtil::View rv = toRegView(view);

    // 逐个落盘；任何一个失败就停下并带出出错位置，避免"写了一半不知道写到哪"。
    for (int i = 0; i < writes.size(); ++i) {
        const RegWrite& w = writes.at(i);
        const QString subKey = w.subKey.isEmpty() ? defaultSubKey : w.subKey;
        if (subKey.isEmpty()) {
            if (error)
                *error = QStringLiteral("第 %1 个写入没有目标键。").arg(i + 1);
            return false;
        }

        if (!writeValueRaw(root, subKey, w.valueName, w.valueType, w.value, rv)) {
            if (error) {
                // 必须带出根键名：只写 "SOFTWARE\..." 时，用户根本分不清
                // 失败的是 HKLM 还是 HKCU，而这恰恰是权限问题的关键区别。
                *error = QStringLiteral("写入第 %1 个值（%2\\%3\\%4）失败：%5")
                             .arg(i + 1)
                             .arg(shortRootName(root),
                                  subKey,
                                  w.valueName.isEmpty() ? QStringLiteral("(默认值)")
                                                        : w.valueName,
                                  RegUtil::lastError());
            }
            return false;
        }
    }
    return true;
}

int TweakManager::optionIndex(const TweakItem& item, const State& state)
{
    for (int i = 0; i < item.options.size(); ++i) {
        if (matches(item, state, item.options.at(i).state))
            return i;
    }
    return -1;
}

bool TweakManager::applyDefault(const TweakItem& item, QString* error)
{
    return apply(item, item.defaultState, error);
}
