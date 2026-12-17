// QingMo - 扩展管理对话框共享视觉与交互辅助（主题配色 / 局部样式表 / 自绘控件）
#pragma once

#include "theme.h"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QStyledItemDelegate>
#include <QString>
#include <QWidget>

namespace qingmo {

/**
 * 扩展对话框配色令牌。
 *
 * 全部由当前 Theme 推导；正文/次要文字/语义色在各自背景上经 ensureContrast
 * 校正到 WCAG 4.5:1，主按钮文字在 accent 上取对比度更高的黑/白。
 */
struct ExtensionUiColors {
    /** 对话框底色。 */
    QColor windowBg;
    /** 面板/详情卡片底色。 */
    QColor panelBg;
    /** 边框色。 */
    QColor border;
    /** 面板正文色（已按 panelBg 校正）。 */
    QColor text;
    /** 对话框底色上的正文色。 */
    QColor textOnWindow;
    /** 面板上的次要文字色。 */
    QColor mutedOnPanel;
    /** 对话框底色上的次要文字色。 */
    QColor mutedOnWindow;
    /** 强调色（主按钮底色）。 */
    QColor accent;
    /** 强调色上的文字/图标色。 */
    QColor accentText;
    /** 主按钮悬停底色。 */
    QColor accentHover;
    /** 主按钮按下底色。 */
    QColor accentPressed;
    /** 强调色浅底（带 alpha，供 QSS 使用）。 */
    QColor accentSoft;
    /** 强调色浅底与面板合成后的不透明色。 */
    QColor accentSoftBg;
    /** 强调色浅底悬停（带 alpha）。 */
    QColor accentSoftHover;
    /** 强调色浅底按下（带 alpha）。 */
    QColor accentSoftPressed;
    /** 强调色浅底边框（带 alpha）。 */
    QColor accentBorder;
    /** 面板上的强调文字色（已校正对比度）。 */
    QColor accentOnPanel;
    /** 强调浅底上的强调文字色（已校正对比度）。 */
    QColor accentOnSoft;
    /** 对话框底色上的强调文字色（已校正对比度）。 */
    QColor accentOnWindow;
    /** 悬停背景。 */
    QColor hover;
    /** 选中背景。 */
    QColor selection;
    /** 输入框底色。 */
    QColor editorBg;
    /** 输入框文字色（已校正对比度）。 */
    QColor editorText;
    /** 输入框选区底色。 */
    QColor editorSelection;
    /** 主按钮焦点环颜色。 */
    QColor focusOnAccent;
    /** 错误前景（已按错误浅底校正）。 */
    QColor errorFg;
    /** 错误浅底（不透明合成色）。 */
    QColor errorBg;
    /** 错误浅底 alpha 版本（供 QSS 使用）。 */
    QColor errorBgCss;
    /** 错误边框 alpha 版本。 */
    QColor errorBorderCss;
    /** 对话框底色上的错误文字（已校正对比度）。 */
    QColor errorOnWindow;
    /** 成功前景（已按成功浅底校正）。 */
    QColor successFg;
    /** 成功浅底（不透明合成色）。 */
    QColor successBg;
    /** 成功浅底 alpha 版本（供 QSS 使用）。 */
    QColor successBgCss;
    /** 成功边框 alpha 版本。 */
    QColor successBorderCss;
    /** 对话框底色上的成功文字（已校正对比度）。 */
    QColor successOnWindow;
    /** 警告前景（已按警告浅底校正）。 */
    QColor warningFg;
    /** 警告浅底（不透明合成色）。 */
    QColor warningBg;
    /** 警告浅底 alpha 版本（供 QSS 使用）。 */
    QColor warningBgCss;
    /** 警告边框 alpha 版本。 */
    QColor warningBorderCss;
    /** 对话框底色上的警告文字（已校正对比度）。 */
    QColor warningOnWindow;
};

/** 由 Theme 推导扩展对话框配色。 */
ExtensionUiColors extensionUiColors(const Theme& theme);

/** 默认主题：按调色板明暗选择 simple / ink（调用方未显式 setTheme 时使用）。 */
Theme defaultExtensionUiTheme(const QWidget* widget);

/** 生成两个扩展对话框共用的局部样式表（按 objectName 限定）。 */
QString extensionUiStyleSheet(const ExtensionUiColors& colors);

/** 将主题应用到对话框/子对话框：设置局部样式表并刷新自绘控件配色。 */
ExtensionUiColors applyExtensionUiTheme(QWidget* root, const Theme& theme);

/** 颜色转 #rrggbb。 */
QString extensionColorHex(const QColor& color);
/** 颜色转 qss rgba(r, g, b, alpha)，alpha 取 0~255。 */
QString extensionColorRgba(const QColor& color, int alpha);

/** 刷新动态属性样式（polish）。 */
void repolishWidget(QWidget* widget);

/** 设置徽标文字与色调（enabled/muted/error/warning/info）。 */
void setBadgeTone(QLabel* label, const QString& tone);

/** 设置横幅色调（error/warning/info/plain）。 */
void setBannerTone(QLabel* label, const QString& tone);

/** 设置底部状态文字与色调（info/success/error/muted）。 */
void setStatusTone(QLabel* label, const QString& text, const QString& tone);

/** 字节数格式化（如 724 B / 2.4 KiB）。 */
QString humanReadableBytes(qint64 bytes);

/** 截断哈希为短码（前 chars 位 + …）。 */
QString shortHashText(const QString& hash, int chars = 12);

/** 权限协议名转中文标签（templates -> 模板，commands -> 命令）。 */
QString permissionDisplayLabel(const QString& protocolName);

/** 权限中文说明。 */
QString permissionDescription(const QString& protocolName);

/**
 * 单行省略标签：按可用宽度中间省略绘制，完整文本写入 tooltip 与无障碍名称。
 * 用于来源路径、长标题等，避免挤压相邻控件。
 */
class ElidedLabel : public QLabel
{
    Q_OBJECT

public:
    /** 构造空标签。 */
    explicit ElidedLabel(QWidget* parent = nullptr);
    /** 构造并设置完整文本。 */
    ElidedLabel(const QString& text, QWidget* parent = nullptr);

