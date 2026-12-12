// =============================================================================
//  SlexionTools - 调优引擎 (tweakmanager.h)
// -----------------------------------------------------------------------------
//  TweakManager 是「数据（TweakItem）」与「注册表」之间唯一的桥梁：
//    · query()         读取某个调优项在注册表中的当前状态
//    · apply()         把一个 RegValue 写入注册表（present=false 表示删除）
//    · applyDefault()  恢复该项的 Windows 默认状态
//    · applyWrites()   把一串 RegWrite 落盘（单选扩展档位：多值 / 跨键 / 删除）
//    · optionIndex()   判断当前状态落在扩展单选的哪一档
//    · stateText()     把当前状态翻译成界面上显示的一行中文
//
//  它不做任何界面操作、也不弹窗；备份与二次确认由调用方（MainWindow）负责。
//
//  【写入前的约定（调用方必须遵守）】
//    1) 先 RegUtil::exportTargets() 备份；
//    2) 高风险项先二次确认；
//    3) 再逐条 apply() / applyDefault()；
//    4) 失败时用备份文件回滚。
//
//  ！！风险警告！！
//    修改注册表存在系统风险，高危操作可能导致系统异常。修改前务必备份。
// =============================================================================

#pragma once

#include "tweakitem.h"

#include <QString>
#include <QVector>

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

class TweakManager
{
public:
    // -------------------------------------------------------------------------
    // 注册表中某个值的当前状态
    // -------------------------------------------------------------------------
    struct State {
        bool     exists = false;   // 值是否存在
        DWORD    type   = 0;       // REG_DWORD / REG_SZ / ...
        RegValue value;            // 解码后的值（exists == false 时无意义）

        bool existsAsDword() const { return exists && type == REG_DWORD; }
        bool existsAsString() const
        {
            return exists && (type == REG_SZ || type == REG_EXPAND_SZ);
        }
    };

    // -------------------------------------------------------------------------
    // 读取
    // -------------------------------------------------------------------------
    static State query(const TweakItem& item);

    // 当前状态与期望值是否一致（用于判断"用户是否改动了这一项"）
    static bool matches(const TweakItem& item, const State& state, const RegValue& desired);

    // 当前状态是否已经是系统默认（用于「恢复系统默认」时跳过无变化的项）
    static bool isDefault(const TweakItem& item, const State& state);

    // 把状态翻译成界面文案，例如
    //   "已启用（=1）" / "已禁用（=0）" / "未设置（系统默认）" / "自定义值：400"
    static QString stateText(const TweakItem& item, const State& state);

    // -------------------------------------------------------------------------
    // 写入
    // -------------------------------------------------------------------------
    // value.present == false 时执行删除：
    //   · item.removeKeyWhenAbsent == true  → 删除整个 regSubKey
    //   · 否则                              → 只删除该值（回到"未设置"）
    static bool apply(const TweakItem& item, const RegValue& value, QString* error = nullptr);

    // 恢复该项的 Windows 默认状态（等价于 apply(item, item.defaultState)）
    static bool applyDefault(const TweakItem& item, QString* error = nullptr);

    // -------------------------------------------------------------------------
    // 单选组的扩展形态（TweakOption）
    // -------------------------------------------------------------------------
    // 把一串 RegWrite 按顺序落盘（present=false 的项执行删除）。
    //   defaultSubKey —— RegWrite::subKey 为空时沿用的键
    //   view          —— 该条目的注册表视图
    static bool applyWrites(HKEY root, const QString& defaultSubKey, TweakRegView view,
                            const QList<RegWrite>& writes, QString* error = nullptr);

    // 当前状态落在哪个选项上（按 TweakOption::state 与主值比较）。
    // 返回下标；没有任何选项匹配时返回 -1。
    static int optionIndex(const TweakItem& item, const State& state);

    // -------------------------------------------------------------------------
    // 辅助
    // -------------------------------------------------------------------------
    // 取出条目对应的根键与 RegUtil 视图；item 无注册表目标时返回 false
    static bool   resolve(const TweakItem& item, HKEY* root, QString* subKey,
                          TweakRegView* view);
    // TweakValueType → REG_* 常量
    static DWORD  win32Type(TweakValueType type);
    // 需要写入的原始字节（供调试 / 日志使用）
    static QString describe(const TweakItem& item, const RegValue& value);
};
