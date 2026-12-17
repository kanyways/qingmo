// QingMo - 命令面板（输入过滤、键盘导航、快捷触发）
#pragma once

#include <QAction>
#include <QDialog>
#include <QList>
#include <QPointer>

class QEvent;
class QLineEdit;
class QListWidget;

namespace qingmo {

class CommandPalette : public QDialog
{
    Q_OBJECT

public:
    explicit CommandPalette(QWidget* parent = nullptr);
    ~CommandPalette() override = default;

    /** 设置可供检索的命令动作列表。 */
    void setCommands(const QList<QAction*>& actions);
    /** 清空输入、居中出现在父窗口上方并聚焦输入框。 */
    void popup();

signals:
    void commandTriggered(QAction* action);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuildList();
    void moveSelection(int delta);
    void triggerCurrent();
    void triggerAction(QAction* action);
    void centerOnParent();

    QLineEdit* input_ = nullptr;
    QListWidget* list_ = nullptr;
    QList<QPointer<QAction>> commands_;
    bool triggering_ = false;
};

} // namespace qingmo