    /** 设置完整文本（同步 tooltip 与无障碍名称）。 */
    void setFullText(const QString& text);
    /** 返回完整文本。 */
    QString fullText() const;
    /** 设置省略模式（默认中间省略）。 */
    void setElideMode(Qt::TextElideMode mode);
    /** 显式设置绘制文字颜色；无效颜色时使用调色板前景色。 */
    void setTextColor(const QColor& color);
    /** 返回当前绘制颜色。 */
    QColor textColor() const;

    /** 返回完整文本宽度（用于布局提示）。 */
    QSize sizeHint() const override;
    /** 最小尺寸提示。 */
    QSize minimumSizeHint() const override;

protected:
    /** 自绘省略文本。 */
    void paintEvent(QPaintEvent* event) override;

private:
    /** 完整文本。 */
    QString m_fullText;
    /** 省略模式。 */
    Qt::TextElideMode m_elideMode = Qt::ElideMiddle;
    /** 显式文字颜色。 */
    QColor m_textColor;
};

/**
 * 自绘复选框/开关，保留 QCheckBox 的行为、焦点与快捷键。
 *
 * 默认绘制带勾选标记的圆角方框；setSwitchStyle(true) 时绘制胶囊开关。
 * 用于规避全局 QSS 中 indicator:checked 无勾选标记的问题，并支持亮暗色。
 */
class ExtensionCheckBox : public QCheckBox
{
    Q_OBJECT

public:
    /** 构造复选框。 */
    explicit ExtensionCheckBox(QWidget* parent = nullptr);
    /** 构造带文字的复选框。 */
    explicit ExtensionCheckBox(const QString& text, QWidget* parent = nullptr);

    /** 切换为开关样式（默认 false，为方框样式）。 */
    void setSwitchStyle(bool isSwitch);
    /** 更新绘制配色。 */
    void setColors(const ExtensionUiColors& colors);

    /** 尺寸提示。 */
    QSize sizeHint() const override;
    /** 最小尺寸提示。 */
    QSize minimumSizeHint() const override;

protected:
    /** 自绘开关/复选框与文字。 */
    void paintEvent(QPaintEvent* event) override;
    /** 整个控件作为命中区，保证 ≥30px 可点击区域。 */
    bool hitButton(const QPoint& pos) const override;

private:
    /** 是否使用开关样式。 */
    bool m_switchStyle = false;
    /** 当前配色。 */
    ExtensionUiColors m_colors;
};

/**
 * 自绘箭头的下拉框：隐藏原生分隔线并随主题绘制圆角折线箭头。
 */
class ExtensionComboBox : public QComboBox
{
    Q_OBJECT

public:
    /** 构造下拉框。 */
    explicit ExtensionComboBox(QWidget* parent = nullptr);

