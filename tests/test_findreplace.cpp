// QingMo - 查找替换栏测试（offscreen）
#include "editor/findreplacebar.h"

#include <QCheckBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTextCursor>
#include <QVBoxLayout>
#include <QWidget>
#include <QtTest>

using namespace qingmo;

namespace {

struct Fixture {
    QWidget window;
    QPlainTextEdit editor;
    FindReplaceBar bar;

    Fixture()
        : bar(&editor)
    {
        QVBoxLayout* layout = new QVBoxLayout(&window);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(&editor, 1);
        layout->addWidget(&bar);
        window.resize(640, 420);
        window.show();
        const bool exposed = QTest::qWaitForWindowExposed(&window);
        Q_UNUSED(exposed);
        QCoreApplication::processEvents();
    }

    void activate(bool withReplace = false)
    {
        bar.activate(withReplace);
        QCoreApplication::processEvents();
    }

    QLineEdit* findEdit() const
    {
        return bar.findChild<QLineEdit*>(QStringLiteral("FindEdit"));
    }

    QLineEdit* replaceEdit() const
    {
        return bar.findChild<QLineEdit*>(QStringLiteral("ReplaceEdit"));
    }

    QCheckBox* check(const QString& objectName) const
    {
        return bar.findChild<QCheckBox*>(objectName);
    }

    QWidget* replaceRow() const
    {
        return bar.findChild<QWidget*>(QStringLiteral("ReplaceRow"));
    }
};

QString selectedText(const QPlainTextEdit& editor)
{
    return editor.textCursor().selectedText();
}

void selectRange(QPlainTextEdit& editor, int start, int end)
{
    QTextCursor cursor(editor.document());
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    editor.setTextCursor(cursor);
}

} // namespace

class TestFindReplace : public QObject
{
    Q_OBJECT

private slots:
    void widgetsAndInitialState();
    void findNextPreviousWrapAndNotFound();
    void caseSensitiveSearch();
    void wholeWordSearch();
    void regexSearchAndInvalidPattern();
    void replaceCurrent();
    void replaceAllAndSingleUndo();
    void replaceAllNotFoundAndEmptyTerm();
    void regexReplaceUsesLiteralText();
    void selectionOnlyReplace();
    void selectionOnlyFallbackToWholeDocument();
    void keyboardShortcutsAndEscapeClose();
};

void TestFindReplace::widgetsAndInitialState()
{
    Fixture f;
    QVERIFY(f.bar.objectName() == QStringLiteral("FindBar"));
    QVERIFY(f.bar.autoFillBackground());
    QVERIFY(!f.bar.isActive());
    QVERIFY(f.findEdit() != nullptr);
    QVERIFY(f.findEdit()->isClearButtonEnabled());
    QVERIFY(f.replaceEdit() != nullptr);
    QVERIFY(f.replaceRow() != nullptr);
    QVERIFY(!f.replaceRow()->isVisible());

    QCheckBox* caseBox = f.check(QStringLiteral("CaseSensitiveCheck"));
    QCheckBox* wordBox = f.check(QStringLiteral("WholeWordCheck"));
    QCheckBox* regexBox = f.check(QStringLiteral("RegexCheck"));
    QCheckBox* selectionBox = f.check(QStringLiteral("SelectionOnlyCheck"));
    QVERIFY(caseBox != nullptr);
    QVERIFY(wordBox != nullptr);
    QVERIFY(regexBox != nullptr);
    QVERIFY(selectionBox != nullptr);
    QCOMPARE(caseBox->text(), QStringLiteral("区分大小写"));
    QCOMPARE(wordBox->text(), QStringLiteral("全词匹配"));
    QCOMPARE(regexBox->text(), QStringLiteral("正则表达式"));
    QCOMPARE(selectionBox->text(), QStringLiteral("仅选区内"));

    QSignalSpy closedSpy(&f.bar, &FindReplaceBar::closed);
    f.activate(false);
    QVERIFY(f.bar.isActive());
    QVERIFY(f.findEdit() != nullptr && f.findEdit()->hasFocus());
    QVERIFY(f.replaceRow() != nullptr && !f.replaceRow()->isVisible());
    f.activate(true);
    QVERIFY(f.replaceRow() != nullptr && f.replaceRow()->isVisible());
    f.bar.deactivate();
    QVERIFY(!f.bar.isActive());
    QCOMPARE(closedSpy.count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(f.editor.hasFocus(), 1000);
}

void TestFindReplace::findNextPreviousWrapAndNotFound()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("one two one"));
    f.activate(false);
    f.findEdit()->setText(QStringLiteral("one"));

    QTextCursor startCursor(f.editor.document());
    startCursor.setPosition(0);
    f.editor.setTextCursor(startCursor);

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);
    QCOMPARE(selectedText(f.editor), QStringLiteral("one"));

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 8);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 11);

    // 向后找不到时回绕到文档头部
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);

    // 向前找不到时回绕到文档尾部
    QVERIFY(f.bar.findNext(true));
    QCOMPARE(f.editor.textCursor().selectionStart(), 8);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 11);

    QVERIFY(f.bar.findNext(true));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);

    QSignalSpy statusSpy(&f.bar, &FindReplaceBar::statusMessage);
    f.findEdit()->setText(QStringLiteral("missing"));
    QVERIFY(!f.bar.findNext(false));
    QVERIFY(!f.bar.findNext(true));
    QCOMPARE(statusSpy.count(), 2);
    QVERIFY(statusSpy.at(0).at(0).toString().contains(QStringLiteral("未找到")));
}

