// QingMo - 表格编辑与富文本粘贴测试（offscreen）
#include "editor/codeeditor.h"
#include "editor/tableactions.h"
#include "editor/tableedit.h"
#include "ui/documenttab.h"
#include "ui/mainwindow.h"
#include "ui/tabletoolbar.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QInputMethodEvent>
#include <QListWidget>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QtTest>

#include <functional>

using namespace qingmo;

namespace {

QTextCursor placeCursorInCell(QTextDocument* doc, int line, int column, int offset = 0)
{
    QTextCursor cursor(doc);
    const TableInfo info = findTableAtLine(doc, line);
    if (!info.valid) {
        return cursor;
    }
    const int rowIndex = line - info.headerLine;
    if (rowIndex < 0 || rowIndex >= info.rows.size()) {
        return cursor;
    }
    const TableRowInfo& row = info.rows.at(rowIndex);
    if (column < 0 || column >= row.cells.size()) {
        return cursor;
    }
    const TableCellSpan& cell = row.cells.at(column);
    const QTextBlock block = doc->findBlockByNumber(row.line);
    if (!block.isValid()) {
        return cursor;
    }
    const int delta = qBound(0, offset, cell.end - cell.start);
    cursor.setPosition(block.position() + cell.start + delta);
    return cursor;
}

QString cellText(const TableRowInfo& row, int index)
{
    if (index < 0 || index >= row.cells.size()) {
        return QString();
    }
    const TableCellSpan& cell = row.cells.at(index);
    return row.text.mid(cell.start, cell.end - cell.start);
}

QString writeTempFile(const QTemporaryDir& dir, const QString& name, const QString& content)
{
    const QString path = dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }
    file.write(content.toUtf8());
    file.close();
    return path;
}

QTabWidget* findDocumentTabs(MainWindow& window)
{
    for (QTabWidget* tabs : window.findChildren<QTabWidget*>()) {
        if (tabs->count() > 0 && qobject_cast<DocumentTab*>(tabs->widget(0))) {
            return tabs;
        }
    }
    return nullptr;
}

const QString kSimpleTable = QStringLiteral(
    "| A | B |\n"
    "| --- | --- |\n"
    "| 1 | 2 |\n"
    "| 3 | 4 |");

} // namespace

class TestEditor : public QObject
{
    Q_OBJECT

private slots:
    void tableRowParsing();
    void tableRecognition();
    void insertTableCases();
    void rowOperations();
    void columnOperations();
    void alignmentOperations();
    void formatTableAndDisplayWidth();
    void tabNavigation();
    void undoRedoTableOperations();
    void codeEditorRichTextPaste();
    void codeEditorTableShortcutsAndContextMenu();
    void tableToolBarAndMainWindow();
    void tableToolBarScreenshots();
    void wikiLinkCompleterInteraction();
};

void TestEditor::tableRowParsing()
{
    TableRowInfo row;
    QVERIFY(parseTableRow(QStringLiteral("| a | b |"), 0, &row));
    QVERIFY(row.leadingPipe);
    QVERIFY(row.trailingPipe);
    QCOMPARE(row.cells.size(), 2);
    QCOMPARE(cellText(row, 0), QStringLiteral("a"));
    QCOMPARE(cellText(row, 1), QStringLiteral("b"));

    QVERIFY(parseTableRow(QStringLiteral("a | b"), 0, &row));
    QVERIFY(!row.leadingPipe);
    QVERIFY(!row.trailingPipe);
    QCOMPARE(row.cells.size(), 2);
    QCOMPARE(cellText(row, 0), QStringLiteral("a"));
    QCOMPARE(cellText(row, 1), QStringLiteral("b"));

    QVERIFY(parseTableRow(QStringLiteral("   a | b"), 0, &row));
    QCOMPARE(row.indent, 3);
    QCOMPARE(row.cells.size(), 2);
    QVERIFY(!parseTableRow(QStringLiteral("    a | b"), 0, &row));
    QVERIFY(!parseTableRow(QStringLiteral("\ta | b"), 0, &row));
    QVERIFY(!parseTableRow(QString(), 0, &row));
    QVERIFY(!parseTableRow(QStringLiteral("plain"), 0, &row));
    QVERIFY(parseTableRow(QStringLiteral("plain"), 0, &row, false));
    QCOMPARE(row.cells.size(), 1);
    QCOMPARE(cellText(row, 0), QStringLiteral("plain"));

    // 转义 \| 不拆分；双反斜杠后的 | 仍是分隔符。
    QVERIFY(parseTableRow(QStringLiteral("| a\\|b | c |"), 0, &row));
    QCOMPARE(row.cells.size(), 2);
    QCOMPARE(cellText(row, 0), QStringLiteral("a\\|b"));
    QCOMPARE(cellText(row, 1), QStringLiteral("c"));

    QVERIFY(parseTableRow(QStringLiteral("| a\\\\|b | c |"), 0, &row));
    QCOMPARE(row.cells.size(), 3);
    QCOMPARE(cellText(row, 0), QStringLiteral("a\\\\"));
    QCOMPARE(cellText(row, 1), QStringLiteral("b"));
    QCOMPARE(cellText(row, 2), QStringLiteral("c"));

    // 行内代码中的 | 不拆分（单反引号与双反引号）。
    QVERIFY(parseTableRow(QStringLiteral("| `a|b` | c |"), 0, &row));
    QCOMPARE(row.cells.size(), 2);
    QCOMPARE(cellText(row, 0), QStringLiteral("`a|b`"));
    QCOMPARE(cellText(row, 1), QStringLiteral("c"));

    QVERIFY(parseTableRow(QStringLiteral("| ``a`|`b`` | c |"), 0, &row));
    QCOMPARE(row.cells.size(), 2);
    QCOMPARE(cellText(row, 0), QStringLiteral("``a`|`b``"));
    QCOMPARE(cellText(row, 1), QStringLiteral("c"));

    // 行尾转义竖线是单元格内容而非外框。
    QVERIFY(parseTableRow(QStringLiteral("a | b\\|"), 0, &row));
    QVERIFY(!row.trailingPipe);
    QCOMPARE(row.cells.size(), 2);
    QCOMPARE(cellText(row, 0), QStringLiteral("a"));
    QCOMPARE(cellText(row, 1), QStringLiteral("b\\|"));

    // 空单元格与单竖线。
    QVERIFY(parseTableRow(QStringLiteral("|  |  |"), 0, &row));
    QCOMPARE(row.cells.size(), 2);
    QVERIFY(cellText(row, 0).isEmpty());
    QVERIFY(cellText(row, 1).isEmpty());
    QVERIFY(!parseTableRow(QStringLiteral("|"), 0, &row));
    QVERIFY(parseTableRow(QStringLiteral("||"), 0, &row));
    QCOMPARE(row.cells.size(), 1);
    QVERIFY(cellText(row, 0).isEmpty());

    // 对齐分隔行解析。
    QVERIFY(parseTableRow(QStringLiteral("| --- | :--- | :---: | ---: |"), 1, &row));
    QVector<TableAlignment> alignments;
    QVERIFY(parseTableAlignmentRow(row, &alignments));
    QCOMPARE(alignments.size(), 4);
    QVERIFY(alignments.at(0) == TableAlignment::Default);
    QVERIFY(alignments.at(1) == TableAlignment::Left);
    QVERIFY(alignments.at(2) == TableAlignment::Center);
    QVERIFY(alignments.at(3) == TableAlignment::Right);

    QVERIFY(parseTableRow(QStringLiteral("|---|"), 0, &row));
    QVERIFY(parseTableAlignmentRow(row, &alignments));
    QCOMPARE(alignments.size(), 1);
    QVERIFY(alignments.at(0) == TableAlignment::Default);

    QVERIFY(parseTableRow(QStringLiteral("| :--- |"), 0, &row));
    QVERIFY(parseTableAlignmentRow(row, &alignments));
    QVERIFY(alignments.at(0) == TableAlignment::Left);

    QVERIFY(parseTableRow(QStringLiteral("| : |"), 0, &row));
    QVERIFY(!parseTableAlignmentRow(row, &alignments));
    QVERIFY(parseTableRow(QStringLiteral("| --x-- |"), 0, &row));
    QVERIFY(!parseTableAlignmentRow(row, &alignments));
}

