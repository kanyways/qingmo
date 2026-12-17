// QingMo - 侧栏文件夹全文搜索面板实现
#include "ui/searchpanel.h"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringListModel>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <cmath>
#include <functional>

namespace qingmo {

namespace {

/** 同一条目重复激活的去重时间窗口（毫秒）。 */
constexpr qint64 kActivationDedupeMs = 150;

/** 搜索历史最多保留的条数。 */
constexpr int kMaxHistoryEntries = 10;

/** 搜索历史 JSON 版本。 */
constexpr int kHistoryVersion = 1;

/** 默认搜索历史文件路径（位于应用配置目录）。 */
QString defaultHistoryFilePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty()) {
        return QString();
    }
    return QDir(dir).filePath(QStringLiteral("search_history.json"));
}

/** 从全局样式表中提取指定选择器的背景色；未找到返回无效颜色。 */
QColor extractSelectorBackground(const QString& selector)
{
    if (!qApp) {
        return QColor();
    }
    const QString styleSheet = qApp->styleSheet();
    if (styleSheet.isEmpty()) {
        return QColor();
    }
    const QRegularExpression re(
        QRegularExpression::escape(selector)
        + QStringLiteral("\\s*\\{[^}]*background\\s*:\\s*(#[0-9a-fA-F]{6})"));
    const QRegularExpressionMatch match = re.match(styleSheet);
    if (!match.hasMatch()) {
        return QColor();
    }
    return QColor(match.captured(1));
}

/**
 * 搜索结果树：自行处理鼠标双击，保证只发送双击事件（无前置按下）时也能触发激活。
 */
class SearchResultTree : public QTreeWidget
{
public:
    using DoubleClickHandler = std::function<void(QTreeWidgetItem*)>;

    explicit SearchResultTree(QWidget* parent = nullptr)
        : QTreeWidget(parent)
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
            QTreeWidgetItem* item = itemAt(event->pos());
            if (item) {
                doubleClickHandler_(item);
                event->accept();
                return;
            }
        }
        QTreeWidget::mouseDoubleClickEvent(event);
    }

private:
    DoubleClickHandler doubleClickHandler_;
};

/**
 * 结果摘要高亮委托：
 * 条目文本仍保留纯文本（兼容既有契约与 tooltip），绘制时用 QTextDocument
 * 渲染带转义的富文本，匹配片段按亮/暗主题高亮。
 */
