#pragma once

// The documents open in one window, in tab order, and which one is current. There is always at
// least one: closing the last leaves a new, empty document. Opening a file that is already open
// switches to it; opening into an untouched Untitled document takes its place.
//
// Asking about unsaved changes is the window's job; close() does not ask.
//
// Qt Core only. Used on the GUI thread.

#include <QList>
#include <QObject>
#include <QString>

namespace jupiter {

class DocumentViewModel;
class RecentFiles;

class WorkspaceViewModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentChanged)

public:
    explicit WorkspaceViewModel(QObject* parent = nullptr);
    ~WorkspaceViewModel() override;

    [[nodiscard]] int count() const { return static_cast<int>(m_documents.size()); }
    [[nodiscard]] DocumentViewModel* document(int index) const;
    [[nodiscard]] int indexOf(const DocumentViewModel* document) const;
    // The index of the document whose file is `path`, or -1. Paths compare as Windows does.
    [[nodiscard]] int indexOfPath(const QString& path) const;
    [[nodiscard]] DocumentViewModel* current() const { return document(m_current); }
    [[nodiscard]] int currentIndex() const { return m_current; }
    void setCurrentIndex(int index);
    // Documents with unsaved changes, in tab order.
    [[nodiscard]] QList<DocumentViewModel*> dirtyDocuments() const;

    // Files that are opened and saved are added to `recent`, which the caller owns.
    void setRecentFiles(RecentFiles* recent) { m_recent = recent; }

    // Adds an empty document after the current one and makes it current.
    DocumentViewModel* newDocument();
    // Opens a file in a new document, or switches to it if it is open. Returns its document. A
    // document created for a file that cannot be read is closed again.
    DocumentViewModel* open(const QString& path);
    // Removes a document without asking. Closing the last one leaves a new, empty document.
    void close(int index);
    // Moves a document, as dragging its tab does.
    void move(int from, int to);

signals:
    // A document was inserted at `index`.
    void documentAdded(int index);
    // The document at `index` was removed; it is deleted later.
    void documentRemoved(int index);
    void documentMoved(int from, int to);
    void currentChanged(int index);

private:
    DocumentViewModel* insert(int index);

    QList<DocumentViewModel*> m_documents;
    int m_current = -1;
    RecentFiles* m_recent = nullptr;
};

} // namespace jupiter
