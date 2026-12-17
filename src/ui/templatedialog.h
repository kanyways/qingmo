// QingMo - 模板 / 代码片段管理对话框
#pragma once

#include "knowledge/templatestore.h"

#include <QDialog>
#include <QString>
#include <memory>

class QAction;
class QEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QShowEvent;

namespace qingmo {

/**
 * 模板管理对话框：左侧搜索与分类列表，右侧编辑模板内容。
 *
 * 模板存储按分类、名称排序展示；插入时展开日期/时间/标题变量后发出
 * insertRequested 并关闭对话框。支持导出/导入 .qingmo-template 分享包，
 * 导入时默认按「重命名冲突」合并并落盘。
 */
class TemplateDialog : public QDialog
{
    Q_OBJECT

public:
    /** 绑定模板存储；store 为空时使用内部临时存储，仅在内存中工作。 */
    explicit TemplateDialog(TemplateStore* store, QWidget* parent = nullptr);
    ~TemplateDialog() override;

    /** 从存储重新加载列表，并尽量保持当前选中的模板。 */
    void refresh();

    /**
     * 由调用方传入当前文档标题与内容，用于“当前文档另存为模板…”按钮与 {{title}} 展开。
     * @param title 文档标题（可为空，空时另存为默认使用“未命名文档”）。
     * @param content 文档正文；全空白时另存为操作会报错。
     */
    void setSourceDocument(const QString& title, const QString& content);
    /** 是否已设置源文档（未设置时另存按钮禁用）。 */
    bool hasSourceDocument() const;
    /** 已设置的源文档标题。 */
    QString sourceTitle() const;
    /** 已设置的源文档内容。 */
    QString sourceContent() const;

    /**
     * 将已设置的源文档另存为新模板（名称/分类/描述为空时自动使用默认值；
     * 同分类重名自动追加 " (2)"、" (3)" 等序号保证唯一；成功后自动落盘并刷新列表）。
     * @param name 模板名称；为空时使用源文档标题或“未命名文档”。
     * @param category 分类；为空时使用“模板”。
     * @param description 描述；为空时使用“来自当前文档”。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 保存成功返回 true。
     */
    bool saveSourceDocumentAsTemplate(const QString& name = QString(),
                                      const QString& category = QString(),
                                      const QString& description = QString(),
                                      QString* error = nullptr);

    /** 设置编辑器当前选区文本，用于 {{selection}} 与“用模板包裹选区”。 */
    void setEditorSelection(const QString& selection);
    /** 当前已设置的编辑器选区文本。 */
    QString editorSelection() const;

    /** 同步当前亮/暗主题状态（刷新图标颜色；窗口底色由全局样式表统一提供）。 */
    void setDarkTheme(bool dark);
    /** 当前是否为暗色主题状态。 */
    bool isDarkTheme() const { return darkTheme_; }

    /**
     * 按当前编辑区模板内容与源文档标题展开占位符。
     * @param selection 选区文本；非空时参与包裹/替换语义。
     */
    ExpandedTemplate expandCurrentTemplate(const QString& selection = QString()) const;

    /**
     * 导出分享包到文件（.qingmo-template）。
     * @param filePath 目标文件路径。
     * @param selectedOnly 为 true 且当前有选中模板时只导出该模板；否则导出全部模板。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 导出成功返回 true。
     */
    bool exportShareToFile(const QString& filePath, bool selectedOnly = true, QString* error = nullptr);

