// QingMo - 表格编辑工具条实现
#include "ui/tabletoolbar.h"

#include "editor/codeeditor.h"
#include "editor/tableedit.h"

#include <QAction>
#include <QKeySequence>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolButton>

namespace qingmo {

namespace {

QString actionObjectName(TableCommand command)
{
    switch (command) {
    case TableCommand::InsertTable:
        return QStringLiteral("TableInsertTableAction");
    case TableCommand::InsertRowAbove:
        return QStringLiteral("TableInsertRowAboveAction");
    case TableCommand::InsertRowBelow:
        return QStringLiteral("TableInsertRowBelowAction");
    case TableCommand::DeleteRow:
        return QStringLiteral("TableDeleteRowAction");
    case TableCommand::InsertColumnLeft:
        return QStringLiteral("TableInsertColumnLeftAction");
    case TableCommand::InsertColumnRight:
        return QStringLiteral("TableInsertColumnRightAction");
    case TableCommand::DeleteColumn:
        return QStringLiteral("TableDeleteColumnAction");
    case TableCommand::AlignDefault:
        return QStringLiteral("TableAlignDefaultAction");
    case TableCommand::AlignLeft:
        return QStringLiteral("TableAlignLeftAction");
    case TableCommand::AlignCenter:
        return QStringLiteral("TableAlignCenterAction");
    case TableCommand::AlignRight:
        return QStringLiteral("TableAlignRightAction");
    case TableCommand::FormatTable:
        return QStringLiteral("TableFormatAction");
    }
    return QString();
}

QString buttonObjectName(TableCommand command)
{
    QString name = actionObjectName(command);
    if (name.endsWith(QLatin1String("Action"))) {
        name.chop(6);
        name += QLatin1String("Button");
    }
    return name;
}

bool isAlignmentCommand(TableCommand command)
{
    return command == TableCommand::AlignDefault || command == TableCommand::AlignLeft
        || command == TableCommand::AlignCenter || command == TableCommand::AlignRight;
}

} // namespace

TableToolBar::TableToolBar(QWidget* parent)
    : QToolBar(parent)
    , theme_(makeTheme(ThemeKind::Light))
{
    setObjectName(QStringLiteral("TableToolBar"));
    setWindowTitle(QStringLiteral("表格工具栏"));
    setAccessibleName(QStringLiteral("表格工具条"));
    setMovable(false);
    setFloatable(false);
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    setIconSize(QSize(18, 18));

    auto createAction = [this](TableCommand command, const QString& shortcut = QString()) {
        QAction* action = new QAction(tableCommandText(command), this);
        action->setObjectName(actionObjectName(command));
        action->setToolTip(tableCommandToolTip(command));
        action->setStatusTip(tableCommandStatusTip(command));
        if (isAlignmentCommand(command)) {
            action->setCheckable(true);
        }
        if (!shortcut.isEmpty()) {
            action->setShortcut(QKeySequence(shortcut));
        }
        connect(action, &QAction::triggered, this, [this, command]() { execute(command); });
        actions_.insert(static_cast<int>(command), action);
        return action;
    };

    QAction* insertTable = createAction(TableCommand::InsertTable, QStringLiteral("Ctrl+Alt+I"));
    QAction* rowAbove = createAction(TableCommand::InsertRowAbove);
    QAction* rowBelow = createAction(TableCommand::InsertRowBelow);
    QAction* deleteRow = createAction(TableCommand::DeleteRow);
    QAction* columnLeft = createAction(TableCommand::InsertColumnLeft);
    QAction* columnRight = createAction(TableCommand::InsertColumnRight);
    QAction* deleteColumn = createAction(TableCommand::DeleteColumn);
    QAction* alignLeft = createAction(TableCommand::AlignLeft);
    QAction* alignCenter = createAction(TableCommand::AlignCenter);
    QAction* alignRight = createAction(TableCommand::AlignRight);
    QAction* alignDefault = createAction(TableCommand::AlignDefault);
    QAction* formatTable = createAction(TableCommand::FormatTable);

    addAction(insertTable);
    configureButton(TableCommand::InsertTable);
    addSeparator();
    addAction(rowAbove);
    configureButton(TableCommand::InsertRowAbove);
    addAction(rowBelow);
    configureButton(TableCommand::InsertRowBelow);
    addAction(deleteRow);
    configureButton(TableCommand::DeleteRow);
    addSeparator();
    addAction(columnLeft);
    configureButton(TableCommand::InsertColumnLeft);
    addAction(columnRight);
    configureButton(TableCommand::InsertColumnRight);
    addAction(deleteColumn);
    configureButton(TableCommand::DeleteColumn);
    addSeparator();
    addAction(alignLeft);
    configureButton(TableCommand::AlignLeft);
    addAction(alignCenter);
    configureButton(TableCommand::AlignCenter);
    addAction(alignRight);
    configureButton(TableCommand::AlignRight);
    addAction(alignDefault);
    configureButton(TableCommand::AlignDefault);
    addSeparator();
    addAction(formatTable);
    configureButton(TableCommand::FormatTable);

    setTheme(theme_);
    updateState();
}

void TableToolBar::configureButton(TableCommand command)
{
    QAction* act = action(command);
    if (!act) {
        return;
    }
    QWidget* widget = widgetForAction(act);
    if (auto* button = qobject_cast<QToolButton*>(widget)) {
        button->setObjectName(buttonObjectName(command));
        button->setAccessibleName(tableCommandAccessibleName(command));
        button->setToolTip(tableCommandToolTip(command));
        button->setStatusTip(tableCommandStatusTip(command));
    }
}

QAction* TableToolBar::action(TableCommand command) const
{
    return actions_.value(static_cast<int>(command), nullptr);
}

void TableToolBar::setEditor(CodeEditor* editor)
{
    if (editor_ == editor) {
        updateState();
        return;
    }
    if (!editor_.isNull()) {
        disconnect(editor_, nullptr, this, nullptr);
    }
    editor_ = editor;
    if (!editor_.isNull()) {
        connect(editor_, &QPlainTextEdit::cursorPositionChanged, this, &TableToolBar::updateState);
        connect(editor_, &QPlainTextEdit::selectionChanged, this, &TableToolBar::updateState);
        connect(editor_, &QPlainTextEdit::textChanged, this, &TableToolBar::updateState);
    }
    updateState();
}

CodeEditor* TableToolBar::editor() const
{
    return editor_.data();
}

void TableToolBar::setTheme(const Theme& theme)
{
    theme_ = theme;
    for (auto it = actions_.constBegin(); it != actions_.constEnd(); ++it) {
        QAction* act = it.value();
        const TableCommand command = static_cast<TableCommand>(it.key());
        QIcon icon = makeTableCommandIcon(command, theme_.text);
        if (act->isCheckable()) {
            // 选中（列对齐命令）时以强调色图标呼应 checked 胶囊底色
            const QIcon on = makeTableCommandIcon(command, theme_.accent);
            for (int sz : {14, 16, 18, 19, 20, 24, 32, 36, 38, 40, 48, 64}) {
                icon.addPixmap(on.pixmap(sz, sz), QIcon::Normal, QIcon::On);
            }
        }
        act->setIcon(icon);
    }
}

void TableToolBar::addCommandsToMenu(QMenu* menu)
{
    if (!menu) {
        return;
    }
    auto add = [this, menu](TableCommand command) {
        if (QAction* act = action(command)) {
            menu->addAction(act);
        }
    };
    add(TableCommand::InsertTable);
    menu->addSeparator();
    add(TableCommand::InsertRowAbove);
    add(TableCommand::InsertRowBelow);
    add(TableCommand::DeleteRow);
    menu->addSeparator();
    add(TableCommand::InsertColumnLeft);
    add(TableCommand::InsertColumnRight);
    add(TableCommand::DeleteColumn);
    menu->addSeparator();
    add(TableCommand::AlignLeft);
    add(TableCommand::AlignCenter);
    add(TableCommand::AlignRight);
    add(TableCommand::AlignDefault);
    menu->addSeparator();
    add(TableCommand::FormatTable);
}

void TableToolBar::updateState()
{
    const bool hasEditor = !editor_.isNull();
    QTextCursor cursor;
    TableCursorPosition pos;
    if (hasEditor) {
        cursor = editor_->textCursor();
        pos = locateCursorInTable(cursor);
    }
    for (auto it = actions_.constBegin(); it != actions_.constEnd(); ++it) {
        const TableCommand command = static_cast<TableCommand>(it.key());
        const bool enabled = hasEditor && isTableCommandEnabled(cursor, command);
        it.value()->setEnabled(enabled);
    }
    auto setChecked = [this](TableCommand command, bool checked) {
        if (QAction* act = action(command)) {
            const QSignalBlocker blocker(act);
            act->setChecked(checked);
        }
    };
    const bool inTable = hasEditor && pos.inTable;
    setChecked(TableCommand::AlignDefault, inTable && pos.alignment == TableAlignment::Default);
    setChecked(TableCommand::AlignLeft, inTable && pos.alignment == TableAlignment::Left);
    setChecked(TableCommand::AlignCenter, inTable && pos.alignment == TableAlignment::Center);
    setChecked(TableCommand::AlignRight, inTable && pos.alignment == TableAlignment::Right);
}

void TableToolBar::execute(TableCommand command)
{
    if (editor_.isNull()) {
        return;
    }
    QTextCursor cursor = editor_->textCursor();
    QString error;
    if (applyTableCommand(cursor, command, &error)) {
        editor_->setTextCursor(cursor);
        editor_->ensureCursorVisible();
        editor_->setFocus();
    } else {
        emit statusMessage(error.isEmpty() ? QStringLiteral("表格操作失败") : error);
    }
    updateState();
}

} // namespace qingmo
