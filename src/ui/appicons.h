// QingMo - 应用内置线性图标（QPainter 运行时绘制，随主题着色）
#pragma once

#include <QColor>
#include <QIcon>

namespace qingmo {

enum class AppIcon {
    New,
    Open,
    FolderOpen,
    Save,
    Export,
    Sidebar,
    Preview,
    PreviewOnly,
    Orientation,
    Refresh,
    ZoomIn,
    ZoomOut,
    Theme,
    Command,
    Search,
    Replace,
    Focus,
    Typewriter,
    Files,
    Outline,
    Undo,
    Redo,
    Cut,
    Copy,
    Paste,
    SelectAll,
    Close,
    Links,
    Database,
    Cards,
    Template,
    Delete,
    Tag,
    File,
    Fullscreen,
    Backlinks,
    Table,
    Plugin,
    Market,
    History,
    Settings
};

/** 生成指定颜色、多尺寸的线性图标（按种类+颜色缓存，含 Normal/Disabled 状态）。 */
QIcon makeAppIcon(AppIcon icon, const QColor& color);

/** 主题色板图标（用于主题菜单）：背景色 + 强调色条。 */
QIcon makeSwatchIcon(const QColor& background, const QColor& accent, const QColor& border);

/** 青墨应用图标（圆角渐变底 + 纸页；标题栏、窗口图标共用）。 */
QIcon makeBrandIcon();

} // namespace qingmo
