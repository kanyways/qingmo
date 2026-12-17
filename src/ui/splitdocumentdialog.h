// QingMo - 拆分 Markdown 文档对话框
#pragma once

#include "core/documenttools.h"
#include "theme.h"

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QShowEvent;
class QSpinBox;
class QTableWidget;
class QTimer;

namespace qingmo {

/**
 * 拆分 Markdown 文档对话框。
 *
 * 展示当前文档名/大小/行数；支持按标题级别（H1–H6）、按行数、按大小（KB）三种方式拆分，
 * 可配置输出目录、文件名前缀、前言独立、标题作为文件名、标题保留在分段内与同名自动重命名。
 * 选项变化后 120ms 防抖刷新拆分预览表格（编号、文件名、行范围、大小、首行摘要、状态）、
 * 汇总信息与警告；「拆分」时按当前控件重新生成计划并逐文件 QSaveFile 原子写入，
 * 同名文件默认询问一次覆盖确认（测试可注入应答）；中途失败会清理本次新建文件并中文报告。
 *
 * 所有控件具备稳定 objectName、accessibleName 与 toolTip；局部样式表由 Theme token 生成，
 * 支持亮/暗主题切换（setTheme）。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class SplitDocumentDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * 构造拆分对话框并立即生成初始预览计划。
     * @param documentPath 当前文档路径（可为空，用于默认输出目录与前缀）。
     * @param documentTitle 当前文档显示名/标题。
     * @param content 当前编辑器正文。
     * @param theme 当前主题。
     * @param parent 父窗口。
     */
    SplitDocumentDialog(const QString& documentPath, const QString& documentTitle,
                        const QString& content, const Theme& theme, QWidget* parent = nullptr);
    ~SplitDocumentDialog() override;

    /** 切换主题并重建局部样式表与调色板。 */
    void setTheme(const Theme& theme);
    /** 返回当前主题。 */
    const Theme& theme() const { return theme_; }

    /** 最近一次刷新得到的拆分计划。 */
    const SplitPlan& currentPlan() const { return currentPlan_; }
    /** 最近一次错误提示文本（空表示无错误）。 */
    QString errorText() const;
    /** 汇总信息文本。 */
    QString summaryText() const;
    /** 预览表格当前显示行数。 */
    int previewRowCount() const;
    /** 预览表格控件（供测试与无障碍查询）。 */
    QTableWidget* previewTable() const { return previewTable_; }

    /** 设置拆分方式（同步单选与控件启用状态）。 */
    void setMode(SplitMode mode);
    SplitMode mode() const;
    /** 设置按标题拆分的级别（1–6，控件范围外自动钳制）。 */
    void setHeadingLevel(int level);
    int headingLevel() const;
    /** 设置按行数拆分的每文件行数（>= 1）。 */
    void setLinesPerFile(int lines);
    int linesPerFile() const;
    /** 设置按大小拆分的字节上限（>= 1024，内部换算 KB 控件）。 */
    void setMaxBytes(int bytes);
    int maxBytes() const;
    /** 设置输出目录输入框并刷新预览。 */
    void setOutputDir(const QString& dir);
    QString outputDir() const;
    /** 设置文件名前缀。 */
    void setFilePrefix(const QString& prefix);
    QString filePrefix() const;
    /** 设置首个标题前内容是否单独成段（前言）。 */
    void setKeepPreambleSeparate(bool enabled);
    bool keepPreambleSeparate() const;
    /** 设置标题是否作为文件名后缀。 */
    void setHeadingAsFilename(bool enabled);
    bool headingAsFilename() const;
    /** 设置标题是否保留在分段正文内。 */
    void setHeadingIncludedInPart(bool enabled);
    bool headingIncludedInPart() const;
    /** 设置同名文件是否自动重命名（追加 -2/-3…）。 */
    void setAutoRename(bool enabled);
    bool autoRename() const;

    /**
     * 重新计算拆分计划并刷新预览表格、汇总与错误/警告提示。
     * @return 计划是否有效（至少 1 个分段）。
     */
    bool refreshPreview();

