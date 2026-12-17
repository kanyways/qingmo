// QingMo - 文本文件读写、换行检测与文档统计实现
#include "core/textfile.h"

#include <QFile>
#include <QSaveFile>
#include <QTextCodec>
#include <QtGlobal>

namespace qingmo {

namespace {

bool isCjkChar(QChar ch)
{
    const ushort u = ch.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF)    // CJK 基本区
        || (u >= 0x3400 && u <= 0x4DBF)    // CJK 扩展 A
        || (u >= 0xF900 && u <= 0xFAFF)    // 兼容表意文字
        || (u >= 0x3040 && u <= 0x30FF)    // 平假名 / 片假名
        || (u >= 0xAC00 && u <= 0xD7AF);   // 韩文音节
}

QString normalizeEol(const QString& raw, Eol* outEol, bool* outMixed)
{
    int crlf = 0;
    int lf = 0;
    int cr = 0;
    const int n = raw.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = raw.at(i);
        if (c == QLatin1Char('\r')) {
            if (i + 1 < n && raw.at(i + 1) == QLatin1Char('\n')) {
                ++crlf;
                ++i;
            } else {
                ++cr;
            }
        } else if (c == QLatin1Char('\n')) {
            ++lf;
        }
    }

    Eol eol = Eol::Lf;
    if (crlf > 0 && crlf >= lf && crlf >= cr) {
        eol = Eol::CrLf;
    } else if (cr > 0 && cr > lf) {
        eol = Eol::Cr;
    }
    if (outEol) {
        *outEol = eol;
    }
    if (outMixed) {
        const int kinds = (crlf > 0 ? 1 : 0) + (lf > 0 ? 1 : 0) + (cr > 0 ? 1 : 0);
        *outMixed = kinds > 1;
    }

    if (crlf == 0 && cr == 0) {
        return raw;
    }
    QString out;
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        const QChar c = raw.at(i);
        if (c == QLatin1Char('\r')) {
            if (i + 1 < n && raw.at(i + 1) == QLatin1Char('\n')) {
                ++i;
            }
            out.append(QLatin1Char('\n'));
        } else {
            out.append(c);
        }
    }
    return out;
}

QString decodeWithCodec(const QByteArray& payload, const char* codecName, bool* ok)
{
    QTextCodec* codec = QTextCodec::codecForName(codecName);
    if (!codec) {
        if (ok) {
            *ok = false;
        }
        return QString();
    }
    QTextCodec::ConverterState state;
    const QString text = codec->toUnicode(payload.constData(), payload.size(), &state);
    if (ok) {
        *ok = state.invalidChars == 0;
    }
    return text;
}

QByteArray encodeWithCodec(const QString& text, const char* codecName)
{
    QTextCodec* codec = QTextCodec::codecForName(codecName);
    if (!codec) {
        return text.toUtf8();
    }
    return codec->fromUnicode(text);
}

} // namespace

bool isProbablyBinary(const QByteArray& bytes)
{
    if (bytes.size() >= 2) {
        const uchar b0 = static_cast<uchar>(bytes.at(0));
        const uchar b1 = static_cast<uchar>(bytes.at(1));
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) {
            return false; // UTF-16 BOM
        }
    }
    const int probe = qMin(bytes.size(), 8192);
    for (int i = 0; i < probe; ++i) {
        if (bytes.at(i) == '\0') {
            return true;
        }
    }
    return false;
}

