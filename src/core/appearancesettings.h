// QingMo - 自定义外观高级设置模型、CSS 安全清洗与主题接入辅助（纯 QtCore）
#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QString>
#include <QtGlobal>

class QSettings;

namespace qingmo {

struct Theme;

/**
 * 自定义外观高级设置（字体族、行距、页边距、自定义 CSS）。
 *
 * 每个字段都支持“跟随主题”哨兵，互不依赖：
 * - fontFamily 为空串 → 跟随主题；
 * - lineHeight 为 0 → 跟随主题；
 * - pageMarginPx 为 -1 → 跟随主题，否则为 0–120 px；
 * - customCss 为空串 → 不追加。
 *
 * 校验与规范化：
 * - validate() 严格检查当前原始值并输出中文错误；
 * - normalized() 清洗/夹取/回退，保证结果能通过 validate()；
 * - appearanceCss() 在默认设置下返回空串，由 Theme::previewCss() 完全接管。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
struct AppearanceSettings {
    /** 自定义 CSS 的 UTF-8 字节上限（64 KiB）。 */
    static constexpr int kCssMaxBytes = 64 * 1024;
    /** 行距最小倍率。 */
    static constexpr double kMinLineHeight = 1.0;
    /** 行距最大倍率。 */
    static constexpr double kMaxLineHeight = 2.5;
    /** 行距控件步进。 */
    static constexpr double kLineHeightStep = 0.05;
    /** 页边距最小值（px）。 */
    static constexpr int kMinPageMarginPx = 0;
    /** 页边距最大值（px）。 */
    static constexpr int kMaxPageMarginPx = 120;
    /** 页边距“跟随主题”哨兵值。 */
    static constexpr int kFollowThemePageMarginPx = -1;
    /** 主题默认预览页边距（px），与 DocumentTab 当前的 30px 一致。 */
    static constexpr int kDefaultThemePageMarginPx = 30;
    /** 字体族名称最大字符数。 */
    static constexpr int kMaxFontFamilyChars = 128;
    /** 外观设置 JSON 文件最大字节数（1 MiB）。 */
    static constexpr int kMaxSettingsFileBytes = 1024 * 1024;
    /** 当前 JSON 格式版本。 */
    static constexpr int kJsonVersion = 1;

    /** 正文字体族；空串表示跟随主题。 */
    QString fontFamily;
    /** 行距倍率；0 表示跟随主题，其他合法值范围为 [1.0, 2.5]。 */
    double lineHeight = 0.0;
    /** 页边距（px）；-1 表示跟随主题，合法范围 [0, 120]。 */
    int pageMarginPx = kFollowThemePageMarginPx;
    /** 自定义 CSS（UTF-8 ≤ 64 KiB，渲染前经 sanitizeCustomCss 清洗）。 */
    QString customCss;

    /**
     * 判断当前值在归一语义下是否等同于默认设置（全部跟随主题）。
     * @return 字体为空/纯空白、行距为 0、页边距为 -1 且 CSS 为空/纯空白时返回 true。
     */
    bool isDefault() const;

    /**
     * 返回规范化后的设置副本：非法字段回退默认并清洗自定义 CSS。
     * 结果满足 validate() 为 true；超限 CSS 清洗后仍超限时回退为空串。
     * @return 规范化设置。
     */
    AppearanceSettings normalized() const;

    /**
     * 严格校验当前值（不做静默修正）。
     * @param error 失败时写入中文错误信息；成功时清空，可为 nullptr。
     * @return 所有字段合法时返回 true。
     */
    bool validate(QString* error = nullptr) const;

    /**
     * 序列化为 JSON v1 字节（使用 normalized() 后的值，Compact 编码）。
     * @return UTF-8 JSON 字节。
     */
    QByteArray toJson() const;