void TestEditor::tableRecognition()
{
    QTextDocument doc;
    doc.setPlainText(QStringLiteral("前言\n\na | b\n--- | :---:\n1 | 2\nbar\n\n结尾"));
    // 行：0 前言 / 1 空 / 2 表头 / 3 分隔 / 4 数据 / 5 无竖线数据 / 6 空 / 7 结尾
    QVERIFY(!findTableAtLine(&doc, 0).valid);
    TableInfo info = findTableAtLine(&doc, 2);
    QVERIFY(info.valid);
    QCOMPARE(info.headerLine, 2);
    QCOMPARE(info.delimiterLine, 3);
    QCOMPARE(info.firstDataLine, 4);
    QCOMPARE(info.lastLine, 5);
    QCOMPARE(info.columnCount, 2);
    QCOMPARE(info.dataRowCount(), 2);
    QCOMPARE(info.rows.size(), 4);
    QVERIFY(info.alignments.at(0) == TableAlignment::Default);
    QVERIFY(info.alignments.at(2 - 1) == TableAlignment::Center);
    QCOMPARE(cellText(info.rows.at(2), 1), QStringLiteral("2"));
    QCOMPARE(info.rows.at(3).cells.size(), 1);
    QCOMPARE(cellText(info.rows.at(3), 0), QStringLiteral("bar"));
    for (int line = 2; line <= 5; ++line) {
        QVERIFY(findTableAtLine(&doc, line).valid);
    }
    QVERIFY(!findTableAtLine(&doc, 6).valid);
    QVERIFY(!findTableAtLine(&doc, 7).valid);
    QVERIFY(!findTableAtLine(&doc, -1).valid);
    QVERIFY(!findTableAtLine(nullptr, 0).valid);

    // 数据行被列表/引用/分隔线等块级结构中断。
    QTextDocument interrupts;
    interrupts.setPlainText(QStringLiteral(
        "| a | b |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n"
        "- item\n"
        "> quote\n"
        "---\n"
        "\n"
        "| c | d |\n"
        "| --- | --- |\n"
        "| 3 | 4 |"));
    TableInfo first = findTableAtLine(&interrupts, 0);
    QVERIFY(first.valid);
    QCOMPARE(first.lastLine, 2);
    QVERIFY(!findTableAtLine(&interrupts, 3).valid);
    QVERIFY(!findTableAtLine(&interrupts, 4).valid);
    TableInfo second = findTableAtLine(&interrupts, 9);
    QVERIFY(second.valid);
    QCOMPARE(second.headerLine, 7);
    QCOMPARE(second.lastLine, 9);

    // 3 空格缩进可识别，4 空格属于缩进代码块。
    QTextDocument indented;
    indented.setPlainText(QStringLiteral(
        "   | a | b |\n"
        "   | --- | --- |\n"
        "   | 1 | 2 |"));
    TableInfo indentedInfo = findTableAtLine(&indented, 2);
    QVERIFY(indentedInfo.valid);
    QCOMPARE(indentedInfo.columnCount, 2);
    QCOMPARE(indentedInfo.rows.at(0).indent, 3);

    QTextDocument indented4;
    indented4.setPlainText(QStringLiteral(
        "    | a | b |\n"
        "    | --- | --- |"));
    QVERIFY(!findTableAtLine(&indented4, 0).valid);

    // 表头与分隔行列数不一致不识别为表格。
    QTextDocument mismatch;
    mismatch.setPlainText(QStringLiteral("| a | b |\n| --- |\n| 1 | 2 |"));
    QVERIFY(!findTableAtLine(&mismatch, 0).valid);

    // 行内代码与转义竖线不参与列拆分。
    QTextDocument pipes;
    pipes.setPlainText(QStringLiteral(
        "| `a|b` | c |\n"
        "| --- | --- |\n"
        "| x\\|y | z |"));
    TableInfo pipeInfo = findTableAtLine(&pipes, 0);
    QVERIFY(pipeInfo.valid);
    QCOMPARE(pipeInfo.columnCount, 2);
    QCOMPARE(pipeInfo.dataRowCount(), 1);
    QCOMPARE(cellText(pipeInfo.rows.at(2), 0), QStringLiteral("x\\|y"));
    QCOMPARE(cellText(pipeInfo.rows.at(2), 1), QStringLiteral("z"));
    QCOMPARE(cellText(pipeInfo.rows.at(0), 0), QStringLiteral("`a|b`"));

    // 光标定位与对齐查询。
    QTextDocument locateDoc;
    locateDoc.setPlainText(QStringLiteral(
        "| A | B |\n"
        "| --- | :---: |\n"
        "| 1 | 2 |"));
    QTextCursor cursor = placeCursorInCell(&locateDoc, 2, 1, 1);
    QVERIFY(isCursorInTable(cursor));
    TableCursorPosition pos = locateCursorInTable(cursor);
    QVERIFY(pos.inTable);
    QVERIFY(!pos.onDelimiter);
    QCOMPARE(pos.logicalRow, 1);
    QCOMPARE(pos.column, 1);
    QCOMPARE(pos.dataRowCount, 1);
    QCOMPARE(pos.columnCount, 2);
    QVERIFY(pos.alignment == TableAlignment::Center);
    TableAlignment alignment = TableAlignment::Default;
    QVERIFY(currentColumnAlignment(cursor, &alignment));
    QVERIFY(alignment == TableAlignment::Center);

    QTextCursor delimiterCursor = placeCursorInCell(&locateDoc, 1, 0, 0);
    pos = locateCursorInTable(delimiterCursor);
    QVERIFY(pos.inTable);
    QVERIFY(pos.onDelimiter);
    QCOMPARE(pos.logicalRow, 0);
    QCOMPARE(pos.column, 0);

    QTextCursor headerCursor = placeCursorInCell(&locateDoc, 0, 1, 0);
    pos = locateCursorInTable(headerCursor);
    QVERIFY(pos.inTable);
    QVERIFY(!pos.onDelimiter);
    QCOMPARE(pos.logicalRow, 0);
    QCOMPARE(pos.column, 1);
    QVERIFY(pos.alignment == TableAlignment::Center);

    QTextDocument plain;
    plain.setPlainText(QStringLiteral("普通段落"));
    QTextCursor plainCursor(&plain);
    QVERIFY(!isCursorInTable(plainCursor));
    QVERIFY(!currentColumnAlignment(plainCursor, &alignment));
}

