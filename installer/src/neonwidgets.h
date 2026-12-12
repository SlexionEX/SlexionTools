// =============================================================================
//  SlexionSetup - 自绘控件（赛博朋克）
//  ----------------------------------------------------------------------------
//  QSS 画不出外发光（没有 box-shadow），所以"发光"这类效果只能落到 QPainter：
//    · NeonProgressBar —— 三层叠加模拟辉光：外晕（宽、低透明）+ 中层 + 亮芯
//    · StepRail        —— 左侧步骤导轨，当前步用洋红，已完成用青色
//  两者都只依赖 QPainter，不引入任何第三方库。
// =============================================================================
#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

#include <QPropertyAnimation>

// -----------------------------------------------------------------------------
//  霓虹进度条
// -----------------------------------------------------------------------------
class NeonProgressBar : public QWidget
{
    Q_OBJECT
    // 动画驱动的是 animated 而不是 value：
    // 若直接对 value 做 Q_PROPERTY，QPropertyAnimation 每帧都会回调 setValue()，
    // 而 setValue() 又去 setStartValue()+start() → 每帧重启动画，表现为抖动甚至不前进。
    Q_PROPERTY(qreal animated READ animated WRITE setAnimated)

public:
    explicit NeonProgressBar(QWidget* parent = nullptr);

    qreal animated() const { return m_animated; }
    void  setAnimated(qreal v);          // 仅由动画调用：存值 + 重绘

    qreal value() const { return m_animated; }
    void  setValue(qreal v);             // 0..1，带缓动
    void  setValueImmediate(qreal v);    // 收尾时用，不做动画

    QSize sizeHint() const override { return QSize(420, 14); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    qreal               m_animated = 0.0;
    QPropertyAnimation* m_anim     = nullptr;
};

// -----------------------------------------------------------------------------
//  步骤导轨
// -----------------------------------------------------------------------------
class StepRail : public QWidget
{
    Q_OBJECT

public:
    struct Step
    {
        QString index;      // "01"
        QString title;      // "欢迎"
        QString subtitle;   // "确认安装信息"
    };

    explicit StepRail(QWidget* parent = nullptr);

    void setSteps(const QVector<Step>& steps);
    void setActive(int index);
    int  active() const { return m_active; }

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVector<Step> m_steps;
    int           m_active = 0;

    // 布局常量（与 paintEvent 共用，避免两处写死不同数值）
    static constexpr int kLeft       = 22;   // 节点圆心 x
    static constexpr int kTop        = 26;   // 第一个节点圆心 y
    static constexpr int kRowHeight  = 76;   // 行距
    static constexpr int kDotRadius  = 5;
    static constexpr int kTextLeft   = 50;
};
