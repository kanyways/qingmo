// QingMo - 查找替换栏实现
#include "editor/findreplacebar.h"

#include <QCheckBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVector>

namespace qingmo {

FindReplaceBar::FindReplaceBar(QPlainTextEdit* editor, QWidget* parent)
    : QWidget(parent)
    , editor_(editor)
{
    setObjectName(QStringLiteral("FindBar"));
    setAutoFillBackground(true);

    QVBoxLayout* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(8, 4, 8, 4);
    rootLayout->setSpacing(4);

    // 第一行：查找输入框 + 导航/关闭按钮
    QHBoxLayout* findLayout = new QHBoxLayout();
    findLayout->setContentsMargins(0, 0, 0, 0);
    findLayout->setSpacing(4);

    findEdit_ = new QLineEdit(this);
    findEdit_->setObjectName(QStringLiteral("FindEdit"));
    findEdit_->setPlaceholderText(QStringLiteral("查找…"));
    findEdit_->setClearButtonEnabled(true);
    findEdit_->setMinimumWidth(56);
    findEdit_->installEventFilter(this);

    prevBtn_ = new QToolButton(this);
    prevBtn_->setObjectName(QStringLiteral("FindPrevButton"));
    // 窄分栏（640px 最小窗口）下用箭头图标按钮替代宽文字按钮，给输入框留出可用宽度
    prevBtn_->setText(QStringLiteral("↑"));
    prevBtn_->setFixedWidth(26);
    prevBtn_->setToolTip(QStringLiteral("上一个 (Shift+Enter)"));
    prevBtn_->setAccessibleName(QStringLiteral("上一个"));

    nextBtn_ = new QToolButton(this);
    nextBtn_->setObjectName(QStringLiteral("FindNextButton"));
    nextBtn_->setText(QStringLiteral("↓"));
    nextBtn_->setFixedWidth(26);
    nextBtn_->setToolTip(QStringLiteral("下一个 (Enter)"));
    nextBtn_->setAccessibleName(QStringLiteral("下一个"));

    closeBtn_ = new QToolButton(this);
    closeBtn_->setObjectName(QStringLiteral("FindCloseButton"));
    closeBtn_->setText(QStringLiteral("×"));
    closeBtn_->setFixedWidth(26);
    closeBtn_->setToolTip(QStringLiteral("关闭查找 (Esc)"));
    closeBtn_->setAccessibleName(QStringLiteral("关闭查找"));

    findLayout->addWidget(findEdit_, 1);
    findLayout->addWidget(prevBtn_);
    findLayout->addWidget(nextBtn_);
    findLayout->addWidget(closeBtn_);
    rootLayout->addLayout(findLayout);

    // 第二行：替换输入框 + 替换按钮（可隐藏）
    replaceRow_ = new QWidget(this);
    replaceRow_->setObjectName(QStringLiteral("ReplaceRow"));
    QHBoxLayout* replaceLayout = new QHBoxLayout(replaceRow_);
    replaceLayout->setContentsMargins(0, 0, 0, 0);
    replaceLayout->setSpacing(4);

    replaceEdit_ = new QLineEdit(replaceRow_);
    replaceEdit_->setObjectName(QStringLiteral("ReplaceEdit"));
    replaceEdit_->setPlaceholderText(QStringLiteral("替换为…"));
    replaceEdit_->setClearButtonEnabled(true);
    replaceEdit_->setMinimumWidth(56);
    replaceEdit_->installEventFilter(this);

    replaceBtn_ = new QPushButton(QStringLiteral("替换"), replaceRow_);
    replaceBtn_->setObjectName(QStringLiteral("ReplaceButton"));
    replaceBtn_->setToolTip(QStringLiteral("替换当前匹配 (Enter)"));

    replaceAllBtn_ = new QPushButton(QStringLiteral("全部替换"), replaceRow_);
    replaceAllBtn_->setObjectName(QStringLiteral("ReplaceAllButton"));
    replaceAllBtn_->setToolTip(QStringLiteral("替换全部匹配"));

    replaceLayout->addWidget(replaceEdit_, 1);
    replaceLayout->addWidget(replaceBtn_);
    replaceLayout->addWidget(replaceAllBtn_);
    replaceRow_->setVisible(false);
    rootLayout->addWidget(replaceRow_);

    // 第三行：查找选项（2×2 网格，窄窗口下不会裁切文字）
    QGridLayout* optionLayout = new QGridLayout();
    optionLayout->setContentsMargins(0, 0, 0, 0);
    optionLayout->setHorizontalSpacing(10);
    optionLayout->setVerticalSpacing(2);

    caseCheck_ = new QCheckBox(QStringLiteral("区分大小写"), this);
    caseCheck_->setObjectName(QStringLiteral("CaseSensitiveCheck"));
    wholeWordCheck_ = new QCheckBox(QStringLiteral("全词匹配"), this);
    wholeWordCheck_->setObjectName(QStringLiteral("WholeWordCheck"));
    regexCheck_ = new QCheckBox(QStringLiteral("正则表达式"), this);
    regexCheck_->setObjectName(QStringLiteral("RegexCheck"));
    selectionCheck_ = new QCheckBox(QStringLiteral("仅选区内"), this);
    selectionCheck_->setObjectName(QStringLiteral("SelectionOnlyCheck"));

    optionLayout->addWidget(caseCheck_, 0, 0);
    optionLayout->addWidget(wholeWordCheck_, 0, 1);
    optionLayout->addWidget(regexCheck_, 1, 0);
    optionLayout->addWidget(selectionCheck_, 1, 1);
    optionLayout->setColumnStretch(2, 1);
    rootLayout->addLayout(optionLayout);

    connect(prevBtn_, &QToolButton::clicked, this, [this]() { findNext(true); });
    connect(nextBtn_, &QToolButton::clicked, this, [this]() { findNext(false); });
    connect(closeBtn_, &QToolButton::clicked, this, [this]() { deactivate(); });
    connect(replaceBtn_, &QPushButton::clicked, this, [this]() { replaceCurrent(); });
    connect(replaceAllBtn_, &QPushButton::clicked, this, [this]() { replaceAll(); });

    hide();
}

void FindReplaceBar::activate(bool withReplace)
{
    active_ = true;

    // 记录激活时的选区，供“仅选区内”模式使用
    selectionRangeValid_ = false;
    selectionStart_ = 0;
    selectionEnd_ = 0;
    if (editor_) {
        const QTextCursor cursor = editor_->textCursor();
        if (cursor.hasSelection() && cursor.selectionStart() < cursor.selectionEnd()) {
            selectionRangeValid_ = true;
            selectionStart_ = cursor.selectionStart();
            selectionEnd_ = cursor.selectionEnd();
        }
    }

    replaceRow_->setVisible(withReplace);
    show();
    findEdit_->setFocus(Qt::ShortcutFocusReason);
    findEdit_->selectAll();
}

void FindReplaceBar::deactivate()
{
    const bool wasActive = active_;
    active_ = false;
    hide();
    if (editor_) {
        editor_->setFocus(Qt::OtherFocusReason);
    }
    if (wasActive) {
        emit closed();
    }
}

bool FindReplaceBar::isActive() const
{
    return active_;
}

bool FindReplaceBar::buildRegex(QRegularExpression* regex, QString* error) const
{
    const QString term = findEdit_->text();
    QRegularExpression::PatternOptions options =
        QRegularExpression::MultilineOption | QRegularExpression::UseUnicodePropertiesOption;
    if (!caseCheck_->isChecked()) {
        options |= QRegularExpression::CaseInsensitiveOption;
    }

    const bool wholeWord = wholeWordCheck_->isChecked();
    QString pattern;
    if (regexCheck_->isChecked()) {
        // 先校验用户输入的正则，避免拼接后错误信息难以理解
        const QRegularExpression probe(term, options);
        if (!probe.isValid()) {
            if (error) {
                *error = QStringLiteral("正则表达式无效：%1").arg(probe.errorString());
            }
            return false;
        }
        pattern = wholeWord ? QStringLiteral("\\b(?:%1)\\b").arg(term) : term;
    } else {
        const QString escaped = QRegularExpression::escape(term);
        pattern = wholeWord ? QStringLiteral("(?<!\\w)%1(?!\\w)").arg(escaped) : escaped;
    }

    const QRegularExpression compiled(pattern, options);
    if (!compiled.isValid()) {
        if (error) {
            *error = QStringLiteral("正则表达式无效：%1").arg(compiled.errorString());
        }
        return false;
    }
    *regex = compiled;
    return true;
}

bool FindReplaceBar::effectiveSelectionRange(int textLength, int* start, int* end) const
{
    if (selectionCheck_->isChecked() && selectionRangeValid_
        && selectionStart_ >= 0 && selectionEnd_ > selectionStart_
        && selectionEnd_ <= textLength) {
        *start = selectionStart_;
        *end = selectionEnd_;
        return true;
    }
    // 未勾选、激活时无选区或选区已失效：退回全文
    *start = 0;
    *end = textLength;
    return false;
}

bool FindReplaceBar::findForward(const QRegularExpression& regex, const QString& text,
                                 int from, int rangeStart, int rangeEnd,
                                 MatchRange* result) const
{
    int offset = qMax(from, rangeStart);
    while (offset <= rangeEnd) {
        const QRegularExpressionMatch match = regex.match(text, offset);
        if (!match.hasMatch()) {
            return false;
        }
        const int matchStart = match.capturedStart();
        const int matchEnd = match.capturedEnd();
        if (matchStart > rangeEnd) {
            return false;
        }
        // 跳过空匹配，避免死循环与无意义的零长度替换
        if (matchEnd <= matchStart) {
            offset = matchStart + 1;
            continue;
        }
        if (matchStart < from) {
            offset = matchStart + 1;
            continue;
        }
        if (matchEnd > rangeEnd) {
            offset = matchStart + 1;
            continue;
        }
        result->start = matchStart;
        result->end = matchEnd;
        return true;
    }
    return false;
}

bool FindReplaceBar::findBackward(const QRegularExpression& regex, const QString& text,
                                  int rangeStart, int rangeEnd, int maxEnd,
                                  MatchRange* result) const
{
    const int limit = qMin(maxEnd, rangeEnd);
    bool found = false;
    int offset = rangeStart;
    while (offset <= rangeEnd) {
        const QRegularExpressionMatch match = regex.match(text, offset);
        if (!match.hasMatch()) {
            break;
        }
        const int matchStart = match.capturedStart();
        const int matchEnd = match.capturedEnd();
        if (matchStart > rangeEnd) {
            break;
        }
        if (matchEnd <= matchStart) {
            offset = matchStart + 1;
            continue;
        }
        if (matchEnd > rangeEnd) {
            offset = matchStart + 1;
            continue;
        }
        if (matchEnd > limit) {
            // 后续匹配起点更靠后，结束位置不可能回到 limit 之内
            break;
        }
        result->start = matchStart;
        result->end = matchEnd;
        found = true;
        offset = matchEnd;
    }
    return found;
}

void FindReplaceBar::selectMatch(const MatchRange& range)
{
    if (!editor_) {
        return;
    }
    QTextCursor cursor(editor_->document());
    cursor.setPosition(range.start);
    cursor.setPosition(range.end, QTextCursor::KeepAnchor);
    editor_->setTextCursor(cursor);
    editor_->centerCursor();
}

bool FindReplaceBar::findNext(bool backwards)
{
    if (!editor_) {
        return false;
    }
    const QString term = findEdit_->text();
    if (term.isEmpty()) {
        return false;
    }

    QRegularExpression regex;
    QString error;
    if (!buildRegex(&regex, &error)) {
        emit statusMessage(error);
        return false;
    }

    const QString text = editor_->document()->toPlainText();
    int rangeStart = 0;
    int rangeEnd = text.length();
    effectiveSelectionRange(text.length(), &rangeStart, &rangeEnd);

    const QTextCursor current = editor_->textCursor();
    int startPos = 0;
    if (current.hasSelection()) {
        startPos = backwards ? current.selectionStart() : current.selectionEnd();
    } else {
        startPos = current.position();
    }
    startPos = qBound(rangeStart, startPos, rangeEnd);

    MatchRange found;
    bool ok = false;
    if (!backwards) {
        ok = findForward(regex, text, startPos, rangeStart, rangeEnd, &found);
        if (!ok) {
            // 回绕到范围头部再试一次
            ok = findForward(regex, text, rangeStart, rangeStart, rangeEnd, &found);
        }
    } else {
        ok = findBackward(regex, text, rangeStart, rangeEnd, startPos, &found);
        if (!ok) {
            // 回绕到范围尾部再试一次
            ok = findBackward(regex, text, rangeStart, rangeEnd, rangeEnd, &found);
        }
    }

    if (!ok) {
        emit statusMessage(QStringLiteral("未找到：%1").arg(term));
        return false;
    }

    selectMatch(found);
    return true;
}

bool FindReplaceBar::replaceCurrent()
{
    if (!editor_) {
        return false;
    }
    const QString term = findEdit_->text();
    if (term.isEmpty()) {
        return false;
    }

    QRegularExpression regex;
    QString error;
    if (!buildRegex(&regex, &error)) {
        emit statusMessage(error);
        return false;
    }

    const QString text = editor_->document()->toPlainText();
    int rangeStart = 0;
    int rangeEnd = text.length();
    const bool limited = effectiveSelectionRange(text.length(), &rangeStart, &rangeEnd);

    MatchRange current;
    bool selectionMatches = false;
    const QTextCursor cursor = editor_->textCursor();
    if (cursor.hasSelection()) {
        const int selStart = cursor.selectionStart();
        const int selEnd = cursor.selectionEnd();
        if (!limited || (selStart >= rangeStart && selEnd <= rangeEnd)) {
            const QRegularExpressionMatch match =
                regex.match(text, selStart, QRegularExpression::NormalMatch,
                            QRegularExpression::AnchoredMatchOption);
            if (match.hasMatch() && match.capturedStart() == selStart && match.capturedEnd() == selEnd
                && selEnd > selStart) {
                current.start = selStart;
                current.end = selEnd;
                selectionMatches = true;
            }
        }
    }

    if (!selectionMatches) {
        if (!findNext(false)) {
            return false;
        }
        const QTextCursor found = editor_->textCursor();
        if (!found.hasSelection()) {
            return false;
        }
        current.start = found.selectionStart();
        current.end = found.selectionEnd();
    }

    const QString replacement = replaceEdit_->text();
    {
        QTextCursor edit = editor_->textCursor();
        edit.setPosition(current.start);
        edit.setPosition(current.end, QTextCursor::KeepAnchor);
        edit.beginEditBlock();
        edit.insertText(replacement);
        edit.endEditBlock();
        editor_->setTextCursor(edit);
    }
    editor_->centerCursor();

    if (limited) {
        const int delta = replacement.length() - (current.end - current.start);
        selectionEnd_ = qMax(selectionStart_, selectionEnd_ + delta);
    }
    return true;
}

int FindReplaceBar::replaceAll()
{
    if (!editor_) {
        return 0;
    }
    const QString term = findEdit_->text();
    if (term.isEmpty()) {
        return 0;
    }

    QRegularExpression regex;
    QString error;
    if (!buildRegex(&regex, &error)) {
        emit statusMessage(error);
        return 0;
    }

    const QString text = editor_->document()->toPlainText();
    int rangeStart = 0;
    int rangeEnd = text.length();
    const bool limited = effectiveSelectionRange(text.length(), &rangeStart, &rangeEnd);

    QVector<MatchRange> matches;
    int offset = rangeStart;
    while (offset <= rangeEnd) {
        const QRegularExpressionMatch match = regex.match(text, offset);
        if (!match.hasMatch()) {
            break;
        }
        const int matchStart = match.capturedStart();
        const int matchEnd = match.capturedEnd();
        if (matchStart > rangeEnd) {
            break;
        }
        if (matchEnd <= matchStart) {
            offset = matchStart + 1;
            continue;
        }
        if (matchEnd > rangeEnd) {
            offset = matchStart + 1;
            continue;
        }
        MatchRange range;
        range.start = matchStart;
        range.end = matchEnd;
        matches.append(range);
        offset = matchEnd;
    }

    if (matches.isEmpty()) {
        emit statusMessage(QStringLiteral("未找到：%1").arg(term));
        return 0;
    }

    // 替换文本按字面量插入，不展开 \1 等反向引用
    const QString replacement = replaceEdit_->text();
    {
        QTextCursor cursor(editor_->document());
        cursor.beginEditBlock();
        // 从后往前替换，前面匹配的位置不受影响
        for (int i = matches.size() - 1; i >= 0; --i) {
            const MatchRange& range = matches.at(i);
            cursor.setPosition(range.start);
            cursor.setPosition(range.end, QTextCursor::KeepAnchor);
            cursor.insertText(replacement);
        }
        cursor.endEditBlock();
    }

    if (limited) {
        int delta = 0;
        for (const MatchRange& range : matches) {
            delta += replacement.length() - (range.end - range.start);
        }
        selectionEnd_ = qMax(selectionStart_, selectionEnd_ + delta);
    }

    emit statusMessage(QStringLiteral("已替换 %1 处").arg(matches.size()));
    return matches.size();
}

bool FindReplaceBar::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && (watched == findEdit_ || watched == replaceEdit_)) {
        QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            deactivate();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (watched == findEdit_) {
                findNext(keyEvent->modifiers() & Qt::ShiftModifier);
                return true;
            }
            replaceCurrent();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FindReplaceBar::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        deactivate();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace qingmo
