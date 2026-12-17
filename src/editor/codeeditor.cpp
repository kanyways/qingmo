// QingMo - 源码编辑器实现
#include "editor/codeeditor.h"

#include "core/htmltomarkdown.h"
#include "editor/tableactions.h"
#include "editor/tableedit.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QTextBlock>
#include <QUrl>
#include <QWheelEvent>

#include <utility>

namespace qingmo {

class LineNumberArea : public QWidget
{
public:
    explicit LineNumberArea(CodeEditor* editor)
        : QWidget(editor)
        , editor_(editor)
    {
    }

    QSize sizeHint() const override
    {
        return QSize(editor_->lineNumberAreaWidth(), 0);
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        editor_->paintLineNumbers(event);
    }

private:
    CodeEditor* editor_ = nullptr;
};

CodeEditor::CodeEditor(QWidget* parent)
    : QPlainTextEdit(parent)
    , theme_(makeTheme(ThemeKind::Light))
{
    lineNumberArea_ = new LineNumberArea(this);

    setFrameShape(QFrame::NoFrame);
    setAcceptDrops(false);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setLineWrapMode(QPlainTextEdit::WidgetWidth);
    setCursorWidth(2);
    document()->setDocumentMargin(10);

    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::updateLineNumberAreaWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::highlightCurrentLine);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        if (typewriterMode_) {
            centerCursor();
        }
    });

    setupWikiLinkCompleter();
    applyEditorFont();
    setTheme(theme_);
    updateLineNumberAreaWidth();
    highlightCurrentLine();
}

void CodeEditor::applyEditorFont()
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    const QStringList families = QFontDatabase().families();
    const QStringList preferred = {QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Code"),
                                   QStringLiteral("Sarasa Mono SC"), QStringLiteral("DejaVu Sans Mono"),
                                   QStringLiteral("Consolas"), QStringLiteral("Menlo")};
    for (const QString& fam : preferred) {
        if (families.contains(fam)) {
            font.setFamily(fam);
            break;
        }
    }
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setPointSize(fontSize_);
    setFont(font);
    if (wikiCompleter_) {
        wikiCompleter_->setFont(font);
    }
    const qreal space = QFontMetricsF(font).horizontalAdvance(QLatin1Char(' '));
    if (space > 0) {
        setTabStopDistance(space * 4.0);
    }
}

void CodeEditor::setWikiLinkProvider(WikiLinkProvider provider)
{
    wikiLinkProvider_ = std::move(provider);
}

void CodeEditor::setWikiLinkCompletionEnabled(bool enabled)
{
    wikiLinkCompletionEnabled_ = enabled;
    if (!enabled) {
        hideWikiLinkCompleter();
    }
}

bool CodeEditor::isWikiLinkCompleterVisible() const
{
    return wikiCompleter_ && wikiCompleter_->isVisible();
}

void CodeEditor::setupWikiLinkCompleter()
{
    wikiCompleter_ = new QListWidget(this);
    wikiCompleter_->setObjectName(QStringLiteral("WikiLinkCompleter"));
    wikiCompleter_->setFocusPolicy(Qt::NoFocus);
    wikiCompleter_->setFrameShape(QFrame::NoFrame);
    wikiCompleter_->setUniformItemSizes(true);
    wikiCompleter_->setSelectionMode(QAbstractItemView::SingleSelection);
    wikiCompleter_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    wikiCompleter_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    wikiCompleter_->setTextElideMode(Qt::ElideRight);
    wikiCompleter_->setAttribute(Qt::WA_StyledBackground, true);
    wikiCompleter_->setAccessibleName(QStringLiteral("Wiki 链接补全"));
    wikiCompleter_->hide();
    connect(wikiCompleter_, &QListWidget::itemClicked, this,
            [this](QListWidgetItem*) { acceptWikiLinkCompletion(); });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        if (wikiCompleter_ && wikiCompleter_->isVisible()) {
            updateWikiLinkCompleter();
        }
    });
}

