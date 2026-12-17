// QingMo - 模板与代码片段存储（纯 QtCore）
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/** 模板展开结果（含真实光标位置与选区处理标记）。 */
struct ExpandedTemplate {
    /** 展开后的文本：变量已替换，{{cursor}}/{{selection}} 占位符已移除。 */
    QString text;
    /**
     * 光标偏移（0 起始 UTF-16 下标，针对 text 计算）。
     * -1 表示模板未包含光标占位符且无选区包裹，调用方默认把光标放到文本末尾。
     */
    int cursorOffset = -1;
    /** 模板是否包含 {{cursor}} 占位符（多个时仅首个决定光标偏移）。 */
    bool hasCursorPlaceholder = false;
    /** 模板是否包含 {{selection}} 占位符。 */
    bool hasSelectionPlaceholder = false;
    /** 选区文本是否被写入展开结果（含占位符替换、光标处插入或前缀包裹）。 */
    bool wrappedSelection = false;
};

/** 一条模板 / 代码片段。 */
struct SnippetTemplate {
    /** 安全标识，仅允许 [A-Za-z0-9_-]；新增时为空会自动生成。 */
    QString id;
    /** 展示名称，同一分类内不可重名。 */
    QString name;
    /** 分类名称，如 "模板" / "代码片段"；为空时默认归入 "模板"。 */
    QString category;
    /** 模板正文，支持 {{date}} / {{time}} / {{title}} 变量。 */
    QString content;
    /** 简短描述（可选）。 */
    QString description;
    /** 最后更新时间（epoch 毫秒）。 */
    qint64 updatedAtMs = 0;
};

/** 模板分享包中的单条模板（不含本地 id，导入时重新分配）。 */
struct TemplateShareItem {
    /** 展示名称（同分类内唯一）。 */
    QString name;
    /** 简短描述（可选）。 */
    QString description;
    /** 分类名称；为空时归入 "模板"。 */
    QString category;
    /** 模板正文。 */
    QString content;
    /** 正文中出现的 {{变量}} 名称（不含花括号，去重并保持首次出现顺序）。 */
    QStringList variables;
};

/** 模板分享包（自包含 JSON 单文件，格式标识 qingmo-template）。 */
struct TemplateSharePackage {
    /** 固定格式标识 "qingmo-template"。 */
    QString format = QStringLiteral("qingmo-template");
    /** 分享包格式版本，当前为 1。 */
    int version = 1;
    /** 导出时间（UTC ISO-8601 字符串）。 */
    QString exportedAt;
    /** 模板列表（至少 1 条）。 */
    QVector<TemplateShareItem> templates;
};

/** 导入时同分类同名模板的冲突处理策略。 */
enum class TemplateImportConflictPolicy {
    /** 跳过冲突模板，保留本地已有模板。 */
    Skip,
    /** 在同一分类内追加 " (2)"、" (3)" 等序号重命名后导入。 */
    Rename,
    /** 用分享包中的描述与正文覆盖已有模板，保留原 id。 */
    Overwrite
};

/** 模板分享包导入结果。 */
struct TemplateImportResult {
    /** 分享包解析与导入是否成功；包格式错误、超限或写入失败时为 false。 */
    bool ok = false;
    /** 新增导入的模板总数（含被重命名的模板）。 */
    int imported = 0;
    /** 其中因同名冲突被重命名的数量（imported 的子集）。 */
    int renamed = 0;
    /** 覆盖已有模板的数量。 */
    int overwritten = 0;
    /** 因同名冲突跳过的数量。 */
    int skipped = 0;
    /** 重命名/跳过等中文提示信息。 */
    QStringList warnings;
    /** 整体失败原因（ok=false 时非空）。 */
    QString error;
};

/**
 * 模板存储：全部模板以单个 JSON 文件保存。
 *
 * JSON 结构：{"version":1,"templates":[
 *   {"id":...,"name":...,"category":...,"content":...,"description":...,"updatedAtMs":...}]}
 * 保存使用 QSaveFile 原子替换；读取损坏文件时返回 false 且不崩溃。
 */
