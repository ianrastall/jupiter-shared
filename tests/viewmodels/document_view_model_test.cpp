#include <jupiter/document_view_model.hpp>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <vector>

namespace {

using jupiter::DocumentViewModel;
using jupiter::core::Edit;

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

} // namespace

TEST_CASE("A new document is empty, clean and untitled", "[viewmodels]")
{
    DocumentViewModel document;
    CHECK(document.text().isEmpty());
    CHECK(document.displayName() == QStringLiteral("Untitled"));
    CHECK_FALSE(document.isDirty());
    CHECK_FALSE(document.canUndo());
    CHECK(document.encodingLabel() == QStringLiteral("UTF-8"));
    CHECK(document.lineEndingsLabel() == QStringLiteral("None"));
}

TEST_CASE("Opening reads on the pool, then resets the editor", "[viewmodels]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("notes.txt"));
    writeFile(path, QByteArray("\xEF\xBB\xBF" "one\ntwo\n"));

    DocumentViewModel document;
    QSignalSpy reset(&document, &DocumentViewModel::reset);
    QSignalSpy opened(&document, &DocumentViewModel::opened);
    QSignalSpy busy(&document, &DocumentViewModel::busyChanged);
    document.open(path);
    CHECK(document.isBusy());
    REQUIRE(opened.wait(5000));
    CHECK(reset.count() == 1);
    CHECK_FALSE(document.isBusy());
    CHECK(busy.count() == 2);
    CHECK(document.text() == QByteArray("one\ntwo\n"));
    CHECK(document.path() == path);
    CHECK(document.displayName() == QStringLiteral("notes.txt"));
    CHECK(document.encodingLabel() == QStringLiteral("UTF-8 with BOM"));
    CHECK(document.lineEndingsLabel() == QStringLiteral("LF"));
    CHECK(document.newLine() == jupiter::core::LineEnding::Lf);
}

TEST_CASE("A failed open keeps the document and says why", "[viewmodels]")
{
    DocumentViewModel document;
    const std::vector<Edit> typed{{0, 0, "kept"}};
    REQUIRE(document.applyUserEdits(typed));
    QSignalSpy failed(&document, &DocumentViewModel::failed);
    document.open(QStringLiteral("Z:/no such folder/missing.txt"));
    REQUIRE(failed.wait(5000));
    CHECK(failed.first().at(0).toString() == QStringLiteral("Could not open missing.txt"));
    CHECK_FALSE(failed.first().at(1).toString().isEmpty());
    CHECK(document.text() == QByteArray("kept"));
    CHECK_FALSE(document.isBusy());
}

TEST_CASE("User edits make it dirty; undo returns edits for the editor", "[viewmodels]")
{
    DocumentViewModel document;
    QSignalSpy dirty(&document, &DocumentViewModel::dirtyChanged);
    QSignalSpy edits(&document, &DocumentViewModel::editsReady);
    const std::vector<Edit> typed{{0, 0, "a"}};
    REQUIRE(document.applyUserEdits(typed));
    CHECK(document.isDirty());
    CHECK(document.canUndo());
    CHECK(dirty.count() == 1);

    document.undo();
    REQUIRE(edits.count() == 1);
    const auto undone = edits.first().at(0).value<std::vector<Edit>>();
    REQUIRE(undone.size() == 1);
    CHECK(undone.front() == Edit{0, 1, ""});
    CHECK_FALSE(document.isDirty());
    CHECK(document.canRedo());
    CHECK(dirty.count() == 2);
}

TEST_CASE("Edits the session refuses ask the editor to reload", "[viewmodels]")
{
    DocumentViewModel document;
    QSignalSpy desynchronized(&document, &DocumentViewModel::desynchronized);
    const std::vector<Edit> outside{{9, 0, "x"}};
    CHECK_FALSE(document.applyUserEdits(outside));
    CHECK(desynchronized.count() == 1);
    CHECK(document.text().isEmpty());
}

