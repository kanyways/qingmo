// QingMo - 自然排序比较（不区分大小写，数字按数值识别）
#pragma once

#include <QString>

namespace qingmo {

/**
 * 不区分大小写、数字按数值识别的自然比较。
 *
 * 比较规则：
 * 1. 连续 ASCII 数字按数值比较（去掉前导零后先比位数，再逐位比较，长数字不溢出）；
 *    数值相同但前导零个数不同的片段视为相等。
 * 2. 字母使用 Unicode case folding 后比较，因此 "a" 与 "A" 相等。
 * 3. 其余字符（含中文）按 Unicode 码点比较，保证稳定排序。
 *
 * @param a 左操作数。
 * @param b 右操作数。
 * @return a < b 返回负数，相等返回 0，a > b 返回正数。
 */
int naturalCompare(const QString& a, const QString& b);

} // namespace qingmo
