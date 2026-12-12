// =============================================================================
//  fluentmessage.h - Fluent 风格消息框
// -----------------------------------------------------------------------------
//  原生 QMessageBox 走 Windows 经典对话框，完全不吃 Fluent 主题，在深色
//  Acrylic 界面里突兀成一块浅色方框。这里用 FluentQt 的 ContentDialog
//  提供等价的三类提示，保证弹窗与主界面同一套 token：
//    · info(parent, title, text)      —— 单步「知道了 / 确定」
//    · warning(parent, title, text)   —— 单步警告
//    · confirm(parent, title, detail) —— 是 / 否 二选一，返回是否点了「是」
//
//  全部是阻塞式调用（内部走 Dialog::exec），语义与 QMessageBox::information /
//  warning / question 一致，替换时直接一一对应即可。
// =============================================================================

#pragma once

#include <QString>

QT_BEGIN_NAMESPACE
class QWidget;
QT_END_NAMESPACE

namespace FluentMessage {

// 信息提示：只有「确定」一个按钮。
void info(QWidget* parent, const QString& title, const QString& text);

// 警告提示：只有「确定」一个按钮，标题带 ⚠ 前缀。
void warning(QWidget* parent, const QString& title, const QString& text);

// 二选一确认：title 为主标题，detail 为补充说明（可含换行）。
// defaultCancel=true 时默认选中「取消」（高风险操作防误触），否则默认「确认」。
// 点击确认返回 true。
bool confirm(QWidget* parent, const QString& title, const QString& detail,
             const QString& confirmText = QStringLiteral("继续"),
             const QString& cancelText = QStringLiteral("取消"),
             bool defaultCancel = false);

} // namespace FluentMessage
