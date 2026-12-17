// QingMo - IR（即时渲染）模式块浮层编辑器实现
#include "ui/irblockeditor.h"

#include "editor/markdownhighlighter.h"

#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QtMath>

namespace qingmo {

namespace {

/** 卡片外侧为阴影与焦点环预留的留白（逻辑像素）。 */
constexpr int kShadowMargin = 6;
/** 卡片内边距（相对 cardRect）：左/右/上/下。 */
constexpr int kPadLeft = 14;
constexpr int kPadRight = 12;
constexpr int kPadTop = 9;
constexpr int kPadBottom = 10;
/** 卡片圆角半径。 */
constexpr qreal kCardRadius = 8.0;
/** 提示标签与编辑区之间的间距。 */
constexpr int kChildSpacing = 6;

/** 选择可用的等宽字体族（按常见桌面发行版优先级）。 */
QString pickMonospaceFamily()
{
    const QStringList candidates = {
        QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"),
        QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"),
        QStringLiteral("Liberation Mono"), QStringLiteral("Noto Sans Mono CJK SC"),
        QStringLiteral("Noto Sans Mono"), QStringLiteral("WenQuanYi Micro Hei Mono"),
        QStringLiteral("Monospace")
    };
    const QStringList families = QFontDatabase().families();
    for (const QString& family : candidates) {
        if (families.contains(family, Qt::CaseInsensitive)) {
            return family;
        }
    }
    return candidates.last();
}

/** 估算一段文本在给定像素宽度下按字符折行后的行数（用于浮层高度计算）。 */
int estimateWrappedLines(const QString& text, const QFontMetricsF& metrics, qreal availableWidth)
{
    const qreal width = qMax<qreal>(48.0, availableWidth);
    const QStringList lines = text.split(QLatin1Char('\n'));
    int total = 0;
    for (const QString& line : lines) {
        if (line.isEmpty()) {
            total += 1;
            continue;
        }
        const qreal advance = metrics.horizontalAdvance(line);
        total += qMax(1, static_cast<int>(qCeil(advance / width)));
    }
    return qMax(1, total);
}

} // namespace

IrBlockEditor::IrBlockEditor(QWidget* parent)
    : QFrame(parent)
    , theme_(makeTheme(ThemeKind::Light))
{
    setObjectName(QStringLiteral("IrBlockEditor"));
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAutoFillBackground(false);
    setAccessibleName(QStringLiteral("编辑 Markdown 源文"));
    setAccessibleDescription(QStringLiteral("Esc 取消并关闭，Ctrl+Enter 提交，Tab 缩进"));

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(kShadowMargin + kPadLeft, kShadowMargin + kPadTop,
                               kShadowMargin + kPadRight, kShadowMargin + kPadBottom);
    layout->setSpacing(kChildSpacing);

    hintLabel_ = new QLabel(this);
    hintLabel_->setObjectName(QStringLiteral("IrBlockEditorHint"));
    hintLabel_->setTextFormat(Qt::PlainText);
    hintLabel_->setTextInteractionFlags(Qt::NoTextInteraction);
    hintLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    layout->addWidget(hintLabel_);

    textEdit_ = new QPlainTextEdit(this);
    textEdit_->setObjectName(QStringLiteral("IrBlockEditorText"));
    textEdit_->setFrameShape(QFrame::NoFrame);
    textEdit_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    textEdit_->setTabChangesFocus(false);
    textEdit_->setAcceptDrops(false);
    textEdit_->setAccessibleName(QStringLiteral("Markdown 源文编辑区"));
    textEdit_->setAccessibleDescription(
        QStringLiteral("编辑当前块的 Markdown 原文，Esc 取消，Ctrl+Enter 提交，Tab 缩进"));
    textEdit_->installEventFilter(this);
    layout->addWidget(textEdit_, 1);

    highlighter_ = new MarkdownHighlighter(textEdit_->document());
    setEditorFontSize(fontPt_);
    setTheme(theme_);
    hide();
}

void IrBlockEditor::setTheme(const Theme& theme)
{
    theme_ = theme;
    if (highlighter_) {
        highlighter_->setTheme(theme_, true);
    }
    applyStyle();
    update();
}

void IrBlockEditor::setEditorFontSize(int pt)
{
    fontPt_ = qBound(7, pt, 32);
    QFont font(pickMonospaceFamily());
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setPointSize(fontPt_);
    if (textEdit_) {
        textEdit_->setFont(font);
    }
    if (highlighter_) {
        highlighter_->setTheme(theme_, true);
    }
}

void IrBlockEditor::applyStyle()
{
    const QColor cardBg = theme_.previewBg.isValid() ? theme_.previewBg : palette().window().color();
    const QColor hintColor
        = ensureContrast(theme_.previewMuted.isValid() ? theme_.previewMuted : theme_.muted, cardBg, 4.5);
    const QColor borderColor = theme_.previewBorder.isValid() ? theme_.previewBorder : theme_.border;
    const QColor editorBg = theme_.editorBg.isValid() ? theme_.editorBg : cardBg;
    const QColor editorFg
        = ensureContrast(theme_.editorText.isValid() ? theme_.editorText : theme_.previewText, editorBg, 4.5);
    const QColor selBg = theme_.editorSelection.isValid() ? theme_.editorSelection : theme_.accent;
    const QColor selFg = contrastRatio(editorFg, selBg) >= 3.0
        ? editorFg
        : (contrastRatio(Qt::white, selBg) >= contrastRatio(QColor(QStringLiteral("#1F2328")), selBg)
               ? QColor(Qt::white)
               : QColor(QStringLiteral("#1F2328")));
    const QColor focusColor
        = ensureContrast(theme_.accent.isValid() ? theme_.accent : theme_.linkColor, cardBg, 3.0);

    if (hintLabel_) {
        hintLabel_->setStyleSheet(
            QStringLiteral("QLabel#IrBlockEditorHint { color: %1; font-size: 9pt; background: transparent; }")
                .arg(hintColor.name()));
    }
    if (textEdit_) {
        const QString family = textEdit_->font().family();
        textEdit_->setStyleSheet(
            QStringLiteral(
                "QPlainTextEdit#IrBlockEditorText {"
                " background-color: %1;"
                " color: %2;"
                " selection-background-color: %3;"
                " selection-color: %4;"
                " border: 1px solid %5;"
                " border-radius: 4px;"
                " padding: 6px 8px;"
                " font-family: '%6';"
                " font-size: %7pt;"
                "}")
                .arg(editorBg.name(), editorFg.name(), selBg.name(), selFg.name(),
                     borderColor.name(), family)
                .arg(fontPt_));
    }
    // 保存聚焦/边框色供 paintEvent 使用（属性避免额外主题状态）。
    setProperty("irFocusColor", focusColor);
    setProperty("irCardBg", cardBg);
    setProperty("irBorderColor", borderColor);
    setProperty("irEditorBg", editorBg);
    setProperty("irEditorFg", editorFg);
}

QRect IrBlockEditor::cardRect() const
{
    return rect().adjusted(kShadowMargin, kShadowMargin, -kShadowMargin, -kShadowMargin);
}

void IrBlockEditor::prepare(const QString& blockKindLabel, int startLine1Based, int lineCount,
                            const QString& text)
{
    kindLabel_ = blockKindLabel;
    const QString lineInfo = lineCount > 1
        ? QStringLiteral("第 %1 行 · %2 行").arg(startLine1Based).arg(lineCount)
        : QStringLiteral("第 %1 行").arg(startLine1Based);
    if (hintLabel_) {
        hintLabel_->setText(QStringLiteral("编辑块 · Esc 取消 · Ctrl+Enter 提交"));
        hintLabel_->setToolTip(QStringLiteral("%1 · %2").arg(blockKindLabel, lineInfo));
    }
    setAccessibleName(QStringLiteral("编辑 Markdown 源文：%1，第 %2 行").arg(blockKindLabel).arg(startLine1Based));
    setAccessibleDescription(QStringLiteral("Esc 取消并关闭且不修改源文，Ctrl+Enter 提交，Tab 缩进"));
    if (textEdit_) {
        QSignalBlocker blocker(textEdit_);
        textEdit_->setPlainText(text);
        QTextCursor cursor = textEdit_->textCursor();
        cursor.movePosition(QTextCursor::End);
        textEdit_->setTextCursor(cursor);
        textEdit_->document()->setModified(false);
        textEdit_->verticalScrollBar()->setValue(0);
    }
}

void IrBlockEditor::focusTextEdit()
{
    if (!textEdit_) {
        return;
    }
    textEdit_->setFocus(Qt::OtherFocusReason);
    QTextCursor cursor = textEdit_->textCursor();
    if (!cursor.hasSelection()) {
        cursor.movePosition(QTextCursor::End);
        textEdit_->setTextCursor(cursor);
    }
    textEdit_->ensureCursorVisible();
}

QString IrBlockEditor::text() const
{
    return textEdit_ ? textEdit_->toPlainText() : QString();
}

void IrBlockEditor::updateGeometryForRect(const QRect& blockRect, const QRect& viewportRect)
{
    if (!textEdit_ || !hintLabel_) {
        return;
    }
    const QFontMetricsF metrics(textEdit_->font());
    const int lineHeight = qMax(12, static_cast<int>(qCeil(metrics.lineSpacing())));
    const int hintHeight = qMax(14, hintLabel_->sizeHint().height());
    const int chromeHeight = 2 * kShadowMargin + kPadTop + kPadBottom + hintHeight + kChildSpacing;

    const int viewW = qMax(200, viewportRect.width());
    const int viewH = qMax(120, viewportRect.height());
    // 卡片本体需完整覆盖目标块矩形，避免原预览文字从卡片左侧/顶部透明阴影留白处露出；
    // 控件尺寸 = 卡片尺寸 + 四周阴影留白。
    const int maxCardWidth = qMax(160, qMax(200, viewW - 8) - 2 * kShadowMargin);
    const int minCardWidth = qMin(300, maxCardWidth);
    const int desiredCardWidth = qMax(blockRect.width(), 420);
    const int cardWidth = qMin(qBound(minCardWidth, desiredCardWidth, maxCardWidth),
                               qMax(120, viewW - 16 - 2 * kShadowMargin));
    const int width = cardWidth + 2 * kShadowMargin;

    // 文本区可用宽度：扣除卡片内边距、编辑框内边距与边框
    const int textAvailWidth = qMax(60, cardWidth - kPadLeft - kPadRight - 18);
    const int wrappedLines = estimateWrappedLines(text(), metrics, textAvailWidth);
    const qreal textPadV = 6.0 * 2.0 + 2.0; // QSS padding 6px 上下 + 1px 边框
    const int visibleLines = qBound(3, wrappedLines + (wrappedLines <= 2 ? 1 : 0), 12);
    const int naturalTextH = static_cast<int>(qCeil(visibleLines * lineHeight + textPadV));
    int maxHeight = qMin(qMax(180, viewH * 7 / 10), qMax(120, viewH - 16));
    maxHeight = qMax(maxHeight, chromeHeight + lineHeight + static_cast<int>(textPadV));
    const int naturalHeight = chromeHeight + naturalTextH;
    const int height = qMin(naturalHeight, maxHeight);
    const int textH = qMax(lineHeight + static_cast<int>(textPadV),
                           height - chromeHeight);
    textEdit_->setFixedHeight(textH);
    resize(width, height);

    const int maxX = qMax(0, viewportRect.width() - width - 8);
    int x = qBound(0, blockRect.left() - kShadowMargin, maxX);
    if (viewportRect.width() >= width + 16) {
        x = qBound(8, blockRect.left() - kShadowMargin, maxX);
    }
    const int maxY = qMax(0, viewportRect.height() - height - 8);
    int y = blockRect.top() - kShadowMargin;
    if (viewportRect.height() >= height + 16) {
        y = qBound(8, y, maxY);
    } else {
        y = qMax(0, qMin(y, maxY));
    }
    move(x, y);
    if (layout()) {
        layout()->activate();
    }
}

void IrBlockEditor::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRectF card(cardRect());
    if (card.width() <= 0.0 || card.height() <= 0.0) {
        return;
    }
    const QColor focusColor = property("irFocusColor").value<QColor>();
    const QColor cardBg = property("irCardBg").value<QColor>();
    const QColor borderColor = property("irBorderColor").value<QColor>();
    const QColor accent = focusColor.isValid() ? focusColor : theme_.accent;

