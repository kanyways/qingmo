// QingMo - 命令面板实现
#include "ui/commandpalette.h"

#include <QAction>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaType>
#include <QMouseEvent>
#include <QScreen>
#include <QVBoxLayout>

#include <functional>

namespace qingmo {

namespace {

QString cleanActionText(const QString& raw)
{
    QString text = raw;
    text.remove(QLatin1Char('&'));
    return text.trimmed();
}

/**
 * 命令列表视图：自行处理鼠标双击，保证只发送双击事件（无前置按下）时也能触发命令。
 */
class PaletteListWidget : public QListWidget
{
public:
    using DoubleClickHandler = std::function<void(QListWidgetItem*)>;

    explicit PaletteListWidget(QWidget* parent = nullptr)
        : QListWidget(parent)
    {
    }

    void setDoubleClickHandler(DoubleClickHandler handler)
    {
        doubleClickHandler_ = std::move(handler);
    }

protected:
    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (doubleClickHandler_) {
            QListWidgetItem* item = itemAt(event->pos());
            if (item) {
                doubleClickHandler_(item);
                event->accept();
                return;
            }
        }
        QListWidget::mouseDoubleClickEvent(event);
    }

private:
    DoubleClickHandler doubleClickHandler_;
};

} // namespace

CommandPalette::CommandPalette(QWidget* parent)
    : QDialog(parent)
{
    // 允许 QSignalSpy 等按类型名捕获 QAction* 参数
    qRegisterMetaType<QAction*>("QAction*");

    setObjectName(QStringLiteral("CommandPalette"));
    setWindowTitle(QStringLiteral("命令面板"));
    setFixedSize(520, 380);
    setSizeGripEnabled(false);

    input_ = new QLineEdit(this);
    input_->setObjectName(QStringLiteral("CommandPaletteInput"));
    input_->setPlaceholderText(QStringLiteral("输入命令名称…"));
    input_->setClearButtonEnabled(false);
    input_->installEventFilter(this);

    auto* paletteList = new PaletteListWidget(this);
    paletteList->setDoubleClickHandler([this](QListWidgetItem* item) {
        if (!item) {
            return;
        }
        const int commandIndex = item->data(Qt::UserRole).toInt();
        if (commandIndex >= 0 && commandIndex < commands_.size()) {
            triggerAction(commands_.at(commandIndex).data());
        }
    });
    list_ = paletteList;
    list_->setObjectName(QStringLiteral("CommandPaletteList"));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setUniformItemSizes(true);
    list_->setAlternatingRowColors(false);
    list_->installEventFilter(this);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
    layout->addWidget(input_);
    layout->addWidget(list_, 1);

    connect(input_, &QLineEdit::textChanged, this, [this](const QString&) {
        rebuildList();
    });
    connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) {
            return;
        }
        const int commandIndex = item->data(Qt::UserRole).toInt();
        if (commandIndex >= 0 && commandIndex < commands_.size()) {
            triggerAction(commands_.at(commandIndex).data());
        }
    });
}

void CommandPalette::setCommands(const QList<QAction*>& actions)
{
    commands_.clear();
    commands_.reserve(actions.size());
    for (QAction* action : actions) {
        if (action) {
            commands_.append(QPointer<QAction>(action));
        }
    }
    rebuildList();
}

void CommandPalette::popup()
{
    input_->clear();
    rebuildList();
    centerOnParent();
    show();
    raise();
    activateWindow();
    input_->setFocus(Qt::OtherFocusReason);
    input_->selectAll();
    if (list_->count() > 0) {
        list_->setCurrentRow(0);
        list_->scrollToItem(list_->currentItem());
    }
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && (watched == input_ || watched == list_)) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (watched == input_) {
            switch (keyEvent->key()) {
            case Qt::Key_Down:
                moveSelection(1);
                return true;
            case Qt::Key_Up:
                moveSelection(-1);
                return true;
            case Qt::Key_Return:
            case Qt::Key_Enter:
                triggerCurrent();
                return true;
            case Qt::Key_Escape:
                hide();
                return true;
            default:
                break;
            }
        } else {
            switch (keyEvent->key()) {
            case Qt::Key_Return:
            case Qt::Key_Enter:
                triggerCurrent();
                return true;
            case Qt::Key_Escape:
                hide();
                return true;
            default:
                break;
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void CommandPalette::rebuildList()
{
    const QString query = input_ ? input_->text() : QString();
    list_->clear();

    for (int i = 0; i < commands_.size(); ++i) {
        QAction* action = commands_.at(i).data();
        if (!action) {
            continue;
        }
        if (!action->isVisible() || !action->isEnabled()) {
            continue;
        }
        const QString name = cleanActionText(action->text());
        if (name.isEmpty()) {
            continue;
        }
        if (!query.isEmpty() && !name.contains(query, Qt::CaseInsensitive)) {
            continue;
        }
        const QString shortcut = action->shortcut().toString(QKeySequence::NativeText);
        const QString display = shortcut.isEmpty()
            ? name
            : QStringLiteral("%1    %2").arg(name, shortcut);
        auto* item = new QListWidgetItem(display, list_);
        item->setData(Qt::UserRole, i);
    }

    if (list_->count() > 0) {
        list_->setCurrentRow(0);
    }
}

void CommandPalette::moveSelection(int delta)
{
    const int count = list_->count();
    if (count <= 0) {
        return;
    }
    int row = list_->currentRow();
    if (row < 0) {
        row = 0;
    } else {
        row += delta;
    }
    row = qBound(0, row, count - 1);
    list_->setCurrentRow(row);
    if (QListWidgetItem* item = list_->currentItem()) {
        list_->scrollToItem(item);
    }
}

void CommandPalette::triggerCurrent()
{
    QListWidgetItem* item = list_->currentItem();
    if (!item) {
        return;
    }
    const int commandIndex = item->data(Qt::UserRole).toInt();
    if (commandIndex < 0 || commandIndex >= commands_.size()) {
        return;
    }
    triggerAction(commands_.at(commandIndex).data());
}

void CommandPalette::triggerAction(QAction* action)
{
    if (!action || !action->isEnabled() || triggering_ || !isVisible()) {
        return;
    }
    triggering_ = true;
    hide();
    emit commandTriggered(action);
    triggering_ = false;
}

void CommandPalette::centerOnParent()
{
    QRect target;
    if (parentWidget()) {
        QWidget* window = parentWidget()->window();
        if (window) {
            target = window->frameGeometry();
        }
    }
    if (!target.isValid()) {
        if (QScreen* screen = QGuiApplication::primaryScreen()) {
            target = screen->availableGeometry();
        }
    }
    if (!target.isValid()) {
        return;
    }
    const int x = target.x() + (target.width() - width()) / 2;
    const int y = target.y() + (target.height() - height()) / 2;
    move(x, y);
}

} // namespace qingmo