void TestEditor::insertTableCases()
{
    const QString expected = QStringLiteral(
        "| 列 1 | 列 2 |\n"
        "| ---- | ---- |\n"
        "|      |      |");

    QTextDocument doc;
    QTextCursor cursor(&doc);
    QString error;
    QVERIFY(insertTable(cursor, 2, 2, &error));
    QVERIFY(error.isEmpty());
    QCOMPARE(doc.toPlainText(), expected);
    QVERIFY(cursor.hasSelection());
    QCOMPARE(cursor.selectedText(), QStringLiteral("列 1"));
    TableInfo info = findTableAtLine(&doc, 0);
    QVERIFY(info.valid);
    QCOMPARE(info.columnCount, 2);
    QCOMPARE(info.dataRowCount(), 1);

    // 自定义行数/列数：rows 含表头。
    QTextDocument customDoc;
    QTextCursor customCursor(&customDoc);
    QVERIFY(insertTable(customCursor, 4, 3));
    const QStringList customLines = customDoc.toPlainText().split(QLatin1Char('\n'));
    QCOMPARE(customLines.size(), 5);
    QVERIFY(customLines.first().contains(QStringLiteral("列 3")));
    TableInfo customInfo = findTableAtLine(&customDoc, 0);
    QVERIFY(customInfo.valid);
    QCOMPARE(customInfo.columnCount, 3);
    QCOMPARE(customInfo.dataRowCount(), 3);
    QCOMPARE(customCursor.selectedText(), QStringLiteral("列 1"));

    // 参数越界安全失败且不修改文档。
    QTextDocument invalidDoc;
    QTextCursor invalidCursor(&invalidDoc);
    error.clear();
    QVERIFY(!insertTable(invalidCursor, 1, 2, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(invalidDoc.toPlainText().isEmpty());
    error.clear();
    QVERIFY(!insertTable(invalidCursor, 2, 0, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!insertTable(invalidCursor, 2, 33, &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!insertTable(invalidCursor, 201, 2, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(invalidDoc.toPlainText().isEmpty());

    // 光标在段落末尾：表格单独成块并与段落空行分隔。
    QTextDocument endDoc;
    endDoc.setPlainText(QStringLiteral("段落"));
    QTextCursor endCursor(&endDoc);
    endCursor.movePosition(QTextCursor::End);
    QVERIFY(insertTable(endCursor, 2, 2));
    QCOMPARE(endDoc.toPlainText(), QStringLiteral("段落\n\n") + expected);
    QVERIFY(endCursor.hasSelection());
    QCOMPARE(endCursor.selectedText(), QStringLiteral("列 1"));

    // 光标在段落开头且后面有文字：表格在前，空行后保留原文。
    QTextDocument startDoc;
    startDoc.setPlainText(QStringLiteral("后文"));
    QTextCursor startCursor(&startDoc);
    startCursor.setPosition(0);
    QVERIFY(insertTable(startCursor, 2, 2));
    QCOMPARE(startDoc.toPlainText(), expected + QStringLiteral("\n\n后文"));

    // 段落中间的同一行前后都有文字。
    QTextDocument midLineDoc;
    midLineDoc.setPlainText(QStringLiteral("前后"));
    QTextCursor midLineCursor(&midLineDoc);
    midLineCursor.setPosition(1);
    QVERIFY(insertTable(midLineCursor, 2, 2));
    QCOMPARE(midLineDoc.toPlainText(),
             QStringLiteral("前\n\n") + expected + QStringLiteral("\n\n后"));

    // 空行位于两段之间：保持两侧空行。
    QTextDocument blankDoc;
    blankDoc.setPlainText(QStringLiteral("前\n\n后"));
    QTextCursor blankCursor(&blankDoc);
    blankCursor.setPosition(2);
    QVERIFY(insertTable(blankCursor, 2, 2));
    QCOMPARE(blankDoc.toPlainText(),
             QStringLiteral("前\n\n") + expected + QStringLiteral("\n\n后"));

    // 光标在上一段末尾、下一段已有内容。
    QTextDocument nextDoc;
    nextDoc.setPlainText(QStringLiteral("前\n后"));
    QTextCursor nextCursor(&nextDoc);
    nextCursor.setPosition(1);
    QVERIFY(insertTable(nextCursor, 2, 2));
    QCOMPARE(nextDoc.toPlainText(),
             QStringLiteral("前\n\n") + expected + QStringLiteral("\n\n后"));

    // 选区被表格替换。
    QTextDocument selDoc;
    selDoc.setPlainText(QStringLiteral("旧内容将被替换"));
    QTextCursor selCursor(&selDoc);
    selCursor.setPosition(0);
    selCursor.setPosition(selDoc.characterCount() - 1, QTextCursor::KeepAnchor);
    QVERIFY(insertTable(selCursor, 2, 2));
    QCOMPARE(selDoc.toPlainText(), expected);
}

void TestEditor::rowOperations()
{
    QString error;
    {
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 1);
        QVERIFY(insertRowBelow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "| 1 | 2 |\n"
            "|  |  |\n"
            "| 3 | 4 |"));
        QCOMPARE(cursor.blockNumber(), 3);
        QCOMPARE(cursor.block().text(), QStringLiteral("|  |  |"));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 2);
        QCOMPARE(pos.column, 1);
        QVERIFY(!cursor.hasSelection());
    }
    {
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(insertRowAbove(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "|  |  |\n"
            "| 1 | 2 |\n"
            "| 3 | 4 |"));
        QCOMPARE(cursor.blockNumber(), 2);
        QCOMPARE(cursor.block().text(), QStringLiteral("|  |  |"));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 1);
        QCOMPARE(pos.column, 1);
    }
    {
        // 表头行/分隔行上方不能插入行。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 0, 1, 0);
        error.clear();
        QVERIFY(!insertRowAbove(cursor, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(doc.toPlainText(), kSimpleTable);
        QTextCursor delimiterCursor = placeCursorInCell(&doc, 1, 0, 0);
        QVERIFY(!insertRowAbove(delimiterCursor, &error));
        QCOMPARE(doc.toPlainText(), kSimpleTable);
    }
    {
        // 表头下方插入：成为首数据行。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 0, 1, 0);
        QVERIFY(insertRowBelow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "|  |  |\n"
            "| 1 | 2 |\n"
            "| 3 | 4 |"));
        QCOMPARE(cursor.blockNumber(), 2);
        QCOMPARE(cursor.block().text(), QStringLiteral("|  |  |"));
    }
    {
        // 删除中间数据行：光标落到下一行同列。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(deleteRow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "| 3 | 4 |"));
        QCOMPARE(cursor.selectedText(), QStringLiteral("4"));
    }
    {
        // 删除最后一行：光标落到上一行同列。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 3, 0, 0);
        QVERIFY(deleteRow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "| 1 | 2 |"));
        QCOMPARE(cursor.selectedText(), QStringLiteral("1"));
    }
    {
        // 删除唯一数据行：保留表头与分隔行。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "| 1 | 2 |"));
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(deleteRow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |\n"
            "| --- | --- |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.dataRowCount(), 0);
    }
    {
        // 删除表头：首数据行提升为表头，分隔行保留。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 0, 1, 0);
        QVERIFY(deleteRow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| 1 | 2 |\n"
            "| --- | --- |\n"
            "| 3 | 4 |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.columnCount, 2);
        QCOMPARE(info.dataRowCount(), 1);
        QCOMPARE(cellText(info.rows.at(0), 0), QStringLiteral("1"));
        QCOMPARE(cellText(info.rows.at(0), 1), QStringLiteral("2"));
        QCOMPARE(cursor.selectedText(), QStringLiteral("2"));
    }
    {
        // 分隔行上的删除按表头处理。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 1, 1, 0);
        QVERIFY(deleteRow(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| 1 | 2 |\n"
            "| --- | --- |\n"
            "| 3 | 4 |"));
    }
    {
        // 仅表头的表格整体删除。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| A | B |\n"
            "| --- | --- |"));
        QTextCursor cursor = placeCursorInCell(&doc, 0, 0, 0);
        QVERIFY(deleteRow(cursor, &error));
        QVERIFY(doc.toPlainText().isEmpty());
    }
    {
        // 非表格安全失败。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral("普通文本"));
        QTextCursor cursor(&doc);
        error.clear();
        QVERIFY(!insertRowAbove(cursor, &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!insertRowBelow(cursor, &error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(!deleteRow(cursor, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(doc.toPlainText(), QStringLiteral("普通文本"));
    }
}

void TestEditor::columnOperations()
{
    const QString base = QStringLiteral(
        "| A | B | C |\n"
        "| :--- | :---: | ---: |\n"
        "| 1 | 2 | 3 |\n"
        "| 4 | 5 | 6 |");
    QString error;
    {
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(insertColumnLeft(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A |  | B | C |\n"
            "| :--- | --- | :---: | ---: |\n"
            "| 1 |  | 2 | 3 |\n"
            "| 4 |  | 5 | 6 |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.columnCount, 4);
        QVERIFY(info.alignments.at(0) == TableAlignment::Left);
        QVERIFY(info.alignments.at(1) == TableAlignment::Default);
        QVERIFY(info.alignments.at(2) == TableAlignment::Center);
        QVERIFY(info.alignments.at(3) == TableAlignment::Right);
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 1);
        QCOMPARE(pos.column, 1);
        QVERIFY(!cursor.hasSelection());
    }
    {
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(insertColumnRight(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B |  | C |\n"
            "| :--- | :---: | --- | ---: |\n"
            "| 1 | 2 |  | 3 |\n"
            "| 4 | 5 |  | 6 |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.columnCount, 4);
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 1);
        QCOMPARE(pos.column, 2);
    }
    {
        // 从表头行插入列，光标定位到新列。
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 0, 0, 0);
        QVERIFY(insertColumnRight(cursor, &error));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 0);
        QCOMPARE(pos.column, 1);
        QCOMPARE(cursor.blockNumber(), 0);
    }
    {
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(deleteColumn(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | C |\n"
            "| :--- | ---: |\n"
            "| 1 | 3 |\n"
            "| 4 | 6 |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.columnCount, 2);
        QVERIFY(info.alignments.at(0) == TableAlignment::Left);
        QVERIFY(info.alignments.at(1) == TableAlignment::Right);
        QCOMPARE(cursor.selectedText(), QStringLiteral("3"));
    }
    {
        // 删除最后一列安全失败。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| H |\n"
            "| --- |\n"
            "| 1 |"));
        QTextCursor cursor = placeCursorInCell(&doc, 2, 0, 0);
        error.clear();
        QVERIFY(!deleteColumn(cursor, &error));
        QVERIFY(error.contains(QStringLiteral("至少保留 1 列")));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| H |\n"
            "| --- |\n"
            "| 1 |"));
    }
    {
        // 短数据行在插入列时补齐。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| A | B |\n"
            "| --- | --- |\n"
            "| 1 |"));
        QTextCursor cursor = placeCursorInCell(&doc, 2, 0, 0);
        QVERIFY(insertColumnRight(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A |  | B |\n"
            "| --- | --- | --- |\n"
            "| 1 |  |  |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.columnCount, 3);
        QCOMPARE(info.rows.at(2).cells.size(), 3);
    }
    {
        // 非表格安全失败。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral("普通文本"));
        QTextCursor cursor(&doc);
        QVERIFY(!insertColumnLeft(cursor, &error));
        QVERIFY(!insertColumnRight(cursor, &error));
        QVERIFY(!deleteColumn(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral("普通文本"));
    }
}

void TestEditor::alignmentOperations()
{
    const QString base = QStringLiteral(
        "| A | B | C |\n"
        "|  :-----:  |  ---  |  ---  |\n"
        "| 1 | 2 | 3 |");
    QString error;
    {
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(setColumnAlignment(cursor, TableAlignment::Left, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B | C |\n"
            "|  :-----:  |  :---  |  ---  |\n"
            "| 1 | 2 | 3 |"));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.column, 1);
        QVERIFY(pos.alignment == TableAlignment::Left);
        QVERIFY(!cursor.hasSelection());
    }
    {
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(setColumnAlignment(cursor, TableAlignment::Center, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B | C |\n"
            "|  :-----:  |  :---:  |  ---  |\n"
            "| 1 | 2 | 3 |"));
    }
    {
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 0);
        QVERIFY(setColumnAlignment(cursor, TableAlignment::Right, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B | C |\n"
            "|  :-----:  |  ---:  |  ---  |\n"
            "| 1 | 2 | 3 |"));
    }
    {
        // 设为默认对齐时保留原列宽（7 个短横）与周边空格。
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 0, 0);
        QVERIFY(setColumnAlignment(cursor, TableAlignment::Default, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B | C |\n"
            "|  -------  |  ---  |  ---  |\n"
            "| 1 | 2 | 3 |"));
    }
    {
        // 已是对齐时无修改。
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 2, 0, 0);
        QVERIFY(setColumnAlignment(cursor, TableAlignment::Center, &error));
        QCOMPARE(doc.toPlainText(), base);
    }
    {
        // 在分隔行上设置对齐，光标保持分隔行内。
        QTextDocument doc;
        doc.setPlainText(base);
        QTextCursor cursor = placeCursorInCell(&doc, 1, 1, 0);
        QVERIFY(setColumnAlignment(cursor, TableAlignment::Left, &error));
        QCOMPARE(cursor.blockNumber(), 1);
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B | C |\n"
            "|  :-----:  |  :---  |  ---  |\n"
            "| 1 | 2 | 3 |"));
    }
    {
        QTextDocument doc;
        doc.setPlainText(QStringLiteral("普通文本"));
        QTextCursor cursor(&doc);
        QVERIFY(!setColumnAlignment(cursor, TableAlignment::Left, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral("普通文本"));
    }
}

void TestEditor::formatTableAndDisplayWidth()
{
    QCOMPARE(displayWidth(QStringLiteral("abc")), 3);
    QCOMPARE(displayWidth(QStringLiteral("中文")), 4);
    QCOMPARE(displayWidth(QStringLiteral("A中")), 3);
    QCOMPARE(displayWidth(QStringLiteral("é")), 1);
    QCOMPARE(displayWidth(QString::fromUtf8("\xF0\x9F\x98\x80")), 2);

    QString error;
    {
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| Name | 值 | 备注 |\n"
            "| :--- | :---: | ---: |\n"
            "| a | 中文内容 | x |\n"
            "| longer | 1 | yy |"));
        QTextCursor cursor = placeCursorInCell(&doc, 2, 1, 2);
        QVERIFY(formatTable(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| Name   |    值    | 备注 |\n"
            "| :----- | :------: | ---: |\n"
            "| a      | 中文内容 |    x |\n"
            "| longer |    1     |   yy |"));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 1);
        QCOMPARE(pos.column, 1);
        QVERIFY(!cursor.hasSelection());
        QCOMPARE(cursor.blockNumber(), 2);

        // 已整理的表格再次整理为无操作。
        const QString formatted = doc.toPlainText();
        QVERIFY(formatTable(cursor, &error));
        QCOMPARE(doc.toPlainText(), formatted);
    }
    {
        // 无首尾竖线与短行会被规范化为完整管道表格。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "a | b\n"
            "--- | ---\n"
            "1"));
        QTextCursor cursor(&doc);
        cursor.setPosition(0);
        QVERIFY(formatTable(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| a   | b   |\n"
            "| --- | --- |\n"
            "| 1   |     |"));
    }
    {
        QTextDocument doc;
        doc.setPlainText(QStringLiteral("普通文本"));
        QTextCursor cursor(&doc);
        QVERIFY(!formatTable(cursor, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral("普通文本"));
    }
}

