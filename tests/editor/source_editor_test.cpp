#include <jupiter/document_tabs.hpp>
#include <jupiter/document_view_model.hpp>
#include <jupiter/find_bar.hpp>
#include <jupiter/message_strip.hpp>
#include <jupiter/source_editor.hpp>
#include <jupiter/workspace_view_model.hpp>

#include <ILexer.h>
#include <Lexilla.h>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QInputMethodEvent>
#include <QCheckBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cstdio>
#include <random>

namespace {

using jupiter::DocumentViewModel;
using jupiter::SourceEditor;

void writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(bytes);
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

// An editor shown and focused, bound to a fresh document.
struct Fixture {
    DocumentViewModel document;
    SourceEditor editor;

    Fixture()
    {
        editor.resize(800, 600);
        editor.setDocument(&document);
        editor.show();
        editor.activateWindow();
        editor.setFocus();
        QCoreApplication::processEvents();
    }

    void open(const QString& path)
    {
        QSignalSpy opened(&document, &DocumentViewModel::opened);
        document.open(path);
        REQUIRE(opened.wait(30000));
    }

    // Key events carrying text, one character (or surrogate pair) at a time. QTest::keyClicks
    // accepts only ASCII.
    void type(const QString& text)
    {
        for (qsizetype i = 0; i < text.size();) {
            const qsizetype width = text.at(i).isHighSurrogate() ? 2 : 1;
            const QString piece = text.mid(i, width);
            QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, piece);
            QApplication::sendEvent(&editor, &press);
            QKeyEvent release(QEvent::KeyRelease, 0, Qt::NoModifier, piece);
            QApplication::sendEvent(&editor, &release);
            i += width;
        }
    }
    void key(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) { QTest::keyClick(&editor, key, modifiers); }

    [[nodiscard]] bool inStep() const { return editor.editorText() == document.text(); }
};

void compose(SourceEditor& editor, const QString& preedit, const QString& commit = {})
{
    QInputMethodEvent event(preedit, {});
    if (!commit.isEmpty())
        event.setCommitString(commit);
    QApplication::sendEvent(&editor, &event);
}

} // namespace

TEST_CASE("Typing reaches the session; undo and redo come back from it", "[editor]")
{
    Fixture f;
    f.type(QStringLiteral("hello big world"));
    CHECK(f.document.text() == QByteArray("hello big world"));
    CHECK(f.inStep());
    CHECK(f.document.isDirty());

    f.key(Qt::Key_Z, Qt::ControlModifier);
    CHECK(f.document.text() == QByteArray("hello big "));
    CHECK(f.inStep());
    f.editor.undo();
    CHECK(f.editor.editorText() == QByteArray("hello "));
    f.key(Qt::Key_Y, Qt::ControlModifier);
    CHECK(f.editor.editorText() == QByteArray("hello big "));
    CHECK(f.inStep());
    CHECK(f.editor.caretColumn() == 11);
}

TEST_CASE("Typing over a selection is one undo step", "[editor]")
{
    Fixture f;
    f.type(QStringLiteral("old"));
    f.document.breakTyping();
    f.editor.selectAll();
    f.type(QStringLiteral("new"));
    CHECK(f.document.text() == QByteArray("new"));
    f.editor.undo();
    CHECK(f.editor.editorText() == QByteArray("old"));
    CHECK(f.inStep());
}

TEST_CASE("Backspace Delete and the selection commands stay in step", "[editor]")
{
    Fixture f;
    f.type(QStringLiteral("abcdef"));
    f.key(Qt::Key_Backspace);
    f.key(Qt::Key_Home);
    f.key(Qt::Key_Delete);
    CHECK(f.document.text() == QByteArray("bcde"));
    f.key(Qt::Key_Right, Qt::ShiftModifier);
    CHECK(f.editor.hasSelection());
    f.editor.deleteSelection();
    CHECK(f.document.text() == QByteArray("cde"));
    CHECK(f.inStep());
}

TEST_CASE("Enter inserts the document's own line break", "[editor]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("lf.txt"));
    writeFile(path, "a\nb\n");
    Fixture f;
    f.open(path);
    CHECK(f.editor.editorText() == QByteArray("a\nb\n"));
    f.key(Qt::Key_End);
    f.key(Qt::Key_Return);
    CHECK(f.document.text() == QByteArray("a\n\nb\n"));
    CHECK(f.inStep());
}

