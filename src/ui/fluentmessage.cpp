// =============================================================================
//  fluentmessage.cpp - Fluent 风格消息框实现
// -----------------------------------------------------------------------------
//  用 FluentQt ContentDialog 复刻 QMessageBox 的三类提示。要点：
//    · ContentDialog 是「同窗口子控件」式对话框，父窗口必须是顶层窗口；
//    · 正文用 FluentQt 的 Label（带 Fluent 排版与前景色），随主题自动重绘；
//    · 按钮文案走 setPrimaryButtonText / setCloseButtonText，
//      默认按钮用 setDefaultButton 指定；
//    · exec() 内部走 Dialog::open + QDialog::exec，返回 ResultPrimary 等。
// =============================================================================

#include "fluentmessage.h"

#include <FluentQt/DialogsFlyouts.h>
#include <FluentQt/TextFields.h>

#include <QDialog>
#include <QPointer>
#include <QWidget>

using fluent::dialogs_flyouts::ContentDialog;
using fluent::textfields::Label;

namespace {

// 正文标签：Fluent 排版 + 主文字色，足够宽避免过窄折行。
Label* makeBodyLabel(QWidget* parent, const QString& text)
{
    auto* label = new Label(text, parent);
    label->setFluentTypography(::Typography::FontRole::Body);
    label->setWordWrap(true);
    label->setTextColorRole(Label::TextColorRole::Primary);
    label->setMinimumWidth(340);
    return label;
}

// 组装一个承载正文、带指定按钮的 ContentDialog。
// primaryText 为空则只显示关闭按钮（单步提示用关闭按钮当「确定」）。
ContentDialog* makeDialog(QWidget* parent, const QString& title, const QString& text,
                          const QString& primaryText, const QString& closeText,
                          int defaultButton)
{
    auto* dialog = new ContentDialog(parent ? parent->window() : nullptr);
    if (parent)
        dialog->setThemeSource(parent);
    dialog->setTitle(title);
    dialog->setDragEnabled(false);   // 提示框不允许拖动，和 WinUI ContentDialog 一致
    dialog->setModal(true);
    dialog->setContent(makeBodyLabel(dialog, text));
    dialog->setPrimaryButtonText(primaryText);
    dialog->setCloseButtonText(closeText);
    dialog->setDefaultButton(defaultButton);
    return dialog;
}

} // namespace

namespace FluentMessage {

void info(QWidget* parent, const QString& title, const QString& text)
{
    QPointer<ContentDialog> dialog =
        makeDialog(parent, title, text, QString(), QStringLiteral("确定"),
                   ContentDialog::Close);
    dialog->exec();
    if (dialog)
        delete dialog;
}

void warning(QWidget* parent, const QString& title, const QString& text)
{
    QPointer<ContentDialog> dialog =
        makeDialog(parent, QStringLiteral("⚠ ") + title, text, QString(),
                   QStringLiteral("确定"), ContentDialog::Close);
    dialog->exec();
    if (dialog)
        delete dialog;
}

bool confirm(QWidget* parent, const QString& title, const QString& detail,
             const QString& confirmText, const QString& cancelText,
             bool defaultCancel)
{
    QPointer<ContentDialog> dialog =
        makeDialog(parent, title, detail, confirmText, cancelText,
                   defaultCancel ? ContentDialog::Close : ContentDialog::Primary);
    dialog->exec();
    const bool accepted = dialog && dialog->result() == ContentDialog::ResultPrimary;
    if (dialog)
        delete dialog;
    return accepted;
}

} // namespace FluentMessage
