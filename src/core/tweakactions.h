// =============================================================================
//  SlexionTools - 动作分发 (tweakactions.h)
// -----------------------------------------------------------------------------
//  目录中 widgetHint == "button" 的条目只描述"要做什么"，具体怎么做由本模块执行。
//  动作分三类：
//    1) 打开类   —— 打开系统对话框 / 设置页 / 资源管理器位置 / 注册表定位
//    2) 工具类   —— 重置图标缓存、重置组策略、生成电池报告、创建快捷方式 ...
//    3) 说明类   —— 系统无法通过注册表实现的功能，给出如实说明
//
//  之所以集中在一个模块里，是为了让"新增功能"依然只需要改目录数据：
//  只要在 TweakCatalog 里写 .button("动作ID", "按钮文字", "参数")，
//  再在本模块补一个分支即可。
//
//  ！！风险警告！！
//    部分动作会删除注册表键、重启资源管理器或写入 BCD。这些操作一旦执行
//    立即生效，调用方必须在此之前完成备份与用户确认。
// =============================================================================

#pragma once

#include <QString>

QT_BEGIN_NAMESPACE
class QWidget;
QT_END_NAMESPACE

namespace TweakActions {

struct Result {
    bool    ok        = true;    // 动作是否成功
    bool    cancelled = false;   // 用户主动取消（不是错误）
    QString message;             // 给用户看的说明（成功摘要或失败原因）
};

// 执行动作。
//   actionId —— TweakItem::actionId
//   arg      —— TweakItem::actionArg
//   parent   —— 对话框父窗口，可为 nullptr
Result run(const QString& actionId, const QString& arg, QWidget* parent);

// 该动作 ID 是否已实现（供数据自检：目录里写了动作但忘了实现时会提示）
bool isKnown(const QString& actionId);

// 所有已实现的动作 ID（自检用）
QStringList knownActionIds();

// -----------------------------------------------------------------------------
// 动作型单选的「当前态探测」
//
//   TweakItem::probeId 指向下面这些探测 ID。返回**选项下标**（0 起），
//   -1 表示"查不出来"（界面会退回默认档位显示，不会误报）。
//
//   为什么需要它：TCP 拥塞算法与 DEP 都不在注册表里，
//   没有任何值可供 TweakManager::query() 比较，只能主动去问系统。
// -----------------------------------------------------------------------------
int probe(const QString& probeId);

// 已实现的探测 ID（自检用）
QStringList knownProbeIds();

} // namespace TweakActions
