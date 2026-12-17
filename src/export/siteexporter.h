// QingMo - 离线静态站点导出（多页 HTML + 本地搜索 + 图片媒体 + 离线图表/公式）
#pragma once

#include "knowledge/workspaceindex.h"

#include <QMap>
#include <QString>
#include <QStringList>

namespace qingmo {

/** 静态站点导出选项。 */
struct SiteExportOptions {
    /** 站点标题；为空时取工作区根目录名。 */
    QString siteTitle;
    /**
     * 输出目录：必须不存在或为空目录；已存在的非空目录会被拒绝，
     * 导出过程不会删除或覆盖任何未知文件。
     */
    QString outputDir;
    /** 是否生成 search-index.js / search.js 与首页搜索框。 */
    bool includeSearch = true;
    /** 是否在笔记页生成反向链接面板。 */
    bool includeBacklinks = true;
    /** 是否复制本地图片到 media/ 并重写 img src。 */
    bool includeAssets = true;
    /** 单个笔记/资源文件的读取上限（字节）；超出则跳过并记录警告。 */
    int maxFileBytes = 20 * 1024 * 1024;
    /** 可选首页简介；为空时自动生成。 */
    QString siteDescription;
    /** 可选主题 id（用于正文结构后处理与站点配色）；为空使用默认浅色主题。 */
    QString themeId;
};

/** 静态站点导出结果。 */
struct SiteExportResult {
    /** 整体是否成功。 */
    bool ok = false;
    /** 成功导出的笔记数量。 */
    int noteCount = 0;
    /** 失败时的中文错误信息。 */
    QString error;
    /** 非致命警告（缺失/越界/超限图片、未解析链接、跳过笔记等）。 */
    QStringList warnings;
    /** 生成的 index.html 绝对路径。 */
    QString indexPath;
    /** 笔记绝对路径 -> 站点相对页面路径（如 notes/标题.html）。 */
    QMap<QString, QString> pagePaths;
    /** 复制到 media/ 的唯一图片数量。 */
    int mediaCount = 0;
    /** 导出笔记的 wiki 链接总数（含未解析）。 */
    int linkCount = 0;
};

/**
 * 把工作区笔记导出为可离线浏览的静态 HTML 站点。
 *
 * 每篇笔记生成 notes/<slug>.html（保留中文、安全字符、碰撞编号），
 * 首页 index.html 提供笔记列表、标签云与搜索；本地图片复制到 media/；
 * Mermaid 与数学公式离线渲染为 PNG data URI；wiki 链接与 .md 相对链接
 * 重写为站内相对路径；YAML front matter 不输出；危险 HTML 由
 * renderMarkdownToHtml 清理。
 *
 * 安全：所有读取文件校验 canonical 路径位于工作区根内且为普通文件、大小
 * 不超过 maxFileBytes；拒绝非空输出目录；失败时仅清理本次新建的文件与目录。
 *
 * @param index 已建立的工作区索引（只读）
 * @param options 导出选项
 * @return 导出结果；失败时 error 非空且不残留本次写入文件
 */
SiteExportResult exportStaticSite(const WorkspaceIndex& index, const SiteExportOptions& options);

} // namespace qingmo
