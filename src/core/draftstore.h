// QingMo - 未保存草稿与崩溃恢复存储（纯 QtCore）
#pragma once

#include <QString>
#include <QVector>
#include <QtGlobal>

namespace qingmo {

/** 一份未保存草稿（或崩溃恢复草稿）。 */
struct Draft {
    /** 安全文件名标识，仅允许 [A-Za-z0-9_-]。 */
    QString id;
    /** 原始文件绝对路径，未命名文档为空。 */
    QString filePath;
    /** 展示名，如 "未命名" 或文件名。 */
    QString title;
    /** 完整正文（LF 换行）。 */
    QString text;
    /** 光标位置（可选，默认 0）。 */
    int cursorPosition = 0;
    /** 保存时间（epoch 毫秒）。 */
    qint64 savedAtMs = 0;
};

/**
 * 草稿存储：每个草稿以独立 JSON 文件保存于 directory/<id>.json。
 *
 * 写入使用 QSaveFile 原子替换；id 始终校验字符集，防止路径穿越。
 * JSON 结构：{"version":1,"id":...,"filePath":...,"title":...,"text":...,
 *              "cursorPosition":...,"savedAtMs":...}
 */
class DraftStore {
public:
    /** 构造时自动创建目录（mkpath）。 */
    explicit DraftStore(const QString& directory);

    /** 返回草稿目录路径。 */
    QString directory() const;

    /**
     * 保存草稿：savedAtMs<=0 时自动填入当前时间，QSaveFile 原子写入。
     * @param draft 草稿内容；id 不合法时直接失败。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 保存成功返回 true。
     */
    bool save(const Draft& draft, QString* error = nullptr) const;

    /** 读取全部有效草稿，按 savedAtMs 降序（相同时按 id 升序）；损坏或版本不符的文件跳过。 */
    QVector<Draft> list() const;

    /** 幂等删除指定 id 的草稿；文件不存在返回 true，id 不合法返回 false。 */
    bool remove(const QString& id) const;

    /** 读取指定草稿；id 不合法、文件不存在或内容损坏返回 false。 */
    bool load(const QString& id, Draft* out) const;

    /**
     * 淘汰最旧草稿，保留最近的草稿。
     * maxCount <= 0 表示不限制数量；maxBytes <= 0 表示不限制字节数。
     * 字节数按磁盘上 JSON 文件大小累计；至少保留最新一条（即使单条超过上限）。
     */
    void prune(int maxCount, qint64 maxBytes) const;

    /** 由绝对路径计算稳定 id：sha1(absolutePath UTF-8) 的小写十六进制。 */
    static QString idForPath(const QString& absolutePath);

    /** 生成新的未命名文档 id：QUuid 去花括号形式。 */
    static QString newUntitledId();

private:
    /** 草稿存储目录。 */
    QString m_directory;
};

} // namespace qingmo
