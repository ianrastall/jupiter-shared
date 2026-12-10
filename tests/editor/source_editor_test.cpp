#include <jupiter/document_view_model.hpp>
#include <jupiter/source_editor.hpp>

#include <ILexer.h>
#include <Lexilla.h>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QInputMethodEvent>
#include <QKeyEvent>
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

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
