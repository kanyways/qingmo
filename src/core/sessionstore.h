// QingMo - 会话恢复存储（纯 QtCore）
#pragma once

#include <QString>
#include <QVector>

namespace qingmo {

/** 会话中的单个文档恢复信息。 */
struct SessionDocument {
    /** 绝对路径；未命名文档为空。 */
    QString path;
    /** 光标位置。 */
    int cursorPosition = 0;
    /** 编辑区垂直滚动位置。 */
    int editorScroll = 0;
    /** 预览区垂直滚动位置。 */
    int previewScroll = 0;
};

/** 一次会话的恢复状态。 */
struct Session {
    /** 当前活动文档下标，load 时越界会收敛为 0。 */
    int activeIndex = 0;
    /** 打开的文档列表。 */
    QVector<SessionDocument> documents;
};

/**
 * 会话存储：以 QSaveFile 原子写入 JSON 文件。
 *
 * JSON 结构：{"version":1,"activeIndex":0,"documents":[
 *   {"path":...,"cursorPosition":...,"editorScroll":...,"previewScroll":...}]}
 */
class SessionStore {
public:
    /** 绑定会话文件路径；保存时自动创建父目录。 */
    explicit SessionStore(const QString& filePath);

    /** 返回会话文件路径。 */
    QString filePath() const;

    /**
     * 原子保存会话。
     * @param session 会话内容；documents 结构与顺序原样保存。
     * @param error 失败时写入中文错误信息；成功时清空。
     * @return 保存成功返回 true。
     */
    bool save(const Session& session, QString* error = nullptr) const;

    /** 读取会话；文件不存在、内容损坏或版本不符返回空 Session（activeIndex=0 且 documents 为空）。 */
    Session load() const;

    /** 删除会话文件；文件不存在时静默返回。 */
    void clear() const;

private:
    /** 会话文件路径。 */
    QString m_filePath;
};

} // namespace qingmo