class SearchResultDelegate : public QStyledItemDelegate
{
public:
    explicit SearchResultDelegate(const SearchPanel* panel, QObject* parent = nullptr)
        : QStyledItemDelegate(parent)
        , panel_(panel)
    {
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem bgOption = option;
        initStyleOption(&bgOption, index);
        bgOption.text.clear();
        bgOption.icon = QIcon();
        QStyle* style = bgOption.widget ? bgOption.widget->style() : QApplication::style();
        if (style) {
            style->drawControl(QStyle::CE_ItemViewItem, &bgOption, painter, bgOption.widget);
        }

        const int width = contentWidth(option);
        QTextDocument doc;
        buildDocument(option, index, width, &doc);
        painter->save();
        painter->setClipRect(option.rect.adjusted(4, 4, -4, -4));
        painter->translate(option.rect.left() + 8, option.rect.top() + 6);
        doc.drawContents(painter, QRectF(0, 0, width + 4, option.rect.height()));
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override
    {
        const int width = contentWidth(option);
        QTextDocument doc;
        buildDocument(option, index, width, &doc);
        const int height = static_cast<int>(std::ceil(doc.size().height())) + 12;
        const int minHeight = option.fontMetrics.height() * 2 + 14;
        return QSize(width + 20, qMax(minHeight, height));
    }

private:
    int contentWidth(const QStyleOptionViewItem& option) const
    {
        int avail = 0;
        if (option.rect.width() > 40) {
            avail = option.rect.width() - 20;
        }
        if (option.widget && option.widget->width() > 60) {
            const int widgetAvail = option.widget->width() - 34;
            avail = avail > 0 ? qMin(avail, widgetAvail) : widgetAvail;
        }
        return qMax(100, avail > 0 ? avail : 230);
    }

    void buildDocument(const QStyleOptionViewItem& option,
                       const QModelIndex& index,
                       int width,
                       QTextDocument* doc) const
    {
        const QString filePath = index.data(Qt::UserRole).toString();
        const int line = index.data(Qt::UserRole + 1).toInt();
        const QString lineText = index.data(Qt::UserRole + 2).toString();
        const QString query = index.data(Qt::UserRole + 3).toString();
        const int flags = index.data(Qt::UserRole + 4).toInt();

        SearchOptions searchOptions;
        searchOptions.caseSensitive = (flags & 1) != 0;
        searchOptions.wholeWord = (flags & 2) != 0;
        searchOptions.useRegex = (flags & 4) != 0;

        const bool dark = panel_ ? panel_->isDarkTheme() : false;
        const SearchHighlightPalette colors = searchHighlightPalette(option.palette, dark);
        const QString textColor = colors.text.name();
        const QString header = QFileInfo(filePath).fileName() + QStringLiteral(":") + QString::number(line);
        const QString lineHtml = lineText.isEmpty()
            ? QStringLiteral("&nbsp;")
            : buildSearchHighlightHtml(lineText,
                                       query,
                                       searchOptions,
                                       colors.background,
                                       colors.foreground,
                                       colors.text);
        const QString html = QStringLiteral(
                                 "<span style=\"color:%1; font-weight:600;\">%2</span>"
                                 "<br><span style=\"color:%1;\">%3</span>")
                                 .arg(textColor,
                                      header.toHtmlEscaped(),
                                      lineHtml);
        if (!doc) {
            return;
        }
        doc->setDocumentMargin(0);
        doc->setDefaultFont(option.font);
        doc->setHtml(html);
        doc->setTextWidth(width);
    }

    const SearchPanel* panel_ = nullptr;
};

/** 将标签输入框内容按逗号/分号/空白拆分并规范化。 */
QStringList splitTagInput(const QString& raw)
{
    static const QRegularExpression sep(QStringLiteral("[\\s,;]+"));
    QStringList result;
    const QStringList parts = raw.split(sep, Qt::SkipEmptyParts);
    QSet<QString> seen;
    for (const QString& part : parts) {
        QString tag = part.trimmed();
        if (tag.startsWith(QLatin1Char('#'))) {
            tag.remove(0, 1);
        }
        tag = tag.trimmed();
        if (tag.isEmpty()) {
            continue;
        }
        const QString key = tag.toLower();
        if (seen.contains(key)) {
            continue;
        }
        seen.insert(key);
        result.append(tag);
    }
    return result;
}

} // namespace

SearchHighlightPalette searchHighlightPalette(const QPalette& palette, bool dark)
{
    SearchHighlightPalette result;
    if (dark) {
        // 暗色：深琥珀底 + 浅米色字，对比度约 7.8:1
        result.background = QColor(QStringLiteral("#5C4A00"));
        result.foreground = QColor(QStringLiteral("#FFF4CC"));
        result.text = QColor(QStringLiteral("#E6EDF3"));
        return result;
    }
    // 浅色：暖黄色底 + 近黑字，对比度约 13.9:1
    result.background = QColor(QStringLiteral("#FFE58A"));
    result.foreground = QColor(QStringLiteral("#1F1A00"));
    QColor textColor = palette.color(QPalette::Text);
    if (!textColor.isValid() || textColor.lightness() > 200) {
        textColor = QColor(QStringLiteral("#1F2328"));
    }
    result.text = textColor;
    return result;
}

