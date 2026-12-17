// QingMo - 主窗口实现
#include "ui/mainwindow.h"

#include "core/appearancesettings.h"
#include "core/draftstore.h"
#include "core/sessionstore.h"
#include "editor/codeeditor.h"
#include "export/exporter.h"
#include "export/siteexporter.h"
#include "extensions/pluginmanager.h"
#include "extensions/templatemarket.h"
#include "knowledge/flashcardstore.h"
#include "knowledge/historystore.h"
#include "knowledge/templatestore.h"
#include "ui/appearancesettingsdialog.h"
#include "ui/appicons.h"
#include "ui/backlinkspanel.h"
#include "ui/commandpalette.h"
#include "ui/databaseviewdialog.h"
#include "ui/documenttab.h"
#include "ui/filetreepanel.h"
#include "ui/flashcarddialog.h"
#include "ui/historydialog.h"
#include "ui/knowledgegraphdialog.h"
#include "ui/loadingoverlay.h"
#include "ui/mergedocumentsdialog.h"
#include "ui/mindmapview.h"
#include "ui/pluginmanagerdialog.h"
#include "ui/searchpanel.h"
#include "ui/splitdocumentdialog.h"
#include "ui/syncmanagerdialog.h"
#include "ui/tabletoolbar.h"
#include "ui/templatedialog.h"
#include "ui/templatemarketdialog.h"
#include "ui/titlebar.h"
#include "ui/viewmodeswitcher.h"

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QCursor>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSettings>
#include <QSizePolicy>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QWindow>
#include <QVBoxLayout>

#include <functional>

namespace qingmo {

namespace {

constexpr int kMaxRecentFiles = 10;

QString appVersion()
{
    return QStringLiteral("0.1.0");
}

/** 离屏平台不支持窗口激活，跳过可避免无意义的 QWARN。 */
bool isOffscreenPlatform()
{
    return QGuiApplication::platformName().compare(QLatin1String("offscreen"), Qt::CaseInsensitive) == 0;
}

/** 构造导出上下文：路径基准、预览样式、图表配色，以及与预览共享的主题结构与正文字号。 */
ExportContext makeExportContext(DocumentTab* tab)
{
    ExportContext ctx;
    const Theme& t = tab->theme();
    const AppearanceSettings& appearance = tab->appearanceSettings();
    ctx.baseUrl = QUrl::fromLocalFile(tab->baseDirectory() + QLatin1Char('/'));
    ctx.css = t.previewCss(tab->previewFontSize()) + QLatin1Char('\n')
        + appearanceCss(appearance, t);
    // 导出元数据标题使用去扩展名文件名；未命名文档保留「未命名」。
    const QString documentPath = tab->filePath();
    ctx.title = documentPath.trimmed().isEmpty() ? tab->displayName()
                                                 : exportTitleFromPath(documentPath);
    if (ctx.title.trimmed().isEmpty()) {
        ctx.title = tab->displayName();
    }
    ctx.pageMarginPx = effectivePageMargin(appearance, t, AppearanceSettings::kDefaultThemePageMarginPx);
    ctx.diagramStyle.background = t.previewBg;
    ctx.diagramStyle.text = t.previewText;
    ctx.diagramStyle.muted = t.previewMuted;
    ctx.diagramStyle.accent = t.accent;
    ctx.diagramStyle.border = t.previewBorder;
    ctx.diagramStyle.fontSizePx = qMax(12, tab->previewFontSize() * 4 / 3);
    ctx.diagramStyle.maxWidth = 760.0;
    // theme 指针在导出调用期间有效（tab 生命周期覆盖整个同步导出过程）
    ctx.theme = &tab->theme();
    ctx.themeFontPt = tab->previewFontSize();
    return ctx;
}

/**
 * 标签栏关闭按钮：自绘高对比 X 图标，随主题配色并在悬停时以强调色圆角底高亮。
 * 使用 QTabBar::setTabButton 替换系统默认关闭按钮，保证深/浅主题下均清晰可见。
 */
class TabCloseButton : public QAbstractButton
{
public:
    explicit TabCloseButton(QWidget* parent = nullptr)
        : QAbstractButton(parent)
    {
        setObjectName(QStringLiteral("TabCloseButton"));
        setToolTip(QStringLiteral("关闭标签页"));
        setAccessibleName(QStringLiteral("关闭标签页"));
        setCursor(Qt::ArrowCursor);
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(18, 18);
        setAttribute(Qt::WA_Hover, true);
    }

    QSize sizeHint() const override { return QSize(18, 18); }

    void setColors(const QColor& normal, const QColor& hover, const QColor& hoverBackground)
    {
        normalColor_ = normal;
        hoverColor_ = hover;
        hoverBackground_ = hoverBackground;
        update();
    }

protected:
    void enterEvent(QEvent* event) override
    {
        hovered_ = true;
        update();
        QAbstractButton::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        hovered_ = false;
        update();
        QAbstractButton::leaveEvent(event);
    }

    void paintEvent(QPaintEvent* event) override
    {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const bool active = hovered_ || underMouse() || isDown();
        if (active) {
            QColor background = hoverBackground_;
            if (isDown()) {
                background = background.darker(112);
            }
            painter.setPen(Qt::NoPen);
            painter.setBrush(background);
            // 圆形悬停底比圆角方块更克制，与标签页胶囊/查看器圆形按钮语言一致
            painter.drawEllipse(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0));
        }
        const QColor color = active ? hoverColor_ : normalColor_;
        painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap));
        const QPointF center = QRectF(rect()).center();
        const qreal radius = 3.6;
        painter.drawLine(QPointF(center.x() - radius, center.y() - radius),
                         QPointF(center.x() + radius, center.y() + radius));
        painter.drawLine(QPointF(center.x() + radius, center.y() - radius),
                         QPointF(center.x() - radius, center.y() + radius));
    }

private:
    QColor normalColor_;
    QColor hoverColor_;
    QColor hoverBackground_;
    bool hovered_ = false;
};

/** 为标签栏每个标签安装/刷新主题化关闭按钮（已存在则只更新配色）。 */
void syncTabCloseButtons(QTabWidget* tabs, const Theme& theme)
{
    if (!tabs) {
        return;
    }
    QTabBar* bar = tabs->tabBar();
    if (!bar) {
        return;
    }
    const QColor normal = ensureContrast(theme.muted, theme.editorBg, 4.5);
    const QColor hoverBackground = theme.accent;
    const QColor preferred = contrastRatio(Qt::white, hoverBackground)
            >= contrastRatio(QColor(QStringLiteral("#1F2328")), hoverBackground)
        ? QColor(Qt::white)
        : QColor(QStringLiteral("#1F2328"));
    const QColor hover = ensureContrast(preferred, hoverBackground, 4.5);

    for (int i = 0; i < bar->count(); ++i) {
        QWidget* existing = bar->tabButton(i, QTabBar::RightSide);
        auto* button = dynamic_cast<TabCloseButton*>(existing);
        if (!button) {
            button = new TabCloseButton(bar);
            if (existing) {
                existing->hide();
                existing->deleteLater();
            }
            bar->setTabButton(i, QTabBar::RightSide, button);
            QObject::connect(button, &QAbstractButton::clicked, bar, [bar, button]() {
                int index = -1;
                for (int j = 0; j < bar->count(); ++j) {
                    if (bar->tabButton(j, QTabBar::RightSide) == button) {
                        index = j;
                        break;
                    }
                }
                if (index >= 0) {
                    QMetaObject::invokeMethod(bar, "tabCloseRequested", Qt::DirectConnection,
                                              Q_ARG(int, index));
                }
            });
        }
        button->setColors(normal, hover, hoverBackground);
        if (!button->isVisible()) {
            button->show();
        }
    }
}

/**
 * 主题菜单：带图标且可勾选的菜单项在 Qt 样式表下不会绘制原生勾选标记，
 * 这里在默认绘制后为当前选中项在右侧留白区补画强调色对勾，保证明暗主题均清晰可见。
 */