    /**
     * 从 JSON 字节加载设置。
     * 未知字段忽略；已知字段类型错误或越界时逐项回退默认并规范化；
     * 空输入、JSON 损坏、根非对象、版本缺失/不支持或 format 不匹配时返回 false
     * 并保持当前对象不变。
     * @param data JSON 字节。
     * @param error 失败时写入中文错误信息；成功时清空，可为 nullptr。
     * @return 加载成功返回 true。
     */
    bool fromJson(const QByteArray& data, QString* error = nullptr);

    /**
     * 使用 QSaveFile 原子写入 JSON 文件（自动创建父目录）。
     * @param filePath 目标文件路径；为空、是目录或写入失败时返回 false。
     * @param error 失败时写入中文错误信息；成功时清空，可为 nullptr。
     * @return 写入成功返回 true。
     */
    bool saveToFile(const QString& filePath, QString* error = nullptr) const;

    /**
     * 从 JSON 文件加载设置（文件上限 1 MiB）。
     * 失败时保持当前对象不变。
     * @param filePath 配置文件路径。
     * @param error 失败时写入中文错误信息；成功时清空，可为 nullptr。
     * @return 加载成功返回 true。
     */
    bool loadFromFile(const QString& filePath, QString* error = nullptr);

    /**
     * 写入可注入的 QSettings（位于 appearance/ 组，写入 normalized() 后的值）。
     * @param settings 调用方提供的 QSettings 对象。
     */
    void toSettings(QSettings& settings) const;

    /**
     * 从可注入的 QSettings 读取设置（位于 appearance/ 组），非法值回退默认并规范化。
     * @param settings 调用方提供的 QSettings 对象。
     */
    void fromSettings(QSettings& settings);

    /** 字段逐一相等比较。 */
    bool operator==(const AppearanceSettings& other) const;
    /** 字段逐一不等比较。 */
    bool operator!=(const AppearanceSettings& other) const;
};

/**
 * 清洗自定义 CSS：移除注释、所有 @ 规则、外部/不安全声明与 HTML 危险字符，
 * 仅保留合法的 selector { property: value; } 规则并规范化输出。
 *
 * 策略要点：禁止所有 url()（含 data:image）、expression()、javascript:、vbscript:、
 * behavior、-moz-binding、反斜杠转义与 < > 字符；完整说明见 docs/design/APPEARANCE_SETTINGS.md。
 * @param css 用户原始 CSS。
 * @return 清洗后的 CSS（无尾随换行）；无可保留规则时返回空串。
 */
QString sanitizeCustomCss(const QString& css);

/**
 * 生成追加到预览 CSS 之后的额外规则。
 *
 * 默认设置返回空串（完全跟随 Theme::previewCss）；否则依次输出字体族、行距、
 * 页边距（供 HTML 导出使用的 body padding 规则）与清洗后的自定义 CSS。
 * 自定义 CSS 中的 body/html/:root 及 body p、body > h1 前缀选择器会重写为
 * Qt QTextDocument 可识别的 body, p, li, td, th 等分组选择器。
 * Qt 预览的页边距请配合 effectivePageMargin() 设置 QTextDocument::documentMargin。
 * @param settings 外观设置（内部会先 normalized() 防御）。
 * @param theme 当前主题；当前实现输出与主题无关，保留用于未来主题相关回退。
 * @return 追加 CSS 文本（每条规则以换行结尾）；默认设置返回空串。
 */
QString appearanceCss(const AppearanceSettings& settings, const Theme& theme);

/**
 * 计算生效的预览页边距（px）。
 * 显式 0–120 优先；跟随主题/非法值回退 themeMargin；themeMargin 为负时回退 30。
 * @param settings 外观设置。
 * @param theme 当前主题（保留参数）。
 * @param themeMargin 调用方的主题/预览默认页边距（如 30）。
 * @return 生效页边距（>= 0）。
 */
int effectivePageMargin(const AppearanceSettings& settings, const Theme& theme, int themeMargin);

} // namespace qingmo

Q_DECLARE_METATYPE(qingmo::AppearanceSettings)