TEST_CASE("Save as writes on the pool and marks the document saved", "[viewmodels]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("out.txt"));
    DocumentViewModel document;
    QSignalSpy failed(&document, &DocumentViewModel::failed);
    document.save();
    CHECK(failed.count() == 1);

    const std::vector<Edit> typed{{0, 0, "line\r\n"}};
    REQUIRE(document.applyUserEdits(typed));
    QSignalSpy saved(&document, &DocumentViewModel::saved);
    QSignalSpy pathChanged(&document, &DocumentViewModel::pathChanged);
    document.saveAs(path, jupiter::core::Encoding::Utf8Bom);
    CHECK(document.isSaving());
    REQUIRE(saved.wait(5000));
    CHECK(readFile(path) == QByteArray("\xEF\xBB\xBF" "line\r\n"));
    CHECK_FALSE(document.isDirty());
    CHECK(document.path() == path);
    CHECK(pathChanged.count() == 1);
    CHECK(document.encodingLabel() == QStringLiteral("UTF-8 with BOM"));
    CHECK(document.lineEndingsLabel() == QStringLiteral("CRLF"));
}

namespace {

jupiter::core::Query plain(const char* pattern)
{
    return {pattern, false, true, false};
}

// Opens `path` and waits for it.
void openAndWait(DocumentViewModel& document, const QString& path)
{
    QSignalSpy opened(&document, &DocumentViewModel::opened);
    document.open(path);
    REQUIRE(opened.wait(5000));
}

// Waits until the document's search describes its current text.
void waitForSearch(DocumentViewModel& document)
{
    QSignalSpy changed(&document, &DocumentViewModel::searchChanged);
    while (!document.isSearchCurrent())
        REQUIRE(changed.wait(5000));
}

} // namespace

TEST_CASE("Search finds every match and follows edits", "[viewmodels][find]")
{
    DocumentViewModel document;
    REQUIRE(document.applyUserEdits(std::vector<Edit>{{0, 0, "one two one"}}));
    document.setSearch(plain("one"));
    waitForSearch(document);
    using Range = jupiter::core::Range;
    CHECK(document.searchMatches() == std::vector<Range>{{0, 3}, {8, 11}});

    REQUIRE(document.applyUserEdits(std::vector<Edit>{{0, 0, "one "}}));
    CHECK_FALSE(document.isSearchCurrent());
    waitForSearch(document);
    CHECK(document.searchMatches().size() == 3);

    document.setSearch({"(", true, false, false});
    waitForSearch(document);
    CHECK(document.searchMatches().empty());
    CHECK(document.searchError().contains(QStringLiteral("not a valid regular expression")));

    document.clearSearch();
    CHECK(document.searchMatches().empty());
    CHECK(document.searchError().isEmpty());
}

TEST_CASE("Replace one checks the match; Replace all is one undo step", "[viewmodels][find]")
{
    DocumentViewModel document;
    REQUIRE(document.applyUserEdits(std::vector<Edit>{{0, 0, "a1 b2 c3"}}));
    const jupiter::core::Query digits{R"((\w)(\d))", true, true, false};
    QSignalSpy failed(&document, &DocumentViewModel::failed);
    CHECK_FALSE(document.replaceMatch(digits, QStringLiteral("x"), 1, 3));
    CHECK(failed.isEmpty());
    CHECK(document.replaceMatch(digits, QStringLiteral("$2$1"), 0, 2));
    CHECK(document.text() == QByteArray("1a b2 c3"));

    QSignalSpy replaced(&document, &DocumentViewModel::replacedAll);
    QSignalSpy edits(&document, &DocumentViewModel::editsReady);
    document.replaceAll(digits, QStringLiteral("$2$1"));
    REQUIRE(replaced.wait(5000));
    CHECK(replaced.first().at(0).toInt() == 2);
    CHECK_FALSE(edits.first().at(1).toBool());
    CHECK(document.text() == QByteArray("1a 2b 3c"));
    document.undo();
    CHECK(document.text() == QByteArray("1a b2 c3"));
}