LoadResult decodeText(const QByteArray& bytes)
{
    LoadResult result;
    if (isProbablyBinary(bytes)) {
        result.binary = true;
        result.error = QStringLiteral("看起来是二进制文件，无法作为文本打开");
        return result;
    }

    Encoding encoding = Encoding::Utf8;
    QString raw;
    bool decodeOk = true;

    if (bytes.startsWith("\xEF\xBB\xBF")) {
        encoding = Encoding::Utf8Bom;
        raw = decodeWithCodec(bytes.mid(3), "UTF-8", &decodeOk);
    } else if (bytes.startsWith("\xFF\xFE")) {
        encoding = Encoding::Utf16Le;
        raw = decodeWithCodec(bytes.mid(2), "UTF-16LE", &decodeOk);
    } else if (bytes.startsWith("\xFE\xFF")) {
        encoding = Encoding::Utf16Be;
        raw = decodeWithCodec(bytes.mid(2), "UTF-16BE", &decodeOk);
    } else {
        raw = decodeWithCodec(bytes, "UTF-8", &decodeOk);
        if (!decodeOk) {
            // 非 UTF-8：尝试 GB18030（常见中文旧文件）
            bool gbOk = false;
            const QString gb = decodeWithCodec(bytes, "GB18030", &gbOk);
            if (gbOk) {
                raw = gb;
                encoding = Encoding::Gb18030;
                decodeOk = true;
            }
        }
    }

    if (!decodeOk) {
        result.error = QStringLiteral("无法识别文本编码（支持 UTF-8、UTF-16 与 GB18030）");
        return result;
    }

    Eol eol = Eol::Lf;
    bool mixed = false;
    result.data.text = normalizeEol(raw, &eol, &mixed);
    result.data.encoding = encoding;
    result.data.eol = eol;
    result.data.mixedEol = mixed;
    result.ok = true;
    return result;
}

QByteArray encodeText(const TextFileData& data)
{
    // 折叠连续 '\r' 时保持简单：内部文本已归一化为 LF
    QString withEol;
    const QString& src = data.text;
    const QString nl = eolString(data.eol);
    if (nl == QStringLiteral("\n")) {
        withEol = src;
    } else if (nl == QStringLiteral("\r\n")) {
        withEol = src;
        withEol.replace(QLatin1String("\n"), QLatin1String("\r\n"));
    } else {
        withEol = src;
        withEol.replace(QLatin1String("\n"), QLatin1String("\r"));
    }

    QByteArray payload;
    switch (data.encoding) {
    case Encoding::Utf8:
        payload = withEol.toUtf8();
        break;
    case Encoding::Utf8Bom:
        payload = QByteArray("\xEF\xBB\xBF", 3) + withEol.toUtf8();
        break;
    case Encoding::Utf16Le:
        payload = QByteArray("\xFF\xFE", 2) + encodeWithCodec(withEol, "UTF-16LE");
        break;
    case Encoding::Utf16Be:
        payload = QByteArray("\xFE\xFF", 2) + encodeWithCodec(withEol, "UTF-16BE");
        break;
    case Encoding::Gb18030: {
        QTextCodec* codec = QTextCodec::codecForName("GB18030");
        payload = codec ? codec->fromUnicode(withEol) : withEol.toUtf8();
        break;
    }
    }
    return payload;
}

QString eolString(Eol eol)
{
    switch (eol) {
    case Eol::CrLf:
        return QStringLiteral("\r\n");
    case Eol::Cr:
        return QStringLiteral("\r");
    case Eol::Lf:
    default:
        return QStringLiteral("\n");
    }
}

QString eolLabel(Eol eol)
{
    switch (eol) {
    case Eol::CrLf:
        return QStringLiteral("CRLF");
    case Eol::Cr:
        return QStringLiteral("CR");
    case Eol::Lf:
    default:
        return QStringLiteral("LF");
    }
}

QString encodingName(Encoding enc)
{
    switch (enc) {
    case Encoding::Utf8Bom:
        return QStringLiteral("UTF-8 BOM");
    case Encoding::Utf16Le:
        return QStringLiteral("UTF-16 LE");
    case Encoding::Utf16Be:
        return QStringLiteral("UTF-16 BE");
    case Encoding::Gb18030:
        return QStringLiteral("GB18030");
    case Encoding::Utf8:
    default:
        return QStringLiteral("UTF-8");
    }
}

