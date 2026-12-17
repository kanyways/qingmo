// QingMo - 轻量跨平台 Markdown 编辑器
// 文本文件读写、换行检测与文档统计（不依赖 GUI）
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace qingmo {

/** 支持的文本编码（保存时按原编码写回）。 */
enum class Encoding {
    Utf8,
    Utf8Bom,
    Utf16Le,
    Utf16Be,
    Gb18030
};

/** 换行符风格。 */
enum class Eol {
    Lf,
    CrLf,
    Cr
};

/** 一份已解码的文本文件：text 始终以 LF 归一化保存。 */
struct TextFileData {
    QString text;
    Encoding encoding = Encoding::Utf8;
    Eol eol = Eol::Lf;
    bool mixedEol = false;
};

/** 大纲中的一条标题。 */
struct Heading {
    int level = 1;
    QString text;
    /** 0 起始的行号（对应编辑器 block number）。 */
    int line = 0;
};

/** 文档统计信息。 */
struct Stats {
    int lines = 0;
    qint64 chars = 0;
    int words = 0;
    bool wordsComputed = true;
};

/** 加载结果。 */
struct LoadResult {
    bool ok = false;
    QString error;
    TextFileData data;
    bool binary = false;
};

/** 粗判二进制内容（UTF-16 BOM 文本除外）。 */
bool isProbablyBinary(const QByteArray& bytes);

/** 从原始字节解码文本，识别 BOM / UTF-8 / UTF-16 / GB18030。 */
LoadResult decodeText(const QByteArray& bytes);

/** 按 data.encoding / data.eol 把归一化文本编码回字节。 */
QByteArray encodeText(const TextFileData& data);

/** 读取文件并解码。 */
LoadResult loadTextFile(const QString& path);

/** 原子写回文件（QSaveFile），失败时返回 false 并填写 error。 */
bool saveTextFile(const QString& path, const TextFileData& data, QString* error = nullptr);

/** 提取 ATX 标题（忽略围栏代码块内的 #）。 */
QVector<Heading> extractHeadings(const QString& text);

/** 统计行数 / 字符数 / 字数；超长文本可跳过字数统计。 */
Stats computeStats(const QString& text, qint64 maxWordCountChars = 4 * 1024 * 1024);

QString eolString(Eol eol);
QString eolLabel(Eol eol);
QString encodingName(Encoding enc);

} // namespace qingmo