    // 柔和阴影：两层低透明度圆角描边，不使用 QGraphicsDropShadowEffect（避免离屏合成问题）
    const QColor shadowColor = theme_.dark ? QColor(0, 0, 0, 90) : QColor(15, 23, 42, 38);
    painter.setPen(Qt::NoPen);
    for (int i = 3; i >= 1; --i) {
        QColor layer = shadowColor;
        layer.setAlpha(qMax(6, shadowColor.alpha() / (i + 1)));
        painter.setBrush(layer);
        painter.drawRoundedRect(card.adjusted(-i * 0.6, -i * 0.2 + i * 0.8, i * 0.6, i * 0.6 + i * 0.8),
                                kCardRadius + i * 0.6, kCardRadius + i * 0.6);
    }

    // 2px 高对比焦点环（ensureContrast >= 3:1）+ 卡片主体
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(accent, 2.0));
    painter.drawRoundedRect(card.adjusted(-0.5, -0.5, 0.5, 0.5), kCardRadius + 0.5, kCardRadius + 0.5);

    painter.setPen(Qt::NoPen);
    painter.setBrush(cardBg);
    painter.drawRoundedRect(card, kCardRadius, kCardRadius);

    // 1px 内描边
    if (borderColor.isValid()) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(borderColor, 1.0));
        painter.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), kCardRadius - 0.5, kCardRadius - 0.5);
    }

    // 左侧 3px 强调色竖条（非颜色冗余信号：与焦点环共同标示编辑态）
    QPainterPath clip;
    clip.addRoundedRect(card, kCardRadius, kCardRadius);
    painter.save();
    painter.setClipPath(clip);
    painter.setPen(Qt::NoPen);
    painter.setBrush(accent);
    const QRectF bar(card.left() + 1.0, card.top() + 10.0, 3.0, qMax<qreal>(8.0, card.height() - 20.0));
    painter.drawRoundedRect(bar, 1.5, 1.5);
    painter.restore();
}

