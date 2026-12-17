// QingMo - 高保真 HTML/CSS 静态渲染组件（litehtml + QPainter，纯 QtGui/QtCore）
#pragma once

#include <QColor>
#include <QHash>
#include <QImage>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace qingmo {

/**
 * 高保真静态渲染的输入配置。
 *
 * 坐标与尺寸默认均为 CSS 逻辑像素；scale 控制输出 QImage 的物理像素倍率。
 * 主题 token 留空时按 dark 自动选择内置亮/暗默认配色。
 * baseDir 是图片安全边界：仅允许解析到该目录内部的相对本地栅格图。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
struct HighFidelityRenderOptions {
    /** 布局宽度（CSS px），必须 >= 32。 */
    int width = 800;
    /** 视口高度（CSS px），用于 vh 与 @media height 查询。 */
    int viewportHeight = 800;
    /** 输出像素倍率，范围 (0, 4]。 */
    qreal scale = 1.0;
    /** 暗色主题标记，影响默认配色与 <mark>/<kbd> 等默认样式。 */
    bool dark = false;
    /** 页面背景色；无效时按 dark 取默认。 */
    QColor background;
    /** 正文文字色；无效时按 dark 取默认。 */
    QColor foreground;
    /** 标题文字色；无效时按 dark 取默认。 */
    QColor headingColor;
    /** 次要文字色；无效时按 dark 取默认。 */
    QColor mutedColor;
    /** 链接文字色；无效时按 dark 取默认。 */
    QColor linkColor;
    /** 代码背景色；无效时按 dark 取默认。 */
    QColor codeBackground;
    /** 代码文字色；无效时按 dark 取默认。 */
    QColor codeForeground;
    /** 边框色；无效时按 dark 取默认。 */
    QColor borderColor;
    /** 强调色；无效时按 dark 取默认。 */
    QColor accentColor;
    /** 正文字体族 CSS 列表；为空时使用内置中文字体回退列表。 */
    QString fontFamily;
    /** 正文基础字号（px）。 */
    int fontSizePx = 16;
    /** 正文行高倍数（无单位）。 */
    qreal lineHeight = 1.6;
    /** 文档目录，本地图片只能位于该目录内；为空时禁止所有图片加载。 */
    QString baseDir;
    /**
     * 内部嵌入图片映射（key 为完整资源 URL，如 qingmo-diagram://<key>、qingmo-math://<key>、
     * qingmo-view://...）。仅放行上述三种内部 scheme 且仅从此映射取图；其他协议/远程/SVG/data 仍被拒绝。
     */
    QHash<QString, QImage> embeddedImages;
    /** 追加在默认样式之后的额外 CSS（会经过安全检查）。 */
    QString extraCss;
    /** HTML 字符数上限，超过直接返回错误以便调用方降级。 */
    int maxHtmlChars = 8 * 1024 * 1024;
    /** 输出高度上限（CSS px），超过返回错误避免分配超大图片。 */
    int maxHeight = 16384;
    /** 单次渲染最多加载的不同图片数。 */
    int maxImages = 256;
    /** 单张图片文件字节上限（与现有预览一致：20MB）。 */
    qint64 maxImageBytes = 20 * 1024 * 1024;
    /** 单张图片单边像素上限（与现有预览一致：16384px）。 */
    int maxImageEdge = 16384;
    /** 单张图片总像素上限（与现有预览一致：64MP）。 */
    qint64 maxImagePixels = 64000000;
    /** 图片解码缓存字节预算，超出后不再缓存但仍可绘制。 */
    qint64 maxImageCacheBytes = 64 * 1024 * 1024;
};

/** 渲染结果中的可点击链接区域（坐标相对文档左上角，CSS px）。 */
struct HighFidelityLink {
    QRectF rect;
    QString href;
    QString title;
};

/** 渲染结果中的锚点元素区域（id 属性）。 */
struct HighFidelityAnchor {
    QRectF rect;
    QString id;
};

/** 渲染结果中的图片信息（用于后续图片查看器/占位提示桥接）。 */
struct HighFidelityImageInfo {
    QRectF rect;
    QString src;
    bool loaded = false;
    bool blocked = false;
};

/** 高保真 HTML 渲染结果；ok 为 false 时 error 给出中文原因，调用方可降级回 QTextDocument。 */
struct HighFidelityRenderResult {
    bool ok = false;
    QString error;
    QImage image;
    /** 布局宽度（CSS px）。 */
    int contentWidth = 0;
    /** 布局得到的内容高度（CSS px）。 */
    int contentHeight = 0;
    /** 文档尺寸（CSS px）。 */
    QSizeF documentSize;
    QVector<HighFidelityLink> links;
    QVector<HighFidelityAnchor> anchors;
    QVector<HighFidelityImageInfo> images;
    /** 被安全检查拒绝或中和的 HTML/CSS/资源记录，便于测试与诊断。 */
    QStringList blockedResources;
    /** 成功加载的不同本地图片数量。 */
    int loadedImageCount = 0;
};

/**
 * 基于 litehtml 的离线高保真 HTML/CSS 静态渲染器。
 *
 * - 纯 QtGui/QtCore（无 QWidget 依赖），可在工作线程中渲染为 QImage。
 * - 不执行脚本、不联网：<script>、on* 事件、javascript: URL、iframe/object/embed、
 *   @import/外链 CSS、远程图片与 data URI 图片全部被中和/拒绝；外链仅作为链接区域返回。
 * - 主题与自定义 CSS 通过 options.extraCss 注入；默认样式提供基础 Markdown HTML 排版。
 * - 旧版 QTextDocument 无法处理的 flex、border-radius、box-shadow、渐变、CSS 变量、
 *   position/z-index、letter-spacing、@media 等由本渲染器（litehtml + QPainter）支持。
 * - 空输入、无效宽度、超过大小/高度上限、解析失败时返回 ok=false 与 error，不抛异常。
 *
 * @author Kai.Wang
 * @since 0.1.0
 */
class HighFidelityHtmlRenderer {
public:
    /**
     * 将 HTML 片段渲染为 QImage 并提取链接/锚点/图片信息。
     *
     * @param html 待渲染 HTML（可为完整文档或片段，UTF-8/QString）。
     * @param options 布局、主题、安全边界与上限配置。
     * @return 渲染结果；失败时 image 为空且 error 非空。
     */
    static HighFidelityRenderResult renderHtml(const QString& html,
                                               const HighFidelityRenderOptions& options = HighFidelityRenderOptions());

    /**
     * 生成默认基础样式表（含主题 token），可单独查看/复用。
     *
     * @param options 主题与字体配置。
     * @return CSS 文本。
     */
    static QString defaultCss(const HighFidelityRenderOptions& options);

    /**
     * 清洗 HTML：移除脚本、事件属性、危险标签与不安全 URL，保留安全样式与常规结构。
     *
     * @param html 原始 HTML。
     * @param blocked 可选输出，记录被拒绝的项目。
     * @return 可交给 litehtml 解析的安全 HTML。
     */
    static QString sanitizeHtml(const QString& html, QStringList* blocked = nullptr);

    /**
     * 清洗 CSS：移除 @import、javascript:/expression/behavior 及远程/危险 url()。
     *
     * @param css 原始 CSS（样式表或内联 style 值）。
     * @param blocked 可选输出，记录被拒绝的项目。
     * @return 安全 CSS 文本。
     */
    static QString sanitizeCss(const QString& css, QStringList* blocked = nullptr);
};

} // namespace qingmo
