// QingMo - 合并 Markdown 文档对话框
#pragma once

#include "core/documenttools.h"
#include "theme.h"

#include <QDialog>
#include <QVector>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QShowEvent;
class QTreeWidget;

namespace qingmo {

/**
 * 合并 Markdown 文档对话框。
 *
 * 左侧/上方为待合并文档列表（支持添加文件、添加当前标签页、移除、上移/下移排序，
 * 每项显示名称与大小），下方为分隔方式、源标题、目录等选项与输出路径；
 * 校验失败在对话框内以中文错误条提示，「合并」成功后发出 accepted() 并通过
 * mergedFilePath() 返回输出文件绝对路径。不修改任何输入文件，输出经 QSaveFile 原子写入。
 *
 * 所有控件具备稳定 objectName、accessibleName 与 toolTip，Tab 顺序自然；
 * 局部样式表由当前 Theme token 生成，支持亮/暗主题切换（setTheme）。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class MergeDocumentsDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造对话框。
     * @param theme 当前主题（亮/暗），用于局部样式表与调色板。
     * @param parent 父窗口。
     */
    explicit MergeDocumentsDialog(const Theme& theme, QWidget* parent = nullptr);
    ~MergeDocumentsDialog() override;

    /** 切换主题并重建局部样式表与调色板。 */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    const Theme& theme() const { return theme_; }

    /**
     * 添加单个磁盘文件（读取内容并显示大小；失败时返回 false 并输出中文错误）。
     * 已存在同路径条目时选中该条目并返回 true（不重复添加）。
     * @param path 文件路径。
     * @param error 失败原因（可空）。
     * @return 是否已加入/已存在于列表。
     */
    bool addFile(const QString& path, QString* error = nullptr);
    /**
     * 批量添加文件；逐个尝试，错误汇总到 errors（可空）并在界面显示首个错误。
     * @param paths 文件路径列表。
     * @param errors 可选错误输出列表。
     */
    void addFiles(const QStringList& paths, QStringList* errors = nullptr);

    /**
     * 直接添加内存中的文档（用于测试或调用方预置内容）。
     * @param input 文档（title 为空时由 path 推导）。
     */
    void addDocument(const MergeDocumentInput& input);

    /**
     * 注入当前打开的标签页文档（允许含未保存内容）；由主窗口调用。
     * @param path 标签页文件路径（未保存文档为空）。
     * @param title 显示名/标题。
     * @param content 当前编辑器正文。
     */
    void setCurrentDocument(const QString& path, const QString& title, const QString& content);
    /** 是否已注入当前文档。 */
    bool hasCurrentDocument() const { return currentDocAvailable_; }
    /** 将当前文档加入列表（已存在时选中已有条目并返回 true）。 */
    bool addCurrentDocument();

    /** 当前待合并条目数量。 */
    int documentCount() const { return entries_.size(); }
    /** 当前条目对应的源文件路径列表（内存当前文档无路径时为空串）。 */
    QStringList documentPaths() const;
    /** 选中指定行（0 起始）；越界返回 false。 */
    bool selectDocumentRow(int row);
    /** 当前选中行；无选中返回 -1。 */
    int selectedRow() const;
    /** 上移选中条目。 */
    void moveDocumentUp();
    /** 下移选中条目。 */
    void moveDocumentDown();
    /** 移除选中条目。 */
    void removeSelected();

    /** 设置输出路径输入框内容。 */
    void setOutputPath(const QString& path);
    /** 返回输出路径输入框内容（去首尾空白）。 */
    QString outputPath() const;
    /** 设置选项控件状态。 */
    void setOptions(const MergeOptions& options);
    /** 读取当前选项控件状态。 */
    MergeOptions options() const;
    /** 仅设置分隔方式并同步控件。 */
    void setSeparatorMode(MergeSeparator mode);
    /** 仅设置自定义分隔符文本。 */
    void setCustomSeparator(const QString& separator);
    /** 仅设置“添加源标题”勾选。 */
    void setAddSourceHeadings(bool enabled);
    /** 仅设置“生成目录”勾选。 */
    void setGenerateToc(bool enabled);

    /**
     * 校验并执行合并 + 原子写入；失败时在对话框内显示中文错误并返回 false；
     * 成功时记录输出路径、保存 warnings 并 accept()。
     * @return 是否合并成功并已 accept。
     */
    bool performMerge();

    /** 合并成功后的输出文件绝对路径；未成功为空。 */
    QString mergedFilePath() const { return mergedFilePath_; }
    /** 最近一次错误提示文本（空表示无错误）。 */
    QString errorText() const;
    /** 最近一次成功合并的非致命提示（如跳过的空文档）。 */
    QStringList warnings() const { return lastWarnings_; }
    /** 待合并文档列表控件（供测试与无障碍查询）。 */
    QTreeWidget* fileList() const { return fileList_; }

protected:
    void showEvent(QShowEvent* event) override;

private slots:
    void onAddFilesClicked();
    void onAddCurrentClicked();
    void onRemoveClicked();
    void onMoveUpClicked();
    void onMoveDownClicked();
    void onBrowseOutputClicked();
    void onSeparatorChanged();
    void onOptionChanged();
    void onOutputTextChanged();
    void onSelectionChanged();

private:
    struct Entry {
        MergeDocumentInput input;
        bool isCurrent = false;
        bool fromMemory = false;
        qint64 displaySize = 0;
    };

    void buildUi();
    void applyThemeStyle();
    void refreshList(int selectRow = -1);
    void updateButtons();
    void updateCountLabel();
    void refreshOutputHint();
    void setError(const QString& message);
    void setInfo(const QString& message);
    QString suggestedOutputPath() const;
    QString displayNameFor(const Entry& entry) const;
    bool currentAlreadyAdded() const;
    bool selectExistingPath(const QString& path, int* rowOut = nullptr) const;

    Theme theme_;
    QVector<Entry> entries_;
    QString currentPath_;
    QString currentTitle_;
    QString currentContent_;
    bool currentDocAvailable_ = false;
    QString mergedFilePath_;
    QStringList lastWarnings_;

    QTreeWidget* fileList_ = nullptr;
    QLabel* countLabel_ = nullptr;
    QPushButton* addFilesButton_ = nullptr;
    QPushButton* addCurrentButton_ = nullptr;
    QPushButton* removeButton_ = nullptr;
    QPushButton* moveUpButton_ = nullptr;
    QPushButton* moveDownButton_ = nullptr;
    QComboBox* separatorCombo_ = nullptr;
    QLineEdit* customSeparatorEdit_ = nullptr;
    QCheckBox* sourceHeadingsCheck_ = nullptr;
    QCheckBox* tocCheck_ = nullptr;
    QLineEdit* outputPathEdit_ = nullptr;
    QPushButton* browseOutputButton_ = nullptr;
    QLabel* outputHintLabel_ = nullptr;
    QFrame* errorBanner_ = nullptr;
    QLabel* errorLabel_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    QPushButton* cancelButton_ = nullptr;
    QPushButton* confirmButton_ = nullptr;
};

} // namespace qingmo