class ThemeMenu : public QMenu
{
public:
    explicit ThemeMenu(QWidget* parent = nullptr)
        : QMenu(parent)
    {
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QMenu::paintEvent(event);
        QColor checkColor = property("checkColor").value<QColor>();
        if (!checkColor.isValid()) {
            checkColor = palette().color(QPalette::Highlight);
        }
        if (!checkColor.isValid()) {
            checkColor = palette().color(QPalette::Text);
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(checkColor, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (QAction* action : actions()) {
            if (!action || action->isSeparator() || !action->isChecked()) {
                continue;
            }
            const QRect rect = actionGeometry(action);
            if (!rect.isValid()) {
                continue;
            }
            const qreal centerY = rect.center().y() + 0.5;
            const qreal right = rect.right() - 9.0;
            QPolygonF check;
            check << QPointF(right - 9.0, centerY)
                  << QPointF(right - 5.5, centerY + 3.5)
                  << QPointF(right, centerY - 3.5);
            painter.drawPolyline(check);
        }
    }
};

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    settings_ = new QSettings(QStringLiteral("QingMo"), QStringLiteral("QingMo"), this);
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    drafts_ = new DraftStore(configDir + QStringLiteral("/drafts"));
    flashcardStore_ = new FlashcardStore(configDir + QStringLiteral("/flashcards.json"));
    flashcardStore_->load();
    templateStore_ = new TemplateStore(configDir + QStringLiteral("/templates.json"));
    if (!templateStore_->load()) {
        templateStore_->ensureDefaults();
    }
    pluginManager_ = new PluginManager(templateStore_, QString(), QString(), QString(), this);
    templateMarket_ = new TemplateMarket(templateStore_, QString(), this);
    connect(pluginManager_, &PluginManager::commandsChanged, this,
            &MainWindow::rebuildPluginCommandMenu);
    connect(pluginManager_, &PluginManager::pluginsChanged, this, [this]() {
        rebuildPluginCommandMenu();
        updateExtensionStatus();
    });
    connect(pluginManager_, &PluginManager::templatesChanged, this, [this]() {
        rebuildPluginCommandMenu();
        if (templateDialog_) {
            templateDialog_->refresh();
        }
        refreshKnowledge();
    });
    connect(pluginManager_, &PluginManager::statusMessage, this, [this](const QString& message) {
        if (statusBar()) {
            statusBar()->showMessage(message, 3500);
        }
    });
    connect(pluginManager_, &PluginManager::themesChanged, this,
            &MainWindow::handlePluginThemesChanged);
    // 提前扫描插件，确保启动时主题菜单与偏好校验能识别插件主题贡献
    pluginManager_->scan();
    connect(templateMarket_, &TemplateMarket::itemsChanged, this, [this]() {
        if (templateMarketDialog_) {
            templateMarketDialog_->refreshFromMarket();
        }
    });
    connect(templateMarket_, &TemplateMarket::stateChanged, this, [this]() {
        if (templateDialog_) {
            templateDialog_->refresh();
        }
        if (templateMarketDialog_) {
            templateMarketDialog_->refreshFromMarket();
        }
        refreshKnowledge();
    });
    connect(templateMarket_, &TemplateMarket::statusMessage, this, [this](const QString& message) {
        if (statusBar()) {
            statusBar()->showMessage(message, 3500);
        }
    });
    draftTimer_ = new QTimer(this);
    draftTimer_->setSingleShot(true);
    draftTimer_->setInterval(1200);
    connect(draftTimer_, &QTimer::timeout, this, &MainWindow::saveDraftsNow);
    mindMapRefreshTimer_ = new QTimer(this);
    mindMapRefreshTimer_->setSingleShot(true);
    mindMapRefreshTimer_->setInterval(200);
    connect(mindMapRefreshTimer_, &QTimer::timeout, this, &MainWindow::refreshMindMap);
    knowledgeRefreshTimer_ = new QTimer(this);
    knowledgeRefreshTimer_->setSingleShot(true);
    knowledgeRefreshTimer_->setInterval(150);
    connect(knowledgeRefreshTimer_, &QTimer::timeout, this, &MainWindow::refreshKnowledge);
    workspaceRootTimer_ = new QTimer(this);
    workspaceRootTimer_->setSingleShot(true);
    workspaceRootTimer_->setInterval(300);
    connect(workspaceRootTimer_, &QTimer::timeout, this, [this]() {
        if (pendingWorkspaceRoot_.isEmpty()) {
            return;
        }
        const QString root = pendingWorkspaceRoot_;
        pendingWorkspaceRoot_.clear();
        workspaceIndex_.setRoot(root);
        refreshKnowledge();
    });
    viewModeDebounceTimer_ = new QTimer(this);
    viewModeDebounceTimer_->setSingleShot(true);
    viewModeDebounceTimer_->setInterval(260);
    connect(viewModeDebounceTimer_, &QTimer::timeout, this, &MainWindow::flushPendingViewMode);
    loadPreferences();

    setWindowTitle(QStringLiteral("QingMo"));
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAcceptDrops(true);
    resize(1180, 760);
    setMinimumSize(640, 420);

    menuBar_ = new QMenuBar(this);
    menuBar_->setObjectName(QStringLiteral("AppMenuBar"));
    menuBar_->setNativeMenuBar(false);
    titleBar_ = new TitleBar(menuBar_, this);
    setMenuWidget(titleBar_);
    connect(titleBar_, &TitleBar::minimizeRequested, this, &QWidget::showMinimized);
    connect(titleBar_, &TitleBar::maximizeRestoreRequested, this, [this]() {
        if (isMaximized()) {
            showNormal();
        } else {
            showMaximized();
        }
    });
    connect(titleBar_, &TitleBar::closeRequested, this, &QWidget::close);
    qApp->installEventFilter(this);

    buildActions();
    buildCentral();
    buildMenus();
    buildToolBar();
    buildStatusBar();
    wireSidebar();

    // 初始化开关状态
    actToggleSidebar_->setChecked(sidebarVisible_);
    actTogglePreview_->setChecked(previewVisible_);
    actPreviewOnly_->setChecked(previewOnly_);
    actToggleWrap_->setChecked(wrapEnabled_);
    actToggleOrientation_->setChecked(verticalSplit_);
    actFocusMode_->setChecked(false);
    actTypewriter_->setChecked(typewriterMode_);
    sidebar_->setVisible(sidebarVisible_);

    applyTheme(themeId_);
    syncViewModeUi();

    if (!geom_.isEmpty()) {
        restoreGeometry(geom_);
    }
    if (!winState_.isEmpty()) {
        restoreState(winState_);
    }
    if (!splitterState_.isEmpty()) {
        mainSplitter_->restoreState(splitterState_);
    } else {
        mainSplitter_->setSizes({268, 912});
    }

    // 初始目录：未指定文件夹时先显示用户主目录，打开文件后再切到文件所在目录
    const QString startDir = folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_;
    if (QFileInfo(startDir).isDir()) {
        const QString absStart = QDir(startDir).absolutePath();
        fileTree_->setRootPath(absStart);
        if (searchPanel_) {
            searchPanel_->setRootPath(absStart);
        }
    }

    if (!folderRoot_.isEmpty() && QFileInfo(folderRoot_).isDir()) {
        workspaceIndex_.setRoot(QDir(folderRoot_).absolutePath());
    }
    refreshKnowledge();
    rebuildRecentMenu();
    rebuildPluginCommandMenu();
    updateExtensionStatus();
}

MainWindow::~MainWindow()
{
    if (activeLoadConnection_) {
        disconnect(activeLoadConnection_);
        activeLoadConnection_ = QMetaObject::Connection();
    }
    ++activeLoadOpId_;
    pendingOpenQueue_.clear();
    if (activeLoadTab_) {
        activeLoadTab_->cancelLoad();
        activeLoadTab_ = nullptr;
    }
    activeLoadPath_.clear();
    if (knowledgeRefreshTimer_) {
        knowledgeRefreshTimer_->stop();
    }
    if (workspaceRootTimer_) {
        workspaceRootTimer_->stop();
    }
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    if (pluginManagerDialog_) {
        delete pluginManagerDialog_.data();
    }
    if (templateMarketDialog_) {
        delete templateMarketDialog_.data();
    }
    if (appearanceDialog_) {
        delete appearanceDialog_.data();
    }
    delete pluginManager_;
    pluginManager_ = nullptr;
    delete templateMarket_;
    templateMarket_ = nullptr;
    delete flashcardStore_;
    delete templateStore_;
    delete historyStore_;
}

void MainWindow::loadPreferences()
{
    settings_->beginGroup(QStringLiteral("ui"));
    themeId_ = settings_->value(QStringLiteral("themeId")).toString();
    if (themeId_.isEmpty()) {
        themeId_ = settings_->value(QStringLiteral("theme"), 0).toInt() == 1
                       ? defaultDarkThemeId()
                       : defaultLightThemeId();
    }
    // 插件主题 id 以 plugin: 开头；即使当前未启用也先保留，由 applyTheme 统一回退并写回设置
    if (!isThemeAvailable(themeId_) && !themeId_.startsWith(QStringLiteral("plugin:"))) {
        themeId_ = defaultLightThemeId();
    }
    lastLightThemeId_ = settings_->value(QStringLiteral("lastLightTheme")).toString();
    if (lastLightThemeId_.isEmpty() || !isThemeAvailable(lastLightThemeId_)) {
        lastLightThemeId_ = defaultLightThemeId();
    }
    lastDarkThemeId_ = settings_->value(QStringLiteral("lastDarkTheme")).toString();
    if (lastDarkThemeId_.isEmpty() || !isThemeAvailable(lastDarkThemeId_)) {
        lastDarkThemeId_ = defaultDarkThemeId();
    }
    typewriterMode_ = settings_->value(QStringLiteral("typewriterMode"), false).toBool();
    editorFontPt_ = qBound(7, settings_->value(QStringLiteral("editorFontPt"), 11).toInt(), 32);
    previewFontPt_ = qBound(8, settings_->value(QStringLiteral("previewFontPt"), 11).toInt(), 36);
    wrapEnabled_ = settings_->value(QStringLiteral("wrap"), true).toBool();
    previewVisible_ = settings_->value(QStringLiteral("previewVisible"), true).toBool();
    previewOnly_ = settings_->value(QStringLiteral("previewOnly"), false).toBool();
    if (previewOnly_) {
        previewVisible_ = true;
    }
    sidebarVisible_ = settings_->value(QStringLiteral("sidebarVisible"), true).toBool();
    verticalSplit_ = settings_->value(QStringLiteral("verticalSplit"), false).toBool();
    folderRoot_ = settings_->value(QStringLiteral("folderRoot")).toString();
    recentFiles_ = settings_->value(QStringLiteral("recentFiles")).toStringList();
    geom_ = settings_->value(QStringLiteral("geometry")).toByteArray();
    winState_ = settings_->value(QStringLiteral("windowState")).toByteArray();
    splitterState_ = settings_->value(QStringLiteral("splitter")).toByteArray();
    settings_->endGroup();
    appearance_ = AppearanceSettings();
    appearance_.fromSettings(*settings_);
}

void MainWindow::saveSettings()
{
    settings_->beginGroup(QStringLiteral("ui"));
    settings_->setValue(QStringLiteral("theme"), theme_.dark ? 1 : 0);
    settings_->setValue(QStringLiteral("themeId"), themeId_);
    settings_->setValue(QStringLiteral("lastLightTheme"), lastLightThemeId_);
    settings_->setValue(QStringLiteral("lastDarkTheme"), lastDarkThemeId_);
    settings_->setValue(QStringLiteral("typewriterMode"), typewriterMode_);
    settings_->setValue(QStringLiteral("editorFontPt"), editorFontPt_);
    settings_->setValue(QStringLiteral("previewFontPt"), previewFontPt_);
    settings_->setValue(QStringLiteral("wrap"), wrapEnabled_);
    settings_->setValue(QStringLiteral("previewVisible"), previewVisible_);
    settings_->setValue(QStringLiteral("previewOnly"), previewOnly_);
    settings_->setValue(QStringLiteral("sidebarVisible"), sidebarVisible_);
    settings_->setValue(QStringLiteral("verticalSplit"), verticalSplit_);
    settings_->setValue(QStringLiteral("folderRoot"), folderRoot_);
    settings_->setValue(QStringLiteral("recentFiles"), recentFiles_);
    settings_->setValue(QStringLiteral("geometry"), saveGeometry());
    settings_->setValue(QStringLiteral("windowState"), saveState());
    if (mainSplitter_) {
        settings_->setValue(QStringLiteral("splitter"), mainSplitter_->saveState());
    }
    settings_->endGroup();
    appearance_.toSettings(*settings_);
    settings_->sync();
}

void MainWindow::buildActions()
{
    actUndo_ = new QAction(QStringLiteral("撤销"), this);
    actUndo_->setShortcut(QKeySequence::Undo);
    connect(actUndo_, &QAction::triggered, this, [this]() {
        if (DocumentTab* t = currentTab()) {
            t->editor()->undo();
        }
    });
    actRedo_ = new QAction(QStringLiteral("重做"), this);
    actRedo_->setShortcut(QKeySequence::Redo);
    connect(actRedo_, &QAction::triggered, this, [this]() {
        if (DocumentTab* t = currentTab()) {
            t->editor()->redo();
        }
    });
    actCut_ = new QAction(QStringLiteral("剪切"), this);
    actCut_->setShortcut(QKeySequence::Cut);
    connect(actCut_, &QAction::triggered, this, [this]() {
        if (DocumentTab* t = currentTab()) {
            t->editor()->cut();
        }
    });
    actCopy_ = new QAction(QStringLiteral("复制"), this);
    actCopy_->setShortcut(QKeySequence::Copy);
    connect(actCopy_, &QAction::triggered, this, [this]() {
        if (DocumentTab* t = currentTab()) {
            t->editor()->copy();
        }
    });
    actPaste_ = new QAction(QStringLiteral("粘贴"), this);
    actPaste_->setShortcut(QKeySequence::Paste);
    connect(actPaste_, &QAction::triggered, this, [this]() {
        if (DocumentTab* t = currentTab()) {
            t->editor()->paste();
        }
    });
    actSelectAll_ = new QAction(QStringLiteral("全选"), this);
    actSelectAll_->setShortcut(QKeySequence::SelectAll);
    connect(actSelectAll_, &QAction::triggered, this, [this]() {
        if (DocumentTab* t = currentTab()) {
            t->editor()->selectAll();
        }
    });

    actNew_ = new QAction(QStringLiteral("新建"), this);
    actNew_->setShortcut(QKeySequence::New);
    actNew_->setStatusTip(QStringLiteral("新建标签页"));
    connect(actNew_, &QAction::triggered, this, &MainWindow::newFile);

    actOpenFile_ = new QAction(QStringLiteral("打开文件…"), this);
    actOpenFile_->setShortcut(QKeySequence::Open);
    connect(actOpenFile_, &QAction::triggered, this, &MainWindow::openFileDialog);

    actOpenFolder_ = new QAction(QStringLiteral("打开文件夹…"), this);
    actOpenFolder_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+O")));
    connect(actOpenFolder_, &QAction::triggered, this, &MainWindow::openFolderDialog);

    actMergeDocuments_ = new QAction(QStringLiteral("合并 Markdown 文档…"), this);
    actMergeDocuments_->setObjectName(QStringLiteral("ActionMergeDocuments"));
    actMergeDocuments_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+M")));
    actMergeDocuments_->setStatusTip(QStringLiteral("按顺序合并多个 Markdown 文档为新文件"));
    connect(actMergeDocuments_, &QAction::triggered, this, &MainWindow::showMergeDocuments);

    actSplitDocument_ = new QAction(QStringLiteral("拆分当前文档…"), this);
    actSplitDocument_->setObjectName(QStringLiteral("ActionSplitDocument"));
    actSplitDocument_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+L")));
    actSplitDocument_->setStatusTip(QStringLiteral("按标题级别、行数或大小拆分当前 Markdown 文档"));
    actSplitDocument_->setEnabled(false);
    connect(actSplitDocument_, &QAction::triggered, this, &MainWindow::showSplitDocument);

    actSave_ = new QAction(QStringLiteral("保存"), this);
    actSave_->setShortcut(QKeySequence::Save);
    connect(actSave_, &QAction::triggered, this, &MainWindow::saveCurrent);

    actSaveAs_ = new QAction(QStringLiteral("另存为…"), this);
    actSaveAs_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    connect(actSaveAs_, &QAction::triggered, this, &MainWindow::saveCurrentAs);

    actHistory_ = new QAction(QStringLiteral("历史版本…"), this);
    actHistory_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+H")));
    actHistory_->setStatusTip(QStringLiteral("查看并恢复当前文档的本地历史版本"));
    connect(actHistory_, &QAction::triggered, this, &MainWindow::showHistory);

    actExportHtml_ = new QAction(QStringLiteral("导出为 HTML…"), this);
    connect(actExportHtml_, &QAction::triggered, this, &MainWindow::exportCurrentHtml);

    actExportPdf_ = new QAction(QStringLiteral("导出为 PDF…"), this);
    connect(actExportPdf_, &QAction::triggered, this, &MainWindow::exportCurrentPdf);

    actExportDocx_ = new QAction(QStringLiteral("导出为 Word (.docx)…"), this);
    connect(actExportDocx_, &QAction::triggered, this, &MainWindow::exportCurrentDocx);

    actExportEpub_ = new QAction(QStringLiteral("导出为 EPUB…"), this);
    connect(actExportEpub_, &QAction::triggered, this, &MainWindow::exportCurrentEpub);

    actCloseTab_ = new QAction(QStringLiteral("关闭标签页"), this);
    actCloseTab_->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));
    connect(actCloseTab_, &QAction::triggered, this, [this]() {
        const int idx = tabs_->currentIndex();
        if (idx >= 0) {
            closeTab(idx);
        }
    });

    actQuit_ = new QAction(QStringLiteral("退出"), this);
    actQuit_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Q")));
    connect(actQuit_, &QAction::triggered, this, &QWidget::close);

    actFind_ = new QAction(QStringLiteral("查找…"), this);
    actFind_->setShortcut(QKeySequence::Find);
    connect(actFind_, &QAction::triggered, this, &MainWindow::showFind);

    actReplace_ = new QAction(QStringLiteral("替换…"), this);
    actReplace_->setShortcut(QKeySequence(QStringLiteral("Ctrl+H")));
    connect(actReplace_, &QAction::triggered, this, [this]() {
        if (DocumentTab* tab = currentTab()) {
            tab->focusReplace();
        }
    });

    actFolderSearch_ = new QAction(QStringLiteral("在文件夹中搜索…"), this);
    actFolderSearch_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    actFolderSearch_->setStatusTip(QStringLiteral("在当前文件夹的 Markdown/文本文件中搜索内容"));
    connect(actFolderSearch_, &QAction::triggered, this, &MainWindow::showFolderSearch);

    actCommandPalette_ = new QAction(QStringLiteral("命令面板"), this);
    actCommandPalette_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+P")));
    connect(actCommandPalette_, &QAction::triggered, this, &MainWindow::showCommandPalette);

    actZoomIn_ = new QAction(QStringLiteral("放大字号"), this);
    actZoomIn_->setShortcut(QKeySequence::ZoomIn);
    connect(actZoomIn_, &QAction::triggered, this, &MainWindow::zoomIn);

    actZoomOut_ = new QAction(QStringLiteral("缩小字号"), this);
    actZoomOut_->setShortcut(QKeySequence::ZoomOut);
    connect(actZoomOut_, &QAction::triggered, this, &MainWindow::zoomOut);

    actZoomReset_ = new QAction(QStringLiteral("重置字号"), this);
    actZoomReset_->setShortcut(QKeySequence(QStringLiteral("Ctrl+0")));
    connect(actZoomReset_, &QAction::triggered, this, &MainWindow::resetZoom);

    actToggleSidebar_ = new QAction(QStringLiteral("侧边栏"), this);
    actToggleSidebar_->setCheckable(true);
    actToggleSidebar_->setShortcut(QKeySequence(QStringLiteral("Ctrl+B")));
    connect(actToggleSidebar_, &QAction::toggled, this, [this](bool on) {
        sidebarVisible_ = on;
        if (sidebar_) {
            sidebar_->setVisible(on);
        }
    });

    actTogglePreview_ = new QAction(QStringLiteral("预览"), this);
    actTogglePreview_->setCheckable(true);
    actTogglePreview_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    connect(actTogglePreview_, &QAction::toggled, this, [this](bool on) {
        previewVisible_ = on;
        if (!on && previewOnly_) {
            // 全预览模式下关闭预览：退出全预览，恢复源码编辑区
            actPreviewOnly_->setChecked(false);
        }
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* t = tabAt(i)) {
                t->setPreviewVisible(on);
            }
        }
    });

    actPreviewOnly_ = new QAction(QStringLiteral("全预览模式"), this);
    actPreviewOnly_->setCheckable(true);
    actPreviewOnly_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+P")));
    actPreviewOnly_->setStatusTip(QStringLiteral("隐藏源码编辑区，仅显示渲染预览"));
    connect(actPreviewOnly_, &QAction::toggled, this, [this](bool on) {
        if (on) {
            DocumentTab* current = currentTab();
            if (current && current->isIrModeEnabled()) {
                if (!commitIrEditForTab(current)) {
                    QSignalBlocker blocker(actPreviewOnly_);
                    actPreviewOnly_->setChecked(false);
                    return;
                }
                QString err;
                if (!current->setIrModeEnabled(false, &err)) {
                    if (!err.isEmpty() && statusBar()) {
                        statusBar()->showMessage(err, 4000);
                    }
                    QSignalBlocker blocker(actPreviewOnly_);
                    actPreviewOnly_->setChecked(false);
                    return;
                }
                // 退出 IR 触发的 irModeChanged 会按标签页原状态重同步勾选，这里恢复本次请求的勾选。
                if (!actPreviewOnly_->isChecked()) {
                    QSignalBlocker blocker(actPreviewOnly_);
                    actPreviewOnly_->setChecked(true);
                }
            }
        }
        previewOnly_ = on;
        if (on && !actTogglePreview_->isChecked()) {
            actTogglePreview_->setChecked(true);
        }
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* t = tabAt(i)) {
                t->setPreviewOnly(on);
            }
        }
        if (!on) {
            if (DocumentTab* t = currentTab()) {
                t->editor()->setFocus();
            }
        }
    });

    actIrMode_ = new QAction(QStringLiteral("即时渲染模式"), this);
    actIrMode_->setObjectName(QStringLiteral("ActionIrMode"));
    actIrMode_->setCheckable(true);
    actIrMode_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+I")));
    actIrMode_->setStatusTip(QStringLiteral("即时渲染：点击块编辑 Markdown 原文，Esc 取消 · Ctrl+Enter 提交"));
    connect(actIrMode_, &QAction::toggled, this, [this](bool on) {
        DocumentTab* tab = currentTab();
        if (!tab) {
            syncIrModeAction();
            return;
        }
        QString reason;
        if (!tab->setIrModeEnabled(on, &reason)) {
            if (!reason.isEmpty() && statusBar()) {
                statusBar()->showMessage(reason, 4000);
            }
            syncIrModeAction();
            return;
        }
        if (on) {
            // 与全预览模式互斥：进入 IR 时清除全预览勾选（退出 IR 后恢复该标签页原视图状态）。
            if (actPreviewOnly_ && actPreviewOnly_->isChecked()) {
                {
                    QSignalBlocker blocker(actPreviewOnly_);
                    actPreviewOnly_->setChecked(false);
                }
                previewOnly_ = false;
                for (int i = 0; i < tabs_->count(); ++i) {
                    DocumentTab* t = tabAt(i);
                    if (t && t != tab) {
                        t->setPreviewOnly(false);
                    }
                }
            }
            if (statusBar()) {
                statusBar()->showMessage(
                    QStringLiteral("即时渲染：点击块编辑 · Esc 取消 · Ctrl+Enter 提交"), 3500);
            }
        }
        syncIrModeAction();
    });

    viewModeGroup_ = new QActionGroup(this);
    viewModeGroup_->setExclusive(true);
    auto makeViewModeAction = [this](const QString& text, const QString& objectName,
                                     const QString& toolTip) {
        QAction* act = new QAction(text, this);
        act->setObjectName(objectName);
        act->setCheckable(true);
        act->setToolTip(toolTip);
        act->setStatusTip(toolTip);
        viewModeGroup_->addAction(act);
        return act;
    };
    actViewSplit_ = makeViewModeAction(QStringLiteral("分屏"), QStringLiteral("ActionViewModeSplit"),
                                       QStringLiteral("源码编辑与预览分屏显示"));
    actViewSource_ = makeViewModeAction(QStringLiteral("纯源码"), QStringLiteral("ActionViewModeSource"),
                                        QStringLiteral("隐藏预览，仅显示源码编辑区"));
    actViewIr_ = makeViewModeAction(QStringLiteral("即时渲染"), QStringLiteral("ActionViewModeIr"),
                                    QStringLiteral("即时渲染：以块浮层编辑 Markdown 原文"));
    actViewPreview_ = makeViewModeAction(QStringLiteral("全预览"), QStringLiteral("ActionViewModePreview"),
                                         QStringLiteral("隐藏源码编辑区，仅显示渲染预览"));
    actViewSplit_->setChecked(true);
    connect(actViewSplit_, &QAction::triggered, this,
            [this]() { applyViewMode(DocumentTab::ViewMode::Split); });
    connect(actViewSource_, &QAction::triggered, this,
            [this]() { applyViewMode(DocumentTab::ViewMode::SourceOnly); });
    connect(actViewIr_, &QAction::triggered, this,
            [this]() { applyViewMode(DocumentTab::ViewMode::Ir); });
    connect(actViewPreview_, &QAction::triggered, this,
            [this]() { applyViewMode(DocumentTab::ViewMode::PreviewOnly); });

    actToggleTheme_ = new QAction(QStringLiteral("切换深浅主题"), this);
    actToggleTheme_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+D")));
    connect(actToggleTheme_, &QAction::triggered, this, &MainWindow::toggleTheme);

    actToggleOrientation_ = new QAction(QStringLiteral("上下分栏"), this);
    actToggleOrientation_->setCheckable(true);
    actToggleOrientation_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+H")));
    connect(actToggleOrientation_, &QAction::toggled, this, [this](bool on) {
        verticalSplit_ = on;
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* t = tabAt(i)) {
                t->setVerticalSplit(on);
            }
        }
    });

    actToggleWrap_ = new QAction(QStringLiteral("自动换行"), this);
    actToggleWrap_->setCheckable(true);
    actToggleWrap_->setShortcut(QKeySequence(QStringLiteral("Alt+Z")));
    connect(actToggleWrap_, &QAction::toggled, this, [this](bool on) {
        wrapEnabled_ = on;
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* t = tabAt(i)) {
                t->setLineWrapEnabled(on);
            }
        }
    });

    actRefreshPreview_ = new QAction(QStringLiteral("刷新预览"), this);
    actRefreshPreview_->setShortcut(QKeySequence(Qt::Key_F5));
    connect(actRefreshPreview_, &QAction::triggered, this, &MainWindow::refreshPreview);

    actFocusMode_ = new QAction(QStringLiteral("专注模式"), this);
    actFocusMode_->setCheckable(true);
    actFocusMode_->setShortcut(QKeySequence(Qt::Key_F8));
    actFocusMode_->setStatusTip(QStringLiteral("隐藏菜单/工具栏/侧栏/状态栏，专注写作 (F8 退出 / Esc)"));
    // 同时挂到主窗口自身：专注模式会隐藏菜单栏/工具栏，仅挂在其中会让 F8 快捷键失效无法退出。
    addAction(actFocusMode_);
    connect(actFocusMode_, &QAction::toggled, this, &MainWindow::setFocusMode);

    actTypewriter_ = new QAction(QStringLiteral("打字机模式"), this);
    actTypewriter_->setCheckable(true);
    actTypewriter_->setShortcut(QKeySequence(Qt::Key_F9));
    actTypewriter_->setStatusTip(QStringLiteral("光标所在行始终保持在视野中间 (F9)"));
    connect(actTypewriter_, &QAction::toggled, this, [this](bool on) {
        typewriterMode_ = on;
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* t = tabAt(i)) {
                t->editor()->setTypewriterMode(on);
            }
        }
        statusBar()->showMessage(on ? QStringLiteral("打字机模式：开启")
                                    : QStringLiteral("打字机模式：关闭"),
                                 2000);
    });

    actDatabaseView_ = new QAction(QStringLiteral("数据库视图"), this);
    actDatabaseView_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+D")));
    actDatabaseView_->setStatusTip(QStringLiteral("以表格查看工作区全部笔记、标签与 front matter 字段"));
    connect(actDatabaseView_, &QAction::triggered, this, &MainWindow::showDatabaseView);

    actReviewCards_ = new QAction(QStringLiteral("闪卡复习"), this);
    actReviewCards_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+R")));
    actReviewCards_->setStatusTip(QStringLiteral("复习笔记中 Q:/A: 块生成的闪卡"));
    connect(actReviewCards_, &QAction::triggered, this, &MainWindow::showFlashcardReview);

    actTemplates_ = new QAction(QStringLiteral("模板片段…"), this);
    actTemplates_->setObjectName(QStringLiteral("ActionTemplates"));
    actTemplates_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+T")));
    actTemplates_->setStatusTip(QStringLiteral("管理并插入 Markdown 模板与代码片段"));
    connect(actTemplates_, &QAction::triggered, this, &MainWindow::showTemplates);

    actRefreshKnowledge_ = new QAction(QStringLiteral("刷新知识库索引"), this);
    actRefreshKnowledge_->setStatusTip(QStringLiteral("重新扫描当前文件夹中的笔记、链接与闪卡"));
    connect(actRefreshKnowledge_, &QAction::triggered, this, &MainWindow::refreshKnowledgeIndex);

    actAppearanceSettings_ = new QAction(QStringLiteral("外观设置…"), this);
    actAppearanceSettings_->setObjectName(QStringLiteral("ActionAppearanceSettings"));
    actAppearanceSettings_->setShortcut(QKeySequence(QStringLiteral("Ctrl+,")));
    actAppearanceSettings_->setStatusTip(QStringLiteral("自定义预览字体族、行距、页边距与 CSS"));
    connect(actAppearanceSettings_, &QAction::triggered, this, &MainWindow::showAppearanceSettings);

    actTemplateMarket_ = new QAction(QStringLiteral("模板集市…"), this);
    actTemplateMarket_->setObjectName(QStringLiteral("ActionTemplateMarket"));
    actTemplateMarket_->setStatusTip(QStringLiteral("离线浏览、搜索并安装模板分享包"));
    connect(actTemplateMarket_, &QAction::triggered, this, &MainWindow::showTemplateMarket);

    actPluginManager_ = new QAction(QStringLiteral("插件管理…"), this);
    actPluginManager_->setObjectName(QStringLiteral("ActionPluginManager"));
    actPluginManager_->setStatusTip(QStringLiteral("管理声明式插件与插件命令"));
    connect(actPluginManager_, &QAction::triggered, this, &MainWindow::showPluginManager);

    actMindMap_ = new QAction(QStringLiteral("思维导图…"), this);
    actMindMap_->setObjectName(QStringLiteral("ActionMindMap"));
    actMindMap_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+M")));
    actMindMap_->setStatusTip(QStringLiteral("以思维导图查看当前文档标题结构并点击跳转"));
    connect(actMindMap_, &QAction::triggered, this, &MainWindow::showMindMap);

    actKnowledgeGraph_ = new QAction(QStringLiteral("知识图谱…"), this);
    actKnowledgeGraph_->setObjectName(QStringLiteral("ActionKnowledgeGraph"));
    actKnowledgeGraph_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+G")));
    actKnowledgeGraph_->setStatusTip(QStringLiteral("可视化当前工作区笔记之间的双向链接关系"));
    connect(actKnowledgeGraph_, &QAction::triggered, this, &MainWindow::showKnowledgeGraph);

    actSyncBackup_ = new QAction(QStringLiteral("同步与备份…"), this);
    actSyncBackup_->setObjectName(QStringLiteral("ActionSyncBackup"));
    actSyncBackup_->setStatusTip(QStringLiteral("将当前工作区同步到本地目录、WebDAV 或 Git 仓库"));
    connect(actSyncBackup_, &QAction::triggered, this, &MainWindow::showSyncBackup);

    actExportStaticSite_ = new QAction(QStringLiteral("导出静态站点…"), this);
    actExportStaticSite_->setObjectName(QStringLiteral("ActionExportStaticSite"));
    actExportStaticSite_->setStatusTip(QStringLiteral("把当前工作区导出为可离线浏览的多页静态 HTML 站点"));
    connect(actExportStaticSite_, &QAction::triggered, this, &MainWindow::showExportStaticSite);

    actAbout_ = new QAction(QStringLiteral("关于 QingMo"), this);
    connect(actAbout_, &QAction::triggered, this, &MainWindow::showAbout);

    tableToolBar_ = new TableToolBar(this);
    connect(tableToolBar_, &TableToolBar::statusMessage, this, [this](const QString& message) {
        if (statusBar()) {
            statusBar()->showMessage(message, 4000);
        }
    });
}

