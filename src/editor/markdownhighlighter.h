// QingMo - Markdown 语法高亮（轻量规则 + 围栏代码块状态）
#pragma once

#include "theme.h"

#include <QRegularExpression>
#include <QSyntaxHighlighter>

namespace qingmo {

class MarkdownHighlighter : public QSyntaxHighlighter
{
    Q_OBJECT

public:
    explicit MarkdownHighlighter(QTextDocument* document);

    /** 更新配色并重绘。 */
    void setTheme(const Theme& theme, bool reformat = true);

    /** 大文件可关闭高亮（保留对象，仅跳过格式化，避免反复创建/销毁）。 */
    void setActive(bool active, bool reformat = true);
    bool isActive() const { return active_; }

protected:
    void highlightBlock(const QString& text) override;

private:
    Theme theme_;
    bool active_ = true;
    QRegularExpression headingRe_;
    QRegularExpression quoteRe_;
    QRegularExpression listRe_;
    QRegularExpression ruleRe_;
    QRegularExpression inlineRe_;
};

} // namespace qingmo