TEST_CASE("Input-method composition is reported once, as its result", "[editor]")
{
    Fixture f;
    f.type(QStringLiteral("x "));
    compose(f.editor, QStringLiteral("k"));
    compose(f.editor, QStringLiteral("か"));
    CHECK(f.document.text() == QByteArray("x "));
    compose(f.editor, {}, QStringLiteral("科学"));
    CHECK(f.document.text() == QStringLiteral("x 科学").toUtf8());
    CHECK(f.inStep());
    f.editor.undo();
    CHECK(f.editor.editorText() == QByteArray("x "));
    CHECK(f.inStep());
}

TEST_CASE("Saving writes what was typed", "[editor]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("typed.txt"));
    Fixture f;
    f.type(QStringLiteral("café"));
    QSignalSpy saved(&f.document, &DocumentViewModel::saved);
    f.document.saveAs(path);
    REQUIRE(saved.wait(5000));
    CHECK(readFile(path) == QStringLiteral("café").toUtf8());
    CHECK_FALSE(f.document.isDirty());
    f.type(QStringLiteral("!"));
    CHECK(f.document.isDirty());
    f.editor.undo();
    CHECK_FALSE(f.document.isDirty());
}

TEST_CASE("Random editing keeps the editor and the session in step", "[editor]")
{
    Fixture f;
    std::mt19937 random(20261210);
    const QString pieces[] = {QStringLiteral("a"), QStringLiteral("word "), QStringLiteral("é"),
                              QStringLiteral("€"), QStringLiteral("\U0001F600"), QStringLiteral("\t")};
    const Qt::Key moves[] = {Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down, Qt::Key_Home, Qt::Key_End};
    int checked = 0;
    for (int i = 0; i < 1500; ++i) {
        switch (random() % 9) {
        case 0:
        case 1:
        case 2:
            f.type(pieces[random() % std::size(pieces)]);
            break;
        case 3:
            f.key(Qt::Key_Return);
            break;
        case 4:
            f.key(random() % 2 ? Qt::Key_Backspace : Qt::Key_Delete);
            break;
        case 5:
            f.key(moves[random() % std::size(moves)], random() % 3 == 0 ? Qt::ShiftModifier : Qt::NoModifier);
            break;
        case 6:
            f.key(Qt::Key_Z, Qt::ControlModifier);
            break;
        case 7:
            f.key(Qt::Key_Y, Qt::ControlModifier);
            break;
        case 8:
            compose(f.editor, QStringLiteral("k"));
            compose(f.editor, {}, QStringLiteral("か"));
            break;
        }
        QCoreApplication::processEvents();
        if (!f.inStep()) {
            FAIL("Out of step after operation " << i);
        }
        ++checked;
    }
    CHECK(checked == 1500);
    while (f.document.canUndo())
        f.editor.undo();
    CHECK(f.editor.editorText().isEmpty());
    CHECK(f.inStep());
}

TEST_CASE("A 5 MB single line opens and edits", "[editor]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("long.txt"));
    writeFile(path, QByteArray(5 * 1024 * 1024, 'x'));
    Fixture f;
    f.open(path);
    CHECK(f.editor.editorText().size() == 5 * 1024 * 1024);
    f.key(Qt::Key_End, Qt::ControlModifier);
    f.type(QStringLiteral("!"));
    CHECK(f.document.text().endsWith("x!"));
    CHECK(f.inStep());
}

TEST_CASE("Lexilla is built in", "[editor]")
{
    Scintilla::ILexer5* lexer = CreateLexer("cpp");
    REQUIRE(lexer != nullptr);
    lexer->Release();
    CHECK(GetLexerCount() > 100);
}

// Release timings for HANDOFF.md: editor_tests "[measure]"
TEST_CASE("Measure opening and typing", "[.measure]")
{
    QTemporaryDir dir;
    QByteArray lines;
    for (int i = 0; lines.size() < 100 * 1024 * 1024; ++i)
        lines += QByteArray("Line ") + QByteArray::number(i) + " of a large text file, with some words to fill it out.\r\n";
    const struct {
        const char* name;
        QByteArray bytes;
    } corpus[] = {{"5 MB single line", QByteArray(5 * 1024 * 1024, 'x')}, {"100 MB, 1.3M CRLF lines", lines}};

    for (const auto& file : corpus) {
        const QString path = dir.filePath(QString::fromLatin1(file.name).replace(u' ', u'_'));
        writeFile(path, file.bytes);
        Fixture f;
        QElapsedTimer timer;
        timer.start();
        QSignalSpy reset(&f.document, &DocumentViewModel::reset);
        QSignalSpy opened(&f.document, &DocumentViewModel::opened);
        f.document.open(path);
        REQUIRE(opened.wait(60000));
        const qint64 shown = timer.elapsed();
        QCoreApplication::processEvents();
        const qint64 painted = timer.elapsed();

        f.key(Qt::Key_End, Qt::ControlModifier);
        timer.restart();
        for (int i = 0; i < 200; ++i)
            f.type(QStringLiteral("a"));
        const double perKey = static_cast<double>(timer.nsecsElapsed()) / 200.0 / 1000.0;

        timer.restart();
        QSignalSpy saved(&f.document, &DocumentViewModel::saved);
        f.document.save();
        REQUIRE(saved.wait(60000));
        const qint64 savedIn = timer.elapsed();
        CHECK(f.inStep());
        std::printf("%s: open and load %lld ms, first events %lld ms, keystroke %.1f us, save %lld ms\n", file.name,
                    static_cast<long long>(shown), static_cast<long long>(painted), perKey,
                    static_cast<long long>(savedIn));
    }
}

