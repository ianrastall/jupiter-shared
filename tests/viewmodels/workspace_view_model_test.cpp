#include <jupiter/document_view_model.hpp>
#include <jupiter/recent_files.hpp>
#include <jupiter/workspace_view_model.hpp>

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <vector>

namespace {

using jupiter::DocumentViewModel;
using jupiter::RecentFiles;
using jupiter::WorkspaceViewModel;

QString makeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& bytes)
{
    const QString path = dir.filePath(name);
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(bytes);
    return path;
}

void waitOpened(DocumentViewModel* document)
{
    QSignalSpy opened(document, &DocumentViewModel::opened);
    REQUIRE(opened.wait(5000));
}

} // namespace

TEST_CASE("A workspace starts with one untouched document", "[workspace]")
{
    WorkspaceViewModel workspace;
    REQUIRE(workspace.count() == 1);
    CHECK(workspace.currentIndex() == 0);
    CHECK(workspace.current()->isUntouched());
    CHECK(workspace.dirtyDocuments().isEmpty());
}

TEST_CASE("Opening fills an untouched document, then adds tabs, and switches to open files", "[workspace]")
{
    QTemporaryDir dir;
    const QString a = makeFile(dir, QStringLiteral("a.txt"), "alpha");
    const QString b = makeFile(dir, QStringLiteral("b.txt"), "beta");
    WorkspaceViewModel workspace;
    QSignalSpy added(&workspace, &WorkspaceViewModel::documentAdded);

    DocumentViewModel* first = workspace.open(a);
    CHECK(first == workspace.document(0));
    waitOpened(first);
    CHECK(added.isEmpty());
    CHECK(workspace.count() == 1);

    DocumentViewModel* second = workspace.open(b);
    CHECK(added.count() == 1);
    CHECK(workspace.count() == 2);
    CHECK(workspace.currentIndex() == 1);
    // Asked again before it is read: still the same document.
    CHECK(workspace.open(b) == second);
    waitOpened(second);

    CHECK(workspace.open(QDir::toNativeSeparators(a).toUpper()) == first);
    CHECK(workspace.currentIndex() == 0);
    CHECK(workspace.count() == 2);
}

TEST_CASE("A file that cannot be read leaves no tab behind", "[workspace]")
{
    WorkspaceViewModel workspace;
    workspace.current()->applyUserEdits(std::vector<jupiter::core::Edit>{{0, 0, "typed"}});
    DocumentViewModel* failing = workspace.open(QStringLiteral("Z:/missing/none.txt"));
    REQUIRE(workspace.count() == 2);
    QSignalSpy removed(&workspace, &WorkspaceViewModel::documentRemoved);
    QSignalSpy failed(failing, &DocumentViewModel::openFailed);
    REQUIRE(failed.wait(5000));
    CHECK(removed.count() == 1);
    CHECK(workspace.count() == 1);
    CHECK(workspace.current()->text() == QByteArray("typed"));
}

TEST_CASE("Closing moves to the neighbour and never leaves the workspace empty", "[workspace]")
{
    WorkspaceViewModel workspace;
    DocumentViewModel* one = workspace.current();
    DocumentViewModel* two = workspace.newDocument();
    DocumentViewModel* three = workspace.newDocument();
    REQUIRE(workspace.currentIndex() == 2);

    workspace.setCurrentIndex(1);
    workspace.close(1);
    CHECK(workspace.count() == 2);
    CHECK(workspace.current() == three);
    workspace.close(0);
    CHECK(workspace.current() == three);
    CHECK(workspace.currentIndex() == 0);

    QSignalSpy added(&workspace, &WorkspaceViewModel::documentAdded);
    workspace.close(0);
    CHECK(workspace.count() == 1);
    CHECK(added.count() == 1);
    CHECK(workspace.current()->isUntouched());
    CHECK(workspace.current() != three);
    (void)one;
    (void)two;
}

TEST_CASE("Moving a document keeps the current one current", "[workspace]")
{
    WorkspaceViewModel workspace;
    DocumentViewModel* one = workspace.current();
    workspace.newDocument();
    DocumentViewModel* three = workspace.newDocument();
    workspace.setCurrentIndex(0);
    workspace.move(0, 2);
    CHECK(workspace.document(2) == one);
    CHECK(workspace.current() == one);
    CHECK(workspace.currentIndex() == 2);
    CHECK(workspace.document(1) == three);
}

TEST_CASE("Recent files keep ten, newest first, and drop files that are gone", "[workspace]")
{
    QSettings().remove(QStringLiteral("documents/recentFiles"));
    QTemporaryDir dir;
    RecentFiles recent;
    for (int i = 0; i < 12; ++i)
        recent.add(dir.filePath(QStringLiteral("f%1.txt").arg(i)));
    REQUIRE(recent.files().size() == RecentFiles::limit);
    CHECK(recent.files().front().endsWith(QStringLiteral("f11.txt")));
    recent.add(dir.filePath(QStringLiteral("F5.TXT")));
    CHECK(recent.files().front().endsWith(QStringLiteral("F5.TXT")));
    CHECK(recent.files().size() == RecentFiles::limit);
    CHECK(RecentFiles().files() == recent.files());

    recent.clear();
    WorkspaceViewModel workspace;
    workspace.setRecentFiles(&recent);
    const QString a = makeFile(dir, QStringLiteral("a.txt"), "a");
    waitOpened(workspace.open(a));
    CHECK(recent.files() == QStringList{QDir::toNativeSeparators(a)});

    recent.add(dir.filePath(QStringLiteral("gone.txt")));
    DocumentViewModel* gone = workspace.open(dir.filePath(QStringLiteral("gone.txt")));
    QSignalSpy failed(gone, &DocumentViewModel::openFailed);
    REQUIRE(failed.wait(5000));
    CHECK(recent.files() == QStringList{QDir::toNativeSeparators(a)});
    recent.clear();
}