void TestFindReplace::caseSensitiveSearch()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("cat Cat"));
    f.activate(false);
    f.findEdit()->setText(QStringLiteral("Cat"));

    QTextCursor cursor(f.editor.document());
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);

    // 默认不区分大小写，命中开头的 cat
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);

    // 勾选区分大小写后只命中 Cat
    f.check(QStringLiteral("CaseSensitiveCheck"))->setChecked(true);
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 4);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 7);
    QCOMPARE(selectedText(f.editor), QStringLiteral("Cat"));

    f.findEdit()->setText(QStringLiteral("cat"));
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);
}

void TestFindReplace::wholeWordSearch()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("concatenate cat scatter cat"));
    f.activate(false);
    f.findEdit()->setText(QStringLiteral("cat"));
    f.check(QStringLiteral("WholeWordCheck"))->setChecked(true);

    QTextCursor cursor(f.editor.document());
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 12);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 15);
    QCOMPARE(selectedText(f.editor), QStringLiteral("cat"));

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 24);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 27);

    // 下一次回绕到第一个独立单词 cat，而不是 concatenate / scatter
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 12);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 15);

    // 正则 + 全词匹配叠加
    f.findEdit()->setText(QStringLiteral("c.t"));
    f.check(QStringLiteral("RegexCheck"))->setChecked(true);
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 12);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 15);

    // 中文全词匹配：不命中“测试中”里的“测试”
    f.check(QStringLiteral("RegexCheck"))->setChecked(false);
    f.editor.setPlainText(QStringLiteral("测试 测试中 测试"));
    f.findEdit()->setText(QStringLiteral("测试"));
    cursor = QTextCursor(f.editor.document());
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 2);
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(f.editor.textCursor().selectionStart(), 7);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 9);
}

void TestFindReplace::regexSearchAndInvalidPattern()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("a1 b22 c333"));
    f.activate(false);
    f.check(QStringLiteral("RegexCheck"))->setChecked(true);
    f.findEdit()->setText(QStringLiteral("\\d+"));

    QTextCursor cursor(f.editor.document());
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(selectedText(f.editor), QStringLiteral("1"));
    QCOMPARE(f.editor.textCursor().selectionStart(), 1);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 2);

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(selectedText(f.editor), QStringLiteral("22"));
    QCOMPARE(f.editor.textCursor().selectionStart(), 4);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 6);

    QVERIFY(f.bar.findNext(false));
    QCOMPARE(selectedText(f.editor), QStringLiteral("333"));
    QCOMPARE(f.editor.textCursor().selectionStart(), 8);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 11);

    QSignalSpy statusSpy(&f.bar, &FindReplaceBar::statusMessage);
    f.findEdit()->setText(QStringLiteral("("));
    QVERIFY(!f.bar.findNext(false));
    QVERIFY(!f.bar.replaceCurrent());
    QCOMPARE(f.bar.replaceAll(), 0);
    QVERIFY(statusSpy.count() >= 1);
    QVERIFY(statusSpy.at(0).at(0).toString().contains(QStringLiteral("正则表达式无效")));
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("a1 b22 c333"));
}