class TemplateStore {
public:
    /** 分享包格式标识（manifest.format）。 */
    static constexpr const char* kShareFormat = "qingmo-template";
    /** 当前分享包格式版本。 */
    static constexpr int kShareFormatVersion = 1;
    /** 分享包 JSON 字节数上限（2 MiB，防止超大文件占用内存）。 */
    static constexpr int kMaxSharePackageBytes = 2 * 1024 * 1024;
    /** 单个分享包最多包含的模板数量。 */
    static constexpr int kMaxShareTemplates = 200;
    /** 模板名称最大字符数。 */
    static constexpr int kMaxShareNameChars = 120;
    /** 模板分类名称最大字符数。 */
    static constexpr int kMaxShareCategoryChars = 60;
    /** 模板描述最大字符数。 */
    static constexpr int kMaxShareDescriptionChars = 500;
    /** 单条模板正文最大字符数。 */
    static constexpr int kMaxShareContentChars = 256 * 1024;
    /** 单条模板变量数量上限。 */
    static constexpr int kMaxShareVariables = 64;

    /** 绑定模板文件路径（不会立即读写磁盘）。 */
    explicit TemplateStore(const QString& filePath);

    /** 返回模板文件路径。 */
    QString filePath() const;

    /** 从磁盘加载模板；文件不存在、损坏或版本不符返回 false 并清空内存数据。 */
    bool load();

    /** 原子写入 JSON 文件；路径为空或写入失败返回 false。 */
    bool save() const;

    /** 返回全部模板副本，按 category、name 升序排列。 */
    QVector<SnippetTemplate> all() const;

    /** 返回去重并排序后的分类列表。 */
    QStringList categories() const;

    /**
     * 新增模板。
     * @param item 模板内容；id 为空时自动生成，成功后回填 id 与 updatedAtMs。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 新增成功返回 true。
     */
    bool add(SnippetTemplate* item, QString* error = nullptr);

    /**
     * 更新已有模板（按 id 匹配）。
     * @param item 新的模板内容；id 必须对应已有模板。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 更新成功返回 true。
     */
    bool update(const SnippetTemplate& item, QString* error = nullptr);

    /** 按 id 删除模板；id 不合法或不存在返回 false。 */
    bool remove(const QString& id);

    /** 按 id 查找模板；未找到返回 nullptr。返回指针在下次增删改前有效。 */
    const SnippetTemplate* find(const QString& id) const;

    /** 当前没有任何模板时加入内置默认模板（会议纪要、代码 Review、TODO 片段）并尝试落盘。 */
    void ensureDefaults();

    /**
     * 展开模板变量：{{date}} -> yyyy-MM-dd，{{time}} -> HH:mm，
     * {{title}} -> title（未传入时替换为空串）。
     */
    static QString expandVariables(const QString& content, const QString& title = QString());

    /**
     * 展开模板变量与编辑占位符（单遍扫描，替换值不会二次展开）。
     *
     * 语义：
     * - {{date}} / {{time}} / {{title}} 按当前时间与 title 展开；
     * - {{selection}} 全部替换为 selection；
     * - {{cursor}} 全部移除，首个出现位置决定 cursorOffset；
     * - selection 非空且模板无 {{selection}}：
     *   - 存在 {{cursor}} 时在该处插入选区，光标位于选区末尾；
     *   - 两者皆无时退化为前缀包裹（展开模板 + 选区），光标位于末尾；
     * - selection 为空时按普通插入处理，占位符移除。
     *
     * @param content 模板正文。
     * @param title 标题变量值，空串表示替换为空。
     * @param selection 编辑器当前选中的文本，可为空。
     * @return 展开文本、光标偏移与占位符使用标记。
     */
    static ExpandedTemplate expandTemplate(const QString& content,
                                           const QString& title = QString(),
                                           const QString& selection = QString());

    /**
     * 将文档内容另存为新模板。
     *
     * 校验：名称非空且不超过 120 字符；内容非空（去空白后）且不超过 262144 字符；
     * 分类空时归入“模板”且不超过 60 字符；描述不超过 500 字符；同分类同名由 add 拒绝。
     * 成功加入内存后，若绑定了文件路径则自动 save()；写入失败时回滚新增并返回 false。
     *
     * @param name 模板名称（去首尾空白）。
     * @param content 文档正文（保留原始换行与空白，仅拒绝全空白内容）。
     * @param category 分类，空时默认“模板”。
     * @param description 描述（可选）。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 成功返回 true。
     */
    bool saveDocumentAsTemplate(const QString& name,
                                const QString& content,
                                const QString& category = QString(),
                                const QString& description = QString(),
                                QString* error = nullptr);