    /**
     * 从分享包文件导入模板并刷新列表；store 绑定了文件路径时导入成功后自动落盘。
     * 若落盘失败会尝试恢复导入前的内存快照并返回失败。
     * @param filePath 分享包文件路径。
     * @param policy 同分类同名冲突处理策略（Skip/Rename/Overwrite）。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 导入结果（含新增/重命名/覆盖/跳过数量与警告）；失败时 ok=false。
     */
    TemplateImportResult importShareFromFile(
        const QString& filePath,
        TemplateImportConflictPolicy policy,
        QString* error = nullptr);

signals:
    /** 用户点击“插入到编辑器”时发出，内容已完成变量展开（含移除占位符）。兼容旧调用。 */
    void insertRequested(const QString& content);
    /**
     * 用户点击“插入到编辑器”时发出，携带精确光标偏移。
     * @param content 展开后的文本。
     * @param cursorOffset 光标偏移（0 起始 UTF-16 下标）；-1 表示放到文本末尾。
     */
    void insertTemplateRequested(const QString& content, int cursorOffset);
    /**
     * 用户点击“用模板包裹选区”且存在选区时发出，调用方应替换选区。
     * @param content 已包含选区文本的展开结果。
     * @param cursorOffset 包裹后的光标偏移；-1 表示放到文本末尾。
     */
    void wrapSelectionRequested(const QString& content, int cursorOffset);

protected:
    /** 主题/调色板变化时刷新图标颜色。 */
    void changeEvent(QEvent* event) override;
    /** 首次显示或再次显示时按已生效的样式刷新图标颜色。 */
    void showEvent(QShowEvent* event) override;

private:
    /** 按当前调色板刷新搜索框与按钮图标。 */
    void updateIcons();
    /** 按搜索框内容重建左侧列表。 */
    void rebuildList();
    /** 将指定模板内容加载到右侧编辑区。 */
    void loadTemplateIntoEditor(const QString& id);
    /** 清空右侧编辑区，进入新建空白草稿状态。 */
    void clearEditorForNew();
    /** 在底部状态区显示提示/错误信息；error 为 true 时使用错误色调。 */
    void showStatus(const QString& message, bool error = false);

    void onNewClicked();
    void onDeleteClicked();
    void onSaveClicked();
    void onInsertClicked();
    void onImportClicked();
    void onExportClicked();
    /** 将已设置的当前文档另存为模板（按钮动作）。 */
    void onSaveDocumentClicked();
    /** 用当前模板包裹编辑器选区；无选区时退化为普通插入。 */
    void onWrapSelectionClicked();
    /** 按源文档状态启用/禁用另存为模板按钮并更新提示。 */
    void updateSaveDocumentButton();
    /** 计算同分类下唯一的模板名称（冲突时追加 " (2)" 序号）。 */
    QString uniqueTemplateName(const QString& baseName, const QString& category) const;

    /** 外部传入的存储；为空时指向 ownedStore_。 */
    TemplateStore* store_ = nullptr;
    /** store 为空时使用的内存模板存储。 */
    std::unique_ptr<TemplateStore> ownedStore_;

    /** 顶部搜索框。 */
    QLineEdit* searchEdit_ = nullptr;
    /** 搜索框前置搜索图标动作。 */
    QAction* searchIconAction_ = nullptr;
    /** 左侧模板列表。 */
    QListWidget* list_ = nullptr;
    /** 模板名称输入框。 */
    QLineEdit* nameEdit_ = nullptr;
    /** 模板分类输入框。 */
    QLineEdit* categoryEdit_ = nullptr;
    /** 模板描述输入框。 */
    QLineEdit* descriptionEdit_ = nullptr;
    /** 模板内容编辑区（等宽字体）。 */
    QPlainTextEdit* contentEdit_ = nullptr;
    /** 底部状态提示。 */
    QLabel* statusLabel_ = nullptr;
    /** 新建按钮。 */
    QPushButton* newButton_ = nullptr;
    /** 删除按钮。 */
    QPushButton* deleteButton_ = nullptr;
    /** 导入分享包按钮。 */
    QPushButton* importButton_ = nullptr;
    /** 导出分享包按钮。 */
    QPushButton* exportButton_ = nullptr;
    /** 当前文档另存为模板按钮。 */
    QPushButton* saveDocumentButton_ = nullptr;
    /** 保存按钮。 */
    QPushButton* saveButton_ = nullptr;
    /** 用模板包裹选区按钮。 */
    QPushButton* wrapButton_ = nullptr;
    /** 插入到编辑器按钮。 */
    QPushButton* insertButton_ = nullptr;
    /** 关闭按钮。 */
    QPushButton* closeButton_ = nullptr;

    /** 当前正在编辑的模板 id；为空表示新建草稿。 */
    QString currentId_;
    /** 程序化修改列表选中项时抑制信号。 */
    bool updatingSelection_ = false;

    /** 调用方传入的当前文档标题。 */
    QString sourceTitle_;
    /** 调用方传入的当前文档内容。 */
    QString sourceContent_;
    /** 是否已由调用方设置源文档。 */
    bool hasSourceDocument_ = false;
    /** 编辑器当前选区文本。 */
    QString editorSelection_;
    /** 当前是否处于暗色主题状态。 */
    bool darkTheme_ = false;
};

} // namespace qingmo