namespace {

using jupiter::core::Range;

void waitForSearch(DocumentViewModel& document)
{
    QSignalSpy changed(&document, &DocumentViewModel::searchChanged);
    while (!document.isSearchCurrent())
        REQUIRE(changed.wait(5000));
    QCoreApplication::processEvents();
}

template <typename T>
T* childNamed(QWidget& parent, const QString& name)
{
    T* found = nullptr;
    for (T* child : parent.findChildren<T*>()) {
        if (child->accessibleName() == name || child->property("text").toString().remove(QLatin1Char('&')) == name)
            found = child;
    }
    REQUIRE(found != nullptr);
    return found;
}

} // namespace

TEST_CASE("The find bar selects as you type, steps, wraps and replaces", "[editor][find]")
{
    Fixture f;
    f.type(QStringLiteral("one two one three one"));
    f.editor.goToLine(1);
    jupiter::FindBar bar;
    bar.setEditor(&f.editor);
    bar.showFind();
    auto* field = childNamed<QLineEdit>(bar, QStringLiteral("Find"));
    QTest::keyClicks(field, QStringLiteral("one"));
    waitForSearch(f.document);
    CHECK(f.editor.selection() == Range{0, 3});
    CHECK(bar.countText() == QStringLiteral("1 of 3"));

    bar.findNext();
    CHECK(f.editor.selection() == Range{8, 11});
    CHECK(bar.countText() == QStringLiteral("2 of 3"));
    bar.findNext();
    QSignalSpy message(&bar, &jupiter::FindBar::message);
    bar.findNext();
    CHECK(f.editor.selection() == Range{0, 3});
    REQUIRE(message.count() == 1);
    CHECK(message.first().at(0).toString() == QStringLiteral("Continued from the start"));
    bar.findPrevious();
    CHECK(f.editor.selection() == Range{18, 21});

    bar.showReplace();
    childNamed<QLineEdit>(bar, QStringLiteral("Replace with"))->setText(QStringLiteral("1"));
    bar.replaceOne();
    waitForSearch(f.document);
    CHECK(f.document.text() == QByteArray("one two one three 1"));
    CHECK(f.editor.selection() == Range{0, 3});
    CHECK(f.inStep());

    bar.replaceAll();
    REQUIRE(message.wait(5000));
    CHECK(message.last().at(0).toString() == QStringLiteral("Replaced 2 matches"));
    CHECK(f.document.text() == QByteArray("1 two 1 three 1"));
    CHECK(f.inStep());
    f.editor.undo();
    CHECK(f.document.text() == QByteArray("one two one three 1"));
    CHECK(f.inStep());

    childNamed<QCheckBox>(bar, QStringLiteral("Regular expression"))->setChecked(true);
    field->setText({});
    QTest::keyClicks(field, QStringLiteral("("));
    waitForSearch(f.document);
    CHECK(bar.countText() == QStringLiteral("Not a valid pattern"));

    bar.close();
    CHECK(bar.isHidden());
    CHECK(f.document.searchQuery().pattern.empty());
}