void TestEditor::tabNavigation()
{
    {
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 0, 0, 1);
        QString error;
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("B"));
        QCOMPARE(cursor.blockNumber(), 0);
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("1"));
        QCOMPARE(cursor.blockNumber(), 2);
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("2"));
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("3"));
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("4"));

        // 最后一格 Tab 追加新行并定位到首列。
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(doc.toPlainText(), kSimpleTable + QStringLiteral("\n|  |  |"));
        QCOMPARE(cursor.blockNumber(), 4);
        QCOMPARE(cursor.block().text(), QStringLiteral("|  |  |"));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 3);
        QCOMPARE(pos.column, 0);

        // 不允许追加时停留在最后一格。
        QTextDocument stopDoc;
        stopDoc.setPlainText(kSimpleTable);
        QTextCursor stopCursor = placeCursorInCell(&stopDoc, 3, 1, 1);
        QVERIFY(navigateTableCell(stopCursor, false, false, &error));
        QCOMPARE(stopDoc.toPlainText(), kSimpleTable);
        QCOMPARE(stopCursor.selectedText(), QStringLiteral("4"));
    }
    {
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 3, 0, 1);
        QString error;
        QVERIFY(navigateTableCell(cursor, true, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("2"));
        QVERIFY(navigateTableCell(cursor, true, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("1"));
        QCOMPARE(cursor.blockNumber(), 2);
        // 从首数据行首列 Shift+Tab 回到表头末列（跳过分隔行）。
        QVERIFY(navigateTableCell(cursor, true, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("B"));
        QCOMPARE(cursor.blockNumber(), 0);
        QVERIFY(navigateTableCell(cursor, true, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("A"));
        // 首格继续 Shift+Tab 保持在首格。
        QVERIFY(navigateTableCell(cursor, true, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("A"));
        QCOMPARE(cursor.blockNumber(), 0);
    }
    {
        // 分隔行上的 Tab 视为表头行位置，向后进入首数据行。
        QTextDocument doc;
        doc.setPlainText(kSimpleTable);
        QTextCursor cursor = placeCursorInCell(&doc, 1, 1, 0);
        QString error;
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("1"));
        QCOMPARE(cursor.blockNumber(), 2);
    }
    {
        // 行内代码与转义竖线单元格整体选中。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| `a|b` | c\\|d |\n"
            "| --- | --- |\n"
            "| x | y |"));
        TableInfo info = findTableAtLine(&doc, 0);
        QVERIFY(info.valid);
        QCOMPARE(info.columnCount, 2);
        QTextCursor cursor = placeCursorInCell(&doc, 0, 0, 0);
        QString error;
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("c\\|d"));
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("x"));
        QCOMPARE(cursor.blockNumber(), 2);
    }
    {
        // 短行缺列：Tab 进入虚拟单元格时补齐该行。
        QTextDocument doc;
        doc.setPlainText(QStringLiteral(
            "| A | B | C |\n"
            "| --- | --- | --- |\n"
            "| x |"));
        QTextCursor cursor = placeCursorInCell(&doc, 0, 2, 0);
        QString error;
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(cursor.selectedText(), QStringLiteral("x"));
        QVERIFY(navigateTableCell(cursor, false, true, &error));
        QCOMPARE(doc.toPlainText(), QStringLiteral(
            "| A | B | C |\n"
            "| --- | --- | --- |\n"
            "| x |  |  |"));
        TableCursorPosition pos = locateCursorInTable(cursor);
        QVERIFY(pos.inTable);
        QCOMPARE(pos.logicalRow, 1);
        QCOMPARE(pos.column, 1);
        QVERIFY(!cursor.hasSelection());
    }
    {
        QTextDocument doc;
        doc.setPlainText(QStringLiteral("非表格文字"));
        QTextCursor cursor(&doc);
        QString error;
        QVERIFY(!navigateTableCell(cursor, false, true, &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(doc.toPlainText(), QStringLiteral("非表格文字"));
    }
}

void TestEditor::undoRedoTableOperations()
{
    CodeEditor editor;
    editor.resize(640, 420);
    editor.show();
    QCoreApplication::processEvents();

    editor.setPlainText(kSimpleTable);
    const int dataPos = editor.toPlainText().indexOf(QStringLiteral("4"));
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(dataPos + 1);
    editor.setTextCursor(cursor);
    QVERIFY(insertRowBelow(cursor));
    editor.setTextCursor(cursor);
    QCOMPARE(editor.toPlainText(), kSimpleTable + QStringLiteral("\n|  |  |"));
    QVERIFY(editor.document()->isUndoAvailable());
    editor.undo();
    QCOMPARE(editor.toPlainText(), kSimpleTable);
    editor.redo();
    QCOMPARE(editor.toPlainText(), kSimpleTable + QStringLiteral("\n|  |  |"));

    // 插入表格单次撤销/重做。
    editor.setPlainText(QString());
    cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    editor.setTextCursor(cursor);
    QVERIFY(insertTable(cursor));
    editor.setTextCursor(cursor);
    const QString inserted = editor.toPlainText();
    QVERIFY(inserted.contains(QStringLiteral("| 列 1 | 列 2 |")));
    editor.undo();
    QVERIFY(editor.toPlainText().isEmpty());
    editor.redo();
    QCOMPARE(editor.toPlainText(), inserted);
}

void TestEditor::codeEditorRichTextPaste()
{
    CodeEditor editor;
    editor.resize(640, 420);
    editor.show();
    QCoreApplication::processEvents();

    // Word 风格 HTML（含样式、条件注释、粗斜体与表格）→ Markdown。
    {
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral(
            "<html xmlns:o=\"urn:schemas-microsoft-com:office:office\"><head>"
            "<style>.MsoNormal{mso-style-name:Normal;}</style>"
            "<!--[if gte mso 9]><xml><o:OfficeDocumentSettings/></xml><![endif]-->"
            "</head><body>"
            "<h1>项目报告</h1>"
            "<p class=MsoNormal><b>重要</b> 结论与 <i>说明</i></p>"
            "<table class=MsoTableGrid><tr><th>名称</th><th>数值</th></tr>"
            "<tr><td><b>甲</b></td><td>10</td></tr></table>"
            "</body></html>"));
        mime->setText(QStringLiteral("项目报告 重要 结论与 说明 名称 数值 甲 10"));
        QApplication::clipboard()->setMimeData(mime);
        editor.paste();
        const QString md = editor.toPlainText();
        QVERIFY(md.contains(QStringLiteral("# 项目报告")));
        QVERIFY(md.contains(QStringLiteral("**重要** 结论与 *说明*")));
        QVERIFY(md.contains(QStringLiteral("| 名称 | 数值 |\n| --- | --- |\n| **甲** | 10 |")));
        QVERIFY(!md.contains(QStringLiteral("<table")));
        QVERIFY(!md.contains(QStringLiteral("Mso")));
        QVERIFY(editor.document()->isUndoAvailable());
        editor.undo();
        QVERIFY(editor.toPlainText().isEmpty());
        editor.redo();
        QCOMPARE(editor.toPlainText(), md);
    }

    // Excel 风格表格 HTML，走 Ctrl+V 键盘路径。
    {
        editor.clear();
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral(
            "<html><head><meta charset=utf-8><style>.xl65{color:black}</style>"
            "<!--[if gte mso 9]><xml><x:ExcelWorkbook/></xml><![endif]--></head><body>"
            "<table border=0 cellpadding=0><colgroup><col width=64></colgroup>"
            "<tr><td class=xl65>姓名</td><td>分数</td></tr>"
            "<tr><td>张三</td><td>95</td></tr></table></body></html>"));
        mime->setText(QStringLiteral("姓名\t分数\n张三\t95"));
        QApplication::clipboard()->setMimeData(mime);
        QTest::keyClick(&editor, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(editor.toPlainText(), QStringLiteral(
            "|  |  |\n"
            "| --- | --- |\n"
            "| 姓名 | 分数 |\n"
            "| 张三 | 95 |"));
        QVERIFY(!editor.toPlainText().contains(QStringLiteral("xl65")));
    }

    // 网页 HTML（标题、链接、嵌套列表、代码块）保留缩进。
    {
        editor.clear();
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral(
            "<h2>标题</h2>"
            "<p>见 <a href=\"https://example.com\">链接</a></p>"
            "<ul><li>项目一<ul><li>子项</li></ul></li></ul>"
            "<pre><code class=\"language-cpp\">int main() {\n  return 0;\n}</code></pre>"));
        mime->setText(QStringLiteral("标题 见 链接 项目一 子项"));
        QApplication::clipboard()->setMimeData(mime);
        editor.paste();
        const QString md = editor.toPlainText();
        QVERIFY(md.contains(QStringLiteral("## 标题")));
        QVERIFY(md.contains(QStringLiteral("[链接](https://example.com)")));
        QVERIFY(md.contains(QStringLiteral("- 项目一\n    - 子项")));
        QVERIFY(md.contains(QStringLiteral("```cpp\nint main() {\n  return 0;\n}\n```")));
    }

    // 选区替换与撤销恢复。
    {
        editor.setPlainText(QStringLiteral("保留前面 [替换这里] 保留后面"));
        const QString needle = QStringLiteral("替换这里");
        const int idx = editor.toPlainText().indexOf(needle);
        QTextCursor selection = editor.textCursor();
        selection.setPosition(idx);
        selection.setPosition(idx + needle.size(), QTextCursor::KeepAnchor);
        editor.setTextCursor(selection);
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral("<p><strong>新</strong>内容</p>"));
        mime->setText(QStringLiteral("新内容"));
        QApplication::clipboard()->setMimeData(mime);
        editor.paste();
        QCOMPARE(editor.toPlainText(), QStringLiteral("保留前面 [**新**内容] 保留后面"));
        editor.undo();
        QCOMPARE(editor.toPlainText(), QStringLiteral("保留前面 [替换这里] 保留后面"));
    }

    // HTML 为空或仅含样式/注释时回落纯文本。
    {
        editor.clear();
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral("   "));
        mime->setText(QStringLiteral("纯文本 第一行\n第二行"));
        QApplication::clipboard()->setMimeData(mime);
        editor.paste();
        QCOMPARE(editor.toPlainText(), QStringLiteral("纯文本 第一行\n第二行"));

        editor.clear();
        QMimeData* styleOnly = new QMimeData;
        styleOnly->setHtml(QStringLiteral("<style>.a{}</style><!-- c -->"));
        styleOnly->setText(QStringLiteral("回退文本"));
        QApplication::clipboard()->setMimeData(styleOnly);
        editor.paste();
        QCOMPARE(editor.toPlainText(), QStringLiteral("回退文本"));

        editor.clear();
        QMimeData* emptyMime = new QMimeData;
        emptyMime->setHtml(QString());
        QApplication::clipboard()->setMimeData(emptyMime);
        editor.paste();
        QVERIFY(editor.toPlainText().isEmpty());
    }

    // 仅 HTML（无 text/plain）也能粘贴转换。
    {
        editor.clear();
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral("<p>仅HTML内容</p>"));
        QApplication::clipboard()->setMimeData(mime);
        editor.paste();
        QCOMPARE(editor.toPlainText(), QStringLiteral("仅HTML内容"));
    }

    // 纯文本粘贴保持原样（含缩进）。
    {
        editor.clear();
        QMimeData* mime = new QMimeData;
        mime->setText(QStringLiteral("   缩进行\n- 列表"));
        QApplication::clipboard()->setMimeData(mime);
        editor.paste();
        QCOMPARE(editor.toPlainText(), QStringLiteral("   缩进行\n- 列表"));
    }

    // 显式“粘贴为纯文本”绕过 HTML 转换。
    {
        editor.clear();
        QMimeData* mime = new QMimeData;
        mime->setHtml(QStringLiteral("<p><b>加粗</b></p>"));
        mime->setText(QStringLiteral("原始纯文本"));
        QApplication::clipboard()->setMimeData(mime);
        QTest::keyClick(&editor, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(editor.toPlainText(), QStringLiteral("原始纯文本"));
    }

    // 图片粘贴逻辑回归：只有图片时发出 imagePasted，不插入文本。
    {
        editor.clear();
        QImage image(16, 12, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QMimeData* mime = new QMimeData;
        mime->setImageData(image);
        QApplication::clipboard()->setMimeData(mime);
        QSignalSpy spy(&editor, &CodeEditor::imagePasted);
        QTest::keyClick(&editor, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.first().at(0).value<QImage>().size(), QSize(16, 12));
        QVERIFY(editor.toPlainText().isEmpty());
    }
}

void TestEditor::codeEditorTableShortcutsAndContextMenu()
{
    CodeEditor editor;
    editor.resize(640, 420);
    editor.show();
    QCoreApplication::processEvents();

    // 表格内 Tab / Shift+Tab 导航优先于缩进，不插入空格。
    editor.setPlainText(QStringLiteral(
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |"));
    int pos = editor.toPlainText().indexOf(QLatin1Char('A'));
    QTextCursor cursor = editor.textCursor();
    cursor.setPosition(pos);
    editor.setTextCursor(cursor);
    QTest::keyClick(&editor, Qt::Key_Tab);
    QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("B"));
    QCOMPARE(editor.toPlainText(), QStringLiteral(
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |"));
    QTest::keyClick(&editor, Qt::Key_Tab, Qt::ShiftModifier);
    QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("A"));
    QCOMPARE(editor.toPlainText(), QStringLiteral(
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |"));

    // 最后一格 Tab 追加新行，可撤销。
    editor.setPlainText(QStringLiteral(
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |"));
    const QString beforeAppend = editor.toPlainText();
    pos = beforeAppend.indexOf(QLatin1Char('2'));
    cursor = editor.textCursor();
    cursor.setPosition(pos + 1);
    editor.setTextCursor(cursor);
    QTest::keyClick(&editor, Qt::Key_Tab);
    QCOMPARE(editor.toPlainText(), beforeAppend + QStringLiteral("\n|  |  |"));
    QCOMPARE(editor.document()->blockCount(), 4);
    editor.undo();
    QCOMPARE(editor.toPlainText(), beforeAppend);

    // 表格外保持默认 Tab 缩进与 Shift+Tab 反缩进。
    editor.setPlainText(QStringLiteral("plain"));
    cursor = editor.textCursor();
    cursor.setPosition(0);
    editor.setTextCursor(cursor);
    QTest::keyClick(&editor, Qt::Key_Tab);
    QCOMPARE(editor.toPlainText(), QStringLiteral("    plain"));
    QTest::keyClick(&editor, Qt::Key_Backtab);
    QCOMPARE(editor.toPlainText(), QStringLiteral("plain"));

    // 右键上下文菜单：表格子菜单在表格内启用并可执行命令。
    editor.setPlainText(QStringLiteral(
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |"));
    pos = editor.toPlainText().indexOf(QLatin1Char('1'));
    cursor = editor.textCursor();
    cursor.setPosition(pos);
    editor.setTextCursor(cursor);
    bool menuInspected = false;
    bool actionTriggered = false;
    int attempts = 0;
    QTimer timer;
    timer.setInterval(20);
    QObject::connect(&timer, &QTimer::timeout, &editor, [&]() {
        QMenu* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            if (++attempts > 100) {
                timer.stop();
                if (QWidget* popup = QApplication::activePopupWidget()) {
                    popup->close();
                }
            }
            return;
        }
        timer.stop();
        QMenu* tableMenu = nullptr;
        for (QAction* action : menu->actions()) {
            if (action->menu() && action->text() == QStringLiteral("表格")) {
                tableMenu = action->menu();
                break;
            }
        }
        if (!tableMenu) {
            menu->close();
            return;
        }
        menuInspected = true;
        for (QAction* action : tableMenu->actions()) {
            if (action->text() == QStringLiteral("在下方插入行")) {
                actionTriggered = action->isEnabled();
                if (actionTriggered) {
                    action->trigger();
                }
                break;
            }
        }
        menu->close();
    });
    timer.start();
    QContextMenuEvent contextEvent(QContextMenuEvent::Mouse, QPoint(10, 10),
                                   editor.viewport()->mapToGlobal(QPoint(10, 10)));
    QCoreApplication::sendEvent(editor.viewport(), &contextEvent);
    timer.stop();
    QVERIFY(menuInspected);
    QVERIFY(actionTriggered);
    QVERIFY(editor.toPlainText().contains(QStringLiteral("\n|  |  |")));
}

void TestEditor::tableToolBarAndMainWindow()
{
    MainWindow window;
    window.resize(1180, 760);
    window.show();
    QCoreApplication::processEvents();

    TableToolBar* tableBar = window.findChild<TableToolBar*>(QStringLiteral("TableToolBar"));
    QVERIFY(tableBar != nullptr);
    QVERIFY(window.findChild<QToolBar*>(QStringLiteral("TableToolBar")) != nullptr);
    QCOMPARE(tableBar->toolButtonStyle(), Qt::ToolButtonIconOnly);

    const QList<TableCommand> commands = {
        TableCommand::InsertTable,       TableCommand::InsertRowAbove,
        TableCommand::InsertRowBelow,    TableCommand::DeleteRow,
        TableCommand::InsertColumnLeft,  TableCommand::InsertColumnRight,
        TableCommand::DeleteColumn,      TableCommand::AlignDefault,
        TableCommand::AlignLeft,         TableCommand::AlignCenter,
        TableCommand::AlignRight,        TableCommand::FormatTable};
    for (TableCommand command : commands) {
        QAction* action = tableBar->action(command);
        QVERIFY2(action != nullptr, qPrintable(QString::number(static_cast<int>(command))));
        QVERIFY(!action->text().isEmpty());
        QVERIFY(!action->toolTip().isEmpty());
        QVERIFY(!action->statusTip().isEmpty());
        QWidget* widget = tableBar->widgetForAction(action);
        auto* button = qobject_cast<QToolButton*>(widget);
        QVERIFY(button != nullptr);
        QVERIFY(!button->objectName().isEmpty());
        QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!button->toolTip().isEmpty());
    }
    QCOMPARE(tableBar->action(TableCommand::InsertTable)->shortcut(),
             QKeySequence(QStringLiteral("Ctrl+Alt+I")));
    QVERIFY(tableBar->action(TableCommand::InsertRowAbove)->isEnabled() == false);
    QVERIFY(tableBar->action(TableCommand::InsertTable)->isEnabled() == false);

    QMenuBar* appMenu = window.findChild<QMenuBar*>(QStringLiteral("AppMenuBar"));
    QVERIFY(appMenu != nullptr);
    QMenu* tableMenu = nullptr;
    for (QAction* action : appMenu->actions()) {
        if (action->text() == QStringLiteral("表格")) {
            tableMenu = action->menu();
            break;
        }
    }
    QVERIFY(tableMenu != nullptr);
    bool menuHasInsert = false;
    for (QAction* action : tableMenu->actions()) {
        if (action == tableBar->action(TableCommand::InsertTable)) {
            menuHasInsert = true;
            break;
        }
    }
    QVERIFY(menuHasInsert);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString tablePath = writeTempFile(dir, QStringLiteral("table.md"), QStringLiteral(
        "# 文档一\n\n"
        "| A | B |\n"
        "| --- | :---: |\n"
        "| 1 | 2 |\n"));
    const QString plainPath = writeTempFile(dir, QStringLiteral("plain.md"), QStringLiteral(
        "# 文档二\n\n普通文本\n"));
    QVERIFY(!tablePath.isEmpty());
    QVERIFY(!plainPath.isEmpty());

    window.openFiles({tablePath});
    QCoreApplication::processEvents();
    QTabWidget* tabs = findDocumentTabs(window);
    QVERIFY(tabs != nullptr);
    DocumentTab* tab1 = qobject_cast<DocumentTab*>(tabs->currentWidget());
    QVERIFY(tab1 != nullptr);
    QCOMPARE(tab1->filePath(), QFileInfo(tablePath).absoluteFilePath());
    QVERIFY(tableBar->editor() == tab1->editor());

    // 光标在非表格行：仅“插入表格”可用。
    QTextCursor nonTableCursor(tab1->editor()->document());
    nonTableCursor.setPosition(0);
    tab1->editor()->setTextCursor(nonTableCursor);
    QCoreApplication::processEvents();
    QVERIFY(tableBar->action(TableCommand::InsertTable)->isEnabled());
    QVERIFY(!tableBar->action(TableCommand::InsertRowAbove)->isEnabled());
    QVERIFY(!tableBar->action(TableCommand::DeleteRow)->isEnabled());
    QVERIFY(!tableBar->action(TableCommand::AlignLeft)->isEnabled());
    QVERIFY(!tableBar->action(TableCommand::FormatTable)->isEnabled());

    // 光标移入表格 B 列：表格相关命令启用，对齐按钮反映当前列对齐。
    const int bPos = tab1->editor()->toPlainText().indexOf(QStringLiteral("B"));
    QVERIFY(bPos > 0);
    QTextCursor tableCursor = tab1->editor()->textCursor();
    tableCursor.setPosition(bPos);
    tab1->editor()->setTextCursor(tableCursor);
    QCoreApplication::processEvents();
    QVERIFY(tableBar->action(TableCommand::InsertTable)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::InsertRowAbove)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::InsertRowBelow)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::DeleteRow)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::InsertColumnLeft)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::InsertColumnRight)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::DeleteColumn)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::FormatTable)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::AlignCenter)->isEnabled());
    QVERIFY(tableBar->action(TableCommand::AlignCenter)->isChecked());
    QVERIFY(!tableBar->action(TableCommand::AlignLeft)->isChecked());

    // 对齐操作更新分隔行并同步勾选状态。
    tableBar->action(TableCommand::AlignRight)->trigger();
    QCoreApplication::processEvents();
    QVERIFY(tab1->editor()->toPlainText().contains(QStringLiteral("| --- | ----: |")));
    QVERIFY(tableBar->action(TableCommand::AlignRight)->isChecked());
    QVERIFY(!tableBar->action(TableCommand::AlignCenter)->isChecked());

    // 插入/删除行效果。
    tableBar->action(TableCommand::InsertRowBelow)->trigger();
    QCoreApplication::processEvents();
    QVERIFY(tab1->editor()->toPlainText().contains(
        QStringLiteral("| --- | ----: |\n|  |  |\n| 1 | 2 |")));
    tableBar->action(TableCommand::DeleteRow)->trigger();
    QCoreApplication::processEvents();
    QVERIFY(!tab1->editor()->toPlainText().contains(QStringLiteral("|  |  |")));

    // 切换到普通文档标签：相关按钮禁用；切回后恢复。
    window.openFiles({plainPath});
    QCoreApplication::processEvents();
    DocumentTab* tab2 = qobject_cast<DocumentTab*>(tabs->currentWidget());
    QVERIFY(tab2 != nullptr);
    QVERIFY(tab2 != tab1);
    QCOMPARE(tab2->filePath(), QFileInfo(plainPath).absoluteFilePath());
    QVERIFY(tableBar->editor() == tab2->editor());
    QVERIFY(tableBar->action(TableCommand::InsertTable)->isEnabled());
    QVERIFY(!tableBar->action(TableCommand::InsertRowAbove)->isEnabled());

    tabs->setCurrentWidget(tab1);
    QCoreApplication::processEvents();
    QVERIFY(tableBar->editor() == tab1->editor());
    QVERIFY(tableBar->action(TableCommand::InsertRowAbove)->isEnabled());

    // 在普通文档中通过工具条插入表格。
    tabs->setCurrentWidget(tab2);
    QCoreApplication::processEvents();
    tab2->editor()->setPlainText(QStringLiteral("占位"));
    QTextCursor endCursor = tab2->editor()->textCursor();
    endCursor.movePosition(QTextCursor::End);
    tab2->editor()->setTextCursor(endCursor);
    QCoreApplication::processEvents();
    const QString tab1Text = tab1->editor()->toPlainText();
    tableBar->action(TableCommand::InsertTable)->trigger();
    QCoreApplication::processEvents();
    QVERIFY(tab2->editor()->toPlainText().contains(QStringLiteral("| 列 1 | 列 2 |")));
    QCOMPARE(tab1->editor()->toPlainText(), tab1Text);
    QVERIFY(tableBar->action(TableCommand::InsertRowAbove)->isEnabled());

    // 专注模式隐藏/恢复表格工具条。
    QAction* focusAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->text().contains(QStringLiteral("专注模式"))) {
            focusAction = action;
            break;
        }
    }
    QVERIFY(focusAction != nullptr);
    focusAction->trigger();
    QVERIFY(tableBar->isHidden());
    focusAction->trigger();
    QVERIFY(!tableBar->isHidden());
}