QString buildSearchHighlightHtml(const QString& text, const QString& query,
                                 const SearchOptions& options,
                                 const QColor& highlightBackground,
                                 const QColor& highlightForeground,
                                 const QColor& textColor)
{
    const QString textHex = textColor.isValid() ? textColor.name() : QStringLiteral("#1F2328");
    const QString bgHex = highlightBackground.isValid()
        ? highlightBackground.name()
        : QStringLiteral("#FFE58A");
    const QString fgHex = highlightForeground.isValid()
        ? highlightForeground.name()
        : QStringLiteral("#1F1A00");
    const auto plainSpan = [&textHex](const QString& segment) {
        if (segment.isEmpty()) {
            return QString();
        }
        return QStringLiteral("<span style=\"color:%1;\">%2</span>")
            .arg(textHex, segment.toHtmlEscaped());
    };
    const auto matchSpan = [&bgHex, &fgHex](const QString& segment) {
        return QStringLiteral("<span style=\"background-color:%1;color:%2;font-weight:600;\">%3</span>")
            .arg(bgHex, fgHex, segment.toHtmlEscaped());
    };

    const QVector<SearchMatchRange> ranges = findMatchRanges(text, query, options);
    if (ranges.isEmpty()) {
        return plainSpan(text);
    }

    QString html;
    int cursor = 0;
    for (const SearchMatchRange& range : ranges) {
        const int start = qBound(0, range.start, text.size());
        const int end = qBound(start, range.start + range.length, text.size());
        if (end <= start || start < cursor) {
            continue;
        }
        html += plainSpan(text.mid(cursor, start - cursor));
        html += matchSpan(text.mid(start, end - start));
        cursor = end;
    }
    html += plainSpan(text.mid(cursor));
    return html;
}

