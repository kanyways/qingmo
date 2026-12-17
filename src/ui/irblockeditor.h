// QingMo - IR（即时渲染）模式块浮层编辑器
//
// 在预览视口上方浮出圆角卡片，编辑目标 SourceBlock 的原始 Markdown 源文。
// 浮层只做本地缓冲：Esc 发出 cancelled() 丢弃缓冲，Ctrl+Enter 发出 commitRequested(text)，
// 由 DocumentTab 负责快照校验与单次最小范围写回。
#pragma once

#include "theme.h"

#include <QFrame>
#include <QString>

class QLabel;
class QPlainTextEdit;

namespace qingmo {

class MarkdownHighlighter;

/**
 * IR 块浮层编辑器。
 *
 * 组成：顶部提示标签（objectName IrBlockEditorHint，显示块类型/行号与快捷键提示）+
 * 等宽 Markdown 文本编辑器（objectName IrBlockEditorText，带独立语法高亮与本地撤销栈）。
 * 视觉全部由 Theme 语义 token 生成，不依赖主题全局 QSS；支持亮/暗主题与高对比度焦点环。
 */
class IrBlockEditor : public QFrame
{
    Q_OBJECT

public:
    /** 构造空浮层（默认隐藏，由 DocumentTab 控制显示）。 */
    explicit IrBlockEditor(QWidget* parent = nullptr);

    /** 析构：释放子控件由 Qt 负责。 */
    ~IrBlockEditor() override = default;

    /** 应用主题 token（配色/边框/焦点环/文本编辑区样式）。 */
    void setTheme(const Theme& theme);

    /** 当前主题（只读）。 */
    const Theme& theme() const { return theme_; }

    /** 设置等宽字体字号（pt），与主编辑区字号保持协调。 */
    void setEditorFontSize(int pt);

    /** 当前浮层编辑器字号（pt）。 */
    int editorFontSize() const { return fontPt_; }

    /**
     * 准备显示目标块：写入提示文案、无障碍标签并重置本地编辑缓冲。
     * @param blockKindLabel 块类型中文名（如「段落」「标题」）。
     * @param startLine1Based 块首行号（1 起始，仅展示用）。
     * @param lineCount 块行数。
     * @param text 目标块原始 Markdown 文本。
     */
    void prepare(const QString& blockKindLabel, int startLine1Based, int lineCount,
                 const QString& text);

    /**
     * 按目标预览块矩形与预览视口矩形计算并应用浮层几何（覆盖在块区域附近）。
     * 宽度限制在 [300, 视口宽-24]；高度随内容增长，最多占视口 70%，过长时内部滚动。
     * @param blockRect 目标块在预览视口中的矩形（逻辑像素）。
     * @param viewportRect 预览视口矩形。
     */
    void updateGeometryForRect(const QRect& blockRect, const QRect& viewportRect);

    /** 当前浮层编辑器中的 Markdown 文本。 */
    QString text() const;

    /** 内部文本编辑器指针（供测试与无障碍检查）。 */
    QPlainTextEdit* textEdit() const { return textEdit_; }

    /** 顶部提示标签指针（供测试检查）。 */
    QLabel* hintLabel() const { return hintLabel_; }

    /** 卡片主体矩形（不含阴影/焦点环留白）。 */
    QRect cardRect() const;

    /** 让内部文本编辑器取得焦点并把光标放到末尾。 */
    void focusTextEdit();

signals:
    /** 用户按下 Ctrl+Enter（或 Cmd+Enter）：请求提交当前文本。 */
    void commitRequested(const QString& text);

    /** 用户按下 Esc：请求取消并丢弃缓冲。 */
    void cancelled();

protected:
    /** 绘制圆角卡片、柔和阴影、焦点环与左侧强调竖条。 */
    void paintEvent(QPaintEvent* event) override;

    /** 浮层自身获得焦点时的 Esc/Ctrl+Enter/Tab 处理。 */
    void keyPressEvent(QKeyEvent* event) override;

    /** 拦截内部文本编辑器的 Esc/Ctrl+Enter/Tab 键。 */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /** 按当前主题刷新子控件字体与局部样式表。 */
    void applyStyle();

    /** 对当前行/选区缩进或反缩进 4 空格。 */
    void indentSelection(bool outdent);

    /** 处理 Esc/Ctrl+Enter/Tab；返回 true 表示已消费。 */
    bool handleEditorKey(QKeyEvent* event);

    QLabel* hintLabel_ = nullptr;          ///< 顶部提示标签
    QPlainTextEdit* textEdit_ = nullptr;   ///< 等宽 Markdown 编辑器
    MarkdownHighlighter* highlighter_ = nullptr; ///< 浮层独立 Markdown 高亮器
    Theme theme_;                          ///< 当前主题
    int fontPt_ = 11;                      ///< 当前字号
    QString kindLabel_;                    ///< 当前块类型中文名
};

} // namespace qingmo
