#include "neonwidgets.h"

#include <QFont>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QtMath>

namespace {

// 与主程序 skin 同一套色值（mainwindow.cpp 的 cyberpunkTokens）
const QColor kCyan        (0x00, 0xF0, 0xFF);
const QColor kCyanDim     (0x0F, 0xB8, 0xCC);
const QColor kMagenta     (0xFF, 0x2D, 0x95);
const QColor kTrack       (0x10, 0x1A, 0x2C);
const QColor kBorder      (0x1B, 0x2A, 0x40);
const QColor kText        (0xD6, 0xF5, 0xFF);
const QColor kTextMuted   (0x7C, 0x93, 0xB0);
const QColor kTextDim     (0x46, 0x56, 0x6E);

QColor withAlpha(const QColor& c, int alpha)
{
    QColor out(c);
    out.setAlpha(alpha);
    return out;
}

} // namespace

// =============================================================================
//  NeonProgressBar
// =============================================================================
NeonProgressBar::NeonProgressBar(QWidget* parent)
    : QWidget(parent)
{
    setMinimumHeight(14);
    setMaximumHeight(14);
    m_anim = new QPropertyAnimation(this, QByteArrayLiteral("animated"), this);
    m_anim->setDuration(260);
    m_anim->setEasingCurve(QEasingCurve::OutCubic);
}

void NeonProgressBar::setAnimated(qreal v)
{
    m_animated = qBound(0.0, v, 1.0);
    update();
}

void NeonProgressBar::setValue(qreal v)
{
    v = qBound(0.0, v, 1.0);
    if (qFuzzyCompare(v + 1.0, m_anim->endValue().toReal() + 1.0) && m_anim->state() == QAbstractAnimation::Running)
        return;

    m_anim->stop();
    m_anim->setStartValue(m_animated);   // 从"当前画面位置"续走，而不是从头跳
    m_anim->setEndValue(v);
    m_anim->start();
}

void NeonProgressBar::setValueImmediate(qreal v)
{
    m_anim->stop();
    setAnimated(v);
}

void NeonProgressBar::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const qreal h    = 8.0;                       // 亮芯高度（控件本身 14，留出辉光空间）
    const qreal y    = (height() - h) / 2.0;
    const qreal w    = width();
    const qreal r    = h / 2.0;
    const qreal fill = qBound(0.0, m_animated, 1.0) * w;

    // 1) 轨道
    p.setPen(Qt::NoPen);
    p.setBrush(kTrack);
    p.drawRoundedRect(QRectF(0, y, w, h), r, r);
    p.setPen(QPen(kBorder, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(0.5, y + 0.5, w - 1, h - 1), r, r);

    if (fill <= 0.5)
        return;

    // 2) 外晕：更宽、更低透明，模拟辉光扩散
    QLinearGradient glow(0, 0, w, 0);
    glow.setColorAt(0.0, withAlpha(kCyanDim, 40));
    glow.setColorAt(1.0, withAlpha(kMagenta, 56));
    p.setPen(Qt::NoPen);
    p.setBrush(glow);
    p.drawRoundedRect(QRectF(-2, y - 3, fill + 4, h + 6), (h + 6) / 2.0, (h + 6) / 2.0);

    // 3) 中层
    QLinearGradient mid(0, 0, w, 0);
    mid.setColorAt(0.0, withAlpha(kCyan, 90));
    mid.setColorAt(1.0, withAlpha(kMagenta, 110));
    p.setBrush(mid);
    p.drawRoundedRect(QRectF(0, y - 1, fill, h + 2), (h + 2) / 2.0, (h + 2) / 2.0);

    // 4) 亮芯
    QLinearGradient core(0, 0, w, 0);
    core.setColorAt(0.0, kCyan);
    core.setColorAt(0.75, kCyan);
    core.setColorAt(1.0, kMagenta);
    p.setBrush(core);
    p.drawRoundedRect(QRectF(0, y, fill, h), r, r);

    // 5) 前端亮点：一个小圆形高光，让"正在推进"有方向感
    QRadialGradient head(fill, y + h / 2.0, 14);
    head.setColorAt(0.0, withAlpha(QColor(255, 255, 255), 200));
    head.setColorAt(0.5, withAlpha(kMagenta, 90));
    head.setColorAt(1.0, withAlpha(kMagenta, 0));
    p.setBrush(head);
    p.drawEllipse(QPointF(fill, y + h / 2.0), 14, 14);
}