void CodeEditor::applyWikiCompleterTheme()
{
    if (!wikiCompleter_) {
        return;
    }
    const QColor bg = theme_.panelBg.isValid() ? theme_.panelBg : theme_.windowBg;
    const QColor fg = theme_.editorText.isValid() ? theme_.editorText : theme_.text;
    const QColor border = theme_.border.isValid() ? theme_.border : theme_.muted;
    const QColor selBg = theme_.selection.isValid() ? theme_.selection : theme_.accent;
    QColor selFg = fg;
    if (contrastRatio(selFg, selBg) < 3.0) {
        selFg = theme_.dark ? QColor(QStringLiteral("#ffffff")) : QColor(QStringLiteral("#111111"));
    }
    const QColor hover = theme_.hover.isValid() ? theme_.hover : bg;
    QString qss;
    qss += QStringLiteral(
               "QListWidget#WikiLinkCompleter { background-color: %1; color: %2; border: 1px solid %3; "
               "border-radius: 8px; padding: 4px; outline: 0; }")
               .arg(bg.name(), fg.name(), border.name());
    qss += QStringLiteral(
               "QListWidget#WikiLinkCompleter::item { padding: 4px 10px; border-radius: 5px; }");
    qss += QStringLiteral(
               "QListWidget#WikiLinkCompleter::item:hover { background-color: %1; color: %2; }")
               .arg(hover.name(), fg.name());
    qss += QStringLiteral(
               "QListWidget#WikiLinkCompleter::item:selected { background-color: %1; color: %2; }")
               .arg(selBg.name(), selFg.name());
    wikiCompleter_->setStyleSheet(qss);
    wikiCompleter_->viewport()->update();
}

void CodeEditor::setTheme(const Theme& theme)
{
    theme_ = theme;
    QPalette pal = palette();
    pal.setColor(QPalette::Base, theme_.editorBg);
    pal.setColor(QPalette::Text, theme_.editorText);
    pal.setColor(QPalette::Highlight, theme_.editorSelection);
    pal.setColor(QPalette::HighlightedText, theme_.editorText);
    pal.setColor(QPalette::PlaceholderText, theme_.muted);
    setPalette(pal);
    highlightCurrentLine();
    if (lineNumberArea_) {
        lineNumberArea_->update();
    }
    applyWikiCompleterTheme();
    viewport()->update();
}

void CodeEditor::setEditorFontSize(int pt)
{
    fontSize_ = qBound(7, pt, 40);
    applyEditorFont();
    updateLineNumberAreaWidth();
    viewport()->update();
}