void TestEditor::tableToolBarScreenshots()
{
    if (!qEnvironmentVariableIsSet("QINGMO_EDITOR_SHOTS")) {
        return;
    }
    QDir().mkpath(QStringLiteral("/tmp/editor_shots"));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeTempFile(dir, QStringLiteral("shot.md"), QStringLiteral(
        "# 表格编辑工具条预览\n\n"
        "| 名称 | 数值 | 备注 |\n"
        "| :--- | :---: | ---: |\n"
        "| 甲 | 10 | 正常 |\n"
        "| 乙 | 20 | 待复核 |\n\n"
        "正文段落用于展示编辑器区域。\n"));

    MainWindow window;
    window.resize(1180, 760);
    window.openFiles({path});
    window.show();
    QCoreApplication::processEvents();
    DocumentTab* tab = window.findChild<DocumentTab*>();
    QVERIFY(tab != nullptr);
    const int pos = tab->editor()->toPlainText().indexOf(QStringLiteral("数值"));
    QTextCursor cursor = tab->editor()->textCursor();
    cursor.setPosition(pos);
    tab->editor()->setTextCursor(cursor);
    QCoreApplication::processEvents();
    QVERIFY(window.grab().save(QStringLiteral("/tmp/editor_shots/tabletoolbar_light.png")));

    QAction* darkAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->isCheckable() && action->data().toString() == QStringLiteral("tokyo")) {
            darkAction = action;
            break;
        }
    }
    if (darkAction) {
        darkAction->trigger();
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(QStringLiteral("/tmp/editor_shots/tabletoolbar_dark.png")));
    }
}

