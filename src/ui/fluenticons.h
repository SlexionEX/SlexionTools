// =============================================================================
//  SlexionTools - Fluent 图标工厂 (fluenticons.h)
// -----------------------------------------------------------------------------
//  图标来源：FluentQt 内置的 Fluent UI System Icons 字体
//  （third_party/Fluent-Qt/res/icons/FluentQtIcons.ttf，9558 个字形）。
//  因此本工程不需要任何 SVG/PNG 图标资源：字形名直接用上游键名，
//  例如 ic_fluent_folder_20_regular、ic_fluent_broom_20_regular。
//
//  【为什么不用 Segoe Fluent Icons 系统字体】
//  系统字体在 Win10 上是 Segoe MDL2 Assets，Win11 才是 Segoe Fluent Icons，
//  字形码位不一致且缺字会画成豆腐块。内置字体随 exe 走，两套系统表现一致。
//
//  【着色】
//  图标是单色的，颜色由绘制时的画笔决定：
//    Normal   → textSecondary（与 Fluent 导航栏未选中项一致）
//    Selected → accentDefault（选中项跟随系统强调色）
//    Disabled → textDisabled
//
//  【清晰度】
//  每个图标按 1x / 2x / 3x 三档位图生成（QIcon 按屏幕 DPR 自动挑最合适的一档），
//  150% / 200% 缩放下不会像单纯缩放那样发虚。
// =============================================================================

#ifndef SLEXIONTOOLS_UI_FLUENTICONS_H
#define SLEXIONTOOLS_UI_FLUENTICONS_H

#include <QColor>
#include <QIcon>
#include <QString>

namespace FluentIcons {

// 分类 id（TweakCatalog::groups() 的 group.id）→ 上游图标名。
// 未登记的 id 返回空串，调用方按「无图标」处理。
QString forCategory(const QString& categoryId);

// 按当前 Fluent 主题着色（Normal=textSecondary，Selected=accentDefault，Disabled=textDisabled）
QIcon themed(const QString& iconName, int pixelSize = 20);

// 显式指定三种状态颜色；selected / disabled 传无效 QColor 时只生成 Normal。
QIcon themed(const QString& iconName, int pixelSize,
             const QColor& normal, const QColor& selected, const QColor& disabled);

} // namespace FluentIcons

#endif // SLEXIONTOOLS_UI_FLUENTICONS_H