SearchPanel::SearchPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("SearchPanel"));

    QVBoxLayout* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(8, 6, 8, 6);
    rootLayout->setSpacing(6);

    rootLabel_ = new QLabel(this);
    rootLabel_->setObjectName(QStringLiteral("SearchRootLabel"));
    rootLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rootLabel_->setText(QStringLiteral("未打开文件夹"));
    rootLayout->addWidget(rootLabel_);

    // 搜索框 + 历史按钮
    searchEdit_ = new QLineEdit(this);
    searchEdit_->setObjectName(QStringLiteral("SearchInput"));
    searchEdit_->setPlaceholderText(QStringLiteral("搜索文件内容…"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setAccessibleName(QStringLiteral("搜索文件内容"));
    searchEdit_->setToolTip(QStringLiteral("输入正文关键词，或使用 tag:标签 语法按标签过滤"));
    historyButton_ = new QPushButton(QStringLiteral("历史"), this);
    historyButton_->setObjectName(QStringLiteral("SearchHistoryButton"));
    historyButton_->setAccessibleName(QStringLiteral("搜索历史"));
    historyButton_->setToolTip(QStringLiteral("查看最近搜索记录并清除历史"));
    historyButton_->setAutoDefault(false);
    historyButton_->setFixedWidth(58);

    auto* searchLayout = new QHBoxLayout();
    searchLayout->setContentsMargins(0, 0, 0, 0);
    searchLayout->setSpacing(6);
    searchLayout->addWidget(searchEdit_, 1);
    searchLayout->addWidget(historyButton_);
    rootLayout->addLayout(searchLayout);

    historyModel_ = new QStringListModel(this);
    QCompleter* completer = new QCompleter(historyModel_, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setFilterMode(Qt::MatchContains);
    searchEdit_->setCompleter(completer);

    historyMenu_ = new QMenu(this);
    historyMenu_->setObjectName(QStringLiteral("SearchHistoryMenu"));

    // 标签过滤输入 + AND/OR 模式
    tagEdit_ = new QLineEdit(this);
    tagEdit_->setObjectName(QStringLiteral("SearchTagFilter"));
    tagEdit_->setPlaceholderText(QStringLiteral("标签过滤（qt）"));
    tagEdit_->setClearButtonEnabled(true);
    tagEdit_->setAccessibleName(QStringLiteral("按标签过滤"));
    tagEdit_->setToolTip(QStringLiteral("仅显示包含指定标签的文档（逗号或空格分隔）；可在搜索框使用 tag:标签 语法"));
    tagModeCombo_ = new QComboBox(this);
    tagModeCombo_->setObjectName(QStringLiteral("SearchTagMode"));
    tagModeCombo_->addItem(QStringLiteral("全部（AND）"), 0);
    tagModeCombo_->addItem(QStringLiteral("任一（OR）"), 1);
    tagModeCombo_->setAccessibleName(QStringLiteral("标签匹配模式"));
    tagModeCombo_->setToolTip(QStringLiteral("多个标签时：全部标签需同时满足，任一标签满足其一即可"));

    auto* tagLayout = new QHBoxLayout();
    tagLayout->setContentsMargins(0, 0, 0, 0);
    tagLayout->setSpacing(6);
    tagLayout->addWidget(tagEdit_, 1);
    tagLayout->addWidget(tagModeCombo_);
    rootLayout->addLayout(tagLayout);

    QHBoxLayout* optionLayout = new QHBoxLayout();
    optionLayout->setContentsMargins(0, 0, 0, 0);
    optionLayout->setSpacing(8);

    caseCheck_ = new QCheckBox(QStringLiteral("区分大小写"), this);
    caseCheck_->setObjectName(QStringLiteral("SearchCaseCheck"));
    wholeWordCheck_ = new QCheckBox(QStringLiteral("全词"), this);
    wholeWordCheck_->setObjectName(QStringLiteral("SearchWholeWordCheck"));
    regexCheck_ = new QCheckBox(QStringLiteral("正则"), this);
    regexCheck_->setObjectName(QStringLiteral("SearchRegexCheck"));

    optionLayout->addWidget(caseCheck_);
    optionLayout->addWidget(wholeWordCheck_);
    optionLayout->addWidget(regexCheck_);
    optionLayout->addStretch(1);
    rootLayout->addLayout(optionLayout);

    resultsTree_ = new SearchResultTree(this);
    static_cast<SearchResultTree*>(resultsTree_)->setDoubleClickHandler(
        [this](QTreeWidgetItem* item) { activateItem(item); });
    resultsTree_->setObjectName(QStringLiteral("SearchResults"));
    resultsTree_->setHeaderHidden(true);
    resultsTree_->setColumnCount(1);
    resultsTree_->setRootIsDecorated(false);
    resultsTree_->setUniformRowHeights(false);
    resultsTree_->setSelectionMode(QAbstractItemView::SingleSelection);
    resultsTree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    resultsTree_->setItemDelegate(new SearchResultDelegate(this, resultsTree_));
    rootLayout->addWidget(resultsTree_, 1);

    statusLabel_ = new QLabel(this);
    statusLabel_->setObjectName(QStringLiteral("SearchStatus"));
    statusLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    rootLayout->addWidget(statusLabel_);

    watcher_ = new QFutureWatcher<SearchResult>(this);

    connect(searchEdit_, &QLineEdit::returnPressed, this, &SearchPanel::startSearch);
    connect(historyButton_, &QPushButton::clicked, this, &SearchPanel::showHistoryMenu);
    const auto onItemActivated = [this](QTreeWidgetItem* item, int) {
        activateItem(item);
    };
    connect(resultsTree_, &QTreeWidget::itemActivated, this, onItemActivated);
    connect(resultsTree_, &QTreeWidget::itemDoubleClicked, this, onItemActivated);

    setTabOrder(searchEdit_, historyButton_);
    setTabOrder(historyButton_, tagEdit_);
    setTabOrder(tagEdit_, tagModeCombo_);
    setTabOrder(tagModeCombo_, caseCheck_);
    setTabOrder(caseCheck_, wholeWordCheck_);
    setTabOrder(wholeWordCheck_, regexCheck_);
    setTabOrder(regexCheck_, resultsTree_);

    historyFilePath_ = defaultHistoryFilePath();
    loadHistory();
    rebuildHistoryUi();
    updateRootLabel();
}

SearchPanel::~SearchPanel()
{
    closing_ = true;
    ++requestId_;
    if (cancelFlag_) {
        cancelFlag_->store(true);
    }
    if (watcher_) {
        disconnect(watcher_, nullptr, this, nullptr);
        watcher_->cancel();
        watcher_->waitForFinished();
    }
}

void SearchPanel::setRootPath(const QString& dir)
{
    if (dir.isEmpty()) {
        rootPath_.clear();
    } else {
        rootPath_ = QDir::cleanPath(QFileInfo(dir).absoluteFilePath());
    }
    updateRootLabel();
}

QString SearchPanel::rootPath() const
{
    return rootPath_;
}

void SearchPanel::focusSearch()
{
    show();
    raise();
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
    searchEdit_->selectAll();
}

void SearchPanel::setHistoryFilePath(const QString& filePath)
{
    const QString cleaned = filePath.trimmed();
    historyFilePath_ = cleaned.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(cleaned).absoluteFilePath());
    loadHistory();
    rebuildHistoryUi();
}

QString SearchPanel::historyFilePath() const
{
    return historyFilePath_;
}

QStringList SearchPanel::searchHistory() const
{
    return history_;
}

void SearchPanel::recordSearchHistory(const QString& query)
{
    const QString entry = query.trimmed();
    if (entry.isEmpty()) {
        return;
    }
    history_.removeAll(entry);
    history_.prepend(entry);
    while (history_.size() > kMaxHistoryEntries) {
        history_.removeLast();
    }
    saveHistory();
    rebuildHistoryUi();
}

void SearchPanel::clearSearchHistory()
{
    if (history_.isEmpty()) {
        return;
    }
    history_.clear();
    saveHistory();
    rebuildHistoryUi();
    setStatusText(QStringLiteral("已清除搜索历史"));
}

void SearchPanel::setDarkTheme(bool dark)
{
    darkThemeOverride_ = dark ? 1 : 0;
    autoDarkCached_ = false;
    if (resultsTree_) {
        resultsTree_->viewport()->update();
        resultsTree_->doItemsLayout();
    }
}

void SearchPanel::clearDarkThemeOverride()
{
    darkThemeOverride_ = -1;
    autoDarkCached_ = false;
    if (resultsTree_) {
        resultsTree_->viewport()->update();
        resultsTree_->doItemsLayout();
    }
}

bool SearchPanel::isDarkTheme() const
{
    if (darkThemeOverride_ == 0) {
        return false;
    }
    if (darkThemeOverride_ == 1) {
        return true;
    }
    if (autoDarkCached_) {
        return cachedAutoDark_;
    }
    bool dark = palette().color(QPalette::Window).lightness() < 128;
    const QColor bg = extractSelectorBackground(QStringLiteral("QWidget#SearchPanel"));
    if (bg.isValid()) {
        dark = bg.lightness() < 128;
    }
    cachedAutoDark_ = dark;
    autoDarkCached_ = true;
    return dark;
}

void SearchPanel::loadHistory()
{
    history_.clear();
    if (historyFilePath_.isEmpty()) {
        return;
    }
    QFile file(historyFilePath_);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QByteArray bytes = file.readAll();
    file.close();
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("version")).toInt(-1) != kHistoryVersion) {
        return;
    }
    const QJsonValue historyValue = root.value(QStringLiteral("history"));
    if (!historyValue.isArray()) {
        return;
    }
    const QJsonArray array = historyValue.toArray();
    for (const QJsonValue& value : array) {
        if (!value.isString()) {
            continue;
        }
        const QString entry = value.toString().trimmed();
        if (entry.isEmpty() || history_.contains(entry)) {
            continue;
        }
        history_.append(entry);
        if (history_.size() >= kMaxHistoryEntries) {
            break;
        }
    }
}