bool IrBlockEditor::handleEditorKey(QKeyEvent* event)
{
    if (!event) {
        return false;
    }
    const Qt::KeyboardModifiers mods = event->modifiers();
    const int key = event->key();
    if (key == Qt::Key_Escape) {
        emit cancelled();
        event->accept();
        return true;
    }
    if ((key == Qt::Key_Return || key == Qt::Key_Enter)
        && (mods & (Qt::ControlModifier | Qt::MetaModifier))
        && !(mods & Qt::ShiftModifier)) {
        emit commitRequested(text());
        event->accept();
        return true;
    }
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        const bool outdent = key == Qt::Key_Backtab || (mods & Qt::ShiftModifier);
        indentSelection(outdent);
        event->accept();
        return true;
    }
    return false;
}

void IrBlockEditor::keyPressEvent(QKeyEvent* event)
{
    if (handleEditorKey(event)) {
        return;
    }
    QFrame::keyPressEvent(event);
}

bool IrBlockEditor::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == textEdit_ && event->type() == QEvent::KeyPress) {
        if (handleEditorKey(static_cast<QKeyEvent*>(event))) {
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void IrBlockEditor::indentSelection(bool outdent)
{
    if (!textEdit_) {
        return;
    }
    QTextDocument* doc = textEdit_->document();
    QTextCursor cursor = textEdit_->textCursor();
    if (!outdent && !cursor.hasSelection()) {
        cursor.insertText(QStringLiteral("    "));
        textEdit_->setTextCursor(cursor);
        return;
    }
    const int selStart = cursor.selectionStart();
    const int selEnd = cursor.selectionEnd();
    QTextBlock firstBlock = doc->findBlock(selStart);
    QTextBlock lastBlock = cursor.hasSelection() ? doc->findBlock(qMax(selStart, selEnd - 1)) : firstBlock;
    if (!firstBlock.isValid() || !lastBlock.isValid()) {
        return;
    }
    const int firstNumber = firstBlock.blockNumber();
    const int lastNumber = lastBlock.blockNumber();

    QTextCursor edit(doc);
    edit.beginEditBlock();
    for (int number = firstNumber; number <= lastNumber; ++number) {
        QTextBlock block = doc->findBlockByNumber(number);
        if (!block.isValid()) {
            continue;
        }
        QTextCursor lineCursor(block);
        if (outdent) {
            const QString line = block.text();
            int remove = 0;
            if (line.startsWith(QLatin1Char('\t'))) {
                remove = 1;
            } else {
                while (remove < 4 && remove < line.size() && line.at(remove) == QLatin1Char(' ')) {
                    ++remove;
                }
            }
            if (remove > 0) {
                lineCursor.setPosition(block.position());
                lineCursor.setPosition(block.position() + remove, QTextCursor::KeepAnchor);
                lineCursor.removeSelectedText();
            }
        } else {
            lineCursor.setPosition(block.position());
            lineCursor.insertText(QStringLiteral("    "));
        }
    }
    edit.endEditBlock();

    QTextBlock newFirst = doc->findBlockByNumber(firstNumber);
    QTextBlock newLast = doc->findBlockByNumber(lastNumber);
    if (newFirst.isValid() && newLast.isValid()) {
        QTextCursor restored(doc);
        if (cursor.hasSelection()) {
            restored.setPosition(newFirst.position());
            restored.setPosition(newLast.position() + newLast.length(), QTextCursor::KeepAnchor);
        } else {
            const int pos = qMin(doc->characterCount() - 1,
                                 cursor.position() + (outdent ? -1 : 4));
            restored.setPosition(qMax(0, pos));
        }
        textEdit_->setTextCursor(restored);
    }
}

} // namespace qingmo