    /**
     * 导出 JSON 分享包字节（UTF-8，格式 qingmo-template v1，自包含单文件，不引入 ZIP）。
     *
     * JSON 结构：
     * {"format":"qingmo-template","version":1,"exportedAt":"<UTC ISO-8601>",
     *  "templates":[{"name":...,"description":...,"category":...,"content":...,
     *                "variables":["date", ...]}]}
     * 导出前校验字段长度与包体大小上限，保证导出的包可被导入校验通过。
     *
     * @param ids 要导出的模板 id 列表；为空表示导出全部模板。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 成功返回分享包字节；失败返回空 QByteArray。
     */
    QByteArray exportSharePackage(const QStringList& ids = QStringList(),
                                  QString* error = nullptr) const;

    /**
     * 将分享包原子写入文件（QSaveFile，自动创建父目录）。
     * @param filePath 目标文件路径（如 xxx.qingmo-template）。
     */
    bool exportSharePackageToFile(const QString& filePath,
                                  const QStringList& ids = QStringList(),
                                  QString* error = nullptr) const;

    /**
     * 解析并校验分享包 JSON（不修改当前存储，可供集市/导入预览 UI 使用）。
     *
     * 严格校验：包大小上限、JSON 对象结构、format 与 version、exportedAt 格式、
     * templates 非空数组与数量上限、每条模板 name/content 必填字符串及字段长度、
     * category/description 类型、variables 字符串数组与数量上限。
     * 未携带 variables 时按 content 自动提取。
     *
     * @param data 分享包 JSON 字节。
     * @param out 成功时写入解析结果；失败时清空。
     * @param error 失败时写入中文错误信息；成功时清空。
     */
    static bool parseSharePackage(const QByteArray& data, TemplateSharePackage* out,
                                  QString* error = nullptr);

    /** 从文件读取并解析分享包；读取字节数受 kMaxSharePackageBytes 限制。 */
    static bool parseSharePackageFile(const QString& filePath, TemplateSharePackage* out,
                                      QString* error = nullptr);

    /**
     * 将校验通过的分享包导入当前存储（仅修改内存，不自动 save）。
     *
     * 同名判定与 add/update 一致：同分类 + 同名。冲突处理：
     * - Skip：跳过并计入 skipped，本地原模板不变；
     * - Rename：追加 " (2)"、" (3)" 等序号生成同分类唯一名称后新增，
     *   计入 imported 且 renamed；
     * - Overwrite：覆盖已有模板的 description 与 content，保留原 id，
     *   更新 updatedAtMs，计入 overwritten。
     * 新导入模板始终生成新的本地安全 id。
     *
     * @param data 分享包 JSON 字节。
     * @param policy 同名冲突处理策略。
     * @param error 整体失败原因（解析校验失败或写入失败）；成功时清空。
     */
    TemplateImportResult importSharePackage(
        const QByteArray& data,
        TemplateImportConflictPolicy policy = TemplateImportConflictPolicy::Skip,
        QString* error = nullptr);

    /** 从文件读取分享包并导入（读取受大小上限保护），语义同 importSharePackage。 */
    TemplateImportResult importSharePackageFromFile(
        const QString& filePath,
        TemplateImportConflictPolicy policy = TemplateImportConflictPolicy::Skip,
        QString* error = nullptr);

    /**
     * 提取模板正文中的 {{变量}} 名称（去重并保持首次出现顺序）。
     * 变量名可为中英文、数字、下划线等非花括号字符，长度 1~64。
     */
    static QStringList extractVariables(const QString& content);

private:
    /** 模板文件路径。 */
    QString m_filePath;
    /** 内存中的模板列表（未排序，输出时排序）。 */
    QVector<SnippetTemplate> m_items;
};

} // namespace qingmo
