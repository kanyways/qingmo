// QingMo - 自然排序比较实现
#include "core/naturalcompare.h"

#include <QChar>
#include <QtGlobal>

namespace qingmo {

namespace {

bool isAsciiDigit(uint cp)
{
    return cp >= static_cast<uint>('0') && cp <= static_cast<uint>('9');
}

/** 从 index 处读取一个完整 Unicode 码点，charCount 返回消耗的 UTF-16 码元数。 */
uint codePointAt(const QString& text, int index, int* charCount)
{
    const QChar first = text.at(index);
    if (first.isHighSurrogate() && index + 1 < text.size()) {
        const QChar second = text.at(index + 1);
        if (second.isLowSurrogate()) {
            *charCount = 2;
            return QChar::surrogateToUcs4(first, second);
        }
    }
    *charCount = 1;
    return first.unicode();
}

} // namespace

int naturalCompare(const QString& a, const QString& b)
{
    int i = 0;
    int j = 0;
    const int na = a.size();
    const int nb = b.size();

    while (i < na && j < nb) {
        int lenA = 1;
        int lenB = 1;
        const uint cpA = codePointAt(a, i, &lenA);
        const uint cpB = codePointAt(b, j, &lenB);

        if (isAsciiDigit(cpA) && isAsciiDigit(cpB)) {
            // 扫描完整的 ASCII 数字串
            int endA = i;
            while (endA < na && a.at(endA).unicode() >= '0' && a.at(endA).unicode() <= '9') {
                ++endA;
            }
            int endB = j;
            while (endB < nb && b.at(endB).unicode() >= '0' && b.at(endB).unicode() <= '9') {
                ++endB;
            }

            // 去掉前导零后比较有效位长度，避免转整数导致溢出
            int sigA = i;
            while (sigA < endA && a.at(sigA).unicode() == '0') {
                ++sigA;
            }
            int sigB = j;
            while (sigB < endB && b.at(sigB).unicode() == '0') {
                ++sigB;
            }
            const int digitsA = endA - sigA;
            const int digitsB = endB - sigB;
            if (digitsA != digitsB) {
                return digitsA < digitsB ? -1 : 1;
            }
            for (int k = 0; k < digitsA; ++k) {
                const ushort da = a.at(sigA + k).unicode();
                const ushort db = b.at(sigB + k).unicode();
                if (da != db) {
                    return da < db ? -1 : 1;
                }
            }
            // 数值相等（允许前导零不同），继续比较后续片段
            i = endA;
            j = endB;
            continue;
        }

        const uint foldedA = QChar::toCaseFolded(cpA);
        const uint foldedB = QChar::toCaseFolded(cpB);
        if (foldedA != foldedB) {
            return foldedA < foldedB ? -1 : 1;
        }
        i += lenA;
        j += lenB;
    }

    if (i < na) {
        return 1;
    }
    if (j < nb) {
        return -1;
    }
    return 0;
}

} // namespace qingmo