void SearchPanel::saveHistory() const
{
    if (historyFilePath_.isEmpty()) {
        return;
    }
    const QString parentDir = QFileInfo(historyFilePath_).absolutePath();
    if (!parentDir.isEmpty() && !QDir().mkpath(parentDir)) {
        return;
    }
    QJsonArray array;
    for (const QString& entry : history_) {
        array.append(entry);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), kHistoryVersion);
    root.insert(QStringLiteral("history"), array);
    QSaveFile file(historyFilePath_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return;
    }
    file.commit();
}

void SearchPanel::rebuildHistoryUi()
{
    if (historyModel_) {
        historyModel_->setStringList(history_);
    }
    if (!historyMenu_) {
        return;
    }
    // 触发菜单动作时可能正在信号回调内重建菜单：先移除并延迟释放旧动作，避免销毁发送者
    const QList<QAction*> oldActions = historyMenu_->actions();
    for (QAction* oldAction : oldActions) {
        if (!oldAction) {
            continue;
        }
        historyMenu_->removeAction(oldAction);
        oldAction->disconnect(this);
        oldAction->deleteLater();
    }
    for (int i = 0; i < history_.size(); ++i) {
        const QString entry = history_.at(i);
        QAction* action = historyMenu_->addAction(entry);
        action->setData(entry);
        action->setObjectName(QStringLiteral("SearchHistoryEntryAction"));
        connect(action, &QAction::triggered, this, [this, entry]() {
            searchEdit_->setText(entry);
            startSearch();
        });
    }
    if (history_.isEmpty()) {
        QAction* emptyAction = historyMenu_->addAction(QStringLiteral("暂无搜索历史"));
        emptyAction->setObjectName(QStringLiteral("SearchHistoryEmptyAction"));
        emptyAction->setEnabled(false);
    }
    historyMenu_->addSeparator();
    QAction* clearAction = historyMenu_->addAction(QStringLiteral("清除历史"));
    clearAction->setObjectName(QStringLiteral("SearchClearHistoryAction"));
    clearAction->setEnabled(!history_.isEmpty());
    connect(clearAction, &QAction::triggered, this, &SearchPanel::clearSearchHistory);
}