void TestFindReplace::replaceCurrent()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("cat xxx cat"));
    f.activate(true);
    f.findEdit()->setText(QStringLiteral("cat"));
    f.replaceEdit()->setText(QStringLiteral("dog"));

    // 无选区：先查找首个匹配再替换
    QVERIFY(f.bar.replaceCurrent());
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog xxx cat"));

    // 下一次继续查找并替换
    QVERIFY(f.bar.replaceCurrent());
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog xxx dog"));

    // 无剩余匹配：返回 false 并提示
    QSignalSpy statusSpy(&f.bar, &FindReplaceBar::statusMessage);
    QVERIFY(!f.bar.replaceCurrent());
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog xxx dog"));
    QVERIFY(statusSpy.count() == 1);
    QVERIFY(statusSpy.at(0).at(0).toString().contains(QStringLiteral("未找到")));

    // 当前选区就是匹配时直接替换当前匹配
    f.editor.setPlainText(QStringLiteral("cat cat"));
    f.findEdit()->setText(QStringLiteral("cat"));
    f.replaceEdit()->setText(QStringLiteral("dog"));
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(selectedText(f.editor), QStringLiteral("cat"));
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QVERIFY(f.bar.replaceCurrent());
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog cat"));

    // 单独撤销本次替换
    f.editor.undo();
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("cat cat"));
}

void TestFindReplace::replaceAllAndSingleUndo()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("cat cat cat"));
    f.activate(true);
    f.findEdit()->setText(QStringLiteral("cat"));
    f.replaceEdit()->setText(QStringLiteral("dog"));

    QSignalSpy statusSpy(&f.bar, &FindReplaceBar::statusMessage);
    QCOMPARE(f.bar.replaceAll(), 3);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog dog dog"));
    QCOMPARE(statusSpy.count(), 1);
    QCOMPARE(statusSpy.at(0).at(0).toString(), QStringLiteral("已替换 3 处"));

    // 一次撤销即可恢复全部替换（单次 edit block）
    QVERIFY(f.editor.document()->isUndoAvailable());
    f.editor.undo();
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("cat cat cat"));
    QVERIFY(!f.editor.document()->isUndoAvailable());

    f.editor.redo();
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog dog dog"));
}

void TestFindReplace::replaceAllNotFoundAndEmptyTerm()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("aaa bbb"));
    f.activate(true);
    f.findEdit()->setText(QStringLiteral("zzz"));
    f.replaceEdit()->setText(QStringLiteral("x"));

    QSignalSpy statusSpy(&f.bar, &FindReplaceBar::statusMessage);
    QCOMPARE(f.bar.replaceAll(), 0);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("aaa bbb"));
    QVERIFY(statusSpy.count() == 1);
    QVERIFY(statusSpy.at(0).at(0).toString().contains(QStringLiteral("未找到")));

    // 空查找串：无操作
    f.findEdit()->clear();
    QVERIFY(!f.bar.findNext(false));
    QVERIFY(!f.bar.replaceCurrent());
    QCOMPARE(f.bar.replaceAll(), 0);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("aaa bbb"));
}

void TestFindReplace::regexReplaceUsesLiteralText()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("a1 b22"));
    f.activate(true);
    f.check(QStringLiteral("RegexCheck"))->setChecked(true);
    f.findEdit()->setText(QStringLiteral("(\\d+)"));
    // 替换文本按字面量处理，不展开 \1
    f.replaceEdit()->setText(QStringLiteral("\\1"));

    QCOMPARE(f.bar.replaceAll(), 2);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("a\\1 b\\1"));

    f.editor.undo();
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("a1 b22"));

    f.replaceEdit()->setText(QStringLiteral("X"));
    QCOMPARE(f.bar.replaceAll(), 2);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("aX bX"));
}

