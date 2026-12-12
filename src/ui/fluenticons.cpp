#include "ui/fluenticons.h"

#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <QRectF>

#include <FluentQt/FluentQt.h>

#include "design/IconCatalog.h"

namespace FluentIcons {
namespace {

// 分类 id → Fluent UI System Icons 上游键名。
// 选型原则：读得懂语义，不追新；同一栏里形状差异要够大（侧栏 20px 下缩得很小）。
const QHash<QString, QString>& categoryIconMap()
{
    static const QHash<QString, QString> map{
        { QStringLiteral("win11"),        QStringLiteral("ic_fluent_window_20_regular") },
        { QStringLiteral("appearance"),   QStringLiteral("ic_fluent_paint_brush_20_regular") },
        { QStringLiteral("explorer"),     QStringLiteral("ic_fluent_folder_20_regular") },
        { QStringLiteral("contextmenu"),  QStringLiteral("ic_fluent_text_bullet_list_20_regular") },
        { QStringLiteral("shortcut"),     QStringLiteral("ic_fluent_open_20_regular") },
        { QStringLiteral("account"),      QStringLiteral("ic_fluent_person_20_regular") },
        { QStringLiteral("privacy"),      QStringLiteral("ic_fluent_shield_20_regular") },
        { QStringLiteral("apps"),         QStringLiteral("ic_fluent_apps_20_regular") },
        { QStringLiteral("power"),        QStringLiteral("ic_fluent_power_20_regular") },
        { QStringLiteral("notification"), QStringLiteral("ic_fluent_alert_20_regular") },
        { QStringLiteral("network"),      QStringLiteral("ic_fluent_globe_20_regular") },
        { QStringLiteral("update"),       QStringLiteral("ic_fluent_arrow_download_20_regular") },
        { QStringLiteral("input"),        QStringLiteral("ic_fluent_cursor_20_regular") },
        { QStringLiteral("maintenance"),  QStringLiteral("ic_fluent_wrench_20_regular") },
        { QStringLiteral("cleanup"),      QStringLiteral("ic_fluent_broom_20_regular") },
        { QStringLiteral("misc"),         QStringLiteral("ic_fluent_options_20_regular") },
    };
    return map;
}

QPixmap renderGlyph(const QString& glyph, int pixelSize, int scale, const QColor& color)
{
    QPixmap canvas(pixelSize * scale, pixelSize * scale);
    canvas.setDevicePixelRatio(scale);
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    // paintGlyph 用画笔颜色绘制字形（drawText），所以先设画笔再画。
    painter.setPen(color);
    Typography::Icons::paintGlyph(painter, QRectF(0, 0, pixelSize, pixelSize), glyph,
                                  pixelSize);
    painter.end();
    return canvas;
}

QString cacheKey(const QString& iconName, int pixelSize, const QColor& normal,
                 const QColor& selected, const QColor& disabled)
{
    return iconName + QLatin1Char('|') + QString::number(pixelSize) + QLatin1Char('|')
           + normal.name(QColor::HexArgb) + QLatin1Char('|')
           + selected.name(QColor::HexArgb) + QLatin1Char('|')
           + disabled.name(QColor::HexArgb);
}

} // namespace

QString forCategory(const QString& categoryId)
{
    return categoryIconMap().value(categoryId);
}

QIcon themed(const QString& iconName, int pixelSize, const QColor& normal,
             const QColor& selected, const QColor& disabled)
{
    if (iconName.isEmpty() || pixelSize <= 0)
        return QIcon();

    // 主题切换 / 强调色切换会反复取同一枚图标，缓存避免每次重绘都渲一遍字形。
    static QHash<QString, QIcon> cache;
    const QString key = cacheKey(iconName, pixelSize, normal, selected, disabled);
    const auto cached = cache.constFind(key);
    if (cached != cache.constEnd())
        return cached.value();

    const QString glyph = Typography::Icons::glyph(iconName);
    if (glyph.isEmpty())
        return QIcon();

    struct StateSpec {
        QIcon::Mode  mode;
        QColor       color;
    };
    QVector<StateSpec> states{ { QIcon::Normal, normal } };
    if (selected.isValid())
        states.append({ QIcon::Selected, selected });
    if (disabled.isValid())
        states.append({ QIcon::Disabled, disabled });

    QIcon icon;
    for (const StateSpec& state : states) {
        // 1x / 2x / 3x：QIcon 按目标屏幕 DPR 挑最接近的一档，避免缩放发虚。
        for (int scale : { 1, 2, 3 })
            icon.addPixmap(renderGlyph(glyph, pixelSize, scale, state.color), state.mode,
                           QIcon::Off);
    }

    cache.insert(key, icon);
    return icon;
}

QIcon themed(const QString& iconName, int pixelSize)
{
    const auto& colors =
        fluent::ThemeRegistry::instance().colors(fluent::FluentElement::currentTheme());
    return themed(iconName, pixelSize, colors.textSecondary, colors.accentDefault,
                  colors.textDisabled);
}

} // namespace FluentIcons
