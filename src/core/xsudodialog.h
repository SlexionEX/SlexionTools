// =============================================================================
//  SlexionTools - XSudo 对话框 (xsudodialog.h)
//  纯表单：路径 / 参数 / 身份 / 交互模式 / 完成后暂停。
//  执行逻辑全部在 xsudo.cpp，本类只负责输入校验与结果展示。
//
//  窗口壳：fluent::dialogs_flyouts::ContentDialog —— 与主窗口同窗口的浮层对话框
//  （WinUI ContentDialog 模型）：没有独立标题栏、不能拖动、带遮罩，随主窗口居中。
//  不再使用独立顶层窗口，避免出现「标题栏 + 可拖动」的第二套窗口壳。
// =============================================================================

#pragma once

#include <FluentQt/DialogsFlyouts.h>

#include "xsudo.h"

QT_BEGIN_NAMESPACE
class QLabel;
QT_END_NAMESPACE

namespace fluent::basicinput {
class Button;
class CheckBox;
class ComboBox;
} // namespace fluent::basicinput

namespace fluent::textfields {
class LineEdit;
} // namespace fluent::textfields

class XSudoDialog : public fluent::dialogs_flyouts::ContentDialog
{
    Q_OBJECT

public:
    explicit XSudoDialog(QWidget* parent = nullptr);

protected:
    void onThemeUpdated() override;

private slots:
    void browse();
    void onIdentityChanged(int index);
    void run();

private:
    fluent::textfields::LineEdit* m_path        = nullptr;
    fluent::textfields::LineEdit* m_args        = nullptr;
    fluent::basicinput::ComboBox* m_identity    = nullptr;
    fluent::basicinput::CheckBox* m_interactive = nullptr;
    fluent::basicinput::CheckBox* m_pause       = nullptr;
    QLabel*                       m_hint        = nullptr;
    QLabel*                       m_result      = nullptr;
    fluent::basicinput::Button*   m_run         = nullptr;
};