// =============================================================================
//  StepRail
// =============================================================================
StepRail::StepRail(QWidget* parent)
    : QWidget(parent)
{
    setMinimumWidth(212);
    setMaximumWidth(212);
}

void StepRail::setSteps(const QVector<Step>& steps)
{
    m_steps = steps;
    updateGeometry();
    update();
}

void StepRail::setActive(int index)
{
    if (index == m_active)
        return;
    m_active = index;
    update();
}

QSize StepRail::sizeHint() const
{
    // qMax 是模板：实参类型必须一致，int 与 qsizetype 混用会推导失败
    const int rows = qMax(1, static_cast<int>(m_steps.size()));
    return QSize(212, kTop * 2 + kRowHeight * (rows - 1));
}

void StepRail::paintEvent(QPaintEvent*)
{
    if (m_steps.isEmpty())
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const int lastY = kTop + kRowHeight * (m_steps.size() - 1);

    // ---- 竖向连线：已走过的部分发青，未走的保持暗色 ----
    const qreal activeY = kTop + kRowHeight * m_active;
    p.setPen(QPen(withAlpha(kBorder, 220), 1));
    p.drawLine(QPointF(kLeft, kTop), QPointF(kLeft, lastY));

    QLinearGradient lineGrad(0, kTop, 0, qMax(activeY, kTop + 1.0));
    lineGrad.setColorAt(0.0, withAlpha(kCyan, 200));
    lineGrad.setColorAt(1.0, withAlpha(kMagenta, 200));
    p.setPen(QPen(QBrush(lineGrad), 1.4));
    p.drawLine(QPointF(kLeft, kTop), QPointF(kLeft, activeY));

    for (int i = 0; i < m_steps.size(); ++i) {
        const qreal  cy      = kTop + kRowHeight * i;
        const bool   done    = i < m_active;
        const bool   current = i == m_active;

        // ---- 节点 ----
        if (current) {
            // 当前步：洋红实心 + 双层光晕
            QRadialGradient halo(kLeft, cy, 16);
            halo.setColorAt(0.0, withAlpha(kMagenta, 150));
            halo.setColorAt(1.0, withAlpha(kMagenta, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(halo);
            p.drawEllipse(QPointF(kLeft, cy), 16, 16);

            p.setBrush(kMagenta);
            p.drawEllipse(QPointF(kLeft, cy), kDotRadius, kDotRadius);
        } else if (done) {
            p.setPen(Qt::NoPen);
            p.setBrush(kCyan);
            p.drawEllipse(QPointF(kLeft, cy), kDotRadius - 1, kDotRadius - 1);
        } else {
            p.setPen(QPen(withAlpha(kBorder, 255), 1.2));
            p.setBrush(QColor(0x0A, 0x10, 0x1C));
            p.drawEllipse(QPointF(kLeft, cy), kDotRadius, kDotRadius);
        }

        // ---- 序号（等宽，做时间轴刻度感）----
        QFont mono(QStringLiteral("Consolas"));
        mono.setPixelSize(11);
        mono.setLetterSpacing(QFont::AbsoluteSpacing, 1.0);
        p.setFont(mono);
        p.setPen(current ? kMagenta : (done ? withAlpha(kCyan, 200) : kTextDim));
        p.drawText(QRectF(kTextLeft, cy - 19, 60, 14),
                   Qt::AlignLeft | Qt::AlignVCenter, m_steps.at(i).index);

        // ---- 标题 ----
        QFont title = font();
        title.setPixelSize(14);
        title.setBold(current);
        p.setFont(title);
        p.setPen(current ? kText : (done ? withAlpha(kText, 200) : kTextMuted));
        p.drawText(QRectF(kTextLeft, cy - 4, width() - kTextLeft - 12, 18),
                   Qt::AlignLeft | Qt::AlignVCenter, m_steps.at(i).title);

        // ---- 副标题 ----
        QFont sub = font();
        sub.setPixelSize(11);
        p.setFont(sub);
        p.setPen(current ? withAlpha(kTextMuted, 235) : withAlpha(kTextDim, 220));
        p.drawText(QRectF(kTextLeft, cy + 14, width() - kTextLeft - 12, 16),
                   Qt::AlignLeft | Qt::AlignVCenter, m_steps.at(i).subtitle);
    }
}