void CodeEditor::setLineWrapEnabled(bool enabled)
{
    setLineWrapMode(enabled ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
}

bool CodeEditor::lineWrapEnabled() const
{
    return lineWrapMode() != QPlainTextEdit::NoWrap;
}

void CodeEditor::setTypewriterMode(bool enabled)
{
    typewriterMode_ = enabled;
}

int CodeEditor::lineNumberAreaWidth() const
{
    if (!showLineNumbers_) {
        return 0;
    }
    int digits = 2;
    int max = qMax(1, blockCount());
    while (max >= 100) {
        max /= 10;
        ++digits;
    }
    return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

void CodeEditor::updateLineNumberAreaWidth()
{
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
}

void CodeEditor::updateLineNumberArea(const QRect& rect, int dy)
{
    if (!lineNumberArea_) {
        return;
    }
    if (dy) {
        lineNumberArea_->scroll(0, dy);
    } else {
        lineNumberArea_->update(0, rect.y(), lineNumberArea_->width(), rect.height());
    }
    if (rect.contains(viewport()->rect())) {
        updateLineNumberAreaWidth();
    }
}

void CodeEditor::resizeEvent(QResizeEvent* event)
{
    QPlainTextEdit::resizeEvent(event);
    const QRect cr = contentsRect();
    lineNumberArea_->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
}

void CodeEditor::paintLineNumbers(QPaintEvent* event)
{
    QPainter painter(lineNumberArea_);
    painter.fillRect(event->rect(), theme_.lineNumberBg);

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int currentLine = textCursor().blockNumber();
    painter.setFont(font());

    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const QString number = QString::number(blockNumber + 1);
            painter.setPen(blockNumber == currentLine ? theme_.lineNumberCurrent : theme_.lineNumberText);
            painter.drawText(0, top, lineNumberArea_->width() - 7, fontMetrics().height(),
                             Qt::AlignRight | Qt::AlignVCenter, number);
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
}

void CodeEditor::highlightCurrentLine()
{
    QList<QTextEdit::ExtraSelection> selections;
    if (!isReadOnly()) {
        QTextEdit::ExtraSelection sel;
        sel.format.setBackground(theme_.currentLine);
        sel.format.setProperty(QTextFormat::FullWidthSelection, true);
        sel.cursor = textCursor();
        sel.cursor.clearSelection();
        selections.append(sel);
    }
    setExtraSelections(selections);
    if (lineNumberArea_) {
        lineNumberArea_->update();
    }
}

void CodeEditor::indentSelection(bool outdent)
{
    QTextCursor cur = textCursor();
    QTextDocument* doc = document();

    if (!cur.hasSelection()) {
        if (outdent) {
            const int pos = cur.position();
            QTextBlock block = cur.block();
            const int lineStart = block.position();
            const QString lineText = block.text();
            int remove = 0;
            if (pos > lineStart) {
                while (remove < 4 && lineStart + remove < pos && lineText.at(remove) == QLatin1Char(' ')) {
                    ++remove;
                }
                if (remove > 0) {
                    cur.setPosition(pos - remove);
                    cur.setPosition(pos, QTextCursor::KeepAnchor);
                    cur.removeSelectedText();
                    setTextCursor(cur);
                }
            }
        } else {
            const int col = cur.positionInBlock();
            const int spaces = 4 - (col % 4);
            cur.insertText(QString(spaces, QLatin1Char(' ')));
            setTextCursor(cur);
        }
        return;
    }

    const int selStart = cur.selectionStart();
    const int selEnd = cur.selectionEnd();
    QTextBlock first = doc->findBlock(selStart);
    QTextBlock last = doc->findBlock(selEnd);
    if (selEnd > selStart && last.position() == selEnd && last != first) {
        last = last.previous();
    }

    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        QTextCursor c(b);
        if (outdent) {
            const QString t = b.text();
            int remove = 0;
            if (t.startsWith(QLatin1Char('\t'))) {
                remove = 1;
            } else {
                while (remove < 4 && remove < t.size() && t.at(remove) == QLatin1Char(' ')) {
                    ++remove;
                }
            }
            if (remove > 0) {
                c.setPosition(b.position() + remove, QTextCursor::KeepAnchor);
                c.removeSelectedText();
            }
        } else {
            c.insertText(QStringLiteral("    "));
        }
        if (b == last) {
            break;
        }
    }
    edit.endEditBlock();

    // 重新选中受影响的行范围
    QTextCursor nc(doc);
    const QTextBlock newFirst = doc->findBlock(first.position());
    QTextBlock newLast = doc->findBlock(qMin(selEnd + (outdent ? 0 : 4 * (last.blockNumber() - first.blockNumber() + 1)),
                                             doc->characterCount() - 1));
    if (!newLast.isValid()) {
        newLast = doc->lastBlock();
    }
    nc.setPosition(newFirst.position());
    nc.setPosition(newLast.position() + newLast.length() - 1, QTextCursor::KeepAnchor);
    setTextCursor(nc);
}

bool CodeEditor::handleListContinuation()
{
    QTextCursor cur = textCursor();
    if (cur.hasSelection()) {
        return false;
    }
    const QTextBlock block = cur.block();
    const QString line = block.text();
    const int pos = cur.positionInBlock();
    static const QRegularExpression listRe(
        QStringLiteral("^(\\s*)([-*+]|(\\d+)([.)]))(\\s+)(\\[[ xX]\\]\\s+)?"));
    const QRegularExpressionMatch m = listRe.match(line);
    if (!m.hasMatch()) {
        return false;
    }
    const int markerLen = m.capturedLength();
    if (pos < markerLen) {
        return false;
    }
    const QString indent = m.captured(1);
    const QString marker = m.captured(2);
    const QString number = m.captured(3);
    const QString delimiter = m.captured(4);
    const QString spacing = m.captured(5);
    const QString task = m.captured(6);

    const bool emptyItem = line.mid(markerLen).trimmed().isEmpty();
    if (emptyItem) {
        // 空列表项上回车：退出列表（去掉前缀并新起空行）
        QTextCursor edit(block);
        edit.setPosition(block.position());
        edit.setPosition(block.position() + markerLen, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        QTextCursor c = textCursor();
        c.movePosition(QTextCursor::EndOfBlock);
        c.insertText(QStringLiteral("\n"));
        setTextCursor(c);
        return true;
    }

    QString nextMarker = marker;
    if (!number.isEmpty()) {
        nextMarker = QString::number(number.toInt() + 1) + delimiter;
    }
    const QString nextTask = task.isEmpty() ? QString() : QStringLiteral("[ ] ");
    const QString prefix = indent + nextMarker + spacing + nextTask;

    QTextCursor c = textCursor();
    c.beginEditBlock();
    c.insertText(QStringLiteral("\n") + prefix);
    c.endEditBlock();
    setTextCursor(c);
    return true;
}

bool CodeEditor::currentWikiLinkTrigger(QString* prefix, int* startPos) const
{
    if (!wikiLinkCompletionEnabled_ || composing_ || isReadOnly()) {
        return false;
    }
    const QTextCursor cursor = textCursor();
    if (cursor.hasSelection()) {
        return false;
    }
    const QTextBlock block = cursor.block();
    const QString text = block.text();
    const int pos = cursor.positionInBlock();
    if (pos <= 0 || pos > text.size()) {
        return false;
    }
    const int open = text.lastIndexOf(QStringLiteral("[["), pos - 1);
    if (open < 0) {
        return false;
    }
    if (open > 0 && text.at(open - 1) == QLatin1Char('\\')) {
        return false;
    }
    // 已有完整 [[...]]（光标在其后或内部）不弹
    if (text.indexOf(QStringLiteral("]]"), open + 2) >= 0) {
        return false;
    }
    const QString candidate = text.mid(open + 2, pos - (open + 2));
    if (candidate.contains(QLatin1Char('[')) || candidate.contains(QLatin1Char(']'))
        || candidate.contains(QLatin1Char('\n'))) {
        return false;
    }
    // 行内代码反引号奇数个时视为代码内，不触发补全
    int backticks = 0;
    for (int i = 0; i < open; ++i) {
        if (text.at(i) == QLatin1Char('`')) {
            ++backticks;
        }
    }
    if (backticks % 2 == 1) {
        return false;
    }
    if (prefix) {
        *prefix = candidate;
    }
    if (startPos) {
        *startPos = block.position() + open;
    }
    return true;
}

void CodeEditor::hideWikiLinkCompleter()
{
    if (wikiCompleter_ && wikiCompleter_->isVisible()) {
        wikiCompleter_->hide();
    }
    wikiTriggerStart_ = -1;
}

void CodeEditor::moveWikiLinkSelection(int delta)
{
    if (!wikiCompleter_ || wikiCompleter_->count() == 0) {
        return;
    }
    int row = wikiCompleter_->currentRow();
    if (row < 0) {
        row = 0;
    }
    int next = row + delta;
    if (next < 0) {
        next = wikiCompleter_->count() - 1;
    } else if (next >= wikiCompleter_->count()) {
        next = 0;
    }
    wikiCompleter_->setCurrentRow(next);
    if (QListWidgetItem* item = wikiCompleter_->item(next)) {
        wikiCompleter_->scrollToItem(item);
    }
}

void CodeEditor::updateWikiLinkCompleter()
{
    if (!wikiCompleter_) {
        return;
    }
    QString prefix;
    int startPos = -1;
    if (!wikiLinkProvider_ || !currentWikiLinkTrigger(&prefix, &startPos)) {
        hideWikiLinkCompleter();
        return;
    }
    const QStringList all = wikiLinkProvider_();
    QStringList filtered;
    QSet<QString> seen;
    filtered.reserve(qMin(all.size(), 50));
    for (const QString& raw : all) {
        const QString name = raw.trimmed();
        if (name.isEmpty() || seen.contains(name)) {
            continue;
        }
        if (prefix.isEmpty() || name.startsWith(prefix, Qt::CaseInsensitive)) {
            seen.insert(name);
            filtered.append(name);
            if (filtered.size() >= 50) {
                break;
            }
        }
    }
    if (filtered.isEmpty()) {
        hideWikiLinkCompleter();
        return;
    }
    const int itemHeight = qMax(30, fontMetrics().height() + 16);
    wikiCompleter_->clear();
    const QFontMetrics fm(wikiCompleter_->font());
    int maxTextWidth = 0;
    for (const QString& name : filtered) {
        QListWidgetItem* item = new QListWidgetItem(name);
        item->setSizeHint(QSize(0, itemHeight));
        wikiCompleter_->addItem(item);
        maxTextWidth = qMax(maxTextWidth, fm.horizontalAdvance(name));
    }
    wikiCompleter_->setCurrentRow(0);
    wikiTriggerStart_ = startPos;

    const QRect cursorRectInView = cursorRect();
    const QPoint anchor = viewport()->mapTo(this, cursorRectInView.bottomLeft());
    const QPoint topAnchor = viewport()->mapTo(this, cursorRectInView.topLeft());
    const int maxPopupWidth = qMax(140, width() - 12);
    const int popupWidth = qBound(180, maxTextWidth + 42, maxPopupWidth);
    const int rows = qMin(filtered.size(), 10);
    const int popupHeight = rows * itemHeight + 14;
    int x = qBound(4, anchor.x(), qMax(4, width() - popupWidth - 4));
    int y = anchor.y() + 4;
    if (y + popupHeight > height() - 4) {
        y = qMax(4, topAnchor.y() - popupHeight - 4);
    }
    if (y + popupHeight > height() - 4) {
        y = qMax(4, height() - popupHeight - 4);
    }
    wikiCompleter_->setVerticalScrollBarPolicy(
        rows < filtered.size() ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    wikiCompleter_->setGeometry(x, y, popupWidth, popupHeight);
    wikiCompleter_->raise();
    wikiCompleter_->show();
}

void CodeEditor::acceptWikiLinkCompletion()
{
    if (!wikiCompleter_ || wikiCompleter_->currentItem() == nullptr) {
        hideWikiLinkCompleter();
        return;
    }
    const QString name = wikiCompleter_->currentItem()->text();
    int start = wikiTriggerStart_;
    if (start < 0) {
        QString prefix;
        int computed = -1;
        if (!currentWikiLinkTrigger(&prefix, &computed)) {
            hideWikiLinkCompleter();
            return;
        }
        start = computed;
    }
    const QTextCursor current = textCursor();
    if (start < 0 || start > current.position()) {
        hideWikiLinkCompleter();
        return;
    }
    QTextCursor edit(document());
    edit.beginEditBlock();
    edit.setPosition(start);
    edit.setPosition(current.position(), QTextCursor::KeepAnchor);
    edit.insertText(name + QStringLiteral("]]"));
    edit.endEditBlock();
    setTextCursor(edit);
    ensureCursorVisible();
    hideWikiLinkCompleter();
}

void CodeEditor::keyPressEvent(QKeyEvent* event)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    if (wikiCompleter_ && wikiCompleter_->isVisible()) {
        const bool noExtraMods = !(modifiers & (Qt::ControlModifier | Qt::AltModifier
                                                 | Qt::MetaModifier | Qt::ShiftModifier));
        if (event->key() == Qt::Key_Up) {
            moveWikiLinkSelection(-1);
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Down) {
            moveWikiLinkSelection(1);
            event->accept();
            return;
        }
        if (noExtraMods
            && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter
                || event->key() == Qt::Key_Tab)) {
            acceptWikiLinkCompletion();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Escape) {
            hideWikiLinkCompleter();
            event->accept();
            return;
        }
    }
    // 显式粘贴为纯文本：绕过 HTML 转 Markdown。
    if (event->key() == Qt::Key_V && (modifiers & Qt::ControlModifier)
        && (modifiers & Qt::ShiftModifier)
        && !(modifiers & (Qt::AltModifier | Qt::MetaModifier))) {
        pastePlainText();
        return;
    }

    // Ctrl+V 粘贴图片（剪贴板只有图片、没有文本时交给上层保存并插入链接）
    if (event->matches(QKeySequence::Paste) || (event->key() == Qt::Key_V
                                                 && (modifiers & Qt::ControlModifier))) {
        const QMimeData* mime = QApplication::clipboard() ? QApplication::clipboard()->mimeData() : nullptr;
        if (mime && mime->hasImage() && !mime->hasText()) {
            const QImage image = qvariant_cast<QImage>(mime->imageData());
            if (!image.isNull()) {
                emit imagePasted(image);
                return;
            }
        }
    }

    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && !(modifiers & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        if (handleListContinuation()) {
            return;
        }
    }

    const bool plainModifiers = !(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    const bool tabForward = event->key() == Qt::Key_Tab && plainModifiers;
    const bool backtab = event->key() == Qt::Key_Backtab
                         || (event->key() == Qt::Key_Tab && (modifiers & Qt::ShiftModifier) && plainModifiers);
    if (tabForward || backtab) {
        // 表格内 Tab / Shift+Tab 优先用于单元格导航；表格外保持原有缩进行为。
        QTextCursor cursor = textCursor();
        if (isCursorInTable(cursor)) {
            if (navigateTableCell(cursor, backtab, !isReadOnly())) {
                setTextCursor(cursor);
                ensureCursorVisible();
                return;
            }
        }
        if (backtab) {
            indentSelection(true);
            return;
        }
        if (textCursor().hasSelection()) {
            indentSelection(false);
        } else {
            const int col = textCursor().positionInBlock();
            insertPlainText(QString(4 - (col % 4), QLatin1Char(' ')));
        }
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
    if (composing_) {
        hideWikiLinkCompleter();
        return;
    }
    const bool printable = !event->text().isEmpty() && event->text().at(0).isPrint();
    if (printable || event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete) {
        updateWikiLinkCompleter();
    }
}

void CodeEditor::pastePlainText()
{
    const QMimeData* mime = QApplication::clipboard() ? QApplication::clipboard()->mimeData() : nullptr;
    if (!mime || !mime->hasText()) {
        return;
    }
    hideWikiLinkCompleter();
    QMimeData plain;
    plain.setText(mime->text());
    QPlainTextEdit::insertFromMimeData(&plain);
}

bool CodeEditor::canInsertFromMimeData(const QMimeData* source) const
{
    if (source && source->hasHtml() && !source->html().trimmed().isEmpty()) {
        return true;
    }
    return QPlainTextEdit::canInsertFromMimeData(source);
}

void CodeEditor::insertFromMimeData(const QMimeData* source)
{
    if (!source) {
        return;
    }
    if (source->hasHtml()) {
        const QString html = source->html();
        if (!html.trimmed().isEmpty()) {
            const QString plain = source->hasText() ? source->text() : QString();
            const QString markdown = htmlToMarkdown(html, plain);
            if (!markdown.isEmpty()) {
                QTextCursor cursor = textCursor();
                cursor.beginEditBlock();
                cursor.insertText(markdown);
                cursor.endEditBlock();
                setTextCursor(cursor);
                ensureCursorVisible();
                return;
            }
        }
    }
    hideWikiLinkCompleter();
    QPlainTextEdit::insertFromMimeData(source);
}

void CodeEditor::focusOutEvent(QFocusEvent* event)
{
    QPlainTextEdit::focusOutEvent(event);
    hideWikiLinkCompleter();
}

void CodeEditor::inputMethodEvent(QInputMethodEvent* event)
{
    const bool hadComposing = composing_;
    composing_ = event && !event->preeditString().isEmpty();
    if (composing_) {
        hideWikiLinkCompleter();
    }
    QPlainTextEdit::inputMethodEvent(event);
    if (composing_) {
        hideWikiLinkCompleter();
        return;
    }
    if (hadComposing || (event && !event->commitString().isEmpty())) {
        updateWikiLinkCompleter();
    }
}

void CodeEditor::contextMenuEvent(QContextMenuEvent* event)
{
    QMenu* menu = createStandardContextMenu();
    if (!menu) {
        QPlainTextEdit::contextMenuEvent(event);
        return;
    }
    const QMimeData* mime = QApplication::clipboard() ? QApplication::clipboard()->mimeData() : nullptr;
    QAction* pastePlain = menu->addAction(QStringLiteral("粘贴为纯文本"));
    pastePlain->setObjectName(QStringLiteral("PastePlainTextAction"));
    pastePlain->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+V")));
    pastePlain->setEnabled(mime && mime->hasText());
    connect(pastePlain, &QAction::triggered, this, [this]() { pastePlainText(); });

    menu->addSeparator();
    QMenu* tableMenu = menu->addMenu(QStringLiteral("表格"));
    tableMenu->setObjectName(QStringLiteral("EditorTableContextMenu"));
    const QTextCursor current = textCursor();
    const TableCursorPosition tablePos = locateCursorInTable(current);
    const QColor iconColor = theme_.text;
    auto addCommand = [&](TableCommand command) {
        QAction* action = tableMenu->addAction(makeTableCommandIcon(command, iconColor),
                                               tableCommandText(command));
        action->setObjectName(QStringLiteral("ContextTableAction_%1").arg(static_cast<int>(command)));
        action->setToolTip(tableCommandToolTip(command));
        action->setStatusTip(tableCommandStatusTip(command));
        action->setEnabled(isTableCommandEnabled(current, command));
        if (command == TableCommand::AlignDefault || command == TableCommand::AlignLeft
            || command == TableCommand::AlignCenter || command == TableCommand::AlignRight) {
            action->setCheckable(true);
            TableAlignment wanted = TableAlignment::Default;
            if (command == TableCommand::AlignLeft) {
                wanted = TableAlignment::Left;
            } else if (command == TableCommand::AlignCenter) {
                wanted = TableAlignment::Center;
            } else if (command == TableCommand::AlignRight) {
                wanted = TableAlignment::Right;
            }
            action->setChecked(tablePos.inTable && tablePos.alignment == wanted);
        }
        connect(action, &QAction::triggered, this, [this, command]() {
            QTextCursor cursor = textCursor();
            QString error;
            if (!applyTableCommand(cursor, command, &error)) {
                emit statusMessage(error.isEmpty() ? QStringLiteral("表格操作失败") : error);
                return;
            }
            setTextCursor(cursor);
            ensureCursorVisible();
            setFocus();
        });
        return action;
    };
    addCommand(TableCommand::InsertTable);
    tableMenu->addSeparator();
    addCommand(TableCommand::InsertRowAbove);
    addCommand(TableCommand::InsertRowBelow);
    addCommand(TableCommand::DeleteRow);
    tableMenu->addSeparator();
    addCommand(TableCommand::InsertColumnLeft);
    addCommand(TableCommand::InsertColumnRight);
    addCommand(TableCommand::DeleteColumn);
    tableMenu->addSeparator();
    addCommand(TableCommand::AlignLeft);
    addCommand(TableCommand::AlignCenter);
    addCommand(TableCommand::AlignRight);
    addCommand(TableCommand::AlignDefault);
    tableMenu->addSeparator();
    addCommand(TableCommand::FormatTable);

    menu->exec(event->globalPos());
    delete menu;
    event->accept();
}

void CodeEditor::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            emit zoomRequested(delta > 0 ? 1 : -1);
        }
        event->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(event);
}

void CodeEditor::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    QPlainTextEdit::dragEnterEvent(event);
}

void CodeEditor::dropEvent(QDropEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        QStringList paths;
        const QList<QUrl> urls = event->mimeData()->urls();
        for (const QUrl& url : urls) {
            if (url.isLocalFile()) {
                paths.append(url.toLocalFile());
            }
        }
        if (!paths.isEmpty()) {
            event->acceptProposedAction();
            emit filesDropped(paths);
            return;
        }
    }
    QPlainTextEdit::dropEvent(event);
}

} // namespace qingmo