void MainWindow::buildCentral()
{
    mainSplitter_ = new QSplitter(Qt::Horizontal, this);
    mainSplitter_->setChildrenCollapsible(false);
    mainSplitter_->setHandleWidth(1);
    setCentralWidget(mainSplitter_);

    sidebar_ = new QTabWidget(mainSplitter_);
    sidebar_->setObjectName(QStringLiteral("SidebarTabs"));
    sidebar_->setDocumentMode(true);
    sidebar_->setMinimumWidth(256);
    // 16px 线性图标配合新线宽，在 9pt 标签旁保持清晰可辨（旧 12px 过细难辨）
    sidebar_->setIconSize(QSize(16, 16));
    if (QTabBar* tabBar = sidebar_->tabBar()) {
        tabBar->setExpanding(true);
        tabBar->setDrawBase(false);
        QFont tabFont = tabBar->font();
        tabFont.setPointSize(9);
        tabBar->setFont(tabFont);
    }

    fileTree_ = new FileTreePanel(sidebar_);
    sidebar_->addTab(fileTree_, QStringLiteral("文件"));

    outline_ = new QTreeWidget(sidebar_);
    outline_->setObjectName(QStringLiteral("OutlineTree"));
    outline_->setHeaderHidden(true);
    outline_->setUniformRowHeights(true);
    outline_->setIndentation(14);
    outline_->setColumnCount(1);
    outline_->setRootIsDecorated(true);
    outline_->setSelectionMode(QAbstractItemView::SingleSelection);
    sidebar_->addTab(outline_, QStringLiteral("大纲"));

    searchPanel_ = new SearchPanel(sidebar_);
    sidebar_->addTab(searchPanel_, QStringLiteral("搜索"));

    backlinksPanel_ = new BacklinksPanel(sidebar_);
    sidebar_->addTab(backlinksPanel_, QStringLiteral("链接"));
    connect(sidebar_, &QTabWidget::currentChanged, this, &MainWindow::updateSidebarTabIcons);

    connect(searchPanel_, &SearchPanel::statusMessage, this, [this](const QString& msg) {
        statusBar()->showMessage(msg, 4000);
    });
    connect(searchPanel_, &SearchPanel::hitActivated, this, [this](const QString& path, int line) {
        openFile(path);
        DocumentTab* tab = currentTab();
        if (tab && tab->filePath() == QFileInfo(path).absoluteFilePath()) {
            scrollEditorToLine(qMax(0, line - 1));
        }
    });

    tabs_ = new QTabWidget(mainSplitter_);
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setElideMode(Qt::ElideMiddle);
    tabs_->setUsesScrollButtons(true);
    tabs_->setFocusPolicy(Qt::NoFocus);

    connect(tabs_, &QTabWidget::currentChanged, this, &MainWindow::onCurrentTabChanged);
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    if (QTabBar* tabBar = tabs_->tabBar()) {
        connect(tabBar, &QTabBar::tabMoved, this, [this](int, int) {
            syncTabCloseButtons(tabs_, theme_);
        });
    }
    syncTabCloseButtons(tabs_, theme_);

    mainSplitter_->addWidget(sidebar_);
    mainSplitter_->addWidget(tabs_);
    mainSplitter_->setStretchFactor(0, 0);
    mainSplitter_->setStretchFactor(1, 1);
}

void MainWindow::wireSidebar()
{
    connect(fileTree_, &FileTreePanel::fileActivated, this, &MainWindow::openFile);

    if (backlinksPanel_) {
        connect(backlinksPanel_, &BacklinksPanel::locationActivated, this,
                [this](const QString& path, int line) {
                    openFile(path);
                    scrollEditorToLine(qMax(0, line));
                });
        connect(backlinksPanel_, &BacklinksPanel::wikiTargetActivated, this,
                &MainWindow::openWikiTarget);
    }

    connect(outline_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item) {
            return;
        }
        const int line = item->data(0, Qt::UserRole).toInt();
        scrollEditorToLine(line);
        if (DocumentTab* tab = currentTab()) {
            tab->scrollPreviewToHeading(item->data(0, Qt::UserRole + 3).toInt(),
                                        item->data(0, Qt::UserRole + 1).toInt(),
                                        item->data(0, Qt::UserRole + 2).toString());
        }
    });
}

void MainWindow::buildMenus()
{
    QMenu* fileMenu = menuBar_->addMenu(QStringLiteral("文件"));
    fileMenu->addAction(actNew_);
    fileMenu->addAction(actOpenFile_);
    fileMenu->addAction(actOpenFolder_);
    recentMenu_ = fileMenu->addMenu(QStringLiteral("最近打开"));
    fileMenu->addSeparator();
    fileMenu->addAction(actMergeDocuments_);
    fileMenu->addAction(actSplitDocument_);
    fileMenu->addSeparator();
    fileMenu->addAction(actSave_);
    fileMenu->addAction(actSaveAs_);
    fileMenu->addAction(actHistory_);
    fileMenu->addAction(actSyncBackup_);
    fileMenu->addSeparator();
    exportMenu_ = fileMenu->addMenu(QStringLiteral("导出"));
    exportMenu_->addAction(actExportHtml_);
    exportMenu_->addAction(actExportPdf_);
    exportMenu_->addAction(actExportDocx_);
    exportMenu_->addAction(actExportEpub_);
    fileMenu->addSeparator();
    fileMenu->addAction(actCloseTab_);
    fileMenu->addAction(actQuit_);

    QMenu* editMenu = menuBar_->addMenu(QStringLiteral("编辑"));
    editMenu->addAction(actUndo_);
    editMenu->addAction(actRedo_);
    editMenu->addSeparator();
    editMenu->addAction(actCut_);
    editMenu->addAction(actCopy_);
    editMenu->addAction(actPaste_);
    editMenu->addAction(actSelectAll_);
    editMenu->addSeparator();
    editMenu->addAction(actFind_);
    editMenu->addAction(actReplace_);
    editMenu->addAction(actFolderSearch_);

    QMenu* tableMenu = menuBar_->addMenu(QStringLiteral("表格"));
    if (tableToolBar_) {
        tableToolBar_->addCommandsToMenu(tableMenu);
    }

    QMenu* viewMenu = menuBar_->addMenu(QStringLiteral("视图"));
    QMenu* viewModeMenu = viewMenu->addMenu(QStringLiteral("视图模式"));
    viewModeMenu->setObjectName(QStringLiteral("ViewModeMenu"));
    viewModeMenu->addAction(actViewSplit_);
    viewModeMenu->addAction(actViewSource_);
    viewModeMenu->addAction(actViewIr_);
    viewModeMenu->addAction(actViewPreview_);
    viewMenu->addSeparator();
    viewMenu->addAction(actToggleSidebar_);
    viewMenu->addAction(actTogglePreview_);
    viewMenu->addAction(actPreviewOnly_);
    viewMenu->addAction(actIrMode_);
    viewMenu->addAction(actToggleOrientation_);
    viewMenu->addAction(actToggleWrap_);
    viewMenu->addSeparator();
    viewMenu->addAction(actFocusMode_);
    viewMenu->addAction(actTypewriter_);
    viewMenu->addSeparator();
    viewMenu->addAction(actMindMap_);
    viewMenu->addAction(actRefreshPreview_);
    viewMenu->addSeparator();
    viewMenu->addAction(actZoomIn_);
    viewMenu->addAction(actZoomOut_);
    viewMenu->addAction(actZoomReset_);
    viewMenu->addSeparator();
    viewMenu->addAction(actToggleTheme_);

    // 主题子菜单：浅色 / 深色分组 + 插件主题子菜单
    themeMenu_ = new ThemeMenu(viewMenu);
    themeMenu_->setTitle(QStringLiteral("主题样式"));
    viewMenu->addMenu(themeMenu_);
    themeGroup_ = new QActionGroup(this);
    themeGroup_->setExclusive(true);
    rebuildThemeMenu();
    viewMenu->addAction(actAppearanceSettings_);
    viewMenu->addSeparator();
    viewMenu->addAction(actCommandPalette_);

    QMenu* knowledgeMenu = menuBar_->addMenu(QStringLiteral("知识库"));
    knowledgeMenu->addAction(actDatabaseView_);
    knowledgeMenu->addAction(actKnowledgeGraph_);
    knowledgeMenu->addAction(actReviewCards_);
    knowledgeMenu->addAction(actTemplates_);
    knowledgeMenu->addSeparator();
    knowledgeMenu->addAction(actExportStaticSite_);
    knowledgeMenu->addAction(actRefreshKnowledge_);

    extensionMenu_ = menuBar_->addMenu(QStringLiteral("扩展"));
    extensionMenu_->setObjectName(QStringLiteral("ExtensionMenu"));
    extensionMenu_->addAction(actTemplateMarket_);
    extensionMenu_->addAction(actPluginManager_);
    pluginCommandsSeparator_ = extensionMenu_->addSeparator();
    pluginCommandsMenu_ = extensionMenu_->addMenu(QStringLiteral("插件命令"));
    pluginCommandsMenu_->setObjectName(QStringLiteral("PluginCommandsMenu"));
    rebuildPluginCommandMenu();
    updateExtensionStatus();

    QMenu* helpMenu = menuBar_->addMenu(QStringLiteral("帮助"));
    QAction* shortcutsAct = helpMenu->addAction(QStringLiteral("快捷键一览"));
    connect(shortcutsAct, &QAction::triggered, this, &MainWindow::showShortcuts);
    helpMenu->addSeparator();
    helpMenu->addAction(actAbout_);

    // 菜单关闭后若指针已离开菜单栏，清除残留的激活/焦点高亮，避免“文件”等一直保持选中外观
    for (QAction* topAction : menuBar_->actions()) {
        QMenu* menu = topAction ? topAction->menu() : nullptr;
        if (!menu) {
            continue;
        }
        connect(menu, &QMenu::aboutToHide, this, [this]() {
            QTimer::singleShot(0, this, [this]() {
                if (!menuBar_ || QApplication::activePopupWidget()) {
                    return;
                }
                const QRect barRect(menuBar_->mapToGlobal(QPoint(0, 0)), menuBar_->size());
                if (!barRect.contains(QCursor::pos())) {
                    menuBar_->setActiveAction(nullptr);
                    if (menuBar_->hasFocus()) {
                        menuBar_->clearFocus();
                    }
                }
            });
        });
    }
}

void MainWindow::buildToolBar()
{
    toolBar_ = addToolBar(QStringLiteral("主工具栏"));
    toolBar_->setObjectName(QStringLiteral("MainToolBar"));
    toolBar_->setMovable(false);
    toolBar_->setFloatable(false);
    toolBar_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    toolBar_->setIconSize(QSize(19, 19));
    toolBar_->addAction(actNew_);
    toolBar_->addAction(actOpenFile_);
    toolBar_->addAction(actOpenFolder_);
    toolBar_->addAction(actSave_);
    toolBar_->addSeparator();
    toolBar_->addAction(actToggleSidebar_);
    toolBar_->addAction(actTogglePreview_);
    toolBar_->addAction(actPreviewOnly_);
    toolBar_->addAction(actToggleOrientation_);
    toolBar_->addAction(actRefreshPreview_);
    toolBar_->addSeparator();
    viewModeSwitcher_ = new ViewModeSwitcher(toolBar_);
    connect(viewModeSwitcher_, &ViewModeSwitcher::modeRequested, this, &MainWindow::applyViewMode);
    toolBar_->addWidget(viewModeSwitcher_);
    toolBar_->addSeparator();
    toolBar_->addAction(actFind_);
    toolBar_->addAction(actReplace_);

    QWidget* spacer = new QWidget(toolBar_);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolBar_->addWidget(spacer);

    toolBar_->addAction(actFocusMode_);
    toolBar_->addAction(actCommandPalette_);
    themeButton_ = new QToolButton(toolBar_);
    themeButton_->setObjectName(QStringLiteral("ThemeButton"));
    themeButton_->setText(QStringLiteral("主题"));
    themeButton_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    themeButton_->setPopupMode(QToolButton::InstantPopup);
    themeButton_->setMenu(themeMenu_);
    themeButton_->setToolTip(QStringLiteral("切换主题样式"));
    toolBar_->addWidget(themeButton_);

    if (tableToolBar_) {
        addToolBarBreak(Qt::TopToolBarArea);
        addToolBar(Qt::TopToolBarArea, tableToolBar_);
    }
}

void MainWindow::buildStatusBar()
{
    cursorLabel_ = new QLabel(QStringLiteral("行 1, 列 1"), this);
    statsLabel_ = new QLabel(QStringLiteral("0 字 · 0 字符 · 1 行"), this);
    metaLabel_ = new QLabel(QStringLiteral("UTF-8 · LF"), this);
    extensionStatusLabel_ = new QLabel(this);
    extensionStatusLabel_->setObjectName(QStringLiteral("ExtensionStatusLabel"));
    extensionStatusLabel_->setTextFormat(Qt::PlainText);
    extensionStatusLabel_->setCursor(Qt::PointingHandCursor);
    extensionStatusLabel_->setVisible(false);
    extensionStatusLabel_->installEventFilter(this);
    statusBar()->addPermanentWidget(cursorLabel_);
    statusBar()->addPermanentWidget(statsLabel_);
    statusBar()->addPermanentWidget(metaLabel_);
    statusBar()->addPermanentWidget(extensionStatusLabel_);
    statusBar()->setSizeGripEnabled(true);
}

DocumentTab* MainWindow::tabAt(int index) const
{
    if (!tabs_ || index < 0 || index >= tabs_->count()) {
        return nullptr;
    }
    return qobject_cast<DocumentTab*>(tabs_->widget(index));
}

DocumentTab* MainWindow::currentTab() const
{
    return tabs_ ? tabAt(tabs_->currentIndex()) : nullptr;
}

DocumentTab* MainWindow::addTab()
{
    DocumentTab* tab = new DocumentTab(tabs_);
    tab->setTheme(theme_);
    tab->setAppearanceSettings(appearance_);
    tab->editor()->setEditorFontSize(editorFontPt_);
    tab->setPreviewFontSize(previewFontPt_);
    tab->setLineWrapEnabled(wrapEnabled_);
    tab->setPreviewVisible(previewVisible_);
    tab->setPreviewOnly(previewOnly_);
    tab->setVerticalSplit(verticalSplit_);
    tab->editor()->setTypewriterMode(typewriterMode_);
    tab->setWorkspaceIndex(&workspaceIndex_);

    connect(tab, &DocumentTab::modificationChanged, this, [this, tab](bool modified) {
        updateTabTitle(tab);
        if (tab == currentTab()) {
            updateWindowTitle();
        }
        if (modified) {
            scheduleDraftSave();
        } else {
            clearDraftForTab(tab);
        }
    });
    connect(tab->editor(), &QPlainTextEdit::textChanged, this, [this, tab]() {
        if (tab->isModified()) {
            scheduleDraftSave();
        }
        if (tab == currentTab() && mindMapDialog_ && mindMapDialog_->isVisible()
            && mindMapRefreshTimer_) {
            mindMapRefreshTimer_->start();
        }
    });
    connect(tab->editor(), &QPlainTextEdit::undoAvailable, this, [this, tab](bool) {
        if (tab == currentTab()) {
            updateEditActions();
        }
    });
    connect(tab->editor(), &QPlainTextEdit::redoAvailable, this, [this, tab](bool) {
        if (tab == currentTab()) {
            updateEditActions();
        }
    });
    connect(tab->editor(), &QPlainTextEdit::copyAvailable, this, [this, tab](bool) {
        if (tab == currentTab()) {
            updateEditActions();
        }
    });
    connect(tab, &DocumentTab::externalFileChanged, this, [this, tab](const QString&) {
        handleExternalChange(tab, false);
    });
    connect(tab, &DocumentTab::externalFileRemoved, this, [this, tab](const QString&) {
        handleExternalChange(tab, true);
    });
    connect(tab, &DocumentTab::cursorPositionChanged, this, [this, tab](int line, int col) {
        if (tab == currentTab()) {
            cursorLabel_->setText(QStringLiteral("行 %1, 列 %2").arg(line).arg(col));
        }
    });
    connect(tab, &DocumentTab::statsChanged, this, [this, tab](const Stats& stats) {
        if (tab == currentTab()) {
            QString text = QStringLiteral("%1 字 · %2 字符 · %3 行")
                               .arg(stats.wordsComputed ? QString::number(stats.words) : QStringLiteral("–"))
                               .arg(stats.chars)
                               .arg(stats.lines);
            statsLabel_->setText(text);
        }
    });
    connect(tab, &DocumentTab::headingsChanged, this, [this, tab](const QVector<Heading>& headings) {
        if (tab == currentTab()) {
            updateOutline(headings);
        }
    });
    connect(tab, &DocumentTab::openFileRequested, this, &MainWindow::openFile);
    connect(tab, &DocumentTab::wikiLinkActivated, this, &MainWindow::openWikiTarget);
    connect(tab, &DocumentTab::zoomRequested, this, [this](int delta) {
        if (delta > 0) {
            zoomIn();
        } else if (delta < 0) {
            zoomOut();
        }
    });
    connect(tab, &DocumentTab::statusMessage, this, [this](const QString& msg) {
        statusBar()->showMessage(msg, 3500);
    });
    connect(tab, &DocumentTab::irModeChanged, this, [this, tab](bool enabled) {
        if (tab != currentTab()) {
            return;
        }
        syncIrModeAction();
        if (!enabled && actPreviewOnly_) {
            // IR 退出后按标签页恢复的全预览状态同步动作勾选。
            const bool only = tab->isPreviewOnly();
            previewOnly_ = only;
            QSignalBlocker blocker(actPreviewOnly_);
            actPreviewOnly_->setChecked(only);
            if (only && actTogglePreview_ && !actTogglePreview_->isChecked()) {
                QSignalBlocker toggleBlocker(actTogglePreview_);
                actTogglePreview_->setChecked(true);
            }
        }
        syncViewModeUi();
    });
    connect(tab, &DocumentTab::viewModeChanged, this, [this, tab](DocumentTab::ViewMode) {
        if (tab == currentTab()) {
            syncViewModeUi();
        }
    });

    const int idx = tabs_->addTab(tab, QStringLiteral("未命名"));
    syncTabCloseButtons(tabs_, theme_);
    tabs_->setCurrentIndex(idx);
    updateTabTitle(tab);
    return tab;
}

void MainWindow::newFile()
{
    DocumentTab* tab = addTab();
    tab->setUntitledText();
    // setUntitledText 在阻塞信号下重置 modified=false，需重新刷新标签标题去掉初始脏标记。
    updateTabTitle(tab);
    tab->editor()->setFocus();
    updateWindowTitle();
}

void MainWindow::openFileDialog()
{
    const QString startDir = currentTab() && !currentTab()->filePath().isEmpty()
                                 ? QFileInfo(currentTab()->filePath()).absolutePath()
                                 : (folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_);
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("打开文件"), startDir,
        QStringLiteral("Markdown (*.md *.markdown *.mdown *.mkd);;文本文件 (*.txt);;所有文件 (*)"));
    openFiles(files);
}

void MainWindow::openFolderDialog()
{
    const QString startDir = folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_;
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("打开文件夹"), startDir);
    if (!dir.isEmpty()) {
        openFolder(dir);
    }
}

void MainWindow::showMergeDocuments()
{
    if (!commitIrEditForTab(currentTab())) {
        return;
    }
    MergeDocumentsDialog dialog(theme_, this);
    if (DocumentTab* tab = currentTab()) {
        dialog.setCurrentDocument(tab->filePath(), tab->displayName(), tab->editor()->toPlainText());
    }
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString mergedPath = dialog.mergedFilePath();
    if (mergedPath.isEmpty()) {
        return;
    }
    const int mergedCount = dialog.documentCount();
    openFile(mergedPath);
    QString message = QStringLiteral("已合并 %1 个文档：%2").arg(mergedCount).arg(mergedPath);
    if (!dialog.warnings().isEmpty()) {
        message += QStringLiteral("（%1）").arg(dialog.warnings().join(QStringLiteral("；")));
    }
    if (statusBar()) {
        statusBar()->showMessage(message, 5000);
    }
}

void MainWindow::showSplitDocument()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("当前没有可拆分的文档"), 3000);
        }
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    const QString content = tab->editor()->toPlainText();
    if (content.trimmed().isEmpty()) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("当前文档为空，无法拆分"), 3000);
        }
        return;
    }
    SplitDocumentDialog dialog(tab->filePath(), tab->displayName(), content, theme_, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString dir = dialog.outputDirectory();
    const QStringList files = dialog.generatedFiles();
    bool workspaceTouched = false;
    for (const QString& file : files) {
        if (isWorkspacePath(file)) {
            workspaceIndex_.updateFile(QFileInfo(file).absoluteFilePath());
            workspaceTouched = true;
        }
    }
    if (workspaceTouched) {
        refreshKnowledge();
    }
    if (statusBar()) {
        statusBar()->showMessage(
            QStringLiteral("已拆分为 %1 个文件：%2").arg(files.size()).arg(dir), 5000);
    }
}

