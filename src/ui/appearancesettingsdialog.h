// QingMo - 自定义外观高级设置对话框
#pragma once

#include "core/appearancesettings.h"
#include "theme.h"

#include <QDialog>
#include <QString>

class QCheckBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QTextBrowser;
class QTimer;

namespace qingmo {

/**
 * 自定义外观高级设置对话框（字体族、行距、页边距、自定义 CSS）。
 *
 * 布局为「左侧设置表单 + 右侧实时样例预览」，整体包在透明滚动区内，
 * 最小尺寸约 720×560，不随内容/错误提示裁切。所有控件使用主题 token 生成
 * 的局部样式表与调色板，亮/暗主题下保持对比度与清晰焦点环。
 *
 * 交互约定：
 * - 字体族使用可编辑 QFontComboBox（支持未安装字体名）配合“跟随主题”复选；
 * - 行距/页边距数值控件在勾选“跟随主题”时禁用；
 * - CSS 编辑区输入后 150ms 防抖刷新预览，校验实时更新并控制“应用”按钮；
 * - 「恢复默认」重置为全部跟随主题；「取消」/Esc 放弃；「应用」/Enter 校验后
 *   发出 settingsApplied(AppearanceSettings) 并 accept()。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class AppearanceSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    /** 预览样例正文基础字号（pt），与主窗口默认预览字号一致。 */
    static constexpr int kPreviewFontPt = 11;
    /** 输入变化到预览刷新的防抖间隔（毫秒）。 */
    static constexpr int kPreviewDebounceMs = 150;
    /** 主题默认页边距（px），与 DocumentTab 当前的 documentMargin 一致。 */
    static constexpr int kThemeDefaultMarginPx = AppearanceSettings::kDefaultThemePageMarginPx;
    /** “跟随主题”时行距数值框的展示建议值（倍率）。 */
    static constexpr double kSuggestedLineHeight = 1.60;

    /**
     * 构造对话框。
     * @param current 当前生效的外观设置（加载时自动规范化）。
     * @param theme 当前主题，用于局部样式表、调色板与预览渲染。
     * @param parent 父窗口，可为 nullptr。
     */
    AppearanceSettingsDialog(const AppearanceSettings& current,
                             const Theme& theme,
                             QWidget* parent = nullptr);
    ~AppearanceSettingsDialog() override;

    /**
     * 返回当前控件对应的规范化设置（用于 accept 后读取或测试校验）。
     * @return 规范化后的 AppearanceSettings；存在校验错误时仍返回安全回退值。
     */
    AppearanceSettings settings() const;

    /**
     * 将设置载入控件（自动规范化），不触发 settingsApplied；预览经防抖刷新。
     * @param settings 要显示的设置。
     */
    void setSettings(const AppearanceSettings& settings);

    /** 返回当前主题。 */
    const Theme& theme() const { return theme_; }

    /**
     * 切换主题：重建局部样式表、调色板、跟随项展示与样例预览（立即刷新）。
     * @param theme 新主题。
     */
    void setTheme(const Theme& theme);

    /**
     * 校验当前控件值：失败时显示中文错误、禁用应用并阻止关闭；
     * 成功时发出 settingsApplied(规范化设置) 并 accept()。
     */
    void accept() override;

signals:
    /**
     * 用户应用成功时发出，携带经 validate 与 normalized 后的设置。
     * @param settings 校验并规范化后的外观设置。
     */
    void settingsApplied(const AppearanceSettings& settings);

private:
    /** 构建界面控件、布局、样式与信号连接。 */
    void buildUi();
    /** 应用当前主题的局部样式表、调色板与主题徽标。 */
    void applyThemeStyle();
    /** 读取控件当前原始值（未规范化）。 */
    AppearanceSettings collectSettings() const;
    /** 根据“跟随主题”勾选状态启用/禁用对应输入控件。 */
    void updateFollowStates();
    /** 校验当前控件组合（含未勾选跟随却留空字体）；合法返回空串，否则返回中文错误。 */
    QString currentValidationError() const;
    /** 刷新字体示例标签（使用当前选择字体或主题正文字体）。 */
    void updateFontSample();
    /** 刷新 CSS 字节计数/过滤提示并执行校验，更新错误 label 与应用按钮状态。 */
    void updateValidationState();
    /** 启动/重置 150ms 预览防抖定时器。 */
    void schedulePreviewRefresh();
    /** 立即按当前设置与主题渲染样例预览（应用默认样式表、文档边距与 HTML）。 */
    void refreshPreviewNow();
    /** 恢复默认为全部跟随主题。 */
    void onResetClicked();

    /** 当前主题副本。 */
    Theme theme_;
    /** 示例 Markdown 渲染后的 HTML 缓存。 */
    QString sampleHtml_;

    /** 外层滚动区域。 */
    QScrollArea* scrollArea_ = nullptr;
    /** 滚动内容容器。 */
    QWidget* contentWidget_ = nullptr;
    /** 主题徽标（当前主题名称）。 */
    QLabel* themeBadgeLabel_ = nullptr;
    /** 字体族下拉（可编辑）。 */
    QFontComboBox* fontCombo_ = nullptr;
    /** 字体族跟随主题复选。 */
    QCheckBox* fontFollowCheck_ = nullptr;
    /** 字体示例文本。 */
    QLabel* fontSampleLabel_ = nullptr;
    /** 行距数值框。 */
    QDoubleSpinBox* lineHeightSpin_ = nullptr;
    /** 行距跟随主题复选。 */
    QCheckBox* lineHeightFollowCheck_ = nullptr;
    /** 页边距数值框。 */
    QSpinBox* pageMarginSpin_ = nullptr;
    /** 页边距跟随主题复选。 */
    QCheckBox* pageMarginFollowCheck_ = nullptr;
    /** 自定义 CSS 编辑区。 */
    QPlainTextEdit* cssEdit_ = nullptr;
    /** CSS 字节计数/过滤提示。 */
    QLabel* cssMetaLabel_ = nullptr;
    /** 校验错误提示。 */
    QLabel* errorLabel_ = nullptr;
    /** 实时预览浏览器。 */
    QTextBrowser* previewBrowser_ = nullptr;
    /** 恢复默认按钮。 */
    QPushButton* resetButton_ = nullptr;
    /** 取消按钮。 */
    QPushButton* cancelButton_ = nullptr;
    /** 应用按钮（默认按钮）。 */
    QPushButton* applyButton_ = nullptr;
    /** 预览防抖定时器。 */
    QTimer* previewTimer_ = nullptr;

    /** 程序化更新控件时抑制信号副作用。 */
    bool updatingControls_ = false;
    /** 记忆用户自定义字体族，便于切换“跟随主题”后恢复。 */
    QString lastCustomFont_;
};

} // namespace qingmo