void SearchPanel::showHistoryMenu()
{
    if (!historyMenu_ || !historyButton_) {
        return;
    }
    const QPoint pos = historyButton_->mapToGlobal(QPoint(0, historyButton_->height()));
    historyMenu_->popup(pos);
}

void SearchPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateRootLabel();
    if (resultsTree_) {
        resultsTree_->doItemsLayout();
    }
}

void SearchPanel::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event && (event->type() == QEvent::PaletteChange
                  || event->type() == QEvent::StyleChange)) {
        autoDarkCached_ = false;
        if (resultsTree_) {
            resultsTree_->viewport()->update();
            resultsTree_->doItemsLayout();
        }
    }
}

void SearchPanel::cancelPendingSearch(bool wait)
{
    if (cancelFlag_) {
        cancelFlag_->store(true);
    }
    if (!watcher_) {
        return;
    }
    disconnect(watcher_, nullptr, this, nullptr);
    if (watcher_->isRunning()) {
        watcher_->cancel();
        if (wait) {
            watcher_->waitForFinished();
        }
    }
}

void SearchPanel::startSearch()
{
    const QString rawInput = searchEdit_->text();
    const QString root = rootPath_;
    const quint64 requestId = ++requestId_;

    cancelPendingSearch(true);
    resultsTree_->clear();
    lastActivatedItem_ = nullptr;
    lastActivatedAtMs_ = 0;

    if (root.isEmpty()) {
        setStatusText(QStringLiteral("未设置搜索目录"));
        return;
    }
    if (rawInput.trimmed().isEmpty()) {
        setStatusText(QStringLiteral("请输入搜索内容"));
        return;
    }

    recordSearchHistory(rawInput);

    const TagFilterMode mode = (tagModeCombo_->currentIndex() == 1)
        ? TagFilterMode::Or
        : TagFilterMode::And;
    ParsedSearchInput parsed = parseSearchInput(rawInput, mode);

    QStringList combinedTags;
    QSet<QString> seenTags;
    const auto appendTag = [&combinedTags, &seenTags](const QString& raw) {
        QString tag = raw.trimmed();
        if (tag.startsWith(QLatin1Char('#'))) {
            tag.remove(0, 1);
        }
        tag = tag.trimmed();
        if (tag.isEmpty()) {
            return;
        }
        const QString key = tag.toLower();
        if (seenTags.contains(key)) {
            return;
        }
        seenTags.insert(key);
        combinedTags.append(tag);
    };
    for (const QString& tag : parsed.tags) {
        appendTag(tag);
    }
    for (const QString& tag : splitTagInput(tagEdit_->text())) {
        appendTag(tag);
    }

    const QString textQuery = parsed.textQuery;
    if (textQuery.trimmed().isEmpty() && combinedTags.isEmpty()) {
        setStatusText(QStringLiteral("请输入搜索内容"));
        return;
    }

    SearchOptions options;
    options.caseSensitive = caseCheck_->isChecked();
    options.wholeWord = wholeWordCheck_->isChecked();
    options.useRegex = regexCheck_->isChecked();
    options.tags = combinedTags;
    options.tagMode = mode;

    lastQuery_ = textQuery;
    lastOptions_ = options;

    auto cancelFlag = std::make_shared<std::atomic_bool>(false);
    cancelFlag_ = cancelFlag;
    setStatusText(QStringLiteral("搜索中…"));

    connect(watcher_, &QFutureWatcher<SearchResult>::finished, this, [this, requestId]() {
        if (closing_ || requestId != requestId_) {
            return;
        }
        handleSearchFinished();
    });

    const QFuture<SearchResult> future =
        QtConcurrent::run([root, textQuery, options, cancelFlag]() {
            return searchInFolder(root, textQuery, options, cancelFlag);
        });
    watcher_->setFuture(future);
}