void MainWindow::openFolder(const QString& path)
{
    QFileInfo fi(path);
    if (!fi.isDir()) {
        return;
    }
    folderRoot_ = fi.absoluteFilePath();
    if (fileTree_) {
        fileTree_->setRootPath(folderRoot_);
    }
    if (searchPanel_) {
        searchPanel_->setRootPath(folderRoot_);
    }
    workspaceIndex_.setRoot(folderRoot_);
    refreshKnowledge();
    if (!sidebarVisible_) {
        actToggleSidebar_->setChecked(true);
    }
    sidebar_->setCurrentWidget(fileTree_);
    statusBar()->showMessage(QStringLiteral("已打开文件夹：") + folderRoot_, 3000);
}

void MainWindow::openFiles(const QStringList& paths)
{
    bool hasLarge = false;
    for (const QString& p : paths) {
        if (isLargeFileForAsyncLoad(p)) {
            hasLarge = true;
            break;
        }
    }
    if (!hasLarge) {
        // 全部为小文件：保持原有同步循环打开行为（既有测试与交互语义不变）
        for (const QString& p : paths) {
            openFile(p);
        }
        return;
    }
    // 批次中含大文件（>= 256 KiB）：整批按路径顺序进入串行异步打开队列
    enqueueOpenPaths(paths);
}

void MainWindow::handleForwardedFiles(const QStringList& paths)
{
    if (!paths.isEmpty()) {
        openFiles(paths);
    }
    if (isMinimized()) {
        showNormal();
    } else {
        show();
    }
    raise();
    activateWindow();
}

bool MainWindow::openInTab(DocumentTab* tab, const QString& path)
{
    QString error;
    if (!tab->loadFile(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("打开失败"),
                             error + QStringLiteral("\n\n") + path);
        return false;
    }
    if (isWorkspacePath(path)) {
        workspaceIndex_.updateFile(QFileInfo(path).absoluteFilePath());
    }
    updateTabTitle(tab);
    refreshKnowledge();
    return true;
}

void MainWindow::openFile(const QString& path)
{
    QFileInfo fi(path);
    if (!fi.exists()) {
        QMessageBox::warning(this, QStringLiteral("打开失败"),
                             QStringLiteral("文件不存在：\n") + path);
        return;
    }
    if (fi.isDir()) {
        openFolder(fi.absoluteFilePath());
        return;
    }
    const QString abs = fi.absoluteFilePath();

    for (int i = 0; i < tabs_->count(); ++i) {
        DocumentTab* t = tabAt(i);
        if (t && !t->filePath().isEmpty() && t->filePath() == abs) {
            tabs_->setCurrentIndex(i);
            t->editor()->setFocus();
            return;
        }
    }
    if (activeLoadPath_ == abs) {
        if (activeLoadTab_) {
            const int idx = tabs_->indexOf(activeLoadTab_.data());
            if (idx >= 0) {
                tabs_->setCurrentIndex(idx);
                activeLoadTab_->editor()->setFocus();
            }
        }
        return;
    }
    if (isPathQueuedOrLoading(abs)) {
        return;
    }
    if (isLargeFileForAsyncLoad(abs)) {
        // 单个大文件也进入队列（1 项批次），避免同步 loadFile 卡住主线程
        enqueueOpenPaths(QStringList{abs});
        return;
    }

    DocumentTab* reuse = nullptr;
    if (DocumentTab* cur = currentTab()) {
        if (cur->filePath().isEmpty() && !cur->isModified() && cur->editor()->document()->isEmpty()
            && !cur->isLoadInProgress() && !cur->isLoading()) {
            reuse = cur;
        }
    }
    DocumentTab* tab = reuse ? reuse : addTab();
    if (!openInTab(tab, abs)) {
        if (!reuse) {
            tabs_->removeTab(tabs_->indexOf(tab));
            tab->deleteLater();
            if (tabs_->count() == 0) {
                newFile();
            }
        }
        return;
    }
    if (folderRoot_.isEmpty()) {
        openFolder(fi.absolutePath());
    }
    rememberRecent(abs);
    if (tab == currentTab()) {
        metaLabel_->setText(tab->metaLabel());
        updateWindowTitle();
    }
    tab->editor()->setFocus();
    statusBar()->showMessage(QStringLiteral("已打开：") + abs, 3000);
}

QString MainWindow::normalizeOpenPath(const QString& path) const
{
    if (path.isEmpty()) {
        return QString();
    }
    return QFileInfo(path).absoluteFilePath();
}

bool MainWindow::isLargeFileForAsyncLoad(const QString& path) const
{
    if (path.isEmpty()) {
        return false;
    }
    const QFileInfo fi(path);
    if (!fi.exists() || fi.isDir()) {
        return false;
    }
    // 仅按文件字节数判断阈值，避免为了估算字符数而同步读取大文件
    return fi.size() >= DocumentTab::kLargeFileLoadBytes;
}

bool MainWindow::isPathQueuedOrLoading(const QString& absolutePath) const
{
    const QString abs = normalizeOpenPath(absolutePath);
    if (abs.isEmpty()) {
        return false;
    }
    if (activeLoadPath_ == abs) {
        return true;
    }
    for (const PendingOpen& item : pendingOpenQueue_) {
        if (normalizeOpenPath(item.path) == abs) {
            return true;
        }
    }
    return false;
}

void MainWindow::enqueueOpenPaths(const QStringList& paths)
{
    if (paths.isEmpty()) {
        return;
    }
    const bool wasActive = openQueueActive_;
    QStringList accepted;
    for (const QString& raw : paths) {
        if (raw.isEmpty()) {
            continue;
        }
        const QFileInfo fi(raw);
        if (fi.exists() && fi.isDir()) {
            openFolder(fi.absoluteFilePath());
            continue;
        }
        const QString abs = normalizeOpenPath(raw);
        if (DocumentTab* existing = findTabByPath(abs)) {
            const int idx = tabs_->indexOf(existing);
            if (idx >= 0) {
                tabs_->setCurrentIndex(idx);
                existing->editor()->setFocus();
            }
            continue;
        }
        if (activeLoadPath_ == abs) {
            if (activeLoadTab_) {
                const int idx = tabs_->indexOf(activeLoadTab_.data());
                if (idx >= 0) {
                    tabs_->setCurrentIndex(idx);
                    activeLoadTab_->editor()->setFocus();
                }
            }
            continue;
        }
        if (isPathQueuedOrLoading(abs) || accepted.contains(abs)) {
            continue;
        }
        accepted.append(abs);
    }
    if (accepted.isEmpty()) {
        return;
    }
    if (!wasActive) {
        if (workspaceRootTimer_) {
            workspaceRootTimer_->stop();
        }
        if (knowledgeRefreshTimer_ && knowledgeRefreshTimer_->isActive()) {
            knowledgeRefreshTimer_->stop();
            pendingKnowledgeRefresh_ = true;
        }
        if (openQueueSummaryLabel_) {
            openQueueSummaryLabel_->clear();
            openQueueSummaryLabel_->hide();
        }
        openQueueActive_ = true;
        openQueueTotal_ = 0;
        openQueueCurrent_ = 0;
        openQueueCompleted_ = 0;
        openQueueCancelCount_ = 0;
        openQueueErrors_.clear();
    }
    for (const QString& abs : accepted) {
        pendingOpenQueue_.enqueue(PendingOpen{abs});
        ++openQueueTotal_;
    }
    if (!wasActive) {
        openQueueCurrent_ = 1;
        // 延后到事件循环启动：先累积同批/连续追加的全部路径，使首个遮罩即可显示准确的 i/N
        QTimer::singleShot(0, this, &MainWindow::processNextQueuedOpen);
    } else {
        // 批次进行中追加：更新总数并刷新当前遮罩上的队列胶囊
        updateActiveLoadOverlayQueueInfo();
    }
}

void MainWindow::updateActiveLoadOverlayQueueInfo()
{
    if (!activeLoadTab_) {
        return;
    }
    const int current = openQueueCurrent_ > 0 ? openQueueCurrent_ : 1;
    if (LoadingOverlay* overlay = activeLoadTab_->loadingOverlay()) {
        overlay->setQueueInfo(current, openQueueTotal_);
    }
}

void MainWindow::processNextQueuedOpen()
{
    if (!openQueueActive_ || activeLoadTab_ || !activeLoadPath_.isEmpty()) {
        return;
    }
    while (!pendingOpenQueue_.isEmpty()) {
        const PendingOpen item = pendingOpenQueue_.dequeue();
        const QString abs = normalizeOpenPath(item.path);
        openQueueCurrent_ = openQueueCompleted_ + 1;
        if (DocumentTab* existing = findTabByPath(abs)) {
            // 入队后到开始前已被其他入口打开：跳过并推进
            const int idx = tabs_->indexOf(existing);
            if (idx >= 0) {
                tabs_->setCurrentIndex(idx);
            }
            ++openQueueCompleted_;
            continue;
        }
        const QFileInfo fi(abs);
        if (!fi.exists()) {
            const QString name = fi.fileName().isEmpty() ? abs : fi.fileName();
            openQueueErrors_.append(QStringLiteral("%1：%2").arg(name, QStringLiteral("文件不存在")));
            ++openQueueCompleted_;
            continue;
        }
        if (fi.isDir()) {
            openFolder(fi.absoluteFilePath());
            ++openQueueCompleted_;
            continue;
        }
        DocumentTab* reuse = nullptr;
        if (DocumentTab* cur = currentTab()) {
            if (cur->filePath().isEmpty() && !cur->isModified() && cur->editor()->document()->isEmpty()
                && !cur->isLoadInProgress() && !cur->isLoading()) {
                reuse = cur;
            }
        }
        DocumentTab* tab = reuse ? reuse : addTab();
        activeLoadTab_ = tab;
        activeLoadPath_ = abs;
        activeLoadTabReused_ = (reuse != nullptr);
        ++activeLoadOpId_;
        const quint64 opId = activeLoadOpId_;
        if (activeLoadConnection_) {
            disconnect(activeLoadConnection_);
            activeLoadConnection_ = QMetaObject::Connection();
        }
        activeLoadConnection_ = connect(
            tab, &DocumentTab::loadFinished, this,
            [this, tab, opId, abs](bool ok, const QString& error) {
                if (opId != activeLoadOpId_ || activeLoadTab_.data() != tab || activeLoadPath_ != abs) {
                    return;
                }
                handleActiveLoadFinished(ok, error);
            });
        if (tab->loadingOverlay()) {
            tab->loadingOverlay()->setQueueInfo(openQueueCurrent_, openQueueTotal_);
        }
        tab->beginLoadFile(abs);
        return;
    }
    finishOpenQueueIfDrained();
}

void MainWindow::handleActiveLoadFinished(bool ok, const QString& error)
{
    if (activeLoadConnection_) {
        disconnect(activeLoadConnection_);
        activeLoadConnection_ = QMetaObject::Connection();
    }
    const QPointer<DocumentTab> tab = activeLoadTab_;
    const QString abs = activeLoadPath_;
    const bool reused = activeLoadTabReused_;
    activeLoadTab_ = nullptr;
    activeLoadPath_.clear();
    activeLoadTabReused_ = false;
    ++activeLoadOpId_;
    ++openQueueCompleted_;
    const bool cancelled = !ok && error == QStringLiteral("已取消");
    if (ok && tab) {
        DocumentTab* t = tab.data();
        if (folderRoot_.isEmpty()) {
            openFolderForQueue(QFileInfo(abs).absolutePath());
        }
        if (isWorkspacePath(abs)) {
            workspaceIndex_.updateFile(QFileInfo(abs).absoluteFilePath());
        }
        updateTabTitle(t);
        scheduleKnowledgeRefresh();
        rememberRecent(abs);
        applyPendingSessionRestore(abs, t);
        if (t == currentTab()) {
            metaLabel_->setText(t->metaLabel());
            updateWindowTitle();
            t->editor()->setFocus();
            statusBar()->showMessage(QStringLiteral("已打开：") + abs, 3000);
        }
    } else {
        if (cancelled) {
            ++openQueueCancelCount_;
        } else {
            const QString name = QFileInfo(abs).fileName().isEmpty() ? abs : QFileInfo(abs).fileName();
            openQueueErrors_.append(QStringLiteral("%1：%2")
                                        .arg(name, error.isEmpty() ? QStringLiteral("打开失败") : error));
        }
        if (tab) {
            DocumentTab* t = tab.data();
            if (t->loadingOverlay()) {
                t->loadingOverlay()->hideNow();
            }
            if (!reused) {
                const int idx = tabs_->indexOf(t);
                if (idx >= 0) {
                    tabs_->removeTab(idx);
                }
                t->deleteLater();
                if (tabs_->count() == 0) {
                    newFile();
                }
            }
        }
    }
    processNextQueuedOpen();
}

void MainWindow::cancelActiveLoadTab(DocumentTab* tab, bool countAsCancelled)
{
    Q_UNUSED(tab);
    if (activeLoadConnection_) {
        disconnect(activeLoadConnection_);
        activeLoadConnection_ = QMetaObject::Connection();
    }
    const QPointer<DocumentTab> active = activeLoadTab_;
    activeLoadTab_ = nullptr;
    activeLoadPath_.clear();
    activeLoadTabReused_ = false;
    ++activeLoadOpId_;
    if (countAsCancelled) {
        ++openQueueCompleted_;
        ++openQueueCancelCount_;
    }
    if (active) {
        active->cancelLoad();
    }
}

void MainWindow::finishOpenQueueIfDrained()
{
    if (!openQueueActive_ || activeLoadTab_ || !activeLoadPath_.isEmpty()
        || !pendingOpenQueue_.isEmpty()) {
        return;
    }
    const int total = openQueueTotal_;
    const int failed = openQueueErrors_.size();
    const int cancelled = openQueueCancelCount_;
    lastOpenQueueErrors_ = openQueueErrors_;
    QString summary;
    if (total > 1 || failed > 0 || cancelled > 0) {
        const int opened = qMax(0, total - failed - cancelled);
        if (failed > 0) {
            summary = QStringLiteral("已打开 %1 个文件，%2 个失败：%3")
                          .arg(opened)
                          .arg(failed)
                          .arg(openQueueErrors_.join(QStringLiteral("；")));
        } else if (cancelled > 0) {
            summary = QStringLiteral("已打开 %1 个文件，%2 个已取消").arg(opened).arg(cancelled);
        } else {
            summary = QStringLiteral("已打开 %1 个文件").arg(opened);
        }
    }
    openQueueActive_ = false;
    openQueueTotal_ = 0;
    openQueueCurrent_ = 0;
    openQueueCompleted_ = 0;
    openQueueCancelCount_ = 0;
    openQueueErrors_.clear();
    if (!pendingSessionActivePath_.isEmpty()) {
        const QString activePath = pendingSessionActivePath_;
        pendingSessionActivePath_.clear();
        if (DocumentTab* activeTab = findTabByPath(activePath)) {
            const int idx = tabs_->indexOf(activeTab);
            if (idx >= 0) {
                tabs_->setCurrentIndex(idx);
                activeTab->editor()->setFocus();
            }
        }
    }
    if (!pendingWorkspaceRoot_.isEmpty() && workspaceRootTimer_) {
        // 整个批次空闲后再重建目录索引，避免批次中周期性扫描阻塞
        workspaceRootTimer_->start();
    }
    if (pendingKnowledgeRefresh_) {
        pendingKnowledgeRefresh_ = false;
        scheduleKnowledgeRefresh();
    }
    if (!summary.isEmpty() && statusBar()) {
        // 状态栏非模态汇总：常驻标签避免被后续预览进度状态消息覆盖，同时延后一帧补一条临时消息
        if (!openQueueSummaryLabel_) {
            openQueueSummaryLabel_ = new QLabel(statusBar());
            openQueueSummaryLabel_->setObjectName(QStringLiteral("OpenQueueSummaryLabel"));
            openQueueSummaryLabel_->setContentsMargins(8, 0, 8, 0);
            statusBar()->addPermanentWidget(openQueueSummaryLabel_);
        }
        openQueueSummaryLabel_->setText(summary);
        openQueueSummaryLabel_->setToolTip(summary);
        openQueueSummaryLabel_->show();
        QTimer::singleShot(0, this, [this, summary]() {
            if (openQueueActive_ || !statusBar()) {
                return;
            }
            statusBar()->showMessage(summary, 10000);
        });
    }
}

void MainWindow::scheduleKnowledgeRefresh()
{
    if (openQueueActive_) {
        // 批次进行期间只登记一次，待队列全部完成后再刷知识库/反链面板，避免中途阻塞 UI
        pendingKnowledgeRefresh_ = true;
        return;
    }
    if (knowledgeRefreshTimer_) {
        knowledgeRefreshTimer_->start();
    } else {
        refreshKnowledge();
    }
}

void MainWindow::scheduleWorkspaceRootRebuild(const QString& root)
{
    if (root.isEmpty()) {
        return;
    }
    pendingWorkspaceRoot_ = root;
    if (!openQueueActive_) {
        if (workspaceRootTimer_) {
            workspaceRootTimer_->start();
        } else {
            workspaceIndex_.setRoot(root);
            pendingWorkspaceRoot_.clear();
            refreshKnowledge();
        }
    }
}

void MainWindow::openFolderForQueue(const QString& path)
{
    const QFileInfo fi(path);
    if (!fi.isDir()) {
        return;
    }
    folderRoot_ = fi.absoluteFilePath();
    if (fileTree_) {
        fileTree_->setRootPath(folderRoot_);
    }
    if (searchPanel_) {
        searchPanel_->setRootPath(folderRoot_);
    }
    // 目录索引全量扫描延后执行，避免在异步加载完成回调里同步递归读目录/解析阻塞 UI
    scheduleWorkspaceRootRebuild(folderRoot_);
    if (!sidebarVisible_ && actToggleSidebar_) {
        actToggleSidebar_->setChecked(true);
    }
    if (sidebar_ && fileTree_) {
        sidebar_->setCurrentWidget(fileTree_);
    }
    if (statusBar()) {
        statusBar()->showMessage(QStringLiteral("已打开文件夹：") + folderRoot_, 3000);
    }
}

void MainWindow::applyPendingSessionRestore(const QString& absPath, DocumentTab* tab)
{
    if (!tab) {
        return;
    }
    const auto it = pendingSessionRestore_.find(absPath);
    if (it == pendingSessionRestore_.end()) {
        return;
    }
    const PendingSessionState state = it.value();
    pendingSessionRestore_.erase(it);
    tab->setCursorPosition(state.cursorPosition);
    tab->setEditorScroll(state.editorScroll);
    tab->setPreviewScroll(state.previewScroll);
}

void MainWindow::rememberRecent(const QString& path)
{
    const QString abs = QFileInfo(path).absoluteFilePath();
    recentFiles_.removeAll(abs);
    recentFiles_.prepend(abs);
    while (recentFiles_.size() > kMaxRecentFiles) {
        recentFiles_.removeLast();
    }
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    if (!recentMenu_) {
        return;
    }
    recentMenu_->clear();
    if (recentFiles_.isEmpty()) {
        QAction* empty = recentMenu_->addAction(QStringLiteral("（无）"));
        empty->setEnabled(false);
        return;
    }
    for (const QString& path : recentFiles_) {
        QAction* act = recentMenu_->addAction(QFileInfo(path).fileName());
        act->setToolTip(path);
        act->setStatusTip(path);
        connect(act, &QAction::triggered, this, [this, path]() { openFile(path); });
    }
    recentMenu_->addSeparator();
    QAction* clearAct = recentMenu_->addAction(QStringLiteral("清空列表"));
    connect(clearAct, &QAction::triggered, this, [this]() {
        recentFiles_.clear();
        rebuildRecentMenu();
    });
}

bool MainWindow::commitIrEditForTab(DocumentTab* tab)
{
    if (!tab || !tab->hasActiveIrEdit()) {
        return true;
    }
    QString error;
    if (!tab->commitIrBlockEdit(&error)) {
        if (!error.isEmpty() && statusBar()) {
            statusBar()->showMessage(error, 4000);
        }
        return false;
    }
    return true;
}

void MainWindow::syncIrModeAction()
{
    if (!actIrMode_) {
        return;
    }
    DocumentTab* tab = currentTab();
    const bool on = tab && tab->isIrModeEnabled();
    QSignalBlocker blocker(actIrMode_);
    actIrMode_->setChecked(on);
}