LoadResult loadTextFile(const QString& path)
{
    LoadResult result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("无法打开文件：%1").arg(file.errorString());
        return result;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        result.error = QStringLiteral("读取失败：%1").arg(file.errorString());
        return result;
    }
    result = decodeText(bytes);
    return result;
}

bool saveTextFile(const QString& path, const TextFileData& data, QString* error)
{
    const QByteArray bytes = encodeText(data);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("无法写入文件：%1").arg(file.errorString());
        }
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        if (error) {
            *error = QStringLiteral("写入失败：%1").arg(file.errorString());
        }
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("提交写入失败：%1").arg(file.errorString());
        }
        return false;
    }
    return true;
}

QVector<Heading> extractHeadings(const QString& text)
{
    QVector<Heading> headings;
    const int n = text.size();
    int lineStart = 0;
    int lineNo = 0;
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;

    while (lineStart <= n) {
        int lineEnd = text.indexOf(QLatin1Char('\n'), lineStart);
        if (lineEnd < 0) {
            lineEnd = n;
        }
        const QString line = text.mid(lineStart, lineEnd - lineStart);
        lineStart = lineEnd + 1;

        int indent = 0;
        const int len = line.size();
        while (indent < len && indent < 4 && line.at(indent) == QLatin1Char(' ')) {
            ++indent;
        }
        if (indent <= 3 && indent < len) {
            const QChar first = line.at(indent);
            if (first == QLatin1Char('`') || first == QLatin1Char('~')) {
                int run = 0;
                while (indent + run < len && line.at(indent + run) == first) {
                    ++run;
                }
                if (run >= 3) {
                    if (!inFence) {
                        inFence = true;
                        fenceChar = first;
                        fenceLen = run;
                        ++lineNo;
                        continue;
                    }
                    const QString rest = line.mid(indent + run);
                    if (first == fenceChar && run >= fenceLen && rest.trimmed().isEmpty()) {
                        inFence = false;
                        ++lineNo;
                        continue;
                    }
                }
            }
        }

        if (!inFence && indent <= 3 && indent < len && line.at(indent) == QLatin1Char('#')) {
            int level = 0;
            while (indent + level < len && level < 6 && line.at(indent + level) == QLatin1Char('#')) {
                ++level;
            }
            const int after = indent + level;
            if (level >= 1 && (after == len || line.at(after) == QLatin1Char(' ')
                               || line.at(after) == QLatin1Char('\t'))) {
                QString title = line.mid(after).trimmed();
                // 去掉 CommonMark 允许的结尾 # 序列
                int end = title.size();
                while (end > 0 && title.at(end - 1) == QLatin1Char('#')) {
                    --end;
                }
                if (end < title.size()) {
                    if (end == 0) {
                        title.clear();
                    } else if (title.at(end - 1) == QLatin1Char(' ')
                               || title.at(end - 1) == QLatin1Char('\t')) {
                        title = title.left(end).trimmed();
                    }
                }
                if (!title.isEmpty()) {
                    Heading h;
                    h.level = level;
                    h.text = title;
                    h.line = lineNo;
                    headings.append(h);
                }
            }
        }
        ++lineNo;
        if (lineEnd == n) {
            break;
        }
    }
    return headings;
}

Stats computeStats(const QString& text, qint64 maxWordCountChars)
{
    Stats s;
    s.lines = 1;
    for (int i = 0; i < text.size(); ++i) {
        if (text.at(i) == QLatin1Char('\n')) {
            ++s.lines;
        }
    }
    s.chars = text.size();
    if (s.chars > maxWordCountChars) {
        s.wordsComputed = false;
        return s;
    }

    int words = 0;
    bool inWord = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (isCjkChar(c)) {
            if (inWord) {
                ++words;
                inWord = false;
            }
            ++words;
        } else if (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('\'')) {
            inWord = true;
        } else {
            if (inWord) {
                ++words;
                inWord = false;
            }
        }
    }
    if (inWord) {
        ++words;
    }
    s.words = words;
    return s;
}

} // namespace qingmo