TEST_CASE("Document tabs follow the workspace and report changes on disk", "[editor][tabs]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("file.txt"));
    writeFile(path, "first\n");
    jupiter::WorkspaceViewModel workspace;
    jupiter::DocumentTabs tabs(&workspace);
    tabs.resize(800, 600);
    tabs.show();
    QCoreApplication::processEvents();
    REQUIRE(tabs.count() == 1);
    CHECK(tabs.tabText(0) == QStringLiteral("Untitled"));

    DocumentViewModel* document = workspace.open(path);
    QSignalSpy opened(document, &DocumentViewModel::opened);
    REQUIRE(opened.wait(5000));
    CHECK(tabs.count() == 1);
    CHECK(tabs.tabText(0) == QStringLiteral("file.txt"));
    CHECK(tabs.editor(0)->editorText() == QByteArray("first\n"));

    workspace.newDocument();
    CHECK(tabs.count() == 2);
    CHECK(tabs.currentIndex() == 1);
    tabs.setWordWrap(true);
    CHECK(tabs.editor(0)->wordWrap());
    CHECK(tabs.editor(1)->wordWrap());
    tabs.setCurrentIndex(0);
    CHECK(workspace.currentIndex() == 0);

    QTest::keyClicks(tabs.editor(0), QStringLiteral("mine "));
    CHECK(document->text() == QByteArray("mine first\n"));
    CHECK(tabs.tabText(0) == QStringLiteral("*file.txt"));

    writeFile(path, "changed elsewhere\n");
    document->checkDisk();
    jupiter::MessageStrip* strip = tabs.strip(0);
    REQUIRE_FALSE(strip->isHidden());
    CHECK(strip->title() == QStringLiteral("file.txt changed on disk"));
    QSignalSpy reloaded(document, &DocumentViewModel::reloaded);
    childNamed<QPushButton>(*strip, QStringLiteral("Reload"))->click();
    REQUIRE(reloaded.wait(5000));
    CHECK(strip->isHidden());
    CHECK(tabs.editor(0)->editorText() == QByteArray("changed elsewhere\n"));
    CHECK(tabs.tabText(0) == QStringLiteral("file.txt"));
    tabs.editor(0)->undo();
    CHECK(tabs.editor(0)->editorText() == QByteArray("mine first\n"));

    QSignalSpy close(&tabs, &jupiter::DocumentTabs::closeRequested);
    emit tabs.tabCloseRequested(1);
    CHECK(close.count() == 1);
    workspace.close(1);
    CHECK(tabs.count() == 1);
    CHECK(tabs.currentEditor() == tabs.editor(0));
}

TEST_CASE("Measure search, replace, conversion and reload", "[.measure]")
{
    QTemporaryDir dir;
    QByteArray lines;
    for (int i = 0; lines.size() < 100 * 1024 * 1024; ++i)
        lines += QByteArray("Line ") + QByteArray::number(i) + " of a large text file, with some words to fill it out.\r\n";
    const QString path = dir.filePath(QStringLiteral("large.txt"));
    writeFile(path, lines);
    Fixture f;
    f.open(path);
    QCoreApplication::processEvents();
    QElapsedTimer timer;

    const auto timeSearch = [&](const jupiter::core::Query& query) {
        timer.restart();
        f.document.setSearch(query);
        waitForSearch(f.document);
        std::printf("search \"%s\"%s: %zu matches%s in %lld ms\n", query.pattern.c_str(), query.regex ? " (regex)" : "",
                    f.document.searchMatches().size(), f.document.searchTruncated() ? " (limit)" : "",
                    static_cast<long long>(timer.elapsed()));
    };
    timeSearch({"Line 1234567 ", false, true, false});
    timeSearch({"words", false, false, true});
    timeSearch({R"(Line \d+99 of)", true, true, false});
    f.document.clearSearch();

    timer.restart();
    QSignalSpy replaced(&f.document, &DocumentViewModel::replacedAll);
    f.document.replaceAll({"words", false, true, false}, QStringLiteral("terms"));
    REQUIRE(replaced.wait(60000));
    std::printf("replace all: %d replacements in %lld ms\n", replaced.first().at(0).toInt(),
                static_cast<long long>(timer.elapsed()));
    CHECK(f.inStep());

    timer.restart();
    REQUIRE(f.document.convertLineEndings(jupiter::core::LineEnding::Lf));
    std::printf("convert to LF: %lld ms\n", static_cast<long long>(timer.elapsed()));
    CHECK(f.inStep());

    timer.restart();
    f.editor.undo();
    f.editor.undo();
    std::printf("undo both: %lld ms\n", static_cast<long long>(timer.elapsed()));
    CHECK(f.inStep());

    writeFile(path, lines + "One more line.\r\n");
    timer.restart();
    QSignalSpy reloaded(&f.document, &DocumentViewModel::reloaded);
    f.document.reload();
    REQUIRE(reloaded.wait(60000));
    std::printf("reload after an append: %lld ms\n", static_cast<long long>(timer.elapsed()));
    CHECK(f.inStep());
}

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