void MainWindow::syncViewModeUi()
{
    DocumentTab* tab = currentTab();
    const DocumentTab::ViewMode mode = tab ? tab->viewMode() : DocumentTab::ViewMode::Split;
    if (viewModeSwitcher_) {
        viewModeSwitcher_->setEnabled(tab != nullptr);
        viewModeSwitcher_->setIrAvailable(true);
        viewModeSwitcher_->setMode(mode);
    }
    QAction* target = nullptr;
    switch (mode) {
    case DocumentTab::ViewMode::Split:
        target = actViewSplit_;
        break;
    case DocumentTab::ViewMode::SourceOnly:
        target = actViewSource_;
        break;
    case DocumentTab::ViewMode::Ir:
        target = actViewIr_;
        break;
    case DocumentTab::ViewMode::PreviewOnly:
        target = actViewPreview_;
        break;
    }
    for (QAction* act : {actViewSplit_, actViewSource_, actViewIr_, actViewPreview_}) {
        if (act) {
            QSignalBlocker blocker(act);
            act->setChecked(tab != nullptr && act == target);
        }
    }
    if (actPreviewOnly_) {
        QSignalBlocker blocker(actPreviewOnly_);
        actPreviewOnly_->setChecked(tab && tab->isPreviewOnly());
    }
    if (actTogglePreview_) {
        QSignalBlocker blocker(actTogglePreview_);
        const bool previewShown = tab && tab->viewMode() != DocumentTab::ViewMode::SourceOnly;
        actTogglePreview_->setChecked(tab ? previewShown : previewVisible_);
    }
    syncIrModeAction();
    if (tab) {
        previewOnly_ = tab->isPreviewOnly();
        previewVisible_ = tab->viewMode() != DocumentTab::ViewMode::SourceOnly;
    }
}

bool MainWindow::isLargeDocumentForViewModeSwitch(const DocumentTab* tab) const
{
    if (!tab || !tab->editor() || !tab->editor()->document()) {
        return false;
    }
    return tab->editor()->document()->characterCount() > DocumentTab::kSyncPreviewMaxChars;
}

void MainWindow::cancelPendingViewMode()
{
    if (viewModeDebounceTimer_) {
        viewModeDebounceTimer_->stop();
    }
    pendingViewModeTab_ = nullptr;
}

void MainWindow::reflectPendingViewModeUi(DocumentTab::ViewMode mode)
{
    if (viewModeSwitcher_) {
        viewModeSwitcher_->setMode(mode);
    }
    QAction* target = nullptr;
    switch (mode) {
    case DocumentTab::ViewMode::Split:
        target = actViewSplit_;
        break;
    case DocumentTab::ViewMode::SourceOnly:
        target = actViewSource_;
        break;
    case DocumentTab::ViewMode::Ir:
        target = actViewIr_;
        break;
    case DocumentTab::ViewMode::PreviewOnly:
        target = actViewPreview_;
        break;
    }
    for (QAction* act : {actViewSplit_, actViewSource_, actViewIr_, actViewPreview_}) {
        if (act) {
            QSignalBlocker blocker(act);
            act->setChecked(act == target);
        }
    }
    if (actPreviewOnly_) {
        QSignalBlocker blocker(actPreviewOnly_);
        actPreviewOnly_->setChecked(mode == DocumentTab::ViewMode::PreviewOnly);
    }
    if (actTogglePreview_) {
        QSignalBlocker blocker(actTogglePreview_);
        actTogglePreview_->setChecked(mode != DocumentTab::ViewMode::SourceOnly);
    }
}

void MainWindow::applyViewModeNow(DocumentTab* tab, DocumentTab::ViewMode mode)
{
    if (!tab) {
        syncViewModeUi();
        return;
    }
    QString reason;
    if (!tab->setViewMode(mode, &reason)) {
        if (!reason.isEmpty() && statusBar()) {
            statusBar()->showMessage(reason, 4000);
        }
        syncViewModeUi();
        return;
    }
    syncViewModeUi();
}

void MainWindow::flushPendingViewMode()
{
    DocumentTab* tab = pendingViewModeTab_.data();
    const DocumentTab::ViewMode mode = pendingViewMode_;
    pendingViewModeTab_ = nullptr;
    if (!tab || tab != currentTab()) {
        syncViewModeUi();
        return;
    }
    if (mode == tab->viewMode()) {
        syncViewModeUi();
        return;
    }
    applyViewModeNow(tab, mode);
}

void MainWindow::applyViewMode(DocumentTab::ViewMode mode)
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        cancelPendingViewMode();
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("当前没有打开的文档"), 3000);
        }
        syncViewModeUi();
        return;
    }
    // 已是当前真实模式：取消待处理请求并恢复勾选，避免大文档无意义重渲染
    if (mode == tab->viewMode()) {
        cancelPendingViewMode();
        syncViewModeUi();
        return;
    }
    // 大文档：连续快速切换只保留最后一次，等点击稳定后再真正应用，避免每个中间模式都触发布局/预览/公式渲染；
    // IR 模式对大文档本就不受支持（进入检查立即失败并回滚提示），无需去抖，保证错误反馈即时。
    if (mode != DocumentTab::ViewMode::Ir && isLargeDocumentForViewModeSwitch(tab)) {
        pendingViewModeTab_ = tab;
        pendingViewMode_ = mode;
        if (viewModeDebounceTimer_) {
            viewModeDebounceTimer_->start();
        } else {
            applyViewModeNow(tab, mode);
            return;
        }
        reflectPendingViewModeUi(mode);
        return;
    }
    cancelPendingViewMode();
    applyViewModeNow(tab, mode);
}

bool MainWindow::maybeSave(DocumentTab* tab)
{
    if (!tab || !tab->isModified()) {
        return true;
    }
    const QMessageBox::StandardButton ret = QMessageBox::warning(
        this, QStringLiteral("未保存的更改"),
        QStringLiteral("「%1」有未保存的更改，是否保存？").arg(tab->displayName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (ret == QMessageBox::Save) {
        return saveTab(tab, false);
    }
    return ret == QMessageBox::Discard;
}

bool MainWindow::saveTab(DocumentTab* tab, bool forceDialog)
{
    if (!tab) {
        return false;
    }
    if (!commitIrEditForTab(tab)) {
        return false;
    }
    QString path = tab->filePath();
    if (forceDialog || path.isEmpty()) {
        const QString startDir = path.isEmpty()
                                     ? (folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_)
                                     : QFileInfo(path).absolutePath();
        const QString suggested = path.isEmpty() ? startDir + QStringLiteral("/未命名.md") : path;
        path = QFileDialog::getSaveFileName(
            this, QStringLiteral("保存为"), suggested,
            QStringLiteral("Markdown (*.md *.markdown);;文本文件 (*.txt);;所有文件 (*)"));
        if (path.isEmpty()) {
            return false;
        }
        if (QFileInfo(path).suffix().isEmpty()) {
            path += QStringLiteral(".md");
        }
    }
    const QString oldDraftId = tab->draftId();
    QString error;
    if (!tab->saveToFile(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("保存失败"), error + QStringLiteral("\n\n") + path);
        return false;
    }
    recordHistorySnapshot(tab, tab->filePath());
    drafts_->remove(oldDraftId);
    clearDraftForTab(tab);
    updateTabTitle(tab);
    rememberRecent(path);
    if (tab == currentTab()) {
        metaLabel_->setText(tab->metaLabel());
        updateWindowTitle();
    }
    if (isWorkspacePath(path)) {
        workspaceIndex_.updateFile(QFileInfo(path).absoluteFilePath());
    }
    refreshKnowledge();
    statusBar()->showMessage(QStringLiteral("已保存：") + path, 3000);
    return true;
}

void MainWindow::saveCurrent()
{
    saveTab(currentTab(), false);
}

void MainWindow::saveCurrentAs()
{
    saveTab(currentTab(), true);
}

HistoryStore* MainWindow::ensureHistoryStore()
{
    if (!historyStore_) {
        historyStore_ = new HistoryStore();
    }
    if (!historyStore_->isOpen()) {
        QString error;
        if (!historyStore_->open(&error)) {
            return nullptr;
        }
    }
    return historyStore_;
}

void MainWindow::recordHistorySnapshot(DocumentTab* tab, const QString& path)
{
    if (!tab || path.trimmed().isEmpty()) {
        return;
    }
    HistoryStore* store = ensureHistoryStore();
    if (!store) {
        // 历史数据库不可用时静默跳过，不影响文档保存
        return;
    }
    QString error;
    store->saveVersion(path, tab->editor()->toPlainText(), QStringLiteral("保存"), nullptr, nullptr,
                       &error);
}

void MainWindow::closeTab(int index)
{
    DocumentTab* tab = tabAt(index);
    if (!tab) {
        return;
    }
    const bool wasActiveLoad = (tab == activeLoadTab_.data()) || tab->isLoadInProgress();
    if (!wasActiveLoad && !commitIrEditForTab(tab)) {
        return;
    }
    if (!wasActiveLoad && !maybeSave(tab)) {
        return;
    }
    if (lastActiveTab_ == tab) {
        lastActiveTab_ = nullptr;
    }
    clearDraftForTab(tab);
    if (wasActiveLoad) {
        // 先断开队列回调并递增操作序号，再取消加载，避免 cancelLoad 的 loadFinished 被当成失败
        cancelActiveLoadTab(tab, true);
    }
    tabs_->removeTab(index);
    tab->deleteLater();
    if (tabs_->count() == 0) {
        newFile();
    } else {
        onCurrentTabChanged(tabs_->currentIndex());
    }
    if (wasActiveLoad && openQueueActive_) {
        processNextQueuedOpen();
    }
}

void MainWindow::onCurrentTabChanged(int)
{
    DocumentTab* tab = currentTab();
    if (pendingViewModeTab_ && pendingViewModeTab_.data() != tab) {
        cancelPendingViewMode();
    }
    if (tab && lastActiveTab_ && lastActiveTab_ != tab && lastActiveTab_->hasActiveIrEdit()) {
        QString error;
        if (!lastActiveTab_->commitIrBlockEdit(&error)) {
            if (!error.isEmpty() && statusBar()) {
                statusBar()->showMessage(error, 4000);
            }
            if (lastActiveTab_ && tabs_) {
                QSignalBlocker blocker(tabs_);
                tabs_->setCurrentWidget(lastActiveTab_.data());
            }
            return;
        }
    }
    lastActiveTab_ = tab;
    if (fileTree_) {
        fileTree_->setSelectedFile(tab ? tab->filePath() : QString());
    }
    if (!tab) {
        if (tableToolBar_) {
            tableToolBar_->setEditor(nullptr);
        }
        if (actSplitDocument_) {
            actSplitDocument_->setEnabled(false);
        }
        updatePluginCommandStates();
        syncIrModeAction();
        syncViewModeUi();
        if (mindMapDialog_ && mindMapDialog_->isVisible()) {
            refreshMindMap();
        }
        updateWindowTitle();
        return;
    }
    if (tableToolBar_) {
        tableToolBar_->setEditor(tab->editor());
    }
    tab->applyPendingThemeUpdates();
    metaLabel_->setText(tab->metaLabel());
    const QTextCursor cur = tab->editor()->textCursor();
    cursorLabel_->setText(QStringLiteral("行 %1, 列 %2")
                              .arg(cur.blockNumber() + 1)
                              .arg(cur.positionInBlock() + 1));
    tab->refreshAnalysis();
    updateBacklinksPanel();
    updateEditActions();
    syncIrModeAction();
    if (actPreviewOnly_) {
        const bool only = tab->isPreviewOnly();
        previewOnly_ = only;
        QSignalBlocker blocker(actPreviewOnly_);
        actPreviewOnly_->setChecked(only);
    }
    syncViewModeUi();
    if (mindMapDialog_ && mindMapDialog_->isVisible()) {
        refreshMindMap();
    }
    updateWindowTitle();
}

void MainWindow::updateTabTitle(DocumentTab* tab)
{
    if (!tab) {
        return;
    }
    const int idx = tabs_->indexOf(tab);
    if (idx < 0) {
        return;
    }
    const QString name = tab->displayName();
    tabs_->setTabText(idx, tab->isModified() ? QStringLiteral("● ") + name : name);
    tabs_->setTabToolTip(idx, tab->filePath().isEmpty() ? QStringLiteral("未保存的文档") : tab->filePath());
    if (fileTree_ && tab == currentTab()) {
        fileTree_->setSelectedFile(tab->filePath());
    }
}

void MainWindow::updateWindowTitle()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        setWindowTitle(QStringLiteral("QingMo"));
        return;
    }
    setWindowTitle(QStringLiteral("QingMo — %1%2").arg(tab->displayName(),
                                                      tab->isModified() ? QStringLiteral(" ●")
                                                                        : QString()));
}

void MainWindow::updateOutline(const QVector<Heading>& headings)
{
    outline_->clear();
    struct Frame {
        int level;
        QTreeWidgetItem* item;
    };
    QVector<Frame> stack;
    for (int i = 0; i < headings.size(); ++i) {
        const Heading& h = headings.at(i);
        while (!stack.isEmpty() && stack.last().level >= h.level) {
            stack.removeLast();
        }
        QTreeWidgetItem* parent = stack.isEmpty() ? nullptr : stack.last().item;
        QTreeWidgetItem* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(outline_);
        item->setText(0, h.text);
        item->setToolTip(0, h.text);
        item->setData(0, Qt::UserRole, h.line);
        item->setData(0, Qt::UserRole + 1, h.level);
        item->setData(0, Qt::UserRole + 2, h.text);
        item->setData(0, Qt::UserRole + 3, i);
        Frame f;
        f.level = h.level;
        f.item = item;
        stack.append(f);
    }
    outline_->expandAll();
}

void MainWindow::scrollEditorToLine(int line)
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        return;
    }
    QPlainTextEdit* ed = tab->editor();
    QTextDocument* doc = ed->document();
    QTextBlock block = doc->findBlockByNumber(qMax(0, line));
    if (!block.isValid()) {
        return;
    }
    QTextCursor c(block);
    ed->setTextCursor(c);
    ed->centerCursor();
    if (!tab->isPreviewOnly() && !tab->isIrModeEnabled()) {
        ed->setFocus();
    }
}

void MainWindow::showFind()
{
    if (DocumentTab* tab = currentTab()) {
        tab->focusFind();
    }
}

void MainWindow::startup(const QStringList& filesToOpen)
{
    if (!filesToOpen.isEmpty()) {
        openFiles(filesToOpen);
    } else {
        restoreSession();
    }
    restoreDrafts();
    if (tabs_->count() == 0) {
        newFile();
    }
    if (DocumentTab* t = currentTab()) {
        metaLabel_->setText(t->metaLabel());
        updateWindowTitle();
        t->refreshAnalysis();
        t->editor()->setFocus();
    }
}

DocumentTab* MainWindow::findTabByPath(const QString& absolutePath) const
{
    const QString abs = QFileInfo(absolutePath).absoluteFilePath();
    for (int i = 0; i < tabs_->count(); ++i) {
        DocumentTab* t = tabAt(i);
        if (t && t->filePath() == abs) {
            return t;
        }
    }
    return nullptr;
}

bool MainWindow::restoreSession()
{
    SessionStore store(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                       + QStringLiteral("/session.json"));
    const Session session = store.load();
    if (session.documents.isEmpty()) {
        return false;
    }
    QStringList existingPaths;
    bool hasLarge = false;
    for (const SessionDocument& sd : session.documents) {
        if (sd.path.isEmpty() || !QFileInfo::exists(sd.path)) {
            continue;
        }
        existingPaths.append(sd.path);
        if (isLargeFileForAsyncLoad(sd.path)) {
            hasLarge = true;
        }
    }
    if (existingPaths.isEmpty()) {
        return false;
    }
    if (hasLarge) {
        // 会话含大文件：整批进入异步队列，保持会话顺序；光标/滚动在各自加载完成时恢复
        pendingSessionRestore_.clear();
        pendingSessionActivePath_.clear();
        const QString activePath =
            (session.activeIndex >= 0 && session.activeIndex < session.documents.size())
                ? normalizeOpenPath(session.documents.at(session.activeIndex).path)
                : QString();
        for (const SessionDocument& sd : session.documents) {
            if (sd.path.isEmpty() || !QFileInfo::exists(sd.path)) {
                continue;
            }
            const QString abs = normalizeOpenPath(sd.path);
            if (pendingSessionRestore_.contains(abs)) {
                continue;
            }
            PendingSessionState state;
            state.cursorPosition = sd.cursorPosition;
            state.editorScroll = sd.editorScroll;
            state.previewScroll = sd.previewScroll;
            pendingSessionRestore_.insert(abs, state);
        }
        if (!activePath.isEmpty() && pendingSessionRestore_.contains(activePath)) {
            pendingSessionActivePath_ = activePath;
        }
        openFiles(existingPaths);
        // 返回语义：至少成功入队即视为恢复流程启动成功
        return openQueueActive_ || !existingPaths.isEmpty();
    }
    int opened = 0;
    int activeTabIndex = -1;
    for (int i = 0; i < session.documents.size(); ++i) {
        const SessionDocument& sd = session.documents.at(i);
        if (sd.path.isEmpty() || !QFileInfo::exists(sd.path)) {
            continue;
        }
        openFile(sd.path);
        DocumentTab* tab = findTabByPath(sd.path);
        if (!tab) {
            continue;
        }
        tab->setCursorPosition(sd.cursorPosition);
        tab->setEditorScroll(sd.editorScroll);
        tab->setPreviewScroll(sd.previewScroll);
        if (i == session.activeIndex) {
            activeTabIndex = tabs_->indexOf(tab);
        }
        ++opened;
    }
    if (activeTabIndex >= 0) {
        tabs_->setCurrentIndex(activeTabIndex);
    }
    return opened > 0;
}

void MainWindow::saveSession()
{
    SessionStore store(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                       + QStringLiteral("/session.json"));
    Session session;
    for (int i = 0; i < tabs_->count(); ++i) {
        DocumentTab* t = tabAt(i);
        if (!t || t->filePath().isEmpty()) {
            continue;
        }
        SessionDocument sd;
        sd.path = t->filePath();
        sd.cursorPosition = t->cursorPosition();
        sd.editorScroll = t->editorScroll();
        sd.previewScroll = t->previewScroll();
        if (t == currentTab()) {
            session.activeIndex = session.documents.size();
        }
        session.documents.append(sd);
    }
    if (session.documents.isEmpty()) {
        store.clear();
        return;
    }
    store.save(session);
}

void MainWindow::restoreDrafts()
{
    if (!drafts_) {
        return;
    }
    const QVector<Draft> list = drafts_->list();
    if (list.isEmpty()) {
        return;
    }

    QMessageBox box(QMessageBox::Question, QStringLiteral("恢复未保存的草稿"),
                    QStringLiteral("发现 %1 个未保存的草稿（可能来自上次异常退出）。\n是否恢复？")
                        .arg(list.size()),
                    QMessageBox::Yes | QMessageBox::No, this);
    if (QAbstractButton* yes = box.button(QMessageBox::Yes)) {
        yes->setText(QStringLiteral("恢复全部"));
    }
    if (QAbstractButton* no = box.button(QMessageBox::No)) {
        no->setText(QStringLiteral("丢弃全部"));
    }
    box.setDefaultButton(QMessageBox::Yes);
    if (box.exec() != QMessageBox::Yes) {
        for (const Draft& d : list) {
            drafts_->remove(d.id);
        }
        return;
    }

    int restored = 0;
    for (const Draft& d : list) {
        if (d.text.isEmpty() && d.filePath.isEmpty()) {
            drafts_->remove(d.id);
            continue;
        }
        if (!d.filePath.isEmpty()) {
            const QString abs = QFileInfo(d.filePath).absoluteFilePath();
            DocumentTab* target = findTabByPath(abs);
            if (!target && QFileInfo::exists(abs)) {
                openFile(abs);
                target = findTabByPath(abs);
            }
            if (target) {
                target->setTextFromDraft(d.text, d.cursorPosition);
                tabs_->setCurrentWidget(target);
                ++restored;
                continue;
            }
            // 原文件已不存在：作为未命名文档恢复正文
            DocumentTab* tab = addTab();
            tab->setUntitledText(d.text);
            tab->editor()->document()->setModified(true);
            tab->setCursorPosition(d.cursorPosition);
            updateTabTitle(tab);
            ++restored;
        } else {
            DocumentTab* tab = addTab();
            tab->setUntitledText(d.text);
            tab->editor()->document()->setModified(true);
            tab->setCursorPosition(d.cursorPosition);
            updateTabTitle(tab);
            ++restored;
        }
    }

    // 恢复的未命名草稿换了新 id：立即落盘一次，再清理不再被任何标签页引用的旧草稿
    saveDraftsNow();
    QSet<QString> activeIds;
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* t = tabAt(i)) {
            activeIds.insert(t->draftId());
        }
    }
    for (const Draft& d : list) {
        if (!activeIds.contains(d.id)) {
            drafts_->remove(d.id);
        }
    }
    if (restored > 0) {
        statusBar()->showMessage(QStringLiteral("已恢复 %1 个草稿").arg(restored), 4000);
    }
}

