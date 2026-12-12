// =============================================================================
//  SlexionTools - 调优项目录 (tweakcatalog.h)
// -----------------------------------------------------------------------------
//  本文件是**唯一的功能清单**：把 WinAero Tweaker 的全部调优功能表达为数据。
//
//  【为什么要把功能做成"数据"而不是代码】
//    界面上的一草一木（分类树、卡片、控件、风险徽章、注册表路径行）都由
//    TweakItem 的字段驱动。新增一个功能 = 往 tweakcatalog.cpp 里加一条数据，
//    界面代码与写入引擎一行都不用改。
//
//  【三个入口】
//    groups()          —— 左侧分类树的完整结构（15 个顶层分类 / 30+ 子页）
//    items(categoryId) —— 某个子页下的全部条目
//    allItems()        —— 全部条目（备份全部 / 一键恢复默认时使用）
//
//  ！！风险警告！！
//    目录中的注册表路径直接影响真实系统的写入目标。修改任何路径前请先在
//    虚拟机快照中验证。修改注册表存在系统风险，修改前务必备份。
// =============================================================================

#pragma once

#include "tweakitem.h"

#include <QList>
#include <QString>

namespace TweakCatalog {

// 左侧分类树的顶层结构
QList<TweakCategoryGroup> groups();

// 某个子页（TweakCategory::id）下的全部条目；未知 id 返回空表
QList<TweakItem> items(const QString& categoryId);

// 全部条目（按分类树顺序展开）
QList<TweakItem> allItems();

// 按 id 查找单条；找不到返回 false
bool findItem(const QString& id, TweakItem* out);

} // namespace TweakCatalog
