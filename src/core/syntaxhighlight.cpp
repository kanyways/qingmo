// QingMo - 轻量代码语法高亮实现（纯 QtCore）
#include "core/syntaxhighlight.h"

#include <QSet>
#include <QStringList>

namespace qingmo {

namespace {

constexpr int kMaxHighlightLines = 2000;
constexpr int kMaxHighlightBytes = 200 * 1024;

/** 亮/暗两套高对比调色板（十六进制字符串，注入内联 span style）。 */
struct Palette {
    QString keyword;
    QString string;
    QString comment;
    QString number;
    QString literal;
    QString function;
    QString type;
    QString tag;
    QString attribute;
    QString meta;
};

Palette lightPalette()
{
    return Palette{
        QStringLiteral("#cf222e"), // keyword
        QStringLiteral("#0a3069"), // string
        QStringLiteral("#57606a"), // comment
        QStringLiteral("#0550ae"), // number
        QStringLiteral("#0550ae"), // literal (true/false/null)
        QStringLiteral("#8250df"), // function
        QStringLiteral("#953800"), // type / variable
        QStringLiteral("#116329"), // tag / selector
        QStringLiteral("#0550ae"), // attribute / property / key
        QStringLiteral("#8250df"), // meta (preprocessor / decorator / doctype)
    };
}

Palette darkPalette()
{
    return Palette{
        QStringLiteral("#ff7b72"), // keyword
        QStringLiteral("#a5d6ff"), // string
        QStringLiteral("#8b949e"), // comment
        QStringLiteral("#79c0ff"), // number
        QStringLiteral("#79c0ff"), // literal
        QStringLiteral("#d2a8ff"), // function
        QStringLiteral("#ffa657"), // type / variable
        QStringLiteral("#7ee787"), // tag / selector
        QStringLiteral("#79c0ff"), // attribute / property / key
        QStringLiteral("#d2a8ff"), // meta
    };
}

QSet<QString> makeWordSet(const char* words)
{
    QSet<QString> set;
    const QStringList parts = QString::fromLatin1(words).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (const QString& w : parts) {
        set.insert(w);
    }
    return set;
}

const QSet<QString>& keywordsCpp()
{
    static const QSet<QString> set = makeWordSet(
        "alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t "
        "char32_t class compl concept const consteval constexpr constinit const_cast continue co_await "
        "co_return co_yield decltype default delete do double dynamic_cast else enum explicit export "
        "extern float for friend goto if inline int long mutable namespace new noexcept not not_eq "
        "nullptr operator or or_eq private protected public register reinterpret_cast requires return "
        "short signed sizeof static static_assert static_cast struct switch template this thread_local "
        "throw try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor "
        "xor_eq override final");
    return set;
}

const QSet<QString>& keywordsJava()
{
    static const QSet<QString> set = makeWordSet(
        "abstract assert boolean break byte case catch char class const continue default do double else "
        "enum extends final finally float for goto if implements import instanceof int interface long "
        "native new package private protected public return short static strictfp super switch "
        "synchronized this throw throws transient try void volatile while var record sealed permits ");
    return set;
}

const QSet<QString>& keywordsJs()
{
    static const QSet<QString> set = makeWordSet(
        "async await break case catch class const continue debugger default delete do else enum export "
        "extends finally for from function get if implements import in instanceof interface let new of "
        "package private protected public return set static super switch this throw try type typeof var "
        "void while with yield as any boolean number string symbol unknown never readonly declare module "
        "namespace abstract keyof infer is asserts satisfies");
    return set;
}

const QSet<QString>& keywordsGo()
{
    static const QSet<QString> set = makeWordSet(
        "break default func interface select case defer go map struct chan else goto package switch const "
        "fallthrough if range type continue for import return var");
    return set;
}

const QSet<QString>& keywordsRust()
{
    static const QSet<QString> set = makeWordSet(
        "as async await break const continue crate dyn else enum extern fn for if impl in let loop match "
        "mod move mut pub ref return self Self static struct super trait type unsafe use where while");
    return set;
}

const QSet<QString>& keywordsCsharp()
{
    static const QSet<QString> set = makeWordSet(
        "abstract as base bool break byte case catch char checked class const continue decimal default "
        "delegate do double else enum event explicit extern finally fixed float for foreach goto if "
        "implicit in int interface internal is lock long namespace new object operator out override "
        "params private protected public readonly ref return sbyte sealed short sizeof stackalloc static "
        "string struct switch this throw try typeof uint ulong unchecked unsafe ushort using virtual void "
        "volatile while var async await record");
    return set;
}

const QSet<QString>& keywordsKotlin()
{
    static const QSet<QString> set = makeWordSet(
        "as break class continue do else for fun if in interface is object package return super this throw "
        "try typealias typeof val var when while by catch constructor delegate dynamic field file finally "
        "get import init param property receiver set setparam where actual abstract annotation companion "
        "const crossinline data enum expect external final infix inline inner internal lateinit noinline "
        "open operator out override private protected public reified sealed suspend tailrec vararg");
    return set;
}

const QSet<QString>& keywordsSwift()
{
    static const QSet<QString> set = makeWordSet(
        "associatedtype class deinit enum extension fileprivate func import init inout internal let open "
        "operator private public rethrows static struct subscript typealias var break case continue default "
        "defer do else fallthrough for guard if in repeat return switch where while as Any catch is nil "
        "super self Self throw throws true false");
    return set;
}

const QSet<QString>& keywordsPhp()
{
    static const QSet<QString> set = makeWordSet(
        "abstract and array as break callable case catch class clone const continue declare default do echo "
        "else elseif empty enddeclare endfor endforeach endif endswitch endwhile eval exit extends final "
        "finally fn for foreach function global goto if implements include include_once instanceof insteadof "
        "interface isset list match namespace new or print private protected public readonly require "
        "require_once return static switch throw trait try unset use var while xor yield");
    return set;
}

const QSet<QString>& keywordsPython()
{
    static const QSet<QString> set = makeWordSet(
        "def class return if elif else for while in not and or is import from as with try except finally "
        "raise pass break continue lambda yield global nonlocal assert del async await match case");
    return set;
}

const QSet<QString>& keywordsBash()
{
    static const QSet<QString> set = makeWordSet(
        "if then else elif fi for while until do done case esac in function select time coproc local export "
        "readonly declare unset shift source alias unalias echo printf read cd pwd exit return set test trap "
        "eval exec true false");
    return set;
}

const QSet<QString>& keywordsSql()
{
    static const QSet<QString> set = makeWordSet(
        "select from where insert into values update set delete create table alter drop index view join "
        "inner left right outer full on as and or not null is in like between order by group having limit "
        "offset union all distinct primary key foreign references default unique check constraint case when "
        "then else end exists asc desc with recursive insert replace truncate column add modify rename to "
        "trigger procedure function database schema grant revoke transaction commit rollback begin");
    return set;
}

const QSet<QString>& keywordsCss()
{
    static const QSet<QString> set = makeWordSet(
        "important inherit initial unset revert none auto solid dashed dotted double hidden visible block "
        "inline inline-block flex grid table relative absolute fixed sticky static center left right top "
        "bottom bold normal italic underline pointer transparent currentcolor");
    return set;
}

const QSet<QString>& literalsSet()
{
    static const QSet<QString> set = makeWordSet(
        "true false null nullptr NULL nil None True False undefined NaN Infinity nan inf");
    return set;
}

QString normalizeLanguage(const QString& raw)
{
    QString lang = raw.trimmed().toLower();
    if (lang.startsWith(QStringLiteral("language-"))) {
        lang = lang.mid(9);
    }
    if (lang == QLatin1String("c++") || lang == QLatin1String("cxx") || lang == QLatin1String("cc")
        || lang == QLatin1String("h") || lang == QLatin1String("hpp") || lang == QLatin1String("hh")
        || lang == QLatin1String("hxx") || lang == QLatin1String("inl")) {
        return QStringLiteral("cpp");
    }
    if (lang == QLatin1String("py") || lang == QLatin1String("python3")) {
        return QStringLiteral("python");
    }
    if (lang == QLatin1String("js") || lang == QLatin1String("jsx") || lang == QLatin1String("mjs")
        || lang == QLatin1String("cjs")) {
        return QStringLiteral("javascript");
    }
    if (lang == QLatin1String("ts") || lang == QLatin1String("tsx")) {
        return QStringLiteral("typescript");
    }
    if (lang == QLatin1String("sh") || lang == QLatin1String("zsh") || lang == QLatin1String("shell")
        || lang == QLatin1String("console")) {
        return QStringLiteral("bash");
    }
    if (lang == QLatin1String("yml")) {
        return QStringLiteral("yaml");
    }
    if (lang == QLatin1String("htm") || lang == QLatin1String("xhtml") || lang == QLatin1String("vue")) {
        return QStringLiteral("html");
    }
    if (lang == QLatin1String("golang")) {
        return QStringLiteral("go");
    }
    if (lang == QLatin1String("rs")) {
        return QStringLiteral("rust");
    }
    if (lang == QLatin1String("cs") || lang == QLatin1String("c#")) {
        return QStringLiteral("csharp");
    }
    if (lang == QLatin1String("kt") || lang == QLatin1String("kts")) {
        return QStringLiteral("kotlin");
    }
    if (lang == QLatin1String("jsonc")) {
        return QStringLiteral("json");
    }
    return lang;
}

enum class Lang {
    None,
    CLike,
    Python,
    Json,
    Bash,
    Sql,
    Markup,
    Css,
    Yaml
};

Lang langFromName(const QString& normalized)
{
    if (normalized == QLatin1String("c") || normalized == QLatin1String("cpp")
        || normalized == QLatin1String("java") || normalized == QLatin1String("javascript")
        || normalized == QLatin1String("typescript") || normalized == QLatin1String("go")
        || normalized == QLatin1String("rust") || normalized == QLatin1String("csharp")
        || normalized == QLatin1String("kotlin") || normalized == QLatin1String("swift")
        || normalized == QLatin1String("php")) {
        return Lang::CLike;
    }
    if (normalized == QLatin1String("python")) {
        return Lang::Python;
    }
    if (normalized == QLatin1String("json")) {
        return Lang::Json;
    }
    if (normalized == QLatin1String("bash")) {
        return Lang::Bash;
    }
    if (normalized == QLatin1String("sql")) {
        return Lang::Sql;
    }
    if (normalized == QLatin1String("html") || normalized == QLatin1String("xml")) {
        return Lang::Markup;
    }
    if (normalized == QLatin1String("css")) {
        return Lang::Css;
    }
    if (normalized == QLatin1String("yaml")) {
        return Lang::Yaml;
    }
    return Lang::None;
}

bool isIdentStart(QChar c)
{
    return c.isLetter() || c == QLatin1Char('_');
}

bool isIdentPart(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

bool isHexDigit(QChar c)
{
    const ushort u = c.unicode();
    return (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
}

bool isDigit(QChar c)
{
    return c >= QLatin1Char('0') && c <= QLatin1Char('9');
}

void appendEscapedChar(QString& out, QChar c)
{
    switch (c.unicode()) {
    case '&':
        out += QStringLiteral("&amp;");
        break;
    case '<':
        out += QStringLiteral("&lt;");
        break;
    case '>':
        out += QStringLiteral("&gt;");
        break;
    case '"':
        out += QStringLiteral("&quot;");
        break;
    default:
        out += c;
        break;
    }
}

class Highlighter
{
public:
    Highlighter(const QString& code, const Palette& pal, Lang lang, const QString& normalized)
        : code_(code)
        , n_(code.size())
        , pal_(pal)
        , lang_(lang)
        , normalized_(normalized)
    {
    }

    QString run()
    {
        out_.reserve(n_ + n_ / 2 + 32);
        switch (lang_) {
        case Lang::CLike:
            runCLike();
            break;
        case Lang::Python:
            runPython();
            break;
        case Lang::Json:
            runJson();
            break;
        case Lang::Bash:
            runBash();
            break;
        case Lang::Sql:
            runSql();
            break;
        case Lang::Markup:
            runMarkup();
            break;
        case Lang::Css:
            runCss();
            break;
        case Lang::Yaml:
            runYaml();
            break;
        case Lang::None:
            out_ = code_.toHtmlEscaped();
            break;
        }
        return out_;
    }

private:
    enum class Expect { None, FunctionName, TypeName };

    void appendPlain(int start, int end)
    {
        for (int i = start; i < end; ++i) {
            appendEscapedChar(out_, code_.at(i));
        }
    }

    void appendChar(QChar c)
    {
        appendEscapedChar(out_, c);
    }

    void emitSpan(const QString& color, int start, int end)
    {
        if (end <= start) {
            return;
        }
        out_ += QStringLiteral("<span style=\"color:");
        out_ += color;
        out_ += QStringLiteral(";\">");
        appendPlain(start, end);
        out_ += QStringLiteral("</span>");
    }

    bool startsWithAt(int pos, const char* literal) const
    {
        const int len = static_cast<int>(qstrlen(literal));
        if (pos < 0 || pos + len > n_) {
            return false;
        }
        for (int i = 0; i < len; ++i) {
            if (code_.at(pos + i) != QLatin1Char(literal[i])) {
                return false;
            }
        }
        return true;
    }

    int lineEnd(int start) const
    {
        int i = start;
        while (i < n_ && code_.at(i) != QLatin1Char('\n')) {
            ++i;
        }
        return i;
    }

    int blockCommentEnd(int start) const
    {
        const int close = code_.indexOf(QStringLiteral("*/"), start + 2);
        return close < 0 ? n_ : close + 2;
    }

    int quotedEnd(int start, QChar quote, bool allowNewline, bool escape) const
    {
        int i = start + 1;
        while (i < n_) {
            const QChar c = code_.at(i);
            if (escape && c == QLatin1Char('\\') && i + 1 < n_) {
                i += 2;
                continue;
            }
            if (c == quote) {
                return i + 1;
            }
            if (c == QLatin1Char('\n') && !allowNewline) {
                return i;
            }
            ++i;
        }
        return n_;
    }

    int tripleQuotedEnd(int start, QChar quote) const
    {
        int i = start + 3;
        while (i + 2 < n_) {
            if (code_.at(i) == quote && code_.at(i + 1) == quote && code_.at(i + 2) == quote) {
                return i + 3;
            }
            if (code_.at(i) == QLatin1Char('\\') && i + 1 < n_) {
                i += 2;
                continue;
            }
            ++i;
        }
        return n_;
    }

    int numberEnd(int start, bool cssUnits) const
    {
        int i = start;
        if (i + 1 < n_ && code_.at(i) == QLatin1Char('0')
            && (code_.at(i + 1) == QLatin1Char('x') || code_.at(i + 1) == QLatin1Char('X')
                || code_.at(i + 1) == QLatin1Char('b') || code_.at(i + 1) == QLatin1Char('B')
                || code_.at(i + 1) == QLatin1Char('o') || code_.at(i + 1) == QLatin1Char('O'))) {
            i += 2;
            while (i < n_ && (isHexDigit(code_.at(i)) || code_.at(i) == QLatin1Char('_'))) {
                ++i;
            }
            return i;
        }
        while (i < n_ && (isDigit(code_.at(i)) || code_.at(i) == QLatin1Char('_'))) {
            ++i;
        }
        if (i < n_ && code_.at(i) == QLatin1Char('.') && i + 1 < n_ && isDigit(code_.at(i + 1))) {
            ++i;
            while (i < n_ && (isDigit(code_.at(i)) || code_.at(i) == QLatin1Char('_'))) {
                ++i;
            }
        }
        if (i < n_ && (code_.at(i) == QLatin1Char('e') || code_.at(i) == QLatin1Char('E'))) {
            int j = i + 1;
            if (j < n_ && (code_.at(j) == QLatin1Char('+') || code_.at(j) == QLatin1Char('-'))) {
                ++j;
            }
            if (j < n_ && isDigit(code_.at(j))) {
                i = j + 1;
                while (i < n_ && isDigit(code_.at(i))) {
                    ++i;
                }
            }
        }
        if (cssUnits) {
            if (i < n_ && code_.at(i) == QLatin1Char('%')) {
                ++i;
            } else {
                while (i < n_ && code_.at(i).isLetter()) {
                    ++i;
                }
            }
        } else {
            int suffix = 0;
            while (i < n_ && suffix < 3) {
                const QChar c = code_.at(i);
                if (c == QLatin1Char('u') || c == QLatin1Char('U') || c == QLatin1Char('l')
                    || c == QLatin1Char('L') || c == QLatin1Char('f') || c == QLatin1Char('F')
                    || c == QLatin1Char('d') || c == QLatin1Char('D')) {
                    ++i;
                    ++suffix;
                } else {
                    break;
                }
            }
        }
        return i;
    }

    bool atLineStartIgnoringSpaces(int pos) const
    {
        int i = pos - 1;
        while (i >= 0) {
            const QChar c = code_.at(i);
            if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\r')) {
                --i;
                continue;
            }
            return c == QLatin1Char('\n');
        }
        return true;
    }

    const QSet<QString>& clikeKeywords() const
    {
        if (normalized_ == QLatin1String("c") || normalized_ == QLatin1String("cpp")) {
            return keywordsCpp();
        }
        if (normalized_ == QLatin1String("java")) {
            return keywordsJava();
        }
        if (normalized_ == QLatin1String("javascript") || normalized_ == QLatin1String("typescript")) {
            return keywordsJs();
        }
        if (normalized_ == QLatin1String("go")) {
            return keywordsGo();
        }
        if (normalized_ == QLatin1String("rust")) {
            return keywordsRust();
        }
        if (normalized_ == QLatin1String("csharp")) {
            return keywordsCsharp();
        }
        if (normalized_ == QLatin1String("kotlin")) {
            return keywordsKotlin();
        }
        if (normalized_ == QLatin1String("swift")) {
            return keywordsSwift();
        }
        return keywordsPhp();
    }

    bool isKeywordExpectingFunction(const QString& word) const
    {
        if (normalized_ == QLatin1String("python")) {
            return word == QLatin1String("def");
        }
        if (normalized_ == QLatin1String("javascript") || normalized_ == QLatin1String("typescript")) {
            return word == QLatin1String("function");
        }
        if (normalized_ == QLatin1String("go") || normalized_ == QLatin1String("rust")) {
            return word == QLatin1String("func") || word == QLatin1String("fn");
        }
        if (normalized_ == QLatin1String("kotlin")) {
            return word == QLatin1String("fun");
        }
        if (normalized_ == QLatin1String("swift")) {
            return word == QLatin1String("func");
        }
        if (normalized_ == QLatin1String("php")) {
            return word == QLatin1String("function");
        }
        return false;
    }

    bool isKeywordExpectingType(const QString& word) const
    {
        return word == QLatin1String("class") || word == QLatin1String("struct")
            || word == QLatin1String("interface") || word == QLatin1String("enum")
            || word == QLatin1String("trait") || word == QLatin1String("record")
            || word == QLatin1String("protocol");
    }

    /** 通用 CLike / Python 词法扫描（标识符、数字、字符串、注释与关键字）。 */
    void scanCodeLike(bool python, bool slashComments, bool hashComments, bool preprocessor,
                      bool annotations, bool backtick, bool dollarVars, bool tripleQuotes)
    {
        const QSet<QString>& keywords = python ? keywordsPython() : clikeKeywords();
        Expect expect = Expect::None;
        int pos = 0;
        while (pos < n_) {
            const QChar c = code_.at(pos);

            // 预处理指令（C/C++）：整行作为 meta
            if (preprocessor && c == QLatin1Char('#') && atLineStartIgnoringSpaces(pos)) {
                const int end = lineEnd(pos);
                emitSpan(pal_.meta, pos, end);
                pos = end;
                continue;
            }
            // 装饰器 / 注解（@Name）
            if (annotations && c == QLatin1Char('@') && pos + 1 < n_ && isIdentStart(code_.at(pos + 1))) {
                int i = pos + 2;
                while (i < n_ && (isIdentPart(code_.at(i)) || code_.at(i) == QLatin1Char('.'))) {
                    ++i;
                }
                emitSpan(pal_.meta, pos, i);
                pos = i;
                continue;
            }
            // 注释
            if (slashComments && c == QLatin1Char('/') && pos + 1 < n_) {
                if (code_.at(pos + 1) == QLatin1Char('/')) {
                    const int end = lineEnd(pos);
                    emitSpan(pal_.comment, pos, end);
                    pos = end;
                    continue;
                }
                if (code_.at(pos + 1) == QLatin1Char('*')) {
                    const int end = blockCommentEnd(pos);
                    emitSpan(pal_.comment, pos, end);
                    pos = end;
                    continue;
                }
            }
            if (hashComments && c == QLatin1Char('#')) {
                const int end = lineEnd(pos);
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            // 字符串
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                if (tripleQuotes && pos + 2 < n_ && code_.at(pos + 1) == c && code_.at(pos + 2) == c) {
                    const int end = tripleQuotedEnd(pos, c);
                    emitSpan(pal_.string, pos, end);
                    pos = end;
                } else {
                    const int end = quotedEnd(pos, c, false, true);
                    emitSpan(pal_.string, pos, end);
                    pos = end;
                }
                expect = Expect::None;
                continue;
            }
            if (backtick && c == QLatin1Char('`')) {
                const int end = quotedEnd(pos, c, true, true);
                emitSpan(pal_.string, pos, end);
                pos = end;
                expect = Expect::None;
                continue;
            }
            if (python) {
                // r"..." / f"..." / b"..." 等前缀字符串
                if ((c == QLatin1Char('r') || c == QLatin1Char('R') || c == QLatin1Char('f')
                     || c == QLatin1Char('F') || c == QLatin1Char('b') || c == QLatin1Char('B')
                     || c == QLatin1Char('u') || c == QLatin1Char('U'))
                    && pos + 1 < n_
                    && (code_.at(pos + 1) == QLatin1Char('"') || code_.at(pos + 1) == QLatin1Char('\''))) {
                    const QChar q = code_.at(pos + 1);
                    int end = 0;
                    if (pos + 3 < n_ && code_.at(pos + 2) == q && code_.at(pos + 3) == q) {
                        end = tripleQuotedEnd(pos + 1, q);
                    } else {
                        end = quotedEnd(pos + 1, q, false, true);
                    }
                    emitSpan(pal_.string, pos, end);
                    pos = end;
                    expect = Expect::None;
                    continue;
                }
            }
            if (dollarVars && c == QLatin1Char('$') && pos + 1 < n_
                && (isIdentStart(code_.at(pos + 1)) || code_.at(pos + 1) == QLatin1Char('{'))) {
                int i = pos + 1;
                if (code_.at(i) == QLatin1Char('{')) {
                    const int close = code_.indexOf(QLatin1Char('}'), i + 1);
                    i = close < 0 ? n_ : close + 1;
                } else {
                    while (i < n_ && isIdentPart(code_.at(i))) {
                        ++i;
                    }
                }
                emitSpan(pal_.type, pos, i);
                pos = i;
                expect = Expect::None;
                continue;
            }
            // 数字
            if (isDigit(c) || (c == QLatin1Char('.') && pos + 1 < n_ && isDigit(code_.at(pos + 1)))) {
                const int end = numberEnd(pos, false);
                emitSpan(pal_.number, pos, end);
                pos = end;
                expect = Expect::None;
                continue;
            }
            // 标识符
            if (isIdentStart(c)) {
                int i = pos + 1;
                while (i < n_ && isIdentPart(code_.at(i))) {
                    ++i;
                }
                const QString word = code_.mid(pos, i - pos);
                const QString lower = python ? word : word; // 关键字大小写敏感（SQL 单独处理）
                if (expect == Expect::FunctionName) {
                    emitSpan(pal_.function, pos, i);
                    expect = Expect::None;
                } else if (expect == Expect::TypeName) {
                    emitSpan(pal_.type, pos, i);
                    expect = Expect::None;
                } else if (literalsSet().contains(lower)) {
                    emitSpan(pal_.literal, pos, i);
                    expect = Expect::None;
                } else if (keywords.contains(lower)) {
                    emitSpan(pal_.keyword, pos, i);
                    if (isKeywordExpectingFunction(lower)) {
                        expect = Expect::FunctionName;
                    } else if (isKeywordExpectingType(lower)) {
                        expect = Expect::TypeName;
                    } else {
                        expect = Expect::None;
                    }
                } else {
                    // 函数调用：后面紧跟 '('
                    int j = i;
                    while (j < n_ && (code_.at(j) == QLatin1Char(' ') || code_.at(j) == QLatin1Char('\t'))) {
                        ++j;
                    }
                    if (j < n_ && code_.at(j) == QLatin1Char('(')) {
                        emitSpan(pal_.function, pos, i);
                    } else if (!python && !word.isEmpty() && word.at(0).isUpper()
                               && word.size() > 1 && word != word.toUpper()) {
                        emitSpan(pal_.type, pos, i);
                    } else {
                        appendPlain(pos, i);
                    }
                    expect = Expect::None;
                }
                pos = i;
                continue;
            }
            // 其他字符
            if (!c.isSpace()) {
                if (expect == Expect::FunctionName && c != QLatin1Char('*') && c != QLatin1Char('&')
                    && c != QLatin1Char(':')) {
                    expect = Expect::None;
                }
            }
            appendChar(c);
            ++pos;
        }
    }

    void runCLike()
    {
        const bool cppLike = normalized_ == QLatin1String("c") || normalized_ == QLatin1String("cpp");
        const bool jsLike = normalized_ == QLatin1String("javascript") || normalized_ == QLatin1String("typescript");
        const bool annotations = !cppLike;
        scanCodeLike(false, true, false, cppLike, annotations, jsLike, false, false);
    }

    void runPython()
    {
        scanCodeLike(true, false, true, false, false, false, false, true);
    }

    void runJson()
    {
        int pos = 0;
        while (pos < n_) {
            const QChar c = code_.at(pos);
            if (c == QLatin1Char('"')) {
                const int end = quotedEnd(pos, c, false, true);
                int j = end;
                while (j < n_ && code_.at(j).isSpace()) {
                    ++j;
                }
                const bool isKey = j < n_ && code_.at(j) == QLatin1Char(':');
                emitSpan(isKey ? pal_.attribute : pal_.string, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('-') && pos + 1 < n_ && isDigit(code_.at(pos + 1))) {
                const int end = numberEnd(pos + 1, false);
                emitSpan(pal_.number, pos, end);
                pos = end;
                continue;
            }
            if (isDigit(c)) {
                const int end = numberEnd(pos, false);
                emitSpan(pal_.number, pos, end);
                pos = end;
                continue;
            }
            if (isIdentStart(c)) {
                int i = pos + 1;
                while (i < n_ && isIdentPart(code_.at(i))) {
                    ++i;
                }
                const QString word = code_.mid(pos, i - pos);
                if (word == QLatin1String("true") || word == QLatin1String("false")
                    || word == QLatin1String("null")) {
                    emitSpan(pal_.literal, pos, i);
                } else {
                    appendPlain(pos, i);
                }
                pos = i;
                continue;
            }
            appendChar(c);
            ++pos;
        }
    }

    void runBash()
    {
        const QSet<QString>& keywords = keywordsBash();
        int pos = 0;
        while (pos < n_) {
            const QChar c = code_.at(pos);
            if (c == QLatin1Char('#')
                && (pos == 0 || code_.at(pos - 1).isSpace() || code_.at(pos - 1) == QLatin1Char(';')
                    || code_.at(pos - 1) == QLatin1Char('|') || code_.at(pos - 1) == QLatin1Char('&'))) {
                const int end = lineEnd(pos);
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                const int end = quotedEnd(pos, c, true, c == QLatin1Char('"'));
                emitSpan(pal_.string, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('$') && pos + 1 < n_) {
                const QChar next = code_.at(pos + 1);
                int i = pos + 1;
                if (next == QLatin1Char('{')) {
                    const int close = code_.indexOf(QLatin1Char('}'), pos + 2);
                    i = close < 0 ? n_ : close + 1;
                } else if (next == QLatin1Char('(')) {
                    const int close = code_.indexOf(QLatin1Char(')'), pos + 2);
                    i = close < 0 ? n_ : close + 1;
                } else if (isIdentPart(next) || next == QLatin1Char('?') || next == QLatin1Char('!')
                           || next == QLatin1Char('#') || next == QLatin1Char('@')
                           || next == QLatin1Char('*') || next == QLatin1Char('$')) {
                    ++i;
                    while (i < n_ && isIdentPart(code_.at(i))) {
                        ++i;
                    }
                } else {
                    appendChar(c);
                    ++pos;
                    continue;
                }
                emitSpan(pal_.type, pos, i);
                pos = i;
                continue;
            }
            if (isDigit(c) && (pos == 0 || !isIdentPart(code_.at(pos - 1)))) {
                const int end = numberEnd(pos, false);
                emitSpan(pal_.number, pos, end);
                pos = end;
                continue;
            }
            if (isIdentStart(c)) {
                int i = pos + 1;
                while (i < n_ && isIdentPart(code_.at(i))) {
                    ++i;
                }
                const QString word = code_.mid(pos, i - pos);
                if (keywords.contains(word)) {
                    emitSpan(pal_.keyword, pos, i);
                } else {
                    appendPlain(pos, i);
                }
                pos = i;
                continue;
            }
            appendChar(c);
            ++pos;
        }
    }

    void runSql()
    {
        const QSet<QString>& keywords = keywordsSql();
        int pos = 0;
        while (pos < n_) {
            const QChar c = code_.at(pos);
            if (c == QLatin1Char('-') && pos + 1 < n_ && code_.at(pos + 1) == QLatin1Char('-')) {
                const int end = lineEnd(pos);
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('/') && pos + 1 < n_ && code_.at(pos + 1) == QLatin1Char('*')) {
                const int end = blockCommentEnd(pos);
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('#') && atLineStartIgnoringSpaces(pos)) {
                const int end = lineEnd(pos);
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('\'')) {
                int i = pos + 1;
                while (i < n_) {
                    if (code_.at(i) == QLatin1Char('\'')) {
                        if (i + 1 < n_ && code_.at(i + 1) == QLatin1Char('\'')) {
                            i += 2;
                            continue;
                        }
                        ++i;
                        break;
                    }
                    ++i;
                }
                emitSpan(pal_.string, pos, i);
                pos = i;
                continue;
            }
            if (c == QLatin1Char('"') || c == QLatin1Char('`')) {
                const int end = quotedEnd(pos, c, false, c == QLatin1Char('"'));
                emitSpan(pal_.type, pos, end);
                pos = end;
                continue;
            }
            if (isDigit(c)) {
                const int end = numberEnd(pos, false);
                emitSpan(pal_.number, pos, end);
                pos = end;
                continue;
            }
            if (isIdentStart(c)) {
                int i = pos + 1;
                while (i < n_ && isIdentPart(code_.at(i))) {
                    ++i;
                }
                const QString word = code_.mid(pos, i - pos);
                int j = i;
                while (j < n_ && code_.at(j).isSpace()) {
                    ++j;
                }
                if (keywords.contains(word.toLower())) {
                    emitSpan(pal_.keyword, pos, i);
                } else if (j < n_ && code_.at(j) == QLatin1Char('(')) {
                    emitSpan(pal_.function, pos, i);
                } else {
                    appendPlain(pos, i);
                }
                pos = i;
                continue;
            }
            appendChar(c);
            ++pos;
        }
    }

    void runMarkup()
    {
        int pos = 0;
        while (pos < n_) {
            const QChar c = code_.at(pos);
            if (startsWithAt(pos, "<!--")) {
                const int close = code_.indexOf(QStringLiteral("-->"), pos + 4);
                const int end = close < 0 ? n_ : close + 3;
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            if (startsWithAt(pos, "<![CDATA[")) {
                const int close = code_.indexOf(QStringLiteral("]]>"), pos + 9);
                const int end = close < 0 ? n_ : close + 3;
                emitSpan(pal_.meta, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('<') && pos + 1 < n_
                && (code_.at(pos + 1) == QLatin1Char('!') || code_.at(pos + 1) == QLatin1Char('?'))) {
                int i = pos + 2;
                while (i < n_ && code_.at(i) != QLatin1Char('>')) {
                    ++i;
                }
                if (i < n_) {
                    ++i;
                }
                emitSpan(pal_.meta, pos, i);
                pos = i;
                continue;
            }
            if (c == QLatin1Char('<') && pos + 1 < n_
                && (isIdentStart(code_.at(pos + 1))
                    || (code_.at(pos + 1) == QLatin1Char('/') && pos + 2 < n_
                        && isIdentStart(code_.at(pos + 2))))) {
                appendChar(c);
                ++pos;
                if (code_.at(pos) == QLatin1Char('/')) {
                    appendChar(code_.at(pos));
                    ++pos;
                }
                const int nameStart = pos;
                while (pos < n_ && (isIdentPart(code_.at(pos)) || code_.at(pos) == QLatin1Char('-')
                                    || code_.at(pos) == QLatin1Char(':') || code_.at(pos) == QLatin1Char('.'))) {
                    ++pos;
                }
                emitSpan(pal_.tag, nameStart, pos);
                while (pos < n_) {
                    const QChar cc = code_.at(pos);
                    if (cc == QLatin1Char('>')) {
                        appendChar(cc);
                        ++pos;
                        break;
                    }
                    if (cc == QLatin1Char('"') || cc == QLatin1Char('\'')) {
                        const int end = quotedEnd(pos, cc, true, false);
                        emitSpan(pal_.string, pos, end);
                        pos = end;
                        continue;
                    }
                    if (cc.isSpace() || cc == QLatin1Char('=') || cc == QLatin1Char('/')) {
                        appendChar(cc);
                        ++pos;
                        continue;
                    }
                    const int attrStart = pos;
                    while (pos < n_) {
                        const QChar a = code_.at(pos);
                        if (a.isSpace() || a == QLatin1Char('=') || a == QLatin1Char('>')
                            || a == QLatin1Char('/')) {
                            break;
                        }
                        ++pos;
                    }
                    emitSpan(pal_.attribute, attrStart, pos);
                }
                continue;
            }
            if (c == QLatin1Char('&')) {
                int i = pos + 1;
                while (i < n_ && i - pos < 12
                       && (isIdentPart(code_.at(i)) || code_.at(i) == QLatin1Char('#'))) {
                    ++i;
                }
                if (i < n_ && i > pos + 1 && code_.at(i) == QLatin1Char(';')) {
                    ++i;
                    emitSpan(pal_.literal, pos, i);
                    pos = i;
                    continue;
                }
            }
            appendChar(c);
            ++pos;
        }
    }

    void runCss()
    {
        const QSet<QString>& keywords = keywordsCss();
        int pos = 0;
        bool inBlock = false;
        while (pos < n_) {
            const QChar c = code_.at(pos);
            if (c == QLatin1Char('/') && pos + 1 < n_ && code_.at(pos + 1) == QLatin1Char('*')) {
                const int end = blockCommentEnd(pos);
                emitSpan(pal_.comment, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                const int end = quotedEnd(pos, c, false, true);
                emitSpan(pal_.string, pos, end);
                pos = end;
                continue;
            }
            if (c == QLatin1Char('@') && pos + 1 < n_ && isIdentStart(code_.at(pos + 1))) {
                int i = pos + 2;
                while (i < n_ && (isIdentPart(code_.at(i)) || code_.at(i) == QLatin1Char('-'))) {
                    ++i;
                }
                emitSpan(pal_.meta, pos, i);
                pos = i;
                continue;
            }
            if (c == QLatin1Char('#')) {
                int i = pos + 1;
                while (i < n_ && isHexDigit(code_.at(i)) && i - pos <= 8) {
                    ++i;
                }
                const int len = i - pos - 1;
                if ((len == 3 || len == 4 || len == 6 || len == 8)
                    && (i >= n_ || !isIdentPart(code_.at(i)))) {
                    emitSpan(pal_.number, pos, i);
                    pos = i;
                    continue;
                }
                if (!inBlock) {
                    int j = pos + 1;
                    while (j < n_ && isIdentPart(code_.at(j))) {
                        ++j;
                    }
                    appendChar(c);
                    emitSpan(pal_.tag, pos + 1, j);
                    pos = j;
                    continue;
                }
                appendChar(c);
                ++pos;
                continue;
            }
            if (isDigit(c) || (c == QLatin1Char('.') && pos + 1 < n_ && isDigit(code_.at(pos + 1)))) {
                const int end = numberEnd(pos, true);
                emitSpan(pal_.number, pos, end);
                pos = end;
                continue;
            }
            if (isIdentStart(c) || (inBlock && c == QLatin1Char('-') && pos + 1 < n_
                                    && isIdentStart(code_.at(pos + 1)))) {
                int i = pos + 1;
                while (i < n_ && (isIdentPart(code_.at(i)) || code_.at(i) == QLatin1Char('-'))) {
                    ++i;
                }
                const QString word = code_.mid(pos, i - pos);
                int j = i;
                while (j < n_ && code_.at(j).isSpace()) {
                    ++j;
                }
                if (inBlock && j < n_ && code_.at(j) == QLatin1Char(':')) {
                    emitSpan(pal_.attribute, pos, i);
                } else if (inBlock && keywords.contains(word.toLower())) {
                    emitSpan(pal_.keyword, pos, i);
                } else if (inBlock && j < n_ && code_.at(j) == QLatin1Char('(')) {
                    emitSpan(pal_.function, pos, i);
                } else if (!inBlock) {
                    emitSpan(pal_.tag, pos, i);
                } else {
                    appendPlain(pos, i);
                }
                pos = i;
                continue;
            }
            if (c == QLatin1Char('{')) {
                inBlock = true;
            } else if (c == QLatin1Char('}')) {
                inBlock = false;
            }
            appendChar(c);
            ++pos;
        }
    }

    void highlightYamlValue(int start, int end)
    {
        int pos = start;
        while (pos < end) {
            const QChar c = code_.at(pos);
            if (c == QLatin1Char('#')
                && (pos == start || code_.at(pos - 1).isSpace())) {
                emitSpan(pal_.comment, pos, end);
                return;
            }
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                const int qend = quotedEnd(pos, c, false, c == QLatin1Char('"'));
                const int bounded = qMin(qend, end);
                emitSpan(pal_.string, pos, bounded);
                pos = bounded;
                continue;
            }
            if ((c == QLatin1Char('&') || c == QLatin1Char('*')) && pos + 1 < end
                && isIdentStart(code_.at(pos + 1))) {
                int i = pos + 2;
                while (i < end && (isIdentPart(code_.at(i)) || code_.at(i) == QLatin1Char('-'))) {
                    ++i;
                }
                emitSpan(pal_.meta, pos, i);
                pos = i;
                continue;
            }
            if (isDigit(c) || (c == QLatin1Char('-') && pos + 1 < end && isDigit(code_.at(pos + 1)))) {
                const int numberStart = c == QLatin1Char('-') ? pos + 1 : pos;
                const int nend = qMin(numberEnd(numberStart, false), end);
                emitSpan(pal_.number, pos, nend);
                pos = qMax(nend, pos + 1);
                continue;
            }
            if (isIdentStart(c)) {
                int i = pos + 1;
                while (i < end && (isIdentPart(code_.at(i)) || code_.at(i) == QLatin1Char('-'))) {
                    ++i;
                }
                const QString word = code_.mid(pos, i - pos);
                const QString lower = word.toLower();
                if (lower == QLatin1String("true") || lower == QLatin1String("false")
                    || lower == QLatin1String("null") || lower == QLatin1String("yes")
                    || lower == QLatin1String("no") || lower == QLatin1String("on")
                    || lower == QLatin1String("off") || word == QLatin1String("~")) {
                    emitSpan(pal_.literal, pos, i);
                } else {
                    appendPlain(pos, i);
                }
                pos = i;
                continue;
            }
            appendChar(c);
            ++pos;
        }
    }

    void runYaml()
    {
        int pos = 0;
        while (pos < n_) {
            const int lineStart = pos;
            const int lineStop = lineEnd(pos);
            // 整行文档标记
            const QString line = code_.mid(lineStart, lineStop - lineStart);
            const QString trimmed = line.trimmed();
            if (trimmed == QLatin1String("---") || trimmed == QLatin1String("...")) {
                emitSpan(pal_.meta, lineStart, lineStop);
                pos = lineStop;
                if (pos < n_) {
                    appendChar(code_.at(pos));
                    ++pos;
                }
                continue;
            }
            // 缩进
            int i = lineStart;
            while (i < lineStop && (code_.at(i) == QLatin1Char(' ') || code_.at(i) == QLatin1Char('\t'))) {
                ++i;
            }
            appendPlain(lineStart, i);
            // 列表项前缀（可多次）
            while (i < lineStop && code_.at(i) == QLatin1Char('-')
                   && (i + 1 == lineStop || code_.at(i + 1).isSpace())) {
                appendChar(code_.at(i));
                ++i;
                while (i < lineStop && code_.at(i).isSpace()) {
                    appendChar(code_.at(i));
                    ++i;
                }
            }
            if (i >= lineStop) {
                pos = lineStop;
                if (pos < n_) {
                    appendChar(code_.at(pos));
                    ++pos;
                }
                continue;
            }
            if (code_.at(i) == QLatin1Char('#')) {
                emitSpan(pal_.comment, i, lineStop);
                pos = lineStop;
                if (pos < n_) {
                    appendChar(code_.at(pos));
                    ++pos;
                }
                continue;
            }
            // 查找 key:（冒号后为空白或行尾）
            int colon = -1;
            QChar quote;
            for (int k = i; k < lineStop; ++k) {
                const QChar c = code_.at(k);
                if (!quote.isNull()) {
                    if (c == quote) {
                        quote = QChar();
                    }
                } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                    quote = c;
                } else if (c == QLatin1Char('#')) {
                    break;
                } else if (c == QLatin1Char(':')
                           && (k + 1 == lineStop || code_.at(k + 1).isSpace())) {
                    colon = k;
                    break;
                }
            }
            if (colon > i) {
                int keyEnd = colon;
                while (keyEnd > i && code_.at(keyEnd - 1).isSpace()) {
                    --keyEnd;
                }
                // key 中若含引号则按字符串处理
                if (keyEnd > i && (code_.at(i) == QLatin1Char('"') || code_.at(i) == QLatin1Char('\''))) {
                    const QChar q = code_.at(i);
                    const int qend = qMin(quotedEnd(i, q, false, q == QLatin1Char('"')), keyEnd);
                    emitSpan(pal_.string, i, qend);
                    appendPlain(qend, colon);
                } else {
                    emitSpan(pal_.attribute, i, keyEnd);
                    appendPlain(keyEnd, colon);
                }
                appendChar(code_.at(colon));
                highlightYamlValue(colon + 1, lineStop);
            } else {
                highlightYamlValue(i, lineStop);
            }
            pos = lineStop;
            if (pos < n_) {
                appendChar(code_.at(pos));
                ++pos;
            }
        }
    }

    const QString& code_;
    int n_ = 0;
    Palette pal_;
    Lang lang_ = Lang::None;
    QString normalized_;
    QString out_;
};

} // namespace

bool isSyntaxHighlightLanguageSupported(const QString& language)
{
    const QString normalized = normalizeLanguage(language);
    return langFromName(normalized) != Lang::None;
}

QString normalizeSyntaxHighlightLanguage(const QString& language)
{
    return normalizeLanguage(language);
}

bool isWithinSyntaxHighlightLimits(const QString& code)
{
    if (code.toUtf8().size() > kMaxHighlightBytes) {
        return false;
    }
    const int newlines = code.count(QLatin1Char('\n'));
    const int lines = newlines + (code.endsWith(QLatin1Char('\n')) ? 0 : 1);
    return lines <= kMaxHighlightLines;
}

QString highlightCodeToHtml(const QString& code, const QString& language, bool darkTheme)
{
    if (code.isEmpty()) {
        return QString();
    }
    const QString normalized = normalizeLanguage(language);
    const Lang lang = langFromName(normalized);
    if (lang == Lang::None || !isWithinSyntaxHighlightLimits(code)) {
        return code.toHtmlEscaped();
    }
    const Palette pal = darkTheme ? darkPalette() : lightPalette();
    Highlighter highlighter(code, pal, lang, normalized);
    return highlighter.run();
}

} // namespace qingmo