void MainWindow::scheduleDraftSave()
{
    if (draftTimer_) {
        draftTimer_->start();
    }
}

void MainWindow::saveDraftsNow()
{
    if (!drafts_ || !tabs_) {
        return;
    }
    bool savedAny = false;
    for (int i = 0; i < tabs_->count(); ++i) {
        DocumentTab* t = tabAt(i);
        if (!t) {
            continue;
        }
        if (!t->isModified()) {
            drafts_->remove(t->draftId());
            continue;
        }
        Draft d;
        d.id = t->draftId();
        d.filePath = t->filePath();
        d.title = t->displayName();
        d.text = t->editor()->toPlainText();
        d.cursorPosition = t->cursorPosition();
        d.savedAtMs = QDateTime::currentMSecsSinceEpoch();
        QString error;
        if (drafts_->save(d, &error)) {
            savedAny = true;
        }
    }
    if (savedAny) {
        drafts_->prune(200, 256LL * 1024 * 1024);
    }
}

void MainWindow::clearDraftForTab(DocumentTab* tab)
{
    if (drafts_ && tab) {
        drafts_->remove(tab->draftId());
    }
}

void MainWindow::handleExternalChange(DocumentTab* tab, bool removed)
{
    if (!tabs_ || tabs_->indexOf(tab) < 0) {
        return;
    }
    if (removed) {
        QMessageBox box(QMessageBox::Warning, QStringLiteral("文件已被外部删除"),
                        QStringLiteral("「%1」已被其他程序删除或移动。").arg(tab->displayName()),
                        QMessageBox::NoButton, this);
        QPushButton* saveAsBtn = box.addButton(QStringLiteral("另存为…"), QMessageBox::AcceptRole);
        QPushButton* keepBtn = box.addButton(QStringLiteral("保持打开"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == saveAsBtn) {
            tabs_->setCurrentWidget(tab);
            saveTab(tab, true);
        } else if (box.clickedButton() == keepBtn) {
            tab->acceptExternalChange();
            statusBar()->showMessage(QStringLiteral("已保留当前内容（原文件已不在磁盘）"), 4000);
        }
        return;
    }

    QMessageBox box(QMessageBox::Question, QStringLiteral("文件已被外部修改"),
                    QStringLiteral("「%1」在磁盘上被其他程序修改。%2")
                        .arg(tab->displayName(),
                             tab->isModified() ? QStringLiteral("当前文档有未保存的修改。") : QString()),
                    QMessageBox::NoButton, this);
    QPushButton* reloadBtn = box.addButton(QStringLiteral("重新加载"), QMessageBox::AcceptRole);
    QPushButton* keepBtn = box.addButton(tab->isModified() ? QStringLiteral("保留我的修改")
                                                           : QStringLiteral("保持当前"),
                                         QMessageBox::RejectRole);
    QPushButton* saveAsBtn = nullptr;
    if (tab->isModified()) {
        saveAsBtn = box.addButton(QStringLiteral("另存为…"), QMessageBox::ActionRole);
    }
    box.exec();
    if (box.clickedButton() == reloadBtn) {
        if (!commitIrEditForTab(tab)) {
            return;
        }
        QString error;
        if (!tab->loadFile(tab->filePath(), &error)) {
            QMessageBox::warning(this, QStringLiteral("重新加载失败"), error);
        } else {
            drafts_->remove(tab->draftId());
            updateTabTitle(tab);
            if (isWorkspacePath(tab->filePath())) {
                workspaceIndex_.updateFile(QFileInfo(tab->filePath()).absoluteFilePath());
            }
            refreshKnowledge();
            if (tab == currentTab()) {
                metaLabel_->setText(tab->metaLabel());
                tab->refreshAnalysis();
                updateWindowTitle();
            }
            statusBar()->showMessage(QStringLiteral("已重新加载：") + tab->filePath(), 3500);
        }
    } else if (saveAsBtn && box.clickedButton() == saveAsBtn) {
        tabs_->setCurrentWidget(tab);
        saveTab(tab, true);
    } else {
        tab->acceptExternalChange();
        statusBar()->showMessage(QStringLiteral("已保留当前内容"), 3000);
    }
}

void MainWindow::buildCommands()
{
    if (!commandPalette_) {
        return;
    }
    QList<QAction*> commands;
    QSet<QAction*> seen;
    std::function<void(QMenu*)> collect = [&](QMenu* menu) {
        for (QAction* a : menu->actions()) {
            if (!a || a->isSeparator()) {
                continue;
            }
            if (a->menu()) {
                collect(a->menu());
                continue;
            }
            if (a->text().isEmpty() || !a->isEnabled() || seen.contains(a)) {
                continue;
            }
            seen.insert(a);
            commands.append(a);
        }
    };
    for (QAction* top : menuBar_->actions()) {
        if (top->menu()) {
            collect(top->menu());
        }
    }
    commandPalette_->setCommands(commands);
}

void MainWindow::showFolderSearch()
{
    if (!searchPanel_) {
        return;
    }
    if (!sidebarVisible_) {
        actToggleSidebar_->setChecked(true);
    }
    sidebar_->setCurrentWidget(searchPanel_);
    searchPanel_->focusSearch();
}

void MainWindow::showCommandPalette()
{
    if (!commandPalette_) {
        commandPalette_ = new CommandPalette(this);
        connect(commandPalette_, &CommandPalette::commandTriggered, this,
                [](QAction* action) {
                    if (action) {
                        action->trigger();
                    }
                });
    }
    buildCommands();
    commandPalette_->popup();
}

void MainWindow::exportCurrentHtml()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    QString suggested;
    if (tab->filePath().isEmpty()) {
        const QString dir = folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_;
        suggested = dir + QStringLiteral("/未命名.html");
    } else {
        const QFileInfo fi(tab->filePath());
        suggested = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".html");
    }
    QString outPath = QFileDialog::getSaveFileName(this, QStringLiteral("导出为 HTML"), suggested,
                                                   QStringLiteral("HTML 文件 (*.html *.htm)"));
    if (outPath.isEmpty()) {
        return;
    }
    if (QFileInfo(outPath).suffix().isEmpty()) {
        outPath += QStringLiteral(".html");
    }
    const ExportContext baseCtx = makeExportContext(tab);
    ExportContext ctx = baseCtx;
    ctx.css = mergePluginExportCss(baseCtx.css,
                                   pluginManager_ ? pluginManager_->exportStylesCss() : QString(),
                                   QStringLiteral("html"));
    QString error;
    if (!exportHtml(tab->editor()->toPlainText(), ctx, outPath, &error)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), error);
        return;
    }
    statusBar()->showMessage(QStringLiteral("已导出 HTML：") + outPath, 4000);
}

void MainWindow::exportCurrentPdf()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    QString suggested;
    if (tab->filePath().isEmpty()) {
        const QString dir = folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_;
        suggested = dir + QStringLiteral("/未命名.pdf");
    } else {
        const QFileInfo fi(tab->filePath());
        suggested = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(".pdf");
    }
    QString outPath = QFileDialog::getSaveFileName(this, QStringLiteral("导出为 PDF"), suggested,
                                                   QStringLiteral("PDF 文件 (*.pdf)"));
    if (outPath.isEmpty()) {
        return;
    }
    if (QFileInfo(outPath).suffix().isEmpty()) {
        outPath += QStringLiteral(".pdf");
    }
    const ExportContext baseCtx = makeExportContext(tab);
    ExportContext ctx = baseCtx;
    ctx.css = mergePluginExportCss(baseCtx.css,
                                   pluginManager_ ? pluginManager_->exportStylesCss() : QString(),
                                   QStringLiteral("pdf"));
    QString error;
    if (!exportPdf(tab->editor()->toPlainText(), ctx, outPath, &error)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), error);
        return;
    }
    statusBar()->showMessage(QStringLiteral("已导出 PDF：") + outPath, 4000);
}

void MainWindow::exportCurrentDocx()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    QString suggested;
    if (tab->filePath().isEmpty()) {
        const QString dir = folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_;
        suggested = dir + QStringLiteral("/未命名.") + docxExtension();
    } else {
        const QFileInfo fi(tab->filePath());
        suggested = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QLatin1Char('.')
            + docxExtension();
    }
    QString outPath = QFileDialog::getSaveFileName(this, QStringLiteral("导出为 Word"), suggested,
                                                   docxFileFilter());
    if (outPath.isEmpty()) {
        return;
    }
    if (QFileInfo(outPath).suffix().isEmpty()) {
        outPath += QLatin1Char('.') + docxExtension();
    }
    const ExportContext ctx = makeExportContext(tab);
    QString error;
    if (!exportDocx(tab->editor()->toPlainText(), ctx, outPath, &error)) {
        if (error.isEmpty()) {
            error = QStringLiteral("导出 Word 文档失败");
        }
        QMessageBox::warning(this, QStringLiteral("导出失败"), error);
        return;
    }
    statusBar()->showMessage(QStringLiteral("已导出 Word (.docx)：") + outPath, 4000);
}

void MainWindow::exportCurrentEpub()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    QString suggested;
    if (tab->filePath().isEmpty()) {
        const QString dir = folderRoot_.isEmpty() ? QDir::homePath() : folderRoot_;
        suggested = dir + QStringLiteral("/未命名.") + epubExtension();
    } else {
        const QFileInfo fi(tab->filePath());
        suggested = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QLatin1Char('.')
            + epubExtension();
    }
    QString outPath = QFileDialog::getSaveFileName(this, QStringLiteral("导出为 EPUB"), suggested,
                                                   epubFileFilter());
    if (outPath.isEmpty()) {
        return;
    }
    if (QFileInfo(outPath).suffix().isEmpty()) {
        outPath += QLatin1Char('.') + epubExtension();
    }
    const ExportContext baseCtx = makeExportContext(tab);
    ExportContext ctx = baseCtx;
    ctx.css = mergePluginExportCss(baseCtx.css,
                                   pluginManager_ ? pluginManager_->exportStylesCss() : QString(),
                                   QStringLiteral("epub"));
    QString error;
    if (!exportEpub(tab->editor()->toPlainText(), ctx, outPath, &error)) {
        if (error.isEmpty()) {
            error = QStringLiteral("导出 EPUB 失败");
        }
        QMessageBox::warning(this, QStringLiteral("导出失败"), error);
        return;
    }
    statusBar()->showMessage(QStringLiteral("已导出 EPUB：") + outPath, 4000);
}

void MainWindow::updateEditActions()
{
    DocumentTab* tab = currentTab();
    const bool hasTab = tab != nullptr;
    const bool hasSelection = hasTab && tab->editor()->textCursor().hasSelection();
    actUndo_->setEnabled(hasTab && tab->editor()->document()->isUndoAvailable());
    actRedo_->setEnabled(hasTab && tab->editor()->document()->isRedoAvailable());
    actCut_->setEnabled(hasSelection);
    actCopy_->setEnabled(hasSelection);
    actPaste_->setEnabled(hasTab);
    actSelectAll_->setEnabled(hasTab && !tab->editor()->document()->isEmpty());
    if (actSplitDocument_) {
        actSplitDocument_->setEnabled(hasTab);
    }
    updatePluginCommandStates();
}

void MainWindow::showShortcuts()
{
    QMessageBox box(QMessageBox::Information, QStringLiteral("快捷键一览"),
                    QStringLiteral(
                        "<table cellspacing='6'>"
                        "<tr><td><b>文件</b></td><td>新建 Ctrl+N · 打开 Ctrl+O · 打开文件夹 Ctrl+Shift+O · 合并 Markdown 文档 Ctrl+Shift+M · 拆分当前文档 Ctrl+Shift+L · 保存 Ctrl+S · 另存为 Ctrl+Shift+S · 历史版本 Ctrl+Alt+H · 关闭标签 Ctrl+W</td></tr>"
                        "<tr><td><b>导出</b></td><td>文件 → 导出：HTML / PDF / Word (.docx) / EPUB</td></tr>"
                        "<tr><td><b>编辑</b></td><td>撤销 Ctrl+Z · 重做 Ctrl+Y · 查找 Ctrl+F · 替换 Ctrl+H · 文件夹搜索 Ctrl+Shift+F · 粘贴为纯文本 Ctrl+Shift+V</td></tr>"
                        "<tr><td><b>表格</b></td><td>插入表格（工具条/表格菜单） · 单元格导航 Tab / Shift+Tab · 增删行列与列对齐见“表格”菜单或右键“表格”子菜单</td></tr>"
                        "<tr><td><b>视图</b></td><td>侧栏 Ctrl+B · 预览 Ctrl+Shift+E · 全预览 Ctrl+Alt+P · 即时渲染模式 Ctrl+Alt+I（点击块编辑，Esc 取消，Ctrl+Enter 提交） · 上下分栏 Ctrl+Shift+H · 思维导图 Ctrl+Alt+M · 主题切换 Ctrl+Shift+D · 外观设置 Ctrl+, · 刷新预览 F5</td></tr>"
                        "<tr><td><b>知识库</b></td><td>数据库视图 Ctrl+Alt+D · 知识图谱 Ctrl+Alt+G · 闪卡复习 Ctrl+Alt+R · 模板片段 Ctrl+Alt+T · 导出静态站点（知识库菜单） · 同步与备份（文件菜单）</td></tr>"
                        "<tr><td><b>写作</b></td><td>专注模式 F8 · 打字机模式 F9 · 自动换行 Alt+Z · 缩放 Ctrl++/Ctrl+-/Ctrl+0</td></tr>"
                        "<tr><td><b>其他</b></td><td>命令面板 Ctrl+Shift+P</td></tr>"
                        "</table>"),
                    QMessageBox::NoButton, this);
    // 界面为中文，标准按钮文本本地化为“知道了”（Qt 未加载中文翻译时默认显示 OK）
    box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
    box.exec();
}

void MainWindow::zoomIn()
{
    editorFontPt_ = qMin(32, editorFontPt_ + 1);
    previewFontPt_ = qMin(36, previewFontPt_ + 1);
    applyFontSizes();
    statusBar()->showMessage(QStringLiteral("字号：编辑器 %1 pt / 预览 %2 pt").arg(editorFontPt_).arg(previewFontPt_), 2000);
}

void MainWindow::zoomOut()
{
    editorFontPt_ = qMax(7, editorFontPt_ - 1);
    previewFontPt_ = qMax(8, previewFontPt_ - 1);
    applyFontSizes();
    statusBar()->showMessage(QStringLiteral("字号：编辑器 %1 pt / 预览 %2 pt").arg(editorFontPt_).arg(previewFontPt_), 2000);
}

void MainWindow::resetZoom()
{
    editorFontPt_ = 11;
    previewFontPt_ = 11;
    applyFontSizes();
    statusBar()->showMessage(QStringLiteral("字号已重置"), 2000);
}

void MainWindow::applyFontSizes()
{
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* t = tabAt(i)) {
            t->editor()->setEditorFontSize(editorFontPt_);
            t->setPreviewFontSize(previewFontPt_);
        }
    }
}

void MainWindow::toggleTheme()
{
    QString target = theme_.dark ? lastLightThemeId_ : lastDarkThemeId_;
    if (target.isEmpty() || target == themeId_) {
        target = theme_.dark ? defaultLightThemeId() : defaultDarkThemeId();
    }
    applyTheme(target);
    statusBar()->showMessage(QStringLiteral("主题：") + theme_.name, 2000);
}

QString MainWindow::mergePluginExportCss(const QString& baseCss, const QString& pluginCss,
                                         const QString& format)
{
    const QString fmt = format.trimmed().toLower();
    const bool supportsPluginCss = fmt == QStringLiteral("html") || fmt == QStringLiteral("epub");
    if (!supportsPluginCss || pluginCss.trimmed().isEmpty()) {
        return baseCss;
    }
    if (baseCss.isEmpty()) {
        return pluginCss;
    }
    return baseCss + QLatin1Char('\n') + pluginCss;
}

Theme MainWindow::resolveTheme(const QString& id, bool* found) const
{
    if (found) {
        *found = false;
    }
    const QString wanted = id.trimmed();
    if (wanted.isEmpty()) {
        return Theme();
    }
    const Theme builtin = makeThemeById(wanted);
    if (builtin.id == wanted) {
        if (found) {
            *found = true;
        }
        return builtin;
    }
    if (wanted.startsWith(QStringLiteral("plugin:")) && pluginManager_) {
        const QVector<Theme> themes = pluginManager_->pluginThemes();
        for (const Theme& t : themes) {
            if (t.id == wanted) {
                if (found) {
                    *found = true;
                }
                return t;
            }
        }
    }
    return Theme();
}

bool MainWindow::isThemeAvailable(const QString& id) const
{
    bool found = false;
    resolveTheme(id, &found);
    return found;
}

void MainWindow::persistThemeSelection()
{
    if (!settings_) {
        return;
    }
    settings_->beginGroup(QStringLiteral("ui"));
    settings_->setValue(QStringLiteral("theme"), theme_.dark ? 1 : 0);
    settings_->setValue(QStringLiteral("themeId"), themeId_);
    settings_->setValue(QStringLiteral("lastLightTheme"), lastLightThemeId_);
    settings_->setValue(QStringLiteral("lastDarkTheme"), lastDarkThemeId_);
    settings_->endGroup();
    settings_->sync();
}

void MainWindow::rebuildThemeMenu()
{
    if (!themeMenu_ || !themeGroup_) {
        return;
    }
    themeMenu_->clear();
    // QMenu::clear() 只释放动作，不删除仍以 themeMenu_ 为父对象的旧子菜单（如“插件主题”），需显式清理
    const QList<QMenu*> staleSubMenus =
        themeMenu_->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    for (QMenu* subMenu : staleSubMenus) {
        delete subMenu;
    }
    themeActions_.clear();

    bool darkSeparatorAdded = false;
    for (const ThemeInfo& info : availableThemes()) {
        if (info.dark && !darkSeparatorAdded) {
            themeMenu_->addSeparator();
            darkSeparatorAdded = true;
        }
        QAction* act = themeMenu_->addAction(info.name);
        act->setCheckable(true);
        const Theme t = makeThemeById(info.id);
        act->setIcon(makeSwatchIcon(t.previewBg, t.accent, t.border));
        act->setData(info.id);
        act->setToolTip(info.description);
        act->setStatusTip(info.description);
        themeGroup_->addAction(act);
        themeActions_.insert(info.id, act);
        const QString id = info.id;
        connect(act, &QAction::triggered, this, [this, id]() { applyTheme(id); });
    }

    QVector<Theme> pluginThemes;
    if (pluginManager_) {
        pluginThemes = pluginManager_->pluginThemes();
    }
    if (!pluginThemes.isEmpty()) {
        themeMenu_->addSeparator();
        QMenu* pluginThemeMenu = themeMenu_->addMenu(QStringLiteral("插件主题"));
        pluginThemeMenu->setObjectName(QStringLiteral("PluginThemeMenu"));
        for (const Theme& t : pluginThemes) {
            const QString displayName = t.name.trimmed().isEmpty() ? t.id : t.name;
            QAction* act = pluginThemeMenu->addAction(displayName);
            act->setCheckable(true);
            act->setObjectName(QStringLiteral("ThemeAction:") + t.id);
            act->setIcon(makeSwatchIcon(t.previewBg, t.accent, t.border));
            act->setData(t.id);
            const QString tip = QStringLiteral("插件主题：%1（%2）").arg(displayName, t.id);
            act->setToolTip(tip);
            act->setStatusTip(tip);
            themeGroup_->addAction(act);
            themeActions_.insert(t.id, act);
            const QString id = t.id;
            connect(act, &QAction::triggered, this, [this, id]() { applyTheme(id); });
        }
    }

    for (auto it = themeActions_.constBegin(); it != themeActions_.constEnd(); ++it) {
        it.value()->setChecked(it.key() == themeId_);
    }
}

void MainWindow::handlePluginThemesChanged()
{
    rebuildThemeMenu();
    if (themeId_.startsWith(QStringLiteral("plugin:")) && !isThemeAvailable(themeId_)) {
        applyTheme(themeId_);
    }
}