    /** 设置箭头配色（可用与禁用态）。 */
    void setArrowColors(const QColor& normal, const QColor& disabled);

protected:
    /** 绘制下拉框主体与右侧折线箭头。 */
    void paintEvent(QPaintEvent* event) override;

private:
    /** 可用态箭头颜色。 */
    QColor m_arrowColor;
    /** 禁用态箭头颜色。 */
    QColor m_disabledArrowColor;
};

/**
 * 轻量流式布局：宽度不足时自动换行，供权限标签与分类/标签芯片使用，
 * 避免最小窗口宽度下芯片行撑宽内容导致横向裁切。
 */
class ExtensionFlowLayout : public QLayout
{
public:
    /** 构造流式布局。 */
    explicit ExtensionFlowLayout(QWidget* parent = nullptr, int hSpacing = 6, int vSpacing = 6);
    /** 析构并清理未接管项。 */
    ~ExtensionFlowLayout() override;

    /** 追加布局项。 */
    void addItem(QLayoutItem* item) override;
    /** 返回横向间距。 */
    int horizontalSpacing() const;
    /** 返回纵向间距。 */
    int verticalSpacing() const;
    /** 仅支持横向扩展。 */
    Qt::Orientations expandingDirections() const override;
    /** 支持高度随宽度变化。 */
    bool hasHeightForWidth() const override;
    /** 指定宽度下的换行后高度。 */
    int heightForWidth(int width) const override;
    /** 布局项数量。 */
    int count() const override;
    /** 取指定索引布局项。 */
    QLayoutItem* itemAt(int index) const override;
    /** 移除并返回指定索引布局项。 */
    QLayoutItem* takeAt(int index) override;
    /** 最小尺寸（单芯片宽度、单行高度）。 */
    QSize minimumSize() const override;
    /** 推荐尺寸。 */
    QSize sizeHint() const override;
    /** 按可用矩形排列并换行。 */
    void setGeometry(const QRect& rect) override;

private:
    /** 计算/应用布局，testOnly 为 true 时仅返回总高度。 */
    int doLayout(const QRect& rect, bool testOnly) const;

    /** 布局项列表。 */
    QList<QLayoutItem*> m_items;
    /** 横向间距。 */
    int m_hSpacing = 6;
    /** 纵向间距。 */
    int m_vSpacing = 6;
};

/** 列表卡片条目的数据角色（底层 ID 仍使用 Qt::UserRole）。 */
namespace ExtensionCardRole {
/** 标题。 */
constexpr int Title = Qt::UserRole + 1;
/** 副标题（版本/作者等）。 */
constexpr int Subtitle = Qt::UserRole + 2;
/** 第三行（分类/标签等，可为空）。 */
constexpr int Footer = Qt::UserRole + 3;
/** 状态徽标文字（为空不绘制）。 */
constexpr int Badge = Qt::UserRole + 4;
/** 状态徽标色调（success/muted/error/warning/info）。 */
constexpr int BadgeTone = Qt::UserRole + 5;
/** 头像首字母（为空取标题首字符）。 */
constexpr int Initial = Qt::UserRole + 6;
} // namespace ExtensionCardRole

/**
 * 扩展列表卡片委托：绘制圆角卡片、首字母头像、标题/副标题/第三行与状态徽标。
 * 选中态与焦点环均用文字+形状双重表达，不单靠颜色。
 */
class ExtensionCardDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    /** 构造委托。 */
    explicit ExtensionCardDelegate(QObject* parent = nullptr);
    /** 更新配色。 */
    void setColors(const ExtensionUiColors& colors);
    /** 设置行高（px）。 */
    void setRowHeight(int height);

    /** 行尺寸提示。 */
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    /** 绘制卡片。 */
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;

private:
    /** 配色。 */
    ExtensionUiColors m_colors;
    /** 行高。 */
    int m_rowHeight = 60;
};

} // namespace qingmo