void TestEditor::wikiLinkCompleterInteraction()
{
    CodeEditor editor;
    editor.resize(560, 360);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    editor.setFocus();
    editor.setWikiLinkProvider([]() {
        return QStringList{QStringLiteral("Alpha"), QStringLiteral("Alpine"),
                           QStringLiteral("Beta"), QStringLiteral("中文笔记")};
    });
    QListWidget* popup = editor.findChild<QListWidget*>(QStringLiteral("WikiLinkCompleter"));
    QVERIFY(popup != nullptr);
    QCOMPARE(popup->objectName(), QStringLiteral("WikiLinkCompleter"));
    QVERIFY(!popup->isVisible());

    QTest::keyClicks(&editor, QStringLiteral("[["));
    QTRY_VERIFY_WITH_TIMEOUT(editor.isWikiLinkCompleterVisible(), 1000);
    QCOMPARE(popup->count(), 4);
    QCOMPARE(popup->item(0)->text(), QStringLiteral("Alpha"));
    QCOMPARE(popup->currentRow(), 0);

    // 前缀过滤（不区分大小写）+ 上下键 + Enter 接受
    QTest::keyClicks(&editor, QStringLiteral("Al"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->count() == 2, 1000);
    QCOMPARE(popup->item(0)->text(), QStringLiteral("Alpha"));
    QCOMPARE(popup->item(1)->text(), QStringLiteral("Alpine"));
    QTest::keyClick(&editor, Qt::Key_Down);
    QCOMPARE(popup->currentRow(), 1);
    QTest::keyClick(&editor, Qt::Key_Up);
    QCOMPARE(popup->currentRow(), 0);
    QTest::keyClick(&editor, Qt::Key_Down);
    QTest::keyClick(&editor, Qt::Key_Return);
    QCOMPARE(editor.toPlainText(), QStringLiteral("Alpine]]"));
    QVERIFY(!popup->isVisible());
    QCOMPARE(editor.textCursor().position(), editor.toPlainText().size());

    // IME composition 期间不弹；提交后按前缀过滤并支持 Tab 接受
    editor.clear();
    editor.setFocus();
    QTest::keyClicks(&editor, QStringLiteral("[["));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 1000);
    QInputMethodEvent preedit(QStringLiteral("中"), {});
    QCoreApplication::sendEvent(&editor, &preedit);
    QVERIFY(!popup->isVisible());
    QInputMethodEvent commit;
    commit.setCommitString(QStringLiteral("中"));
    QCoreApplication::sendEvent(&editor, &commit);
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 1000);
    QCOMPARE(popup->count(), 1);
    QCOMPARE(popup->item(0)->text(), QStringLiteral("中文笔记"));
    QTest::keyClick(&editor, Qt::Key_Tab);
    QCOMPARE(editor.toPlainText(), QStringLiteral("中文笔记]]"));
    QVERIFY(!popup->isVisible());

    // Esc 关闭且不改动文本
    editor.clear();
    editor.setFocus();
    QTest::keyClicks(&editor, QStringLiteral("[["));
    QTRY_VERIFY_WITH_TIMEOUT(popup->isVisible(), 1000);
    QTest::keyClick(&editor, Qt::Key_Escape);
    QVERIFY(!popup->isVisible());
    QCOMPARE(editor.toPlainText(), QStringLiteral("[["));

    // 已有完整 [[...]]（光标在内部或其后）不弹
    editor.setPlainText(QStringLiteral("[[Alpha]]"));
    QTextCursor cursor = editor.textCursor();
    cursor.movePosition(QTextCursor::End);
    editor.setTextCursor(cursor);
    editor.setFocus();
    QTest::keyClicks(&editor, QStringLiteral(" "));
    QTest::qWait(30);
    QVERIFY(!popup->isVisible());

    editor.setPlainText(QStringLiteral("[[Alpha]]"));
    cursor = editor.textCursor();
    cursor.setPosition(3);
    editor.setTextCursor(cursor);
    editor.setFocus();
    QTest::keyClick(&editor, Qt::Key_X);
    QTest::qWait(30);
    QVERIFY(!popup->isVisible());

    // 无候选 / 关闭开关时不弹
    editor.clear();
    editor.setWikiLinkProvider([]() { return QStringList(); });
    editor.setFocus();
    QTest::keyClicks(&editor, QStringLiteral("[["));
    QTest::qWait(30);
    QVERIFY(!popup->isVisible());

    editor.setWikiLinkProvider([]() { return QStringList{QStringLiteral("Alpha")}; });
    editor.setWikiLinkCompletionEnabled(false);
    editor.clear();
    editor.setFocus();
    QTest::keyClicks(&editor, QStringLiteral("[["));
    QTest::qWait(30);
    QVERIFY(!popup->isVisible());
    editor.setWikiLinkCompletionEnabled(true);
}

QTEST_MAIN(TestEditor)
#include "test_editor.moc"