void MainWindow::applyTheme(const QString& id)
{
    if (!commitIrEditForTab(currentTab())) {
        for (auto it = themeActions_.constBegin(); it != themeActions_.constEnd(); ++it) {
            it.value()->setChecked(it.key() == themeId_);
        }
        return;
    }
    bool found = false;
    Theme candidate = resolveTheme(id, &found);
    bool fallbackUsed = false;
    if (!found) {
        fallbackUsed = true;
        QString fallback = defaultLightThemeId();
        if (id.startsWith(QStringLiteral("plugin:"))) {
            // 插件主题失效时按当前明暗取向回退到默认内置主题
            fallback = theme_.dark ? defaultDarkThemeId() : defaultLightThemeId();
        }
        candidate = makeThemeById(fallback);
        if (candidate.id != fallback) {
            candidate = makeThemeById(defaultLightThemeId());
        }
    }
    theme_ = candidate;
    themeId_ = theme_.id;
    if (theme_.dark) {
        lastDarkThemeId_ = themeId_;
    } else {
        lastLightThemeId_ = themeId_;
    }
    qApp->setStyleSheet(theme_.appStyleSheet());
    applyThemeIcons();
    if (HistoryDialog* historyDialog = findChild<HistoryDialog*>(QStringLiteral("HistoryDialog"))) {
        historyDialog->setTheme(theme_);
    }
    if (appearanceDialog_) {
        appearanceDialog_->setTheme(theme_);
    }
    if (pluginManagerDialog_) {
        pluginManagerDialog_->setTheme(theme_);
    }
    if (templateMarketDialog_) {
        templateMarketDialog_->setTheme(theme_);
    }
    if (searchPanel_) {
        searchPanel_->setDarkTheme(theme_.dark);
    }
    if (templateDialog_) {
        templateDialog_->setDarkTheme(theme_.dark);
    }
    if (mindMapDialog_) {
        mindMapDialog_->setTheme(theme_);
    }
    if (knowledgeGraphDialog_) {
        knowledgeGraphDialog_->setTheme(theme_);
    }
    if (syncDialog_) {
        syncDialog_->setTheme(theme_);
    }
    if (viewModeSwitcher_) {
        viewModeSwitcher_->setTheme(theme_);
    }
    if (tableToolBar_) {
        tableToolBar_->setTheme(theme_);
    }
    syncTabCloseButtons(tabs_, theme_);
    updateBacklinksPanel();
    DocumentTab* active = currentTab();
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* t = tabAt(i)) {
            t->setTheme(theme_, t == active);
        }
    }
    for (auto it = themeActions_.constBegin(); it != themeActions_.constEnd(); ++it) {
        it.value()->setChecked(it.key() == themeId_);
    }
    if (themeMenu_) {
        themeMenu_->setProperty("checkColor", theme_.accent);
        themeMenu_->update();
    }
    if (fileTree_) {
        fileTree_->setIconColors(theme_.muted, theme_.muted);
    }
    if (themeButton_) {
        themeButton_->setToolTip(QStringLiteral("当前主题：%1（点击切换）").arg(theme_.name));
    }
    if (fallbackUsed) {
        persistThemeSelection();
    }
    update();
}

void MainWindow::applyThemeIcons()
{
    const QColor c = theme_.text;
    auto icon = [&c](AppIcon kind) { return makeAppIcon(kind, c); };
    // 可勾选动作在被选中时使用强调色图标，与 QToolButton:checked 的强调色文字/边框一致
    auto toggleIcon = [this, &c](AppIcon kind) {
        QIcon result = makeAppIcon(kind, c);
        const QIcon on = makeAppIcon(kind, theme_.accent);
        for (int sz : {16, 18, 19, 20, 24, 32, 36, 38, 40, 48, 64}) {
            result.addPixmap(on.pixmap(sz, sz), QIcon::Normal, QIcon::On);
        }
        return result;
    };
    actUndo_->setIcon(icon(AppIcon::Undo));
    actRedo_->setIcon(icon(AppIcon::Redo));
    actCut_->setIcon(icon(AppIcon::Cut));
    actCopy_->setIcon(icon(AppIcon::Copy));
    actPaste_->setIcon(icon(AppIcon::Paste));
    actSelectAll_->setIcon(icon(AppIcon::SelectAll));
    actNew_->setIcon(icon(AppIcon::New));
    actOpenFile_->setIcon(icon(AppIcon::Open));
    actOpenFolder_->setIcon(icon(AppIcon::FolderOpen));
    actSave_->setIcon(icon(AppIcon::Save));
    actHistory_->setIcon(icon(AppIcon::History));
    actExportHtml_->setIcon(icon(AppIcon::Export));
    actExportPdf_->setIcon(icon(AppIcon::Export));
    actExportDocx_->setIcon(icon(AppIcon::Export));
    actExportEpub_->setIcon(icon(AppIcon::Export));
    actToggleSidebar_->setIcon(toggleIcon(AppIcon::Sidebar));
    actTogglePreview_->setIcon(toggleIcon(AppIcon::Preview));
    actPreviewOnly_->setIcon(toggleIcon(AppIcon::PreviewOnly));
    actViewSplit_->setIcon(toggleIcon(AppIcon::Orientation));
    actViewSource_->setIcon(toggleIcon(AppIcon::Files));
    actViewIr_->setIcon(toggleIcon(AppIcon::Preview));
    actViewPreview_->setIcon(toggleIcon(AppIcon::PreviewOnly));
    actToggleOrientation_->setIcon(toggleIcon(AppIcon::Orientation));
    actRefreshPreview_->setIcon(icon(AppIcon::Refresh));
    actZoomIn_->setIcon(icon(AppIcon::ZoomIn));
    actZoomOut_->setIcon(icon(AppIcon::ZoomOut));
    actToggleTheme_->setIcon(icon(AppIcon::Theme));
    actCommandPalette_->setIcon(icon(AppIcon::Command));
    actFind_->setIcon(icon(AppIcon::Search));
    actReplace_->setIcon(icon(AppIcon::Replace));
    actFolderSearch_->setIcon(icon(AppIcon::Search));
    if (exportMenu_) {
        exportMenu_->setIcon(icon(AppIcon::Export));
    }
    actFocusMode_->setIcon(toggleIcon(AppIcon::Focus));
    actTypewriter_->setIcon(toggleIcon(AppIcon::Typewriter));
    actDatabaseView_->setIcon(icon(AppIcon::Database));
    actReviewCards_->setIcon(icon(AppIcon::Cards));
    actTemplates_->setIcon(icon(AppIcon::Template));
    actRefreshKnowledge_->setIcon(icon(AppIcon::Refresh));
    actMindMap_->setIcon(icon(AppIcon::Outline));
    actKnowledgeGraph_->setIcon(icon(AppIcon::Links));
    actSyncBackup_->setIcon(icon(AppIcon::Refresh));
    actExportStaticSite_->setIcon(icon(AppIcon::Export));
    actAppearanceSettings_->setIcon(icon(AppIcon::Settings));
    actTemplateMarket_->setIcon(icon(AppIcon::Market));
    actPluginManager_->setIcon(icon(AppIcon::Plugin));
    if (themeButton_) {
        themeButton_->setIcon(icon(AppIcon::Theme));
    }
    updateSidebarTabIcons();
}

void MainWindow::updateSidebarTabIcons()
{
    if (!sidebar_) {
        return;
    }
    static const AppIcon kIcons[] = {
        AppIcon::Files, AppIcon::Outline, AppIcon::Search, AppIcon::Backlinks
    };
    const int current = sidebar_->currentIndex();
    const int count = qMin<int>(sidebar_->count(), int(sizeof(kIcons) / sizeof(kIcons[0])));
    for (int i = 0; i < count; ++i) {
        const QColor color = i == current ? theme_.accent : theme_.muted;
        sidebar_->setTabIcon(i, makeAppIcon(kIcons[i], color));
    }
}

void MainWindow::setFocusMode(bool enabled)
{
    if (focusMode_ == enabled) {
        return;
    }
    focusMode_ = enabled;
    if (enabled) {
        if (menuBar_) {
            menuBar_->setVisible(false);
        }
        if (toolBar_) {
            toolBar_->setVisible(false);
        }
        if (tableToolBar_) {
            tableToolBar_->setVisible(false);
        }
        if (statusBar()) {
            statusBar()->setVisible(false);
        }
        if (sidebar_) {
            sidebar_->setVisible(false);
        }
    } else {
        if (menuBar_) {
            menuBar_->setVisible(true);
        }
        if (toolBar_) {
            toolBar_->setVisible(true);
        }
        if (tableToolBar_) {
            tableToolBar_->setVisible(true);
        }
        if (statusBar()) {
            statusBar()->setVisible(true);
        }
        if (sidebar_) {
            sidebar_->setVisible(sidebarVisible_);
        }
    }
    if (actFocusMode_) {
        QSignalBlocker blocker(actFocusMode_);
        actFocusMode_->setChecked(enabled);
    }
}

void MainWindow::refreshPreview()
{
    if (DocumentTab* tab = currentTab()) {
        tab->refreshPreview(true);
    }
}

void MainWindow::showAbout()
{
    QMessageBox box(QMessageBox::NoIcon, QStringLiteral("关于 QingMo"),
                    QStringLiteral(
                        "<h3>QingMo %1</h3>"
                        "<p>轻量、注重性能的跨平台 Markdown 编辑器<br>"
                        "C++17 · Qt 5.15 Widgets · md4c</p>"
                        "<p>支持 Linux / Windows / macOS（Intel），"
                        "源码编辑 + 实时预览 + 全预览模式 + 即时渲染模式（IR，Ctrl+Alt+I：点击块浮层编辑 Markdown 源文）、"
                        "GFM 表格与任务列表、大纲联动、"
                        "自然排序文件树、文件夹全文搜索、查找替换、草稿恢复、外部修改检测、会话恢复、"
                        "HTML/PDF/Word/EPUB 导出、数学公式排版、命令面板、专注/打字机模式、23 套主题样式、多标签，"
                        "以及知识库双向链接、反向链接面板、数据库视图、知识图谱、闪卡复习、模板片段、本地历史版本与 Markdown 文档合并/拆分；"
                        "支持文档思维导图、同步与备份、静态站点导出、声明式插件（插件主题与导出样式）与模板集市。</p>"
                        "<p>大文档策略：超过 64K 字符的预览分块增量渲染并显示加载/进度遮罩，界面不卡顿；"
                        "超过 800 万字符可按 F5 手动渲染；语法高亮超过 128K 字符自动关闭。</p>")
                        .arg(appVersion()),
                    QMessageBox::NoButton, this);
    box.setIconPixmap(makeBrandIcon().pixmap(56, 56));
    box.addButton(QStringLiteral("关闭"), QMessageBox::AcceptRole);
    box.exec();
}

QString MainWindow::workspaceBaseDir() const
{
    if (!folderRoot_.isEmpty()) {
        return folderRoot_;
    }
    if (DocumentTab* tab = currentTab()) {
        if (!tab->filePath().isEmpty()) {
            return QFileInfo(tab->filePath()).absolutePath();
        }
    }
    return QDir::homePath();
}

bool MainWindow::isWorkspacePath(const QString& absPath) const
{
    if (folderRoot_.isEmpty() || absPath.isEmpty()) {
        return false;
    }
    const QString root = QDir(folderRoot_).absolutePath();
    const QString path = QDir::cleanPath(QFileInfo(absPath).absoluteFilePath());
    if (path == root) {
        return false;
    }
    const QString prefix = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
#ifdef Q_OS_WIN
    return path.startsWith(prefix, Qt::CaseInsensitive);
#else
    return path.startsWith(prefix);
#endif
}

void MainWindow::updateBacklinksPanel()
{
    if (!backlinksPanel_) {
        return;
    }
    QString current;
    if (DocumentTab* tab = currentTab()) {
        if (!tab->filePath().isEmpty() && isWorkspacePath(tab->filePath())) {
            current = QFileInfo(tab->filePath()).absoluteFilePath();
        }
    }
    backlinksPanel_->setSnapshot(&workspaceIndex_.snapshot(), current);
}

void MainWindow::refreshKnowledge()
{
    updateBacklinksPanel();
    if (databaseDialog_ && databaseDialog_->isVisible()) {
        databaseDialog_->setSnapshot(&workspaceIndex_.snapshot());
    }
    if (knowledgeGraphDialog_) {
        knowledgeGraphDialog_->refresh();
    }
    syncWorkspaceIndexToTabs();
}

void MainWindow::jumpToHeading(DocumentTab* tab, const QString& heading)
{
    if (!tab || heading.trimmed().isEmpty()) {
        return;
    }
    const QString wanted = heading.trimmed();
    const QVector<Heading> headings = extractHeadings(tab->editor()->toPlainText());
    int match = -1;
    for (int i = 0; i < headings.size(); ++i) {
        if (headings.at(i).text.trimmed().compare(wanted, Qt::CaseInsensitive) == 0) {
            match = i;
            break;
        }
    }
    if (match < 0) {
        for (int i = 0; i < headings.size(); ++i) {
            if (headings.at(i).text.trimmed().contains(wanted, Qt::CaseInsensitive)) {
                match = i;
                break;
            }
        }
    }
    if (match < 0) {
        statusBar()->showMessage(QStringLiteral("未找到标题：") + wanted, 3000);
        return;
    }
    const Heading& h = headings.at(match);
    scrollEditorToLine(h.line);
    tab->scrollPreviewToHeading(match, h.level, h.text);
}

void MainWindow::openWikiTarget(const QString& target, const QString& heading)
{
    const QString cleanTarget = target.trimmed();
    if (cleanTarget.isEmpty()) {
        return;
    }
    DocumentTab* tab = currentTab();
    const QString fromPath = tab ? tab->filePath() : QString();
    QString resolved = workspaceIndex_.resolveLinkTarget(cleanTarget, fromPath);

    if (resolved.isEmpty() && !cleanTarget.contains(QStringLiteral(".."))
        && !QDir::isAbsolutePath(cleanTarget) && !cleanTarget.contains(QLatin1Char('\\'))) {
        QString relPath = cleanTarget;
        if (QFileInfo(relPath).suffix().isEmpty()) {
            relPath += QStringLiteral(".md");
        }
        const QString candidate = QDir::cleanPath(QDir(workspaceBaseDir()).absoluteFilePath(relPath));
        if (isWorkspacePath(candidate) && QFileInfo::exists(candidate)) {
            workspaceIndex_.updateFile(candidate);
            resolved = candidate;
        }
    }

    if (!resolved.isEmpty()) {
        openFile(resolved);
        if (!heading.trimmed().isEmpty()) {
            jumpToHeading(currentTab(), heading);
        }
        return;
    }

    if (cleanTarget.contains(QStringLiteral("..")) || QDir::isAbsolutePath(cleanTarget)
        || cleanTarget.contains(QLatin1Char('\\'))) {
        statusBar()->showMessage(QStringLiteral("无效的笔记链接：") + cleanTarget, 3000);
        return;
    }
    QString relPath = cleanTarget;
    if (QFileInfo(relPath).suffix().isEmpty()) {
        relPath += QStringLiteral(".md");
    }
    const QString base = workspaceBaseDir();
    const QString notePath = QDir::cleanPath(QDir(base).absoluteFilePath(relPath));
    const QString basePrefix = QDir(base).absolutePath() + QLatin1Char('/');
#ifdef Q_OS_WIN
    const bool insideBase = notePath.startsWith(basePrefix, Qt::CaseInsensitive);
#else
    const bool insideBase = notePath.startsWith(basePrefix);
#endif
    if (!insideBase) {
        statusBar()->showMessage(QStringLiteral("无效的笔记链接：") + cleanTarget, 3000);
        return;
    }
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, QStringLiteral("新建笔记"),
        QStringLiteral("未找到笔记「%1」。\n是否新建以下笔记？\n%2").arg(cleanTarget, notePath),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes) {
        return;
    }
    QDir().mkpath(QFileInfo(notePath).absolutePath());
    QFile file(notePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("新建失败"),
                             QStringLiteral("无法创建文件：\n") + notePath);
        return;
    }
    const QString title = cleanTarget.section(QLatin1Char('/'), -1);
    file.write(QStringLiteral("# %1\n\n").arg(title).toUtf8());
    file.close();
    workspaceIndex_.updateFile(notePath);
    openFile(notePath);
    refreshKnowledge();
    if (!heading.trimmed().isEmpty()) {
        jumpToHeading(currentTab(), heading);
    }
    statusBar()->showMessage(QStringLiteral("已新建笔记：") + notePath, 3000);
}

void MainWindow::showDatabaseView()
{
    if (!databaseDialog_) {
        databaseDialog_ = new DatabaseViewDialog(this);
        connect(databaseDialog_, &DatabaseViewDialog::locationActivated, this,
                [this](const QString& path, int line) {
                    openFile(path);
                    scrollEditorToLine(qMax(0, line));
                });
    }
    databaseDialog_->setSnapshot(&workspaceIndex_.snapshot());
    databaseDialog_->show();
    if (!isOffscreenPlatform()) {
        databaseDialog_->raise();
        databaseDialog_->activateWindow();
    }
}

void MainWindow::showFlashcardReview()
{
    const WorkspaceSnapshot& snap = workspaceIndex_.snapshot();
    QVector<FlashcardItem> items;
    items.reserve(snap.allFlashcards.size());
    for (const FlashcardSource& fc : snap.allFlashcards) {
        FlashcardItem item;
        item.id = fc.id;
        item.filePath = fc.filePath;
        item.question = fc.question;
        item.answer = fc.answer;
        item.line = fc.line;
        items.append(item);
    }
    FlashcardDialog dialog(items, flashcardStore_, this);
    dialog.setDarkTheme(theme_.dark);
    connect(&dialog, &FlashcardDialog::statusMessage, this, [this](const QString& msg) {
        statusBar()->showMessage(msg, 3000);
    });
    dialog.startReview();
    dialog.exec();
}

void MainWindow::insertTemplateContent(const QString& content, int cursorOffset)
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->editor()) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("当前没有可插入内容的文档"), 3000);
        }
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    QPlainTextEdit* editor = tab->editor();
    QTextCursor cursor = editor->textCursor();
    const int start = cursor.selectionStart();
    cursor.beginEditBlock();
    // 存在选区时 insertText 会整体替换选区；无选区时在光标处插入
    cursor.insertText(content);
    const int insertedLength = content.size();
    const int targetOffset = cursorOffset >= 0 ? qBound(0, cursorOffset, insertedLength) : insertedLength;
    const int maxPos = qMax(0, editor->document()->characterCount() - 1);
    cursor.setPosition(qBound(0, qMin(start + targetOffset, maxPos), maxPos));
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    editor->ensureCursorVisible();
    editor->setFocus();
}

void MainWindow::showTemplates()
{
    if (!templateDialog_) {
        templateDialog_ = new TemplateDialog(templateStore_, this);
        connect(templateDialog_, &TemplateDialog::insertTemplateRequested, this,
                [this](const QString& content, int cursorOffset) {
                    templateInsertViaNewSignal_ = true;
                    QTimer::singleShot(0, this, [this]() { templateInsertViaNewSignal_ = false; });
                    insertTemplateContent(content, cursorOffset);
                    if (statusBar()) {
                        statusBar()->showMessage(QStringLiteral("已插入模板片段"), 2500);
                    }
                });
        connect(templateDialog_, &TemplateDialog::insertRequested, this,
                [this](const QString& content) {
                    if (templateInsertViaNewSignal_) {
                        // 新信号已处理同一插入动作，避免同一次点击重复插入
                        templateInsertViaNewSignal_ = false;
                        return;
                    }
                    insertTemplateContent(content, -1);
                    if (statusBar()) {
                        statusBar()->showMessage(QStringLiteral("已插入模板片段"), 2500);
                    }
                });
        connect(templateDialog_, &TemplateDialog::wrapSelectionRequested, this,
                [this](const QString& content, int cursorOffset) {
                    insertTemplateContent(content, cursorOffset);
                    if (statusBar()) {
                        statusBar()->showMessage(QStringLiteral("已用模板包裹选区"), 2500);
                    }
                });
    }
    DocumentTab* tab = currentTab();
    if (tab && tab->editor()) {
        const QString title = tab->filePath().isEmpty()
            ? tab->displayName()
            : QFileInfo(tab->filePath()).completeBaseName();
        const QString content = tab->editor()->toPlainText();
        QString selection = tab->editor()->textCursor().selectedText();
        selection.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        templateDialog_->setSourceDocument(title, content);
        templateDialog_->setEditorSelection(selection);
    } else {
        templateDialog_->setSourceDocument(QString(), QString());
        templateDialog_->setEditorSelection(QString());
    }
    templateDialog_->setDarkTheme(theme_.dark);
    templateDialog_->refresh();
    templateDialog_->show();
    if (!isOffscreenPlatform()) {
        templateDialog_->raise();
        templateDialog_->activateWindow();
    }
}