void SearchPanel::handleSearchFinished()
{
    const SearchResult result = watcher_->result();
    resultsTree_->clear();
    lastActivatedItem_ = nullptr;
    lastActivatedAtMs_ = 0;

    if (!result.error.isEmpty()) {
        setStatusText(result.error);
        return;
    }
    if (result.hits.isEmpty()) {
        setStatusText(QStringLiteral("未找到匹配内容"));
        return;
    }

    const int optionFlags = (lastOptions_.caseSensitive ? 1 : 0)
        | (lastOptions_.wholeWord ? 2 : 0)
        | (lastOptions_.useRegex ? 4 : 0);

    resultsTree_->setUpdatesEnabled(false);
    for (const SearchHit& hit : result.hits) {
        QTreeWidgetItem* item = new QTreeWidgetItem(resultsTree_);
        const QString fileName = QFileInfo(hit.filePath).fileName();
        item->setText(0, QStringLiteral("%1:%2\n%3")
                             .arg(fileName)
                             .arg(hit.line)
                             .arg(hit.lineText));
        item->setData(0, Qt::UserRole, hit.filePath);
        item->setData(0, Qt::UserRole + 1, hit.line);
        item->setData(0, Qt::UserRole + 2, hit.lineText);
        item->setData(0, Qt::UserRole + 3, lastQuery_);
        item->setData(0, Qt::UserRole + 4, optionFlags);
        item->setToolTip(0, QStringLiteral("%1:%2\n%3")
                                .arg(hit.filePath)
                                .arg(hit.line)
                                .arg(hit.lineText));
    }
    resultsTree_->setUpdatesEnabled(true);

    const int count = result.hits.size();
    if (result.truncated) {
        statusLabel_->setText(QStringLiteral("%1 个结果（已截断）").arg(count));
        emit statusMessage(QStringLiteral("找到 %1 个结果（已截断）").arg(count));
    } else {
        statusLabel_->setText(QStringLiteral("%1 个结果").arg(count));
        emit statusMessage(QStringLiteral("找到 %1 个结果").arg(count));
    }
}

void SearchPanel::updateRootLabel()
{
    if (rootPath_.isEmpty()) {
        rootLabel_->setText(QStringLiteral("未打开文件夹"));
        rootLabel_->setToolTip(QString());
        return;
    }
    rootLabel_->setToolTip(rootPath_);
    const int available = qMax(48, width() - 16);
    rootLabel_->setText(rootLabel_->fontMetrics().elidedText(rootPath_, Qt::ElideMiddle, available));
}

void SearchPanel::setStatusText(const QString& text)
{
    statusLabel_->setText(text);
    emit statusMessage(text);
}

void SearchPanel::activateItem(QTreeWidgetItem* item)
{
    if (!item || closing_) {
        return;
    }
    const QString filePath = item->data(0, Qt::UserRole).toString();
    const int line = item->data(0, Qt::UserRole + 1).toInt();
    if (filePath.isEmpty() || line <= 0) {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (lastActivatedItem_ == item && now - lastActivatedAtMs_ < kActivationDedupeMs) {
        return;
    }
    lastActivatedItem_ = item;
    lastActivatedAtMs_ = now;

    emit hitActivated(filePath, line);
    emit statusMessage(QStringLiteral("打开 %1:%2")
                           .arg(QFileInfo(filePath).fileName())
                           .arg(line));
}

} // namespace qingmo