TEST_CASE("A file changed on disk reloads when clean and asks when dirty", "[viewmodels][disk]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("watched.txt"));
    writeFile(path, "first\n");
    DocumentViewModel document;
    openAndWait(document, path);

    SECTION("clean: reloaded at once, through the file watcher")
    {
        QSignalSpy reloaded(&document, &DocumentViewModel::reloaded);
        writeFile(path, "second version\n");
        REQUIRE(reloaded.wait(5000));
        CHECK(document.text() == QByteArray("second version\n"));
        CHECK_FALSE(document.isDirty());
        CHECK(document.canUndo());
        CHECK(document.diskState() == jupiter::core::DiskState::Unchanged);
    }

    SECTION("dirty: reported, then reloaded on request; Undo brings the user's text back")
    {
        REQUIRE(document.applyUserEdits(std::vector<Edit>{{0, 0, "mine "}}));
        QSignalSpy state(&document, &DocumentViewModel::diskStateChanged);
        writeFile(path, "theirs\n");
        document.checkDisk();
        REQUIRE(state.count() == 1);
        CHECK(document.diskState() == jupiter::core::DiskState::Changed);

        QSignalSpy reloaded(&document, &DocumentViewModel::reloaded);
        document.reload();
        REQUIRE(reloaded.wait(5000));
        CHECK(document.text() == QByteArray("theirs\n"));
        CHECK_FALSE(document.isDirty());
        CHECK(document.diskState() == jupiter::core::DiskState::Unchanged);
        document.undo();
        CHECK(document.text() == QByteArray("mine first\n"));
        CHECK(document.isDirty());
    }

    SECTION("dirty: Keep my version stops reporting that change")
    {
        REQUIRE(document.applyUserEdits(std::vector<Edit>{{0, 0, "mine "}}));
        writeFile(path, "theirs\n");
        document.checkDisk();
        REQUIRE(document.diskState() == jupiter::core::DiskState::Changed);
        document.keepCurrent();
        CHECK(document.diskState() == jupiter::core::DiskState::Unchanged);
        document.checkDisk();
        CHECK(document.diskState() == jupiter::core::DiskState::Unchanged);
        CHECK(document.text() == QByteArray("mine first\n"));
    }

    SECTION("removed: reported once, and kept quietly once acknowledged")
    {
        REQUIRE(QFile::remove(path));
        document.checkDisk();
        CHECK(document.diskState() == jupiter::core::DiskState::Missing);
        document.keepCurrent();
        CHECK(document.diskState() == jupiter::core::DiskState::Unchanged);
        document.checkDisk();
        CHECK(document.diskState() == jupiter::core::DiskState::Unchanged);
    }
}

TEST_CASE("Reopen with encoding reinterprets the file", "[viewmodels][disk]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("latin.txt"));
    writeFile(path, "caf\xC3\xA9");
    DocumentViewModel document;
    openAndWait(document, path);
    CHECK(document.encodingLabel() == QStringLiteral("UTF-8"));
    QSignalSpy encoding(&document, &DocumentViewModel::encodingChanged);
    QSignalSpy reloaded(&document, &DocumentViewModel::reloaded);
    document.reload(jupiter::core::Encoding::Windows1252);
    REQUIRE(reloaded.wait(5000));
    CHECK(encoding.count() == 1);
    CHECK(document.encodingLabel() == QStringLiteral("Windows-1252"));
    CHECK(document.text() == QByteArray("caf\xC3\x83\xC2\xA9"));
    CHECK_FALSE(document.isDirty());
}

TEST_CASE("Converting line endings is one step and updates the label", "[viewmodels]")
{
    DocumentViewModel document;
    REQUIRE(document.applyUserEdits(std::vector<Edit>{{0, 0, "a\r\nb\nc"}}));
    QSignalSpy endings(&document, &DocumentViewModel::lineEndingsChanged);
    REQUIRE(document.convertLineEndings(jupiter::core::LineEnding::Lf));
    CHECK(document.text() == QByteArray("a\nb\nc"));
    CHECK(document.lineEndingsLabel() == QStringLiteral("LF"));
    CHECK(document.newLine() == jupiter::core::LineEnding::Lf);
    CHECK(endings.count() == 1);
    document.undo();
    CHECK(document.text() == QByteArray("a\r\nb\nc"));
}

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    // RecentFiles keeps its list in the settings of this test program, not of an app.
    QCoreApplication::setOrganizationName(QStringLiteral("Titania"));
    QCoreApplication::setApplicationName(QStringLiteral("JupiterSharedTests"));
    return Catch::Session().run(argc, argv);
}