void MainWindow::refreshMindMap()
{
    if (!mindMapDialog_) {
        return;
    }
    DocumentTab* tab = currentTab();
    if (!tab) {
        mindMapDialog_->setDocument(QStringLiteral("未命名文档"), QString());
        return;
    }
    const QString title = tab->filePath().isEmpty()
        ? QStringLiteral("未命名文档")
        : QFileInfo(tab->filePath()).completeBaseName();
    mindMapDialog_->setDocument(title, tab->editor()->toPlainText());
}

void MainWindow::activateHeadingAtLine(int line)
{
    if (line < 0) {
        return;
    }
    DocumentTab* tab = currentTab();
    if (!tab) {
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    scrollEditorToLine(line);
    const QVector<Heading> headings = extractHeadings(tab->editor()->toPlainText());
    for (int i = 0; i < headings.size(); ++i) {
        if (headings.at(i).line == line) {
            tab->scrollPreviewToHeading(i, headings.at(i).level, headings.at(i).text);
            break;
        }
    }
}

void MainWindow::showMindMap()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("当前没有打开的文档，无法生成思维导图"), 3000);
        }
        return;
    }
    if (!commitIrEditForTab(tab)) {
        return;
    }
    if (!mindMapDialog_) {
        mindMapDialog_ = new MindMapDialog(this);
        connect(mindMapDialog_, &QDialog::finished, mindMapDialog_, &QObject::deleteLater);
        connect(mindMapDialog_, &MindMapDialog::headingActivated, this,
                &MainWindow::activateHeadingAtLine);
        connect(mindMapDialog_, &MindMapDialog::openLineRequested, this,
                &MainWindow::activateHeadingAtLine);
    }
    mindMapDialog_->setTheme(theme_);
    refreshMindMap();
    mindMapDialog_->show();
    if (!isOffscreenPlatform()) {
        mindMapDialog_->raise();
        mindMapDialog_->activateWindow();
    }
}

void MainWindow::showKnowledgeGraph()
{
    if (!knowledgeGraphDialog_) {
        knowledgeGraphDialog_ = new KnowledgeGraphDialog(&workspaceIndex_, theme_, this);
        connect(knowledgeGraphDialog_, &QDialog::finished, knowledgeGraphDialog_,
                &QObject::deleteLater);
        connect(knowledgeGraphDialog_, &KnowledgeGraphDialog::openFileRequested, this,
                &MainWindow::openFile);
    } else {
        knowledgeGraphDialog_->setWorkspaceIndex(&workspaceIndex_);
        knowledgeGraphDialog_->setTheme(theme_);
    }
    knowledgeGraphDialog_->setTheme(theme_);
    knowledgeGraphDialog_->refresh();
    knowledgeGraphDialog_->show();
    if (!isOffscreenPlatform()) {
        knowledgeGraphDialog_->raise();
        knowledgeGraphDialog_->activateWindow();
    }
}

void MainWindow::showSyncBackup()
{
    if (!syncDialog_) {
        syncDialog_ = new SyncManagerDialog(theme_, this);
        connect(syncDialog_, &QDialog::finished, this, [this](int) {
            if (syncDialog_) {
                syncDialog_->saveConfig(settings_);
            }
        });
        connect(syncDialog_, &QDialog::finished, syncDialog_, &QObject::deleteLater);
    } else {
        syncDialog_->setTheme(theme_);
    }
    // 先载入已保存配置，再用当前工作区目录补全/覆盖本地目录，避免空配置抹掉工作区路径
    syncDialog_->loadConfig(settings_);
    if (!folderRoot_.isEmpty()) {
        syncDialog_->setWorkspacePath(folderRoot_);
    }
    syncDialog_->setTheme(theme_);
    syncDialog_->show();
    if (!isOffscreenPlatform()) {
        syncDialog_->raise();
        syncDialog_->activateWindow();
    }
}

bool MainWindow::exportWorkspaceToStaticSite(const QString& outputDir, QString* error,
                                             QString* indexPath)
{
    if (error) {
        error->clear();
    }
    if (indexPath) {
        indexPath->clear();
    }
    if (outputDir.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("未指定静态站点输出目录");
        }
        return false;
    }
    if (workspaceIndex_.snapshot().notes.isEmpty()) {
        if (error) {
            *error = QStringLiteral("当前工作区没有可导出的 Markdown 笔记");
        }
        return false;
    }
    SiteExportOptions options;
    options.outputDir = outputDir;
    options.siteTitle = folderRoot_.isEmpty() ? QStringLiteral("QingMo 站点")
                                              : QFileInfo(folderRoot_).fileName();
    const bool builtinTheme = !themeId_.startsWith(QStringLiteral("plugin:"))
        && makeThemeById(themeId_).id == themeId_;
    options.themeId = builtinTheme ? themeId_ : QString();
    const SiteExportResult result = exportStaticSite(workspaceIndex_, options);
    if (!result.ok) {
        if (error) {
            *error = result.error.isEmpty() ? QStringLiteral("静态站点导出失败") : result.error;
        }
        return false;
    }
    if (indexPath) {
        *indexPath = result.indexPath;
    }
    return true;
}

void MainWindow::setStaticSiteExportDirectoryOverride(const QString& directory)
{
    staticSiteExportDirOverride_ = directory;
}

void MainWindow::showExportStaticSite()
{
    if (folderRoot_.isEmpty() || workspaceIndex_.snapshot().notes.isEmpty()) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("请先打开包含 Markdown 笔记的文件夹，再导出静态站点"), 4000);
        }
        return;
    }
    QString directory = staticSiteExportDirOverride_;
    if (directory.trimmed().isEmpty()) {
        directory = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择静态站点输出目录"), folderRoot_,
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (directory.isEmpty()) {
            return;
        }
    }
    const QFileInfo dirInfo(directory);
    if (dirInfo.exists()) {
        if (!dirInfo.isDir()) {
            const QString message = QStringLiteral("输出路径不是目录：") + directory;
            if (statusBar()) {
                statusBar()->showMessage(message, 5000);
            }
            QMessageBox::warning(this, QStringLiteral("导出静态站点"), message);
            return;
        }
        const QDir dir(directory);
        if (!dir.entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty()) {
            const QString message = QStringLiteral("输出目录必须为空目录：") + directory;
            if (statusBar()) {
                statusBar()->showMessage(message, 5000);
            }
            QMessageBox::warning(this, QStringLiteral("导出静态站点"), message);
            return;
        }
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    QString indexPath;
    const bool ok = exportWorkspaceToStaticSite(directory, &error, &indexPath);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("静态站点导出失败：") + error, 6000);
        }
        QMessageBox::warning(this, QStringLiteral("导出静态站点"), error);
        return;
    }
    const QString message = QStringLiteral("静态站点已导出：%1（%2 篇笔记）")
                                .arg(indexPath)
                                .arg(workspaceIndex_.snapshot().notes.size());
    if (statusBar()) {
        statusBar()->showMessage(message, 8000);
    }
}

void MainWindow::showHistory()
{
    DocumentTab* tab = currentTab();
    if (!tab) {
        QMessageBox::information(this, QStringLiteral("历史版本"),
                                 QStringLiteral("当前没有打开的文档，请先打开或保存文档。"));
        return;
    }
    const QString path = tab->filePath();
    if (path.trimmed().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("历史版本"),
                                 QStringLiteral("当前文档尚未保存，保存后会自动记录历史版本。"));
        return;
    }
    if (!historyStore_) {
        historyStore_ = new HistoryStore();
    }
    QPointer<DocumentTab> targetTab(tab);
    HistoryDialog dialog(path, historyStore_, this);
    dialog.setTheme(theme_);
    connect(&dialog, &HistoryDialog::restoreRequested, this,
            [this, targetTab, &dialog](qint64, const QString& content) {
                DocumentTab* target = targetTab.data();
                if (!target || tabs_->indexOf(target) < 0) {
                    QMessageBox::warning(this, QStringLiteral("恢复失败"),
                                         QStringLiteral("原文档标签页已关闭，无法恢复历史版本。"));
                    return;
                }
                if (target->isModified()) {
                    const QMessageBox::StandardButton answer = QMessageBox::question(
                        this, QStringLiteral("恢复历史版本"),
                        QStringLiteral("当前文档有未保存的修改，恢复历史版本会覆盖这些修改。\n是否继续？"),
                        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                    if (answer != QMessageBox::Yes) {
                        return;
                    }
                }
                target->setTextFromDraft(content, 0);
                tabs_->setCurrentWidget(target);
                updateTabTitle(target);
                if (target == currentTab()) {
                    metaLabel_->setText(target->metaLabel());
                    updateWindowTitle();
                }
                statusBar()->showMessage(
                    QStringLiteral("已恢复历史版本（内容尚未保存，按 Ctrl+S 写入文件）"), 4000);
                dialog.accept();
            });
    dialog.exec();
}

void MainWindow::showAppearanceSettings()
{
    if (!appearanceDialog_) {
        appearanceDialog_ = new AppearanceSettingsDialog(appearance_, theme_, this);
        connect(appearanceDialog_, &AppearanceSettingsDialog::settingsApplied, this,
                [this](const AppearanceSettings& settings) { applyAppearanceSettings(settings); });
    } else {
        appearanceDialog_->setSettings(appearance_);
        appearanceDialog_->setTheme(theme_);
    }
    appearanceDialog_->show();
    if (!isOffscreenPlatform()) {
        appearanceDialog_->raise();
        appearanceDialog_->activateWindow();
    }
}

void MainWindow::applyAppearanceSettings(const AppearanceSettings& settings)
{
    if (!commitIrEditForTab(currentTab())) {
        return;
    }
    appearance_ = settings.normalized();
    appearance_.toSettings(*settings_);
    saveSettings();
    if (tabs_) {
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* tab = tabAt(i)) {
                tab->setAppearanceSettings(appearance_);
            }
        }
    }
    if (statusBar()) {
        statusBar()->showMessage(QStringLiteral("已应用外观设置"), 3000);
    }
}

void MainWindow::showTemplateMarket()
{
    if (!templateMarket_) {
        return;
    }
    if (!templateMarketDialog_) {
        templateMarketDialog_ = new TemplateMarketDialog(templateMarket_, this);
        templateMarketDialog_->setTheme(theme_);
        connect(templateMarketDialog_, &TemplateMarketDialog::statusMessage, this,
                [this](const QString& message) {
                    if (statusBar()) {
                        statusBar()->showMessage(message, 3500);
                    }
                });
    } else {
        templateMarketDialog_->setTheme(theme_);
    }
    if (templateMarket_->sourceKind() != MarketSourceKind::None) {
        QString error;
        templateMarket_->refresh(&error);
    }
    templateMarketDialog_->show();
    if (!isOffscreenPlatform()) {
        templateMarketDialog_->raise();
        templateMarketDialog_->activateWindow();
    }
}

void MainWindow::showPluginManager()
{
    if (!pluginManager_) {
        return;
    }
    if (!pluginManagerDialog_) {
        pluginManagerDialog_ = new PluginManagerDialog(pluginManager_, this);
        pluginManagerDialog_->setTheme(theme_);
        connect(pluginManagerDialog_, &PluginManagerDialog::statusMessage, this,
                [this](const QString& message) {
                    if (statusBar()) {
                        statusBar()->showMessage(message, 3500);
                    }
                });
    } else {
        pluginManagerDialog_->setTheme(theme_);
    }
    pluginManagerDialog_->show();
    if (!isOffscreenPlatform()) {
        pluginManagerDialog_->raise();
        pluginManagerDialog_->activateWindow();
    }
}

void MainWindow::rebuildPluginCommandMenu()
{
    if (!pluginCommandsMenu_) {
        return;
    }
    pluginCommandsMenu_->clear();
    QVector<ActivePluginCommand> commands;
    if (pluginManager_) {
        commands = pluginManager_->enabledCommands();
    }
    const bool hasTab = currentTab() != nullptr;
    for (const ActivePluginCommand& command : commands) {
        QAction* action = pluginCommandsMenu_->addAction(command.title);
        if (!action) {
            continue;
        }
        action->setObjectName(command.objectName());
        action->setData(command.objectName());
        const QString tip = command.description.isEmpty()
            ? QStringLiteral("来自插件：%1").arg(command.pluginName)
            : QStringLiteral("%1（插件：%2）").arg(command.description, command.pluginName);
        action->setToolTip(tip);
        action->setStatusTip(tip);
        action->setEnabled(hasTab);
        connect(action, &QAction::triggered, this,
                [this, command]() { runPluginCommand(command); });
    }
    const bool hasAny = !commands.isEmpty();
    if (pluginCommandsMenu_->menuAction()) {
        pluginCommandsMenu_->menuAction()->setVisible(hasAny);
    }
    if (pluginCommandsSeparator_) {
        pluginCommandsSeparator_->setVisible(hasAny);
    }
}

void MainWindow::updatePluginCommandStates()
{
    if (!pluginCommandsMenu_) {
        return;
    }
    const bool hasTab = currentTab() != nullptr;
    const QList<QAction*> actions = pluginCommandsMenu_->actions();
    for (QAction* action : actions) {
        if (action && !action->isSeparator()) {
            action->setEnabled(hasTab);
        }
    }
}

void MainWindow::updateExtensionStatus()
{
    if (!extensionStatusLabel_) {
        return;
    }
    int count = 0;
    if (pluginManager_) {
        const QVector<PluginEntry> entries = pluginManager_->plugins();
        for (const PluginEntry& entry : entries) {
            if (entry.status == PluginStatus::Invalid || entry.status == PluginStatus::Incompatible) {
                ++count;
            }
        }
    }
    if (count > 0) {
        extensionStatusLabel_->setText(QStringLiteral("扩展异常 %1").arg(count));
        extensionStatusLabel_->setToolTip(
            QStringLiteral("有 %1 个插件异常或不兼容，点击打开插件管理").arg(count));
        extensionStatusLabel_->setAccessibleName(
            QStringLiteral("扩展异常 %1：点击打开插件管理").arg(count));
        extensionStatusLabel_->setVisible(true);
    } else {
        extensionStatusLabel_->setVisible(false);
    }
}

void MainWindow::runPluginCommand(const ActivePluginCommand& command)
{
    DocumentTab* tab = currentTab();
    if (!tab || !tab->editor()) {
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("请先打开或新建文档以执行插件命令"), 3000);
        }
        return;
    }
    QPlainTextEdit* editor = tab->editor();
    const QTextCursor current = editor->textCursor();
    PluginCommandInput input;
    input.documentText = editor->toPlainText();
    input.selectionStart = qMin(current.anchor(), current.position());
    input.selectionEnd = qMax(current.anchor(), current.position());
    input.title = tab->filePath().isEmpty() ? tab->displayName()
                                            : QFileInfo(tab->filePath()).completeBaseName();
    const PluginCommandResult result = applyPluginCommand(command.action, input);
    if (!result.ok) {
        const QString error = result.error.isEmpty() ? QStringLiteral("未知错误") : result.error;
        if (statusBar()) {
            statusBar()->showMessage(QStringLiteral("插件命令执行失败：%1").arg(error), 4000);
        }
        return;
    }
    if (result.documentText != editor->toPlainText()) {
        QTextCursor replace(editor->document());
        replace.beginEditBlock();
        replace.select(QTextCursor::Document);
        replace.insertText(result.documentText);
        replace.endEditBlock();
    }
    const int maxPos = qMax(0, editor->document()->characterCount() - 1);
    const int selStart = qBound(0, result.selectionStart, maxPos);
    const int selEnd = qBound(0, result.selectionEnd, maxPos);
    const int cursorPos = qBound(0, result.cursorPosition, maxPos);
    QTextCursor outCursor(editor->document());
    if (selEnd > selStart) {
        outCursor.setPosition(selStart);
        outCursor.setPosition(selEnd, QTextCursor::KeepAnchor);
    } else {
        outCursor.setPosition(cursorPos);
    }
    editor->setTextCursor(outCursor);
    editor->setFocus();
    if (statusBar()) {
        statusBar()->showMessage(QStringLiteral("已执行插件命令：%1").arg(command.title), 3000);
    }
}

void MainWindow::syncWorkspaceIndexToTabs()
{
    if (!tabs_) {
        return;
    }
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* tab = tabAt(i)) {
            tab->setWorkspaceIndex(&workspaceIndex_);
        }
    }
}

void MainWindow::refreshKnowledgeIndex()
{
    workspaceIndex_.rebuild();
    refreshKnowledge();
    // 显式刷新索引后按需重渲染已开标签页的嵌入内容（setWorkspaceIndex 同指针不再触发全量重渲染）
    if (tabs_) {
        for (int i = 0; i < tabs_->count(); ++i) {
            if (DocumentTab* tab = tabAt(i)) {
                if (tab->isEmbedPreviewEnabled() && !tab->filePath().isEmpty()) {
                    tab->refreshPreview(false);
                }
            }
        }
    }
    statusBar()->showMessage(QStringLiteral("知识库索引已刷新：%1 篇笔记")
                                 .arg(workspaceIndex_.snapshot().notes.size()),
                             3000);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    // Ctrl+Alt+I 即时渲染模式：表格“插入表格”动作占用同一快捷键，这里在应用级先拦截，
    // 避免 Qt 判定 Ambiguous shortcut overload 而两者均不触发。
    if ((event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress
         || event->type() == QEvent::KeyRelease)
        && QApplication::activeModalWidget() == nullptr
        && QApplication::activePopupWidget() == nullptr) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        const Qt::KeyboardModifiers mods = keyEvent->modifiers();
        if (keyEvent->key() == Qt::Key_I && (mods & Qt::ControlModifier)
            && (mods & Qt::AltModifier)
            && !(mods & (Qt::ShiftModifier | Qt::MetaModifier))) {
            if (event->type() == QEvent::ShortcutOverride) {
                event->accept();
                return true;
            }
            if (event->type() == QEvent::KeyPress) {
                if (!keyEvent->isAutoRepeat() && actIrMode_) {
                    actIrMode_->trigger();
                }
                return true;
            }
            return true;
        }
    }
    if (menuBar_ && watched == menuBar_ && event->type() == QEvent::Leave) {
        if (!QApplication::activePopupWidget()) {
            menuBar_->setActiveAction(nullptr);
            if (menuBar_->hasFocus()) {
                menuBar_->clearFocus();
            }
        }
        return QMainWindow::eventFilter(watched, event);
    }
    if (watched == extensionStatusLabel_ && event->type() == QEvent::MouseButtonRelease) {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton) {
            showPluginManager();
            return true;
        }
    }
    // 无边框窗口：靠近窗口边缘按下左键时交给系统做边缘缩放（Qt 5.15 startSystemResize）
    if (event->type() == QEvent::MouseButtonPress && !isMaximized() && windowHandle()) {
        QWidget* widget = qobject_cast<QWidget*>(watched);
        if (widget && widget->window() == this) {
            auto* me = static_cast<QMouseEvent*>(event);
            if (me->button() == Qt::LeftButton) {
                const QPoint pos = mapFromGlobal(me->globalPos());
                const int margin = 5;
                Qt::Edges edges;
                if (pos.x() <= margin) {
                    edges |= Qt::LeftEdge;
                }
                if (pos.x() >= width() - margin) {
                    edges |= Qt::RightEdge;
                }
                if (pos.y() <= margin) {
                    edges |= Qt::TopEdge;
                }
                if (pos.y() >= height() - margin) {
                    edges |= Qt::BottomEdge;
                }
                if (edges != Qt::Edges() && windowHandle()->startSystemResize(edges)) {
                    return true;
                }
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::keyPressEvent(QKeyEvent* event)
{
    // 专注模式快捷键 F8 之外的兜底退出键；子控件/弹窗未消费的 Esc 才会冒泡到这里。
    if (focusMode_ && event->key() == Qt::Key_Escape
        && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) {
        DocumentTab* tab = currentTab();
        if (!tab || !tab->hasActiveIrEdit()) {
            setFocusMode(false);
            event->accept();
            return;
        }
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* t = tabAt(i)) {
            if (!commitIrEditForTab(t)) {
                event->ignore();
                return;
            }
        }
    }
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* t = tabAt(i)) {
            if (!maybeSave(t)) {
                event->ignore();
                return;
            }
        }
    }
    if (draftTimer_) {
        draftTimer_->stop();
    }
    for (int i = 0; i < tabs_->count(); ++i) {
        if (DocumentTab* t = tabAt(i)) {
            clearDraftForTab(t);
        }
    }
    saveSession();
    saveSettings();
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent* event)
{
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        QStringList paths;
        const QList<QUrl> urls = event->mimeData()->urls();
        for (const QUrl& url : urls) {
            if (url.isLocalFile()) {
                paths.append(url.toLocalFile());
            }
        }
        openFiles(paths);
        event->acceptProposedAction();
        return;
    }
    QMainWindow::dropEvent(event);
}

} // namespace qingmo