    /**
     * 校验输出目录、处理覆盖确认并逐文件原子写入；失败时保持对话框打开并显示中文错误；
     * 成功时记录生成文件列表、输出目录并 accept()。
     * @return 是否成功写入并 accept。
     */
    bool performSplit();

    /** 成功生成的文件绝对路径列表（按计划顺序）。 */
    QStringList generatedFiles() const { return generatedFiles_; }
    /** 成功拆分的目标目录绝对路径。 */
    QString outputDirectory() const { return generatedDirectory_; }
    /** 成功生成的文件数量。 */
    int generatedCount() const { return generatedFiles_.size(); }
    /** 覆盖确认弹窗触发次数（含测试注入应答时的计数）。 */
    int overwritePromptCount() const { return overwritePromptCount_; }
    /**
     * 测试钩子：注入覆盖确认应答，绕过真实 QMessageBox。
     * @param answer -1 恢复询问用户（默认）；0 模拟用户拒绝；1 模拟用户确认覆盖。
     */
    void setOverwriteAnswerForTesting(int answer) { overwriteAnswerForTesting_ = answer; }
    /** 最近一次拆分中本次新建且仍存在的文件（失败清理成功后为空）。 */
    QStringList lastWrittenNew() const { return createdFiles_; }
    /** 最近一次拆分中覆盖的原有文件。 */
    QStringList lastWrittenOverwritten() const { return overwrittenFiles_; }

protected:
    void showEvent(QShowEvent* event) override;

private slots:
    void onModeChanged();
    void onOptionChanged();
    void onPreviewClicked();
    void onConfirmClicked();
    void onBrowseDirClicked();
    void onOutputDirEdited();
    void onPreviewTimerTimeout();

private:
    struct TargetPlan {
        QStringList fileNames;
        QStringList statuses;
    };

    void buildUi();
    void applyThemeStyle();
    void updateControlStates();
    void schedulePreviewRefresh();
    void populatePreview(const SplitPlan& plan, const TargetPlan& targets);
    TargetPlan planTargets(const SplitPlan& plan) const;
    int askOverwriteConfirmation(int count, const QStringList& names);
    QString firstLineSummary(const QString& content) const;
    QString resolveOutputDir() const;
    SplitOptions collectOptions() const;
    void setError(const QString& message);
    void setInfo(const QString& message);

    QString documentPath_;
    QString documentTitle_;
    QString content_;
    Theme theme_;
    SplitPlan currentPlan_;
    QStringList generatedFiles_;
    QString generatedDirectory_;
    QStringList createdFiles_;
    QStringList overwrittenFiles_;
    int overwritePromptCount_ = 0;
    int overwriteAnswerForTesting_ = -1;
    bool updatingControls_ = false;
    QTimer* previewTimer_ = nullptr;

    QLabel* docInfoLabel_ = nullptr;
    QRadioButton* headingRadio_ = nullptr;
    QComboBox* headingLevelCombo_ = nullptr;
    QRadioButton* linesRadio_ = nullptr;
    QSpinBox* linesSpin_ = nullptr;
    QRadioButton* bytesRadio_ = nullptr;
    QSpinBox* maxBytesSpin_ = nullptr;
    QLineEdit* outputDirEdit_ = nullptr;
    QPushButton* browseDirButton_ = nullptr;
    QLineEdit* prefixEdit_ = nullptr;
    QCheckBox* preambleCheck_ = nullptr;
    QCheckBox* headingFilenameCheck_ = nullptr;
    QCheckBox* headingKeepCheck_ = nullptr;
    QCheckBox* autoRenameCheck_ = nullptr;
    QLabel* summaryLabel_ = nullptr;
    QFrame* errorBanner_ = nullptr;
    QLabel* errorLabel_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    QTableWidget* previewTable_ = nullptr;
    QPushButton* previewButton_ = nullptr;
    QPushButton* cancelButton_ = nullptr;
    QPushButton* confirmButton_ = nullptr;
};

} // namespace qingmo
