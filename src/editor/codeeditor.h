// QingMo - 源码编辑器（行号、当前行、缩进、拖入文件、缩放）
#pragma once

#include "theme.h"

#include <QImage>
#include <QPlainTextEdit>
#include <QStringList>

#include <functional>

class QContextMenuEvent;
class QFocusEvent;
class QInputMethodEvent;
class QListWidget;
class QMimeData;

namespace qingmo {

class LineNumberArea;

class CodeEditor : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit CodeEditor(QWidget* parent = nullptr);

    void setTheme(const Theme& theme);
    const Theme& theme() const { return theme_; }

    void setEditorFontSize(int pt);
    int editorFontSize() const { return fontSize_; }
    void setLineWrapEnabled(bool enabled);
    bool lineWrapEnabled() const;

    /** 打字机模式：光标移动时让当前行保持在视口垂直居中。 */
    void setTypewriterMode(bool enabled);
    bool isTypewriterMode() const { return typewriterMode_; }

    /** 行号区域（供 LineNumberArea 绘制调用）。 */
    void paintLineNumbers(QPaintEvent* event);
    int lineNumberAreaWidth() const;

    /** Wiki 补全候选提供回调：返回当前工作区可补全的笔记标题/文件名列表。 */
    using WikiLinkProvider = std::function<QStringList()>;
    /** 设置 Wiki 补全数据源（空回调表示无工作区候选，不弹窗）。 */
    void setWikiLinkProvider(WikiLinkProvider provider);
    WikiLinkProvider wikiLinkProvider() const { return wikiLinkProvider_; }
    /** 启用/禁用 [[ wiki 链接自动补全（默认启用）。 */
    void setWikiLinkCompletionEnabled(bool enabled);
    bool isWikiLinkCompletionEnabled() const { return wikiLinkCompletionEnabled_; }
    /** 补全弹窗是否可见。 */
    bool isWikiLinkCompleterVisible() const;
    /** 补全弹窗控件（objectName WikiLinkCompleter）；未初始化时为空。 */
    QListWidget* wikiLinkCompleter() const { return wikiCompleter_; }

signals:
    /** 拖入本地文件时发出。 */
    void filesDropped(const QStringList& paths);
    /** Ctrl+滚轮缩放请求（+1 放大 / -1 缩小）。 */
    void zoomRequested(int delta);
    /** 剪贴板中粘贴了图片（无文本时）。 */
    void imagePasted(const QImage& image);
    /** 表格等编辑器操作提示（成功失败原因）。 */
    void statusMessage(const QString& message);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    bool canInsertFromMimeData(const QMimeData* source) const override;
    void insertFromMimeData(const QMimeData* source) override;

private slots:
    void updateLineNumberAreaWidth();
    void updateLineNumberArea(const QRect& rect, int dy);
    void highlightCurrentLine();

private:
    void applyEditorFont();
    void indentSelection(bool outdent);
    bool handleListContinuation();
    /** 显式粘贴为纯文本（绕过 HTML 转 Markdown，Ctrl+Shift+V）。 */
    void pastePlainText();
    /** 初始化/配置 wiki 补全弹窗（构造时调用）。 */
    void setupWikiLinkCompleter();
    /** 应用主题样式到补全弹窗。 */
    void applyWikiCompleterTheme();
    /** 解析光标前未闭合的 [[ 前缀与起始位置；不满足条件返回 false。 */
    bool currentWikiLinkTrigger(QString* prefix, int* startPos) const;
    /** 按当前光标/文本刷新补全候选与弹窗位置。 */
    void updateWikiLinkCompleter();
    /** 隐藏补全弹窗并清理触发状态。 */
    void hideWikiLinkCompleter();
    /** 接受当前选中候选，插入 名称]]。 */
    void acceptWikiLinkCompletion();
    /** 上下移动补全列表选中项。 */
    void moveWikiLinkSelection(int delta);

    LineNumberArea* lineNumberArea_ = nullptr;
    QListWidget* wikiCompleter_ = nullptr;
    WikiLinkProvider wikiLinkProvider_;
    bool wikiLinkCompletionEnabled_ = true;
    int wikiTriggerStart_ = -1;
    bool composing_ = false;
    Theme theme_;
    int fontSize_ = 11;
    bool showLineNumbers_ = true;
    bool typewriterMode_ = false;
};

} // namespace qingmo
