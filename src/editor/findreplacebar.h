// QingMo - 查找替换栏（循环查找、正则、全词匹配、选区内替换）
#pragma once

#include <QString>
#include <QWidget>

class QCheckBox;
class QEvent;
class QKeyEvent;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRegularExpression;
class QToolButton;

namespace qingmo {

/**
 * 查找替换栏。
 *
 * 仅依赖 QPlainTextEdit 公开接口，可直接嵌入编辑器上方。
 * 替换文本按字面量写入，不展开正则反向引用（如 \1）。
 */
class FindReplaceBar : public QWidget
{
    Q_OBJECT

public:
    explicit FindReplaceBar(QPlainTextEdit* editor, QWidget* parent = nullptr);

    /** 显示并聚焦查找框；withReplace 控制替换行是否可见。 */
    void activate(bool withReplace);
    /** 隐藏查找栏并把焦点交还编辑器。 */
    void deactivate();
    /** 查找栏当前是否处于激活状态。 */
    bool isActive() const;

public slots:
    /** 循环查找；成功时选中匹配并返回 true，否则提示未找到并返回 false。 */
    bool findNext(bool backwards);
    /** 替换当前匹配（当前无匹配时先向后查找），返回是否发生替换。 */
    bool replaceCurrent();
    /** 全部替换（单次撤销块），返回替换次数。 */
    int replaceAll();

signals:
    /** 状态提示（未找到、正则无效、替换完成等）。 */
    void statusMessage(const QString& message);
    /** 查找栏被关闭（deactivate 从激活态退出时发出）。 */
    void closed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct MatchRange {
        int start = -1;
        int end = -1;
    };

    /** 根据当前选项构建正则；非法正则时返回 false 并写入中文错误。 */
    bool buildRegex(QRegularExpression* regex, QString* error) const;
    /** 计算实际查找范围；返回是否使用了激活时保存的选区范围。 */
    bool effectiveSelectionRange(int textLength, int* start, int* end) const;
    /** 在 [from, rangeEnd] 内向后查找首个完整匹配。 */
    bool findForward(const QRegularExpression& regex, const QString& text,
                     int from, int rangeStart, int rangeEnd,
                     MatchRange* result) const;
    /** 在 [rangeStart, rangeEnd] 内取结束位置不超过 maxEnd 的最后一个匹配。 */
    bool findBackward(const QRegularExpression& regex, const QString& text,
                      int rangeStart, int rangeEnd, int maxEnd,
                      MatchRange* result) const;
    /** 将匹配选中并滚动到可见区域，不改变焦点。 */
    void selectMatch(const MatchRange& range);

    QPlainTextEdit* editor_ = nullptr;
    QLineEdit* findEdit_ = nullptr;
    QLineEdit* replaceEdit_ = nullptr;
    QWidget* replaceRow_ = nullptr;
    QCheckBox* caseCheck_ = nullptr;
    QCheckBox* wholeWordCheck_ = nullptr;
    QCheckBox* regexCheck_ = nullptr;
    QCheckBox* selectionCheck_ = nullptr;
    QToolButton* prevBtn_ = nullptr;
    QToolButton* nextBtn_ = nullptr;
    QToolButton* closeBtn_ = nullptr;
    QPushButton* replaceBtn_ = nullptr;
    QPushButton* replaceAllBtn_ = nullptr;

    bool active_ = false;
    bool selectionRangeValid_ = false;
    int selectionStart_ = 0;
    int selectionEnd_ = 0;
};

} // namespace qingmo