void TestFindReplace::selectionOnlyReplace()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("cat cat cat"));
    // 激活时选中前两个 cat（[0, 7)）
    selectRange(f.editor, 0, 7);
    f.activate(true);
    f.check(QStringLiteral("SelectionOnlyCheck"))->setChecked(true);
    f.findEdit()->setText(QStringLiteral("cat"));
    f.replaceEdit()->setText(QStringLiteral("dog"));

    QCOMPARE(f.bar.replaceAll(), 2);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog dog cat"));

    // 选区内已无匹配，不再命中选区外的第三个 cat
    QSignalSpy statusSpy(&f.bar, &FindReplaceBar::statusMessage);
    QTextCursor cursor(f.editor.document());
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);
    QVERIFY(!f.bar.findNext(false));
    QVERIFY(statusSpy.count() == 1);
    QVERIFY(statusSpy.at(0).at(0).toString().contains(QStringLiteral("未找到")));

    // 取消仅选区内后可在全文命中剩余的 cat
    f.check(QStringLiteral("SelectionOnlyCheck"))->setChecked(false);
    QVERIFY(f.bar.findNext(false));
    QCOMPARE(selectedText(f.editor), QStringLiteral("cat"));
    QCOMPARE(f.editor.textCursor().selectionStart(), 8);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 11);
}

void TestFindReplace::selectionOnlyFallbackToWholeDocument()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("cat cat"));
    f.activate(true);
    // 激活时没有选区：勾选仅选区内应自动退回全文
    f.check(QStringLiteral("SelectionOnlyCheck"))->setChecked(true);
    f.findEdit()->setText(QStringLiteral("cat"));
    f.replaceEdit()->setText(QStringLiteral("dog"));

    QCOMPARE(f.bar.replaceAll(), 2);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog dog"));
}

void TestFindReplace::keyboardShortcutsAndEscapeClose()
{
    Fixture f;
    f.editor.setPlainText(QStringLiteral("cat cat"));
    f.activate(true);
    QVERIFY(f.bar.isActive());
    QVERIFY(f.replaceRow() != nullptr && f.replaceRow()->isVisible());

    f.findEdit()->setText(QStringLiteral("cat"));
    f.findEdit()->setFocus();
    QCoreApplication::processEvents();

    // 查找框 Enter -> 下一个
    QTest::keyClick(f.findEdit(), Qt::Key_Return);
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);

    QTest::keyClick(f.findEdit(), Qt::Key_Return);
    QCOMPARE(f.editor.textCursor().selectionStart(), 4);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 7);

    // Shift+Enter -> 上一个
    QTest::keyClick(f.findEdit(), Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(f.editor.textCursor().selectionStart(), 0);
    QCOMPARE(f.editor.textCursor().selectionEnd(), 3);

    // Esc 关闭并将焦点交还编辑器
    QSignalSpy closedSpy(&f.bar, &FindReplaceBar::closed);
    QTest::keyClick(f.findEdit(), Qt::Key_Escape);
    QCOMPARE(closedSpy.count(), 1);
    QVERIFY(!f.bar.isActive());
    QVERIFY(!f.bar.isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(f.editor.hasFocus(), 1000);

    // 替换框 Enter -> 替换当前匹配；Esc 关闭
    f.activate(true);
    f.findEdit()->setText(QStringLiteral("cat"));
    f.replaceEdit()->setText(QStringLiteral("dog"));
    QTextCursor cursor(f.editor.document());
    cursor.setPosition(0);
    f.editor.setTextCursor(cursor);
    QSignalSpy closedSpy2(&f.bar, &FindReplaceBar::closed);
    QTest::keyClick(f.replaceEdit(), Qt::Key_Return);
    QCOMPARE(f.editor.toPlainText(), QStringLiteral("dog cat"));
    QTest::keyClick(f.replaceEdit(), Qt::Key_Escape);
    QCOMPARE(closedSpy2.count(), 1);
    QVERIFY(!f.bar.isActive());
    QVERIFY(!f.bar.isVisible());
}

QTEST_MAIN(TestFindReplace)
#include "test_findreplace.moc"
