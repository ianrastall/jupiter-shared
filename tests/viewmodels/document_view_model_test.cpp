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

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    return Catch::Session().run(argc, argv);
}
